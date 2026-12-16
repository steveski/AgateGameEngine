#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneMigrations.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Support/Scene/NonDefaultValues.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view SourceName = "Assets/Scenes/Main.oxscene";

		// Design/Scene.md section 6.3, byte for byte: the canonical text of Assets/Scenes/Main.oxscene
		constexpr std::string_view SceneExample = R"({
	"Entities": [
		{
			"Active": true,
			"Components": {
				"Script": {
					"Fields": {
						"Speed": 1.5,
						"Template": "5a1d7c3e9b2f4d60"
					},
					"Script": "c3d4e5f60718293a"
				},
				"Transform": {
					"Rotation": [0, 0, 0],
					"Scale": [1, 1, 1],
					"Translation": [0, 0, 0]
				}
			},
			"ID": "0a9b8c7d6e5f4a3b",
			"Name": "Board",
			"Parent": null
		},
		{
			"Active": false,
			"Components": {
				"MeshRenderer": {
					"CastShadows": true,
					"Materials": ["7f3e2d1c0b4a5968"],
					"Mesh": "0000000000000001",
					"ReceiveShadows": true,
					"Tint": [1, 0.5, 0, 1],
					"Visible": true
				},
				"Transform": {
					"Rotation": [0, 45, 0],
					"Scale": [1, 1, 1],
					"Translation": [-4.5, 8, 0]
				}
			},
			"ID": "5a1d7c3e9b2f4d60",
			"Name": "Block",
			"Parent": "0a9b8c7d6e5f4a3b"
		}
	],
	"FormatVersion": 1,
	"Name": "Main",
	"Type": "Scene"
}
)";

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		// A Scene document {Entities, FormatVersion, Name, Type} around the entity array entitiesText
		JSON MakeScene(std::string_view entitiesText)
		{
			return JSON{ { "Entities", ParseDocument(entitiesText) }, { "FormatVersion", SceneFormatVersion },
				{ "Name", "Main" }, { "Type", "Scene" } };
		}

		SceneReadContext MakeContext()
		{
			SceneReadContext context;
			context.SourceName = SourceName;
			return context;
		}

		// The value at the JSON Pointer pointer, or null when it does not resolve
		JSON GetAt(const JSON& document, const std::string& pointer)
		{
			const JSON::json_pointer location(pointer);
			return document.contains(location) ? document[location] : JSON();
		}

		// The error of a document that must fail; it is the first error the read collected
		Error ReadError(const JSON& document)
		{
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
			REQUIRE_FALSE(scene.IsOk());
			REQUIRE_FALSE(context.Diagnostics.Errors.empty());
			CHECK(context.Diagnostics.Errors.front().Pointer == scene.GetError().Pointer);
			CHECK(scene.GetError().Code == ErrorCode::ParseError);
			return scene.GetError();
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		std::vector<std::string> GetNames(const std::vector<Entity>& entities)
		{
			std::vector<std::string> names;
			names.reserve(entities.size());
			for (const Entity entity : entities)
				names.push_back(entity.GetName());
			return names;
		}

		std::vector<std::string> GetPointers(const std::vector<Error>& errors)
		{
			std::vector<std::string> pointers;
			pointers.reserve(errors.size());
			for (const Error& error : errors)
				pointers.push_back(error.Pointer);
			return pointers;
		}

		size_t CountContaining(const std::vector<Error>& errors, std::string_view text)
		{
			size_t count = 0;
			for (const Error& error : errors)
			{
				if (error.Message.find(text) != std::string::npos)
					count++;
			}
			return count;
		}

		// The names at /Entities/<i>/Name of document, in order
		std::vector<std::string> GetDocumentNames(const JSON& document)
		{
			std::vector<std::string> names;
			const JSON entities = GetAt(document, "/Entities");
			for (size_t index = 0; index < entities.size(); index++)
			{
				const JSON name = GetAt(entities, AppendJSONPointer(AppendJSONPointer("", index), "Name"));
				names.push_back(name.is_string() ? name.get<std::string>() : std::string());
			}
			return names;
		}

		// ---- The robustness case: a document with every component and its seeded mutations

		// One entity named after T holding T's first non-default value (Testing::GetNonDefaultValues)
		template<typename T>
		Entity AddComponentEntity(Scene& scene, UUIDGenerator& generator)
		{
			Entity entity = scene.CreateEntity(std::string(ComponentRegistry::Get<T>().Name), generator.Next());
			if constexpr (std::is_same_v<T, TransformComponent>)
				entity.GetComponent<TransformComponent>() = Testing::GetNonDefaultValues<TransformComponent>().front();
			else if constexpr (std::is_empty_v<T>)
				entity.AddComponent<T>();
			else
				entity.AddComponent<T>(Testing::GetNonDefaultValues<T>().front());
			return entity;
		}

		// One entity per component of the list, in list order, linked as a binary tree in that order, the subtree of
		// the third entity inactive
		template<typename... Component>
		Scope<Scene> MakeEveryComponentScene(ComponentList<Component...>)
		{
			Scope<Scene> scene = CreateScope<Scene>("Every");
			UUIDGenerator generator(Random(1234).GetState());
			const std::vector<Entity> entities = { AddComponentEntity<Component>(*scene, generator)... };
			for (size_t index = 1; index < entities.size(); index++)
				REQUIRE(scene->SetParent(entities[index], entities[(index - 1) / 2], false).IsOk());
			scene->SetActive(entities[2], false);
			return scene;
		}

		// A context that accepts every non-default value: its layers include the one the RigidBody value names
		SceneReadContext MakeEveryComponentContext()
		{
			SceneReadContext context = MakeContext();
			context.PhysicsLayers = { "Default", std::string(Testing::NonDefaultPhysicsLayer) };
			return context;
		}

		// The pointer of every value of value, value's own (pointer) first, then its members in key order or its
		// elements in index order
		void CollectPointers(const JSON& value, const std::string& pointer, std::vector<std::string>& pointers)
		{
			pointers.push_back(pointer);
			if (value.is_object())
			{
				for (const auto& [key, member] : value.get_ref<const JSON::object_t&>())
					CollectPointers(member, AppendJSONPointer(pointer, key), pointers);
			}
			else if (value.is_array())
			{
				for (size_t index = 0; index < value.size(); index++)
					CollectPointers(value[index], AppendJSONPointer(pointer, index), pointers);
			}
		}

		// The pointers of the values of document for which select is true
		template<typename Select>
		std::vector<std::string> FindPointers(const JSON& document, Select select)
		{
			std::vector<std::string> pointers;
			CollectPointers(document, "", pointers);
			std::vector<std::string> selected;
			for (std::string& pointer : pointers)
			{
				if (select(pointer, document[JSON::json_pointer(pointer)]))
					selected.push_back(std::move(pointer));
			}
			return selected;
		}

		size_t PickIndex(Random& random, size_t count)
		{
			return static_cast<size_t>(random.Integer(0, static_cast<int64_t>(count) - 1));
		}

		// A key that is close to key or another key of the same object, so that suggestions and overwrites happen
		std::string MutateKey(const std::string& key, const JSON::object_t& object, Random& random)
		{
			switch (random.Integer(0, 3))
			{
				case 0:
					// A typo: one character dropped
					return key.empty() ? std::string("x") : key.substr(0, key.size() - 1);
				case 1:
				{
					// The first letter in the other case; a key that starts with another character gains a letter
					std::string changed = key;
					if (!changed.empty() && changed[0] >= 'a' && changed[0] <= 'z')
						changed[0] = static_cast<char>(changed[0] - 'a' + 'A');
					else if (!changed.empty() && changed[0] >= 'A' && changed[0] <= 'Z')
						changed[0] = static_cast<char>(changed[0] - 'A' + 'a');
					else
						changed.insert(0, "X");
					return changed;
				}
				case 2:
					return key + "s";
				default:
				{
					// A sibling's name, which overwrites the sibling
					auto other = object.begin();
					std::advance(other, static_cast<std::ptrdiff_t>(PickIndex(random, object.size())));
					return other->first;
				}
			}
		}

		// A JSON value of a random type
		JSON MakeOtherValue(Random& random)
		{
			switch (random.Integer(0, 7))
			{
				case 0:
					return JSON();
				case 1:
					return JSON(true);
				case 2:
					return JSON(0);
				case 3:
					return JSON(-7);
				case 4:
					return JSON(2.5);
				case 5:
					return JSON("text");
				case 6:
					return JSON::array();
				default:
					return JSON::object();
			}
		}

		// A number outside most ranges, or at their edges
		JSON MakeExtremeNumber(Random& random)
		{
			constexpr std::array<double, 9> Numbers = { 1.0e30, -1.0e30, 1.0e300, -1.0e300, 0.0, -1.0, 4294967296.0,
				1.0e-45, 3.5e38 };
			return JSON(Numbers[PickIndex(random, Numbers.size())]);
		}

		JSON MakeNonFiniteNumber(Random& random)
		{
			constexpr std::array<double, 3> Numbers = { std::numeric_limits<double>::infinity(),
				-std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN() };
			return JSON(Numbers[PickIndex(random, Numbers.size())]);
		}

		// The value for an entity's ID or Parent: another entity's ID, the null UUID, uppercase hex, a fresh ID, its
		// own ID, or a value of another type
		JSON MakeEntityReference(const JSON& entities, size_t self, Random& random)
		{
			switch (random.Integer(0, 6))
			{
				case 0:
					return GetAt(
						entities, AppendJSONPointer(AppendJSONPointer("", PickIndex(random, entities.size())), "ID"));
				case 1:
					return JSON("0000000000000000");
				case 2:
					return JSON("0A9B8C7D6E5F4A3B");
				case 3:
					return JSON(UUID(random.NextUInt64() | 1u).ToString());
				case 4:
					return GetAt(entities, AppendJSONPointer(AppendJSONPointer("", self), "ID"));
				case 5:
					return JSON();
				default:
					return MakeOtherValue(random);
			}
		}

		// One random change to document: a renamed or removed key, a value of another type, an extreme or non-finite
		// number, a changed ID or Parent, a truncated array or a changed envelope
		void Mutate(JSON& document, Random& random)
		{
			switch (random.Integer(0, 8))
			{
				case 0:
				case 1:
				{
					const std::vector<std::string> objects = FindPointers(document,
						[](const std::string&, const JSON& value) { return value.is_object() && !value.empty(); });
					if (objects.empty())
						return;
					JSON::object_t& object = document[JSON::json_pointer(objects[PickIndex(random, objects.size())])]
												 .get_ref<JSON::object_t&>();
					auto member = object.begin();
					std::advance(member, static_cast<std::ptrdiff_t>(PickIndex(random, object.size())));
					const std::string key = member->first;
					JSON value = std::move(member->second);
					object.erase(key);
					if (random.Integer(0, 1) == 0)
						object[MutateKey(key, object.empty() ? JSON::object_t{ { key, JSON() } } : object, random)] =
							std::move(value);
					return;
				}
				case 2:
				{
					const std::vector<std::string> values = FindPointers(
						document, [](const std::string& pointer, const JSON&) { return !pointer.empty(); });
					if (!values.empty())
						document[JSON::json_pointer(values[PickIndex(random, values.size())])] = MakeOtherValue(random);
					return;
				}
				case 3:
				case 4:
				{
					const std::vector<std::string> numbers =
						FindPointers(document, [](const std::string&, const JSON& value) { return value.is_number(); });
					if (!numbers.empty())
					{
						document[JSON::json_pointer(numbers[PickIndex(random, numbers.size())])] =
							random.Integer(0, 1) == 0 ? MakeExtremeNumber(random) : MakeNonFiniteNumber(random);
					}
					return;
				}
				case 5:
				case 6:
				{
					JSON* entities =
						document.is_object() && document.contains("Entities") ? &document["Entities"] : nullptr;
					if (entities == nullptr || !entities->is_array() || entities->empty())
						return;
					const size_t index = PickIndex(random, entities->size());
					JSON& entity = (*entities)[index];
					if (!entity.is_object())
						return;
					const std::string key = random.Integer(0, 1) == 0 ? "ID" : "Parent";
					if (random.Integer(0, 5) == 0)
						entity.erase(key);
					else
						entity[key] = MakeEntityReference(*entities, index, random);
					return;
				}
				case 7:
				{
					const std::vector<std::string> arrays = FindPointers(document,
						[](const std::string&, const JSON& value) { return value.is_array() && !value.empty(); });
					if (arrays.empty())
						return;
					JSON& array = document[JSON::json_pointer(arrays[PickIndex(random, arrays.size())])];
					const size_t size = PickIndex(random, array.size());
					JSON::array_t& elements = array.get_ref<JSON::array_t&>();
					elements.resize(size);
					return;
				}
				default:
				{
					if (!document.is_object())
						return;
					constexpr std::array<std::string_view, 3> Keys = { "FormatVersion", "Type", "Name" };
					const std::string key(Keys[PickIndex(random, Keys.size())]);
					constexpr std::array<std::string_view, 3> Texts = { "Prefab", "Scen", "" };
					switch (random.Integer(0, 4))
					{
						case 0:
							document.erase(key);
							return;
						case 1:
							document[key] = SceneFormatVersion + 1;
							return;
						case 2:
							document[key] = 0;
							return;
						case 3:
							document[key] = std::string(Texts[PickIndex(random, Texts.size())]);
							return;
						default:
							document[key] = MakeOtherValue(random);
							return;
					}
				}
			}
		}

		// Whether every token of pointer but the last resolves in document (RFC 6901): where an error about a missing
		// or unknown key can point. Never throws.
		bool IsParentResolvable(const JSON& document, std::string_view pointer)
		{
			if (pointer.empty())
				return true;
			if (pointer.front() != '/')
				return false;
			std::vector<std::string> tokens;
			size_t start = 1;
			while (true)
			{
				const size_t slash = pointer.find('/', start);
				const std::string_view raw =
					pointer.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
				std::string token;
				for (size_t offset = 0; offset < raw.size(); offset++)
				{
					if (raw[offset] != '~')
					{
						token += raw[offset];
						continue;
					}
					if (offset + 1 >= raw.size() || (raw[offset + 1] != '0' && raw[offset + 1] != '1'))
						return false;
					token += raw[offset + 1] == '0' ? '~' : '/';
					offset++;
				}
				tokens.push_back(std::move(token));
				if (slash == std::string_view::npos)
					break;
				start = slash + 1;
			}

			const JSON* current = &document;
			for (size_t index = 0; index + 1 < tokens.size(); index++)
			{
				const std::string& token = tokens[index];
				if (current->is_object())
				{
					const JSON::object_t& object = current->get_ref<const JSON::object_t&>();
					const auto found = object.find(token);
					if (found == object.end())
						return false;
					current = &found->second;
					continue;
				}
				if (!current->is_array() || token.empty() || token.size() > 9 || (token.size() > 1 && token[0] == '0'))
					return false;
				size_t element = 0;
				for (const char digit : token)
				{
					if (digit < '0' || digit > '9')
						return false;
					element = element * 10 + static_cast<size_t>(digit - '0');
				}
				if (element >= current->size())
					return false;
				current = &(*current)[element];
			}
			return true;
		}

		bool IsDocumentErrorCode(ErrorCode code)
		{
			return code == ErrorCode::ParseError || code == ErrorCode::VersionTooNew;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("SceneSerializer: Postion fails at /Entities/0/Components/Transform/Postion with a suggestion")
		{
			const JSON document = MakeScene(R"([
				{"Components": {"Transform": {"Postion": [1, 2, 3]}}, "ID": "0a9b8c7d6e5f4a3b", "Name": "Board"}
			])");
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
			REQUIRE_FALSE(scene.IsOk());
			const Error& error = scene.GetError();
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Pointer == "/Entities/0/Components/Transform/Postion");
			CHECK(error.Message.starts_with(SourceName));
			CHECK(error.Message.find("did you mean 'Translation'?") != std::string::npos);
			REQUIRE(context.Diagnostics.Errors.size() == 1);
			CHECK(context.Diagnostics.Errors[0].Pointer == error.Pointer);
		}

		TEST_CASE("SceneSerializer: collects at most 50 errors and creates no scene")
		{
			UUIDGenerator generator(Random(1234).GetState());
			JSON entities = JSON::array();
			for (uint32_t index = 0; index < 60; index++)
			{
				entities.push_back(
					JSON{ { "Componets", JSON::object() }, { "ID", generator.Next().ToString() }, { "Name", "Typo" } });
			}
			const JSON document = { { "Entities", std::move(entities) }, { "FormatVersion", SceneFormatVersion },
				{ "Name", "Main" }, { "Type", "Scene" } };

			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
			REQUIRE_FALSE(scene.IsOk());
			REQUIRE(context.Diagnostics.Errors.size() == ReadDiagnostics::MaxErrors);
			CHECK(context.Diagnostics.Errors.front().Pointer == "/Entities/0/Componets");
			CHECK(context.Diagnostics.Errors.back().Pointer == "/Entities/49/Componets");
			// The result is the first error with the count of the others appended
			CHECK(scene.GetError().Pointer == "/Entities/0/Componets");
			CHECK(scene.GetError().Message.find("did you mean 'Components'?") != std::string::npos);
			CHECK(scene.GetError().Message.ends_with(" more)"));
		}

		TEST_CASE("SceneSerializer: duplicate IDs, dangling parents and parent cycles fail")
		{
			// A duplicate fails at its own pointer; the hint names the first entity with the ID
			const Error duplicate = ReadError(MakeScene(R"([
				{"ID": "0a9b8c7d6e5f4a3b", "Name": "First"},
				{"ID": "0a9b8c7d6e5f4a3b", "Name": "Second"}
			])"));
			CHECK(duplicate.Pointer == "/Entities/1/ID");
			CHECK(duplicate.Hint.find("/Entities/0") != std::string::npos);

			const Error dangling = ReadError(MakeScene(R"([
				{"ID": "0a9b8c7d6e5f4a3b", "Name": "Child", "Parent": "1111111111111111"}
			])"));
			CHECK(dangling.Pointer == "/Entities/0/Parent");

			// A cycle fails at its first member
			const Error cycle = ReadError(MakeScene(R"([
				{"ID": "aaaaaaaaaaaaaaaa", "Name": "A", "Parent": "bbbbbbbbbbbbbbbb"},
				{"ID": "bbbbbbbbbbbbbbbb", "Name": "B", "Parent": "aaaaaaaaaaaaaaaa"}
			])"));
			CHECK(cycle.Pointer == "/Entities/0/Parent");

			// IDs are required, 16 lowercase hex digits and never zero
			for (const std::string_view entities :
				{ R"([{"Name": "NoID"}])", R"([{"ID": "0000000000000000"}])", R"([{"ID": "0A9B8C7D6E5F4A3B"}])" })
			{
				CAPTURE(entities);
				const Error invalidID = ReadError(MakeScene(entities));
				CHECK(invalidID.Pointer == "/Entities/0/ID");
			}
		}

		TEST_CASE("SceneSerializer: missing fields take defaults and unordered entities keep sibling order")
		{
			// Children before their parent; siblings and roots keep file order
			const JSON document = MakeScene(R"([
				{"ID": "3333333333333333", "Name": "ChildA", "Parent": "1111111111111111"},
				{"Components": {"Transform": {"Translation": [1, 2, 3]}}, "ID": "1111111111111111", "Name": "Root"},
				{"ID": "2222222222222222", "Name": "ChildB", "Parent": "1111111111111111"},
				{"ID": "4444444444444444"}
			])");
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(document, context);
			REQUIRE(result.IsOk());
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(context.Diagnostics.Warnings.empty());
			const Scene& scene = *result.GetValue();
			CHECK(scene.GetName() == "Main");

			const Entity root = scene.FindEntityByUUID(UUID(0x1111111111111111));
			REQUIRE(root.IsValid());
			CHECK(GetNames(scene.GetChildren(root)) == std::vector<std::string>{ "ChildA", "ChildB" });
			CHECK(GetNames(scene.GetRootEntities()) == std::vector<std::string>{ "Root", "Entity" });
			const TransformComponent& transform = root.GetComponent<TransformComponent>();
			CHECK(transform.Translation == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(transform.Rotation == glm::vec3(0.0f));
			CHECK(transform.Scale == glm::vec3(1.0f));
			const Entity bare = scene.FindEntityByUUID(UUID(0x4444444444444444));
			REQUIRE(bare.IsValid());
			CHECK(bare.GetName() == "Entity");
			CHECK(bare.IsActive());
			CHECK_FALSE(bare.GetParent().IsValid());

			// The next save writes scene order and every field
			const JSON saved = SceneSerializer::Serialize(scene);
			REQUIRE(GetAt(saved, "/Entities").size() == 4);
			CHECK(GetAt(saved, "/Entities/0/Name") == "Root");
			CHECK(GetAt(saved, "/Entities/1/Name") == "ChildA");
			CHECK(GetAt(saved, "/Entities/1/Parent") == "1111111111111111");
			CHECK(GetAt(saved, "/Entities/2/Name") == "ChildB");
			CHECK(GetAt(saved, "/Entities/3/Name") == "Entity");
			CHECK(GetAt(saved, "/Entities/3/Active") == true);
			CHECK(saved.contains(JSON::json_pointer("/Entities/3/Parent")));
			CHECK(GetAt(saved, "/Entities/3/Parent").is_null());
			CHECK(GetAt(saved, "/Entities/3/Components/Transform")
				== JSON{ { "Rotation", { 0, 0, 0 } }, { "Scale", { 1, 1, 1 } }, { "Translation", { 0, 0, 0 } } });
		}

		TEST_CASE("SceneSerializer: wrong types, non-finite numbers, unknown enums and range violations fail")
		{
			JSON document = MakeScene(R"([
				{"Components": {"Camera": {"VerticalFieldOfView": "wide"}}, "ID": "1111111111111111", "Name": "Type"},
				{"Components": {"Transform": {"Translation": [0, 0, 0]}}, "ID": "2222222222222222", "Name": "Finite"},
				{"Components": {"Camera": {"Projection": "Fisheye"}}, "ID": "3333333333333333", "Name": "Enum"},
				{"Components": {"PointLight": {"Range": 0}}, "ID": "4444444444444444", "Name": "Range"}
			])");
			// JSON text has no infinity, so the reader meets one only in documents built in memory
			document[JSON::json_pointer("/Entities/1/Components/Transform/Translation/0")] =
				std::numeric_limits<double>::infinity();

			SceneReadContext context = MakeContext();
			REQUIRE_FALSE(SceneSerializer::Deserialize(document, context).IsOk());
			CHECK(GetPointers(context.Diagnostics.Errors)
				== std::vector<std::string>{ "/Entities/0/Components/Camera/VerticalFieldOfView",
					"/Entities/1/Components/Transform/Translation/0", "/Entities/2/Components/Camera/Projection",
					"/Entities/3/Components/PointLight/Range" });
		}

		TEST_CASE("SceneSerializer: an unknown RigidBody layer fails and hex colors read as arrays")
		{
			const JSON unknownLayer = MakeScene(R"([
				{"Components": {"RigidBody": {"Layer": "Enemy"}}, "ID": "1111111111111111", "Name": "Body"}
			])");
			SceneReadContext layers = MakeContext();
			layers.PhysicsLayers = { "Default", "Player" };
			const Result<Scope<Scene>> rejected = SceneSerializer::Deserialize(unknownLayer, layers);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Pointer == "/Entities/0/Components/RigidBody/Layer");

			const JSON knownLayer = MakeScene(R"([
				{"Components": {"RigidBody": {"Layer": "Player"}}, "ID": "1111111111111111", "Name": "Body"}
			])");
			SceneReadContext knownLayers = MakeContext();
			knownLayers.PhysicsLayers = { "Default", "Player" };
			CHECK(SceneSerializer::Deserialize(knownLayer, knownLayers).IsOk());

			// "#RRGGBB" and "#RRGGBBAA" read as sRGB values, and the writer writes arrays
			const JSON hexColors = MakeScene(R"([
				{"Components": {"DirectionalLight": {"Color": "#FF8000"}, "UIText": {"Color": "#00000080"}},
					"ID": "2222222222222222", "Name": "Sun"}
			])");
			SceneReadContext colors = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(hexColors, colors);
			REQUIRE(result.IsOk());
			const Entity sun = result.GetValue()->FindEntityByName("Sun");
			REQUIRE(sun.IsValid());
			const glm::vec3& color = sun.GetComponent<DirectionalLightComponent>().Color;
			CHECK(color.r == 1.0f);
			CHECK(color.g == doctest::Approx(128.0 / 255.0));
			CHECK(color.b == 0.0f);
			CHECK(sun.GetComponent<UITextComponent>().Color.a == doctest::Approx(128.0 / 255.0));
			const JSON saved = SceneSerializer::Serialize(*result.GetValue());
			CHECK(GetAt(saved, "/Entities/0/Components/DirectionalLight/Color").is_array());
			CHECK(GetAt(saved, "/Entities/0/Components/DirectionalLight/Color").size() == 3);
			CHECK(GetAt(saved, "/Entities/0/Components/UIText/Color").size() == 4);
		}

		TEST_CASE("SceneSerializer: undeclared Script fields are kept with a warning")
		{
			const ScriptFieldTypeResolver resolver = [](AssetHandle, std::string_view field) {
				return field == "Speed" ? ScriptFieldType::Number : ScriptFieldType::Unknown;
			};
			const JSON document = MakeScene(R"([
				{"Components": {"Script": {"Fields": {"Legacy": true, "Speed": 1.5}, "Script": "c3d4e5f60718293a"}},
					"ID": "1111111111111111", "Name": "Board"}
			])");
			SceneReadContext context = MakeContext();
			context.ResolveScriptFieldType = resolver;
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(document, context);
			REQUIRE(result.IsOk());
			REQUIRE(context.Diagnostics.Warnings.size() == 1);
			const Error& warning = context.Diagnostics.Warnings[0];
			CHECK(warning.Pointer == "/Entities/0/Components/Script/Fields/Legacy");
			const Entity board = result.GetValue()->FindEntityByName("Board");
			REQUIRE(board.IsValid());
			CHECK(board.GetComponent<ScriptComponent>().Fields == JSON{ { "Legacy", true }, { "Speed", 1.5 } });

			// A declared field of the wrong type fails
			const JSON wrong = MakeScene(R"([
				{"Components": {"Script": {"Fields": {"Speed": "fast"}, "Script": "c3d4e5f60718293a"}},
					"ID": "1111111111111111", "Name": "Board"}
			])");
			SceneReadContext wrongType = MakeContext();
			wrongType.ResolveScriptFieldType = resolver;
			const Result<Scope<Scene>> rejected = SceneSerializer::Deserialize(wrong, wrongType);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Pointer == "/Entities/0/Components/Script/Fields/Speed");

			// Without a resolver (before Phase 9) the fields are neither typed nor warned about
			SceneReadContext untyped = MakeContext();
			REQUIRE(SceneSerializer::Deserialize(document, untyped).IsOk());
			CHECK(untyped.Diagnostics.Warnings.empty());
		}

		TEST_CASE("SceneSerializer: uniqueness warnings name the first entity in scene order")
		{
			// File order X, R1, Y, R2 gives scene order R1, Y, R2, X: Y is the first camera and R2 the first
			// environment, while inactive entities and non-Primary cameras do not count
			const JSON document = MakeScene(R"([
				{"Components": {"Camera": {}, "Environment": {}}, "ID": "4444444444444444", "Name": "X",
					"Parent": "2222222222222222"},
				{"ID": "1111111111111111", "Name": "R1"},
				{"Components": {"Camera": {}}, "ID": "3333333333333333", "Name": "Y", "Parent": "1111111111111111"},
				{"Components": {"Environment": {}}, "ID": "2222222222222222", "Name": "R2"},
				{"Active": false, "Components": {"Camera": {}}, "ID": "5555555555555555", "Name": "Off"},
				{"Components": {"Camera": {"Primary": false}}, "ID": "6666666666666666", "Name": "Secondary"}
			])");
			SceneReadContext context = MakeContext();
			REQUIRE(SceneSerializer::Deserialize(document, context).IsOk());
			CHECK(context.Diagnostics.Warnings.size() == 2);
			CHECK(CountContaining(context.Diagnostics.Warnings, "first in scene order wins: 'Y'") == 1);
			CHECK(CountContaining(context.Diagnostics.Warnings, "first in scene order wins: 'R2'") == 1);
		}

		TEST_CASE("SceneSerializer: a 100,000-deep chain round-trips")
		{
			// Each link one metre above its parent; reading and writing must be iterative (Design/Scene.md §11). The
			// chain's building, updating and destruction are Hierarchy's case (WP 3.3). The document is canonical,
			// with every key and field written, so one read and one write make the whole round trip: the scene that
			// the read builds must write the document's own bytes. The entities copy one Components object, which
			// costs less than building each.
			constexpr uint32_t Depth = 100'000;
			const JSON components = { { "Transform",
				{ { "Rotation", { 0, 0, 0 } }, { "Scale", { 1, 1, 1 } }, { "Translation", { 0, 1, 0 } } } } };
			UUIDGenerator generator(Random(1234).GetState());
			JSON entities = JSON::array();
			entities.get_ref<JSON::array_t&>().reserve(Depth);
			std::string parentID;
			for (uint32_t index = 0; index < Depth; index++)
			{
				std::string id = generator.Next().ToString();
				JSON entity = JSON::object();
				entity["Active"] = true;
				entity["Components"] = components;
				entity["ID"] = id;
				entity["Name"] = "Link";
				entity["Parent"] = parentID.empty() ? JSON() : JSON(parentID);
				entities.push_back(std::move(entity));
				parentID = std::move(id);
			}
			const JSON document = { { "Entities", std::move(entities) }, { "FormatVersion", SceneFormatVersion },
				{ "Name", "Deep" }, { "Type", "Scene" } };
			const std::string canonical = WriteCanonical(document);

			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(document, context);
			REQUIRE(result.IsOk());
			CHECK(context.Diagnostics.Warnings.empty());
			Scene& scene = *result.GetValue();
			REQUIRE(scene.GetEntityCount() == Depth);
			const std::optional<UUID> deepestID = UUID::Parse(parentID);
			REQUIRE(deepestID.has_value());
			const Entity deepest = scene.FindEntityByUUID(deepestID.value_or(UUID()));
			REQUIRE(deepest.IsValid());
			// The parent links survived the read: the deepest link lies Depth metres up
			CHECK(scene.ComputeWorldTransform(deepest)[3][1] == static_cast<float>(Depth));

			// Serialized, the scene writes the document's canonical bytes again (compared as a flag, since a failure
			// would print megabytes)
			const std::string saved = WriteCanonical(SceneSerializer::Serialize(scene));
			const bool isByteIdentical = saved == canonical;
			CHECK(isByteIdentical);
		}

		TEST_CASE("SceneSerializer: the Design/Scene.md example is written byte for byte and reads back unchanged")
		{
			// The example built through the API: Board with a Script, and Block, inactive, under it
			Scene scene("Main");
			Entity board = scene.CreateEntity("Board", UUID(0x0a9b8c7d6e5f4a3b));
			board.AddComponent<ScriptComponent>(ScriptComponent{ .Script = AssetHandle(0xc3d4e5f60718293a),
				.Fields = JSON{ { "Speed", 1.5 }, { "Template", "5a1d7c3e9b2f4d60" } } });
			Entity block = scene.CreateEntity("Block", UUID(0x5a1d7c3e9b2f4d60));
			REQUIRE(scene.SetParent(block, board, false).IsOk());
			TransformComponent& transform = block.GetComponent<TransformComponent>();
			transform.Translation = { -4.5f, 8.0f, 0.0f };
			transform.Rotation = { 0.0f, 45.0f, 0.0f };
			block.AddComponent<MeshRendererComponent>(MeshRendererComponent{ .Mesh = BuiltinAssets::CubeMesh,
				.Materials = { AssetHandle(0x7f3e2d1c0b4a5968) },
				.Tint = { 1.0f, 0.5f, 0.0f, 1.0f } });
			scene.SetActive(block, false);
			const std::string written = WriteCanonical(SceneSerializer::Serialize(scene));
			CHECK(written == SceneExample);

			// Read back, the example is the same scene, with current world transforms, and writes the same bytes
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(ParseDocument(SceneExample), context);
			REQUIRE(result.IsOk());
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(context.Diagnostics.Warnings.empty());
			const Scene& read = *result.GetValue();
			CHECK(read.GetName() == "Main");
			const Entity readBlock = read.FindEntityByUUID(UUID(0x5a1d7c3e9b2f4d60));
			REQUIRE(readBlock.IsValid());
			CHECK_FALSE(readBlock.IsActive());
			CHECK(readBlock.GetParent().GetUUID() == UUID(0x0a9b8c7d6e5f4a3b));
			CHECK(readBlock.GetComponent<MeshRendererComponent>().Tint == glm::vec4(1.0f, 0.5f, 0.0f, 1.0f));
			CHECK(readBlock.GetComponent<WorldTransformComponent>().Matrix == read.ComputeWorldTransform(readBlock));
			CHECK(readBlock.GetComponent<WorldTransformComponent>().Matrix[3][0] == -4.5f);
			const std::string rewritten = WriteCanonical(SceneSerializer::Serialize(read));
			CHECK(rewritten == SceneExample);
		}

		TEST_CASE("SceneSerializer: a Prefab document reads through Deserialize with the Prefab table")
		{
			const JSON prefab = { { "Entities", ParseDocument(R"([
					{"ID": "1111111111111111", "Name": "Crate"},
					{"ID": "2222222222222222", "Name": "Lid", "Parent": "1111111111111111"}
				])") },
				{ "FormatVersion", SceneFormatVersion }, { "Name", "Crate" }, { "Type", "Prefab" } };
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(prefab, context);
			REQUIRE(result.IsOk());
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(result.GetValue()->GetName() == "Crate");
			CHECK(GetNames(result.GetValue()->GetSceneOrder()) == std::vector<std::string>{ "Crate", "Lid" });

			// The Type picks the table only by default: an injected Scene table rejects the Prefab document's Type
			SceneReadContext sceneTable = MakeContext();
			sceneTable.Migrations = &GetSceneMigrations();
			const Result<Scope<Scene>> rejected = SceneSerializer::Deserialize(prefab, sceneTable);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Code == ErrorCode::ParseError);
			CHECK(rejected.GetError().Pointer == "/Type");

			// A Prefab of a newer version is VersionTooNew
			JSON newer = prefab;
			newer["FormatVersion"] = GetPrefabMigrations().CurrentVersion + 1;
			SceneReadContext newerContext = MakeContext();
			const Result<Scope<Scene>> tooNew = SceneSerializer::Deserialize(newer, newerContext);
			REQUIRE_FALSE(tooNew.IsOk());
			CHECK(tooNew.GetError().Code == ErrorCode::VersionTooNew);
		}

		TEST_CASE("SceneSerializer: a newer FormatVersion is VersionTooNew and a missing or older one is ParseError")
		{
			JSON newer = MakeScene("[]");
			newer["FormatVersion"] = SceneFormatVersion + 1;
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				SceneReadContext context = MakeContext();
				context.Code = code;
				const Result<Scope<Scene>> tooNew = SceneSerializer::Deserialize(newer, context);
				REQUIRE_FALSE(tooNew.IsOk());
				CHECK(tooNew.GetError().Code == ErrorCode::VersionTooNew);
				CHECK(tooNew.GetError().Pointer == "/FormatVersion");
				CHECK(tooNew.GetError().Message.starts_with(SourceName));
				CHECK(tooNew.GetError().Hint == "Open it with the newer Onyx that wrote it");
				REQUIRE(context.Diagnostics.Errors.size() == 1);
				CHECK(context.Diagnostics.Errors[0].Code == ErrorCode::VersionTooNew);
			}

			// Missing, older, fractional or of another Type: the document's content is wrong
			JSON missing = MakeScene("[]");
			missing.erase("FormatVersion");
			JSON older = MakeScene("[]");
			older["FormatVersion"] = 0;
			JSON fractional = MakeScene("[]");
			fractional["FormatVersion"] = 1.5;
			JSON material = MakeScene("[]");
			material["Type"] = "Material";
			for (const auto& [document, pointer] :
				{ std::pair{ missing, "/FormatVersion" }, std::pair{ older, "/FormatVersion" },
					std::pair{ fractional, "/FormatVersion" }, std::pair{ material, "/Type" } })
			{
				CAPTURE(pointer);
				const Error error = ReadError(document);
				CHECK(error.Pointer == pointer);
			}
			const Error notObject = ReadError(ParseDocument("[]"));
			CHECK(notObject.Message.starts_with(SourceName));
			CHECK(notObject.Pointer.empty());

			// Under InvalidArgument the content errors carry that code
			SceneReadContext arguments = MakeContext();
			arguments.Code = ErrorCode::InvalidArgument;
			const Result<Scope<Scene>> rejected = SceneSerializer::Deserialize(older, arguments);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Code == ErrorCode::InvalidArgument);

			// An integral FormatVersion such as 1.0 is the current version
			JSON integral = MakeScene(R"([{"ID": "1111111111111111", "Name": "Kept"}])");
			integral["FormatVersion"] = 1.0;
			SceneReadContext integralContext = MakeContext();
			const Result<Scope<Scene>> current = SceneSerializer::Deserialize(integral, integralContext);
			REQUIRE(current.IsOk());
			CHECK(current.GetValue()->FindEntityByName("Kept").IsValid());
		}

		TEST_CASE("SceneSerializer: invalid names and more than MaxEntities entities fail without an assert or a log")
		{
			// Every name is checked before an entity is created: the error carries the context's code at the entity's
			// /Name, and no Scene call ever sees the name
			Testing::LogCapture capture;
			const JSON names = MakeScene(R"([
				{"ID": "1111111111111111", "Name": ""},
				{"ID": "2222222222222222", "Name": "Tab\tName"},
				{"ID": "3333333333333333", "Name": 7}
			])");
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				SceneReadContext context = MakeContext();
				context.Code = code;
				const Result<Scope<Scene>> result = SceneSerializer::Deserialize(names, context);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == code);
				CHECK(GetPointers(context.Diagnostics.Errors)
					== std::vector<std::string>{ "/Entities/0/Name", "/Entities/1/Name", "/Entities/2/Name" });
			}

			// One entity more than a scene holds fails at /Entities before any element is read, so CreateEntity never
			// reaches its MaxEntities error log
			JSON tooMany = MakeScene("[]");
			tooMany["Entities"].get_ref<JSON::array_t&>().resize(size_t{ Scene::MaxEntities } + 1);
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(tooMany, context);
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Code == ErrorCode::ParseError);
			CHECK(result.GetError().Pointer == "/Entities");
			CHECK(result.GetError().Message.find("MaxEntities") != std::string::npos);
			CHECK(context.Diagnostics.Errors.size() == 1);
			CHECK(capture.GetEntries().empty());
		}

		TEST_CASE(
			"SceneSerializer: with a registry asset paths read as handles and unknown handles are kept with a warning")
		{
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			const JSON document = MakeScene(R"([
				{"Components": {"MeshRenderer": {"Materials": ["Builtin/Materials/Red"], "Mesh": "Builtin/Meshes/Cube"},
					"Script": {"Script": "0123456789abcdef"}}, "ID": "1111111111111111", "Name": "Crate"}
			])");
			SceneReadContext context = MakeContext();
			context.Assets = &registry;
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(document, context);
			REQUIRE(result.IsOk());
			CHECK(context.Diagnostics.Errors.empty());
			REQUIRE(context.Diagnostics.Warnings.size() == 1);
			CHECK(context.Diagnostics.Warnings[0].Pointer == "/Entities/0/Components/Script/Script");
			CHECK(context.Diagnostics.Warnings[0].Message.starts_with(SourceName));
			const Entity crate = result.GetValue()->FindEntityByName("Crate");
			REQUIRE(crate.IsValid());
			CHECK(crate.GetComponent<MeshRendererComponent>().Mesh == BuiltinAssets::CubeMesh);
			CHECK(crate.GetComponent<MeshRendererComponent>().Materials
				== std::vector<AssetHandle>{ BuiltinAssets::RedMaterial });
			CHECK(crate.GetComponent<ScriptComponent>().Script == AssetHandle(0x0123456789abcdef));
			// The writer writes the handles, never the paths
			const JSON saved = SceneSerializer::Serialize(*result.GetValue());
			CHECK(GetAt(saved, "/Entities/0/Components/MeshRenderer/Mesh") == BuiltinAssets::CubeMesh.ToString());
			CHECK(GetAt(saved, "/Entities/0/Components/MeshRenderer/Materials/0")
				== BuiltinAssets::RedMaterial.ToString());

			// A path that names no registered asset is NotFound at its pointer, and another type is ParseError
			const JSON missing = MakeScene(R"([
				{"Components": {"MeshRenderer": {"Mesh": "Builtin/Meshes/Torus"}}, "ID": "1111111111111111"}
			])");
			SceneReadContext missingContext = MakeContext();
			missingContext.Assets = &registry;
			const Result<Scope<Scene>> notFound = SceneSerializer::Deserialize(missing, missingContext);
			REQUIRE_FALSE(notFound.IsOk());
			CHECK(notFound.GetError().Code == ErrorCode::NotFound);
			CHECK(notFound.GetError().Pointer == "/Entities/0/Components/MeshRenderer/Mesh");
			const JSON material = MakeScene(R"([
				{"Components": {"MeshRenderer": {"Mesh": "Builtin/Materials/Red"}}, "ID": "1111111111111111"}
			])");
			SceneReadContext materialContext = MakeContext();
			materialContext.Assets = &registry;
			const Result<Scope<Scene>> wrongType = SceneSerializer::Deserialize(material, materialContext);
			REQUIRE_FALSE(wrongType.IsOk());
			CHECK(wrongType.GetError().Code == ErrorCode::ParseError);
			CHECK(wrongType.GetError().Pointer == "/Entities/0/Components/MeshRenderer/Mesh");

			// Without a registry handles are read unchecked, and a path cannot be resolved
			SceneReadContext handlesOnly = MakeContext();
			const JSON handles = MakeScene(R"([
				{"Components": {"Script": {"Script": "0123456789abcdef"}}, "ID": "1111111111111111"}
			])");
			REQUIRE(SceneSerializer::Deserialize(handles, handlesOnly).IsOk());
			CHECK(handlesOnly.Diagnostics.Warnings.empty());
			const Error unresolved = ReadError(document);
			CHECK(unresolved.Pointer == "/Entities/0/Components/MeshRenderer/Mesh");
		}

		TEST_CASE(
			"SceneSerializer: SerializeEntity writes one entity and SerializeSubtree a Prefab named after its root")
		{
			Scene scene("Main");
			const Entity root = scene.CreateEntity("Root", UUID(0x1111111111111111));
			const Entity arm = scene.CreateEntity("Arm", UUID(0x2222222222222222));
			Entity hand = scene.CreateEntity("Hand", UUID(0x3333333333333333));
			const Entity leg = scene.CreateEntity("Leg", UUID(0x4444444444444444));
			static_cast<void>(scene.CreateEntity("Other", UUID(0x5555555555555555)));
			REQUIRE(scene.SetParent(arm, root, false).IsOk());
			REQUIRE(scene.SetParent(hand, arm, false).IsOk());
			REQUIRE(scene.SetParent(leg, root, false).IsOk());
			scene.SetActive(hand, false);
			hand.AddComponent<TagComponent>(TagComponent{ .Tags = { "Grip" } });

			// One Entities[] object: every key, the parent's ID and the components keyed by descriptor name
			const std::string handText = WriteCanonical(SceneSerializer::SerializeEntity(hand));
			CHECK(handText == R"({
	"Active": false,
	"Components": {
		"Tag": {
			"Tags": ["Grip"]
		},
		"Transform": {
			"Rotation": [0, 0, 0],
			"Scale": [1, 1, 1],
			"Translation": [0, 0, 0]
		}
	},
	"ID": "3333333333333333",
	"Name": "Hand",
	"Parent": "2222222222222222"
}
)");

			// Arm's subtree in scene order, as a Prefab named after Arm, whose Parent is null
			const JSON subtree = SceneSerializer::SerializeSubtree(arm);
			CHECK(GetAt(subtree, "/Type") == "Prefab");
			CHECK(GetAt(subtree, "/FormatVersion") == SceneFormatVersion);
			CHECK(GetAt(subtree, "/Name") == "Arm");
			CHECK(GetDocumentNames(subtree) == std::vector<std::string>{ "Arm", "Hand" });
			CHECK(GetAt(subtree, "/Entities/0/Parent").is_null());
			const std::string subtreeHandText = WriteCanonical(GetAt(subtree, "/Entities/1"));
			CHECK(subtreeHandText == handText);
			// The whole tree comes out in pre-order, without the other root
			CHECK(GetDocumentNames(SceneSerializer::SerializeSubtree(root))
				== std::vector<std::string>{ "Root", "Arm", "Hand", "Leg" });

			// The Prefab reads back as a scene of its own and writes the same document
			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> copy = SceneSerializer::Deserialize(subtree, context);
			REQUIRE(copy.IsOk());
			CHECK(copy.GetValue()->GetName() == "Arm");
			const std::vector<Entity> copyRoots = copy.GetValue()->GetRootEntities();
			REQUIRE(GetNames(copyRoots) == std::vector<std::string>{ "Arm" });
			const std::string subtreeText = WriteCanonical(subtree);
			const std::string copyText = WriteCanonical(SceneSerializer::SerializeSubtree(copyRoots.front()));
			CHECK(copyText == subtreeText);
		}

		TEST_CASE(
			"SceneSerializer: Environment, PostProcess, AudioListener and camera warnings point at the first loser")
		{
			// File order Ears, Moon, Sun, Off; scene order Moon, Sun, Ears (Ears is Sun's child), and Off is inactive
			const JSON document = MakeScene(R"([
				{"Components": {"AudioListener": {}}, "ID": "3333333333333333", "Name": "Ears",
					"Parent": "2222222222222222"},
				{"Components": {"AudioListener": {}, "Camera": {}, "Environment": {}, "PostProcess": {}},
					"ID": "1111111111111111", "Name": "Moon"},
				{"Components": {"AudioListener": {}, "Camera": {}, "Environment": {}, "PostProcess": {}},
					"ID": "2222222222222222", "Name": "Sun"},
				{"Active": false,
					"Components": {"AudioListener": {}, "Camera": {}, "Environment": {}, "PostProcess": {}},
					"ID": "4444444444444444", "Name": "Off"}
			])");
			SceneReadContext context = MakeContext();
			REQUIRE(SceneSerializer::Deserialize(document, context).IsOk());
			const std::vector<Error>& warnings = context.Diagnostics.Warnings;
			// The cameras first, then the components whose first active instance wins, in name order
			REQUIRE(GetPointers(warnings)
				== std::vector<std::string>{ "/Entities/2/Components/Camera/Primary",
					"/Entities/2/Components/AudioListener", "/Entities/2/Components/Environment",
					"/Entities/2/Components/PostProcess" });
			for (const Error& warning : warnings)
			{
				CAPTURE(warning.Message);
				CHECK(warning.Code == ErrorCode::Conflict);
				CHECK(warning.Message.starts_with(SourceName));
				CHECK(
					warning.Message.find("first in scene order wins: 'Moon' (1111111111111111)") != std::string::npos);
				CHECK(warning.Hint.find("'Sun' (2222222222222222)") != std::string::npos);
				CHECK(warning.Hint.find("'Off'") == std::string::npos);
			}
			CHECK(warnings[1].Message.starts_with(fmt::format("{}: 3 active entities", SourceName)));
			CHECK(warnings[1].Hint.find("'Ears' (3333333333333333) (/Entities/0)") != std::string::npos);
			CHECK(warnings[2].Message.starts_with(fmt::format("{}: 2 active entities", SourceName)));
		}

		TEST_CASE("SceneSerializer: seeded mutations of a document with every component fail cleanly or load stably")
		{
			// The canonical document with every component's non-default value reads cleanly and writes the same bytes
			const Scope<Scene> scene = MakeEveryComponentScene(AllComponents{});
			const JSON canonical = SceneSerializer::Serialize(*scene);
			const std::string canonicalText = WriteCanonical(canonical);
			{
				SceneReadContext context = MakeEveryComponentContext();
				const Result<Scope<Scene>> read = SceneSerializer::Deserialize(canonical, context);
				REQUIRE(read.IsOk());
				CHECK(context.Diagnostics.Errors.empty());
				CHECK(context.Diagnostics.Warnings.empty());
				const std::string rewritten = WriteCanonical(SceneSerializer::Serialize(*read.GetValue()));
				CHECK(rewritten == canonicalText);
			}

			// Each mutant, seeded 1234 + i, fails with a document code at pointers whose parents resolve in it, or
			// loads, and save, load, save is then stable; nothing asserts or logs
			constexpr uint32_t MutantCount = 1000;
			Testing::LogCapture capture;
			uint32_t failedCount = 0;
			uint32_t loadedCount = 0;
			for (uint32_t index = 0; index < MutantCount; index++)
			{
				const uint64_t seed = 1234 + index;
				CAPTURE(seed);
				Random random(seed);
				JSON mutant = canonical;
				const int64_t mutationCount = random.Integer(1, 3);
				for (int64_t mutation = 0; mutation < mutationCount; mutation++)
					Mutate(mutant, random);

				SceneReadContext context = MakeEveryComponentContext();
				const Result<Scope<Scene>> result = SceneSerializer::Deserialize(mutant, context);
				if (!result.IsOk())
				{
					failedCount++;
					CHECK(IsDocumentErrorCode(result.GetError().Code));
					REQUIRE_FALSE(context.Diagnostics.Errors.empty());
					CHECK(result.GetError().Pointer == context.Diagnostics.Errors.front().Pointer);
					for (const Error& error : context.Diagnostics.Errors)
					{
						CAPTURE(error.Message);
						CHECK(IsDocumentErrorCode(error.Code));
						CHECK(IsParentResolvable(mutant, error.Pointer));
					}
					continue;
				}
				loadedCount++;
				const std::string saved = WriteCanonical(SceneSerializer::Serialize(*result.GetValue()));
				SceneReadContext again = MakeEveryComponentContext();
				const Result<Scope<Scene>> reread = SceneSerializer::Deserialize(ParseDocument(saved), again);
				REQUIRE(reread.IsOk());
				const std::string savedAgain = WriteCanonical(SceneSerializer::Serialize(*reread.GetValue()));
				CHECK(savedAgain == saved);
			}
			// Both outcomes occur, so the case checks both
			CHECK(failedCount > MutantCount / 4);
			CHECK(loadedCount > MutantCount / 20);
			CHECK(capture.GetEntries().empty());
		}
	}

}
