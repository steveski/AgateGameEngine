#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view SourceName = "Assets/Scenes/Main.oxscene";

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

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("SceneSerializer: Postion fails at /Entities/0/Components/Transform/Postion with a suggestion"
			* OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: collects at most 50 errors and creates no scene" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: duplicate IDs, dangling parents and parent cycles fail" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: missing fields take defaults and unordered entities keep sibling order"
			* OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: wrong types, non-finite numbers, unknown enums and range violations fail"
			* OX_TEST_PENDING("3.4"))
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

		TEST_CASE(
			"SceneSerializer: an unknown RigidBody layer fails and hex colors read as arrays" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: undeclared Script fields are kept with a warning" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: uniqueness warnings name the first entity in scene order" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("SceneSerializer: a 100,000-deep chain round-trips" * OX_TEST_PENDING("3.4"))
		{
			// Each link one metre above its parent; reading and writing must be iterative (Design/Scene.md §11). The
			// chain's building, updating and destruction are Hierarchy's case (WP 3.3).
			constexpr uint32_t Depth = 100'000;
			UUIDGenerator generator(Random(1234).GetState());
			JSON entities = JSON::array();
			std::string parentID;
			for (uint32_t index = 0; index < Depth; index++)
			{
				const std::string id = generator.Next().ToString();
				entities.push_back(JSON{ { "Components", { { "Transform", { { "Translation", { 0, 1, 0 } } } } } },
					{ "ID", id }, { "Name", "Link" }, { "Parent", parentID.empty() ? JSON() : JSON(parentID) } });
				parentID = id;
			}
			const JSON document = { { "Entities", std::move(entities) }, { "FormatVersion", SceneFormatVersion },
				{ "Name", "Deep" }, { "Type", "Scene" } };

			SceneReadContext context = MakeContext();
			const Result<Scope<Scene>> result = SceneSerializer::Deserialize(document, context);
			REQUIRE(result.IsOk());
			Scene& scene = *result.GetValue();
			REQUIRE(scene.GetEntityCount() == Depth);
			const std::optional<UUID> deepestID = UUID::Parse(parentID);
			REQUIRE(deepestID.has_value());
			const Entity deepest = scene.FindEntityByUUID(deepestID.value_or(UUID()));
			REQUIRE(deepest.IsValid());
			// The parent links survived the read: the deepest link lies Depth metres up
			CHECK(scene.ComputeWorldTransform(deepest)[3][1] == static_cast<float>(Depth));

			// Serialize, read back and serialize again: the same canonical bytes (compared as a flag, since a failure
			// would print megabytes)
			const std::string saved = WriteCanonical(SceneSerializer::Serialize(scene));
			SceneReadContext again = MakeContext();
			const Result<Scope<Scene>> reread = SceneSerializer::Deserialize(ParseDocument(saved), again);
			REQUIRE(reread.IsOk());
			CHECK(reread.GetValue()->GetEntityCount() == Depth);
			const std::string savedAgain = WriteCanonical(SceneSerializer::Serialize(*reread.GetValue()));
			const bool isByteIdentical = savedAgain == saved;
			CHECK(isByteIdentical);
		}
	}

}
