#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The root's script aims at the prefab's own barrel (internal) and follows an owner outside the prefab
		constexpr std::string_view TurretPrefab = R"({
			"Entities": [
				{
					"Components": {
						"Script": {
							"Fields": {"Owner": "7777777777777777", "Speed": 2, "Target": "2222222222222222"},
							"Script": "c3d4e5f60718293a"
						}
					},
					"ID": "1111111111111111",
					"Name": "Turret"
				},
				{
					"Components": {"Transform": {"Translation": [0, 1, 0]}},
					"ID": "2222222222222222",
					"Name": "Barrel",
					"Parent": "1111111111111111"
				}
			],
			"FormatVersion": 1,
			"Name": "Turret",
			"Type": "Prefab"
		})";

		// A prefab of one entity
		constexpr std::string_view CratePrefab = R"({
			"Entities": [{"ID": "3333333333333333", "Name": "Crate"}],
			"FormatVersion": 1,
			"Name": "Crate",
			"Type": "Prefab"
		})";

		// A prefab has exactly one root
		constexpr std::string_view RootlessPrefab =
			R"({"Entities": [], "FormatVersion": 1, "Name": "Empty", "Type": "Prefab"})";
		constexpr std::string_view TwoRootPrefab = R"({
			"Entities": [{"ID": "1111111111111111", "Name": "A"}, {"ID": "2222222222222222", "Name": "B"}],
			"FormatVersion": 1,
			"Name": "A",
			"Type": "Prefab"
		})";

		constexpr UUID TurretID = UUID(0x1111111111111111);
		constexpr UUID BarrelID = UUID(0x2222222222222222);
		constexpr UUID OwnerID = UUID(0x7777777777777777);

		// Speed is a number; Owner and Target are entity references
		ScriptFieldType ResolveTurretField(AssetHandle, std::string_view field)
		{
			return field == "Speed" ? ScriptFieldType::Number : ScriptFieldType::Entity;
		}

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		// A one-entity prefab, Crate, whose MeshRenderer names mesh (an asset path or handle)
		std::string MakeCratePrefab(std::string_view mesh)
		{
			return R"({"Entities": [{"Components": {"MeshRenderer": {"Mesh": ")" + std::string(mesh)
				+ R"("}}, "ID": "0a9b8c7d6e5f4a3b", "Name": "Crate"}], "FormatVersion": 1, "Name": "Crate", )"
				+ R"("Type": "Prefab"})";
		}

		Ref<const Prefab> LoadPrefab(std::string_view text)
		{
			SceneReadContext context;
			context.SourceName = "Assets/Prefabs/Turret.oxprefab";
			context.ResolveScriptFieldType = &ResolveTurretField;
			Result<Ref<const Prefab>> prefab = Prefab::Load(ParseDocument(text), context);
			REQUIRE(prefab.IsOk());
			return std::move(prefab).GetValue();
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		// The first child of entity, which must have one
		Entity GetFirstChild(const Scene& scene, Entity entity)
		{
			const std::vector<Entity> children = scene.GetChildren(entity);
			REQUIRE_FALSE(children.empty());
			return children.front();
		}

		// A model of one node, Hull
		ModelData MakeHullModel()
		{
			ModelData model;
			model.Name = "Scene 0";
			ModelNode hull;
			hull.Name = "Hull";
			model.Nodes.push_back(std::move(hull));
			return model;
		}

		// Inside the first OnEntitiesDestroying, whose batch is one subtree with its root last, instantiates a prefab
		// under the dying root, duplicates the batch's first entity, a dying child, and instantiates a model under the
		// dying root, recording whether each call returned a valid Entity
		class DyingParentObserver final : public SceneObserver
		{
		public:
			DyingParentObserver(Scene& scene, const Prefab& prefab, const ModelData& model, UUIDGenerator& generator)
				: m_Scene(scene), m_Prefab(prefab), m_Model(model), m_Generator(generator)
			{}

			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				if (m_HasTried || entities.size() < 2)
					return;
				m_HasTried = true;
				InstantiateOptions options;
				options.Generator = &m_Generator;
				m_Results.push_back(m_Scene.Instantiate(m_Prefab, entities.back(), options).IsValid());
				m_Results.push_back(m_Scene.DuplicateEntity(entities.front(), options).IsValid());
				m_Results.push_back(m_Scene.InstantiateModel(m_Model, "Ship", entities.back(), options).IsValid());
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			const std::vector<bool>& GetResults() const { return m_Results; }
		private:
			Scene& m_Scene;
			const Prefab& m_Prefab;
			const ModelData& m_Model;
			UUIDGenerator& m_Generator;
			std::vector<bool> m_Results;
			bool m_HasTried = false;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Prefab: instantiation remaps internal references, Script Entity fields included, and keeps external "
				  "ones"
			* OX_TEST_PENDING("3.4"))
		{
			const Ref<const Prefab> prefab = LoadPrefab(TurretPrefab);
			CHECK(prefab->GetName() == "Turret");
			CHECK(prefab->GetEntityCount() == 2);

			Scene scene("Main");
			const Entity owner = scene.CreateEntity("Owner", OwnerID);
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			options.ResolveScriptFieldType = &ResolveTurretField;
			options.Translation = glm::vec3(5.0f, 0.0f, 0.0f);
			const Entity turret = scene.Instantiate(*prefab, owner, options);
			REQUIRE(turret.IsValid());
			const Entity barrel = GetFirstChild(scene, turret);

			// Fresh UUIDs, the parent links and the Entity-typed script fields follow the copy
			CHECK(turret.GetParent() == owner);
			CHECK(turret.GetUUID() != TurretID);
			CHECK(barrel.GetUUID() != BarrelID);
			CHECK(barrel.GetComponent<RelationshipComponent>().Parent == turret.GetUUID());
			const JSON& fields = turret.GetComponent<ScriptComponent>().Fields;
			CHECK(fields.value("Target", JSON()) == barrel.GetUUID().ToString());
			CHECK(fields.value("Owner", JSON()) == OwnerID.ToString());
			CHECK(fields.value("Speed", JSON()) == 2);
			// The root override applies; the rest of the template is copied as it is
			CHECK(turret.GetComponent<TransformComponent>().Translation == glm::vec3(5.0f, 0.0f, 0.0f));
			CHECK(barrel.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f, 1.0f, 0.0f));
			CHECK(barrel.GetName() == "Barrel");
			CHECK(scene.GetEntityCount() == 3);

			// Duplicating remaps the same way and places the copy right after the original
			const Entity duplicate = scene.DuplicateEntity(turret, options);
			REQUIRE(duplicate.IsValid());
			CHECK(scene.GetChildren(owner) == std::vector<Entity>{ turret, duplicate });
			CHECK(duplicate.GetName() == "Turret");
			const Entity duplicateBarrel = GetFirstChild(scene, duplicate);
			CHECK(duplicate.GetComponent<ScriptComponent>().Fields.value("Target", JSON())
				== duplicateBarrel.GetUUID().ToString());
			CHECK(duplicate.GetComponent<ScriptComponent>().Fields.value("Owner", JSON()) == OwnerID.ToString());
		}

		TEST_CASE("Prefab: documents with zero or two roots fail" * OX_TEST_PENDING("3.4"))
		{
			for (const std::string_view text : { RootlessPrefab, TwoRootPrefab })
			{
				CAPTURE(text);
				SceneReadContext context;
				context.SourceName = "Assets/Prefabs/Broken.oxprefab";
				const Result<Ref<const Prefab>> prefab = Prefab::Load(ParseDocument(text), context);
				REQUIRE_FALSE(prefab.IsOk());
				CHECK(prefab.GetError().Code == ErrorCode::ParseError);
				CHECK(prefab.GetError().Pointer == "/Entities");
			}

			// A Scene document is no prefab
			SceneReadContext context;
			const Result<Ref<const Prefab>> scene = Prefab::Load(
				ParseDocument(R"({"Entities": [], "FormatVersion": 1, "Name": "Main", "Type": "Scene"})"), context);
			REQUIRE_FALSE(scene.IsOk());
			CHECK(scene.GetError().Pointer == "/Type");
		}

		TEST_CASE("Prefab: an asset path reads as its handle, and a path that names no asset is NotFound at its pointer"
			* OX_TEST_PENDING("3.4"))
		{
			// Documents name assets by path or handle and readers keep the handle; an unknown path is NotFound, not
			// ParseError, at the field's JSON Pointer (Onyx/Asset/AssetReference.h)
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			SceneReadContext context;
			context.Assets = &registry;
			context.SourceName = "Assets/Prefabs/Crate.oxprefab";
			const Result<Ref<const Prefab>> crate =
				Prefab::Load(ParseDocument(MakeCratePrefab("Builtin/Meshes/Cube")), context);
			REQUIRE(crate.IsOk());
			Scene scene("Main");
			InstantiateOptions options;
			options.PreserveUUIDs = true;
			const Entity instance = scene.Instantiate(*crate.GetValue(), Entity(), options);
			REQUIRE(instance.IsValid());
			CHECK(instance.GetComponent<MeshRendererComponent>().Mesh == BuiltinAssets::CubeMesh);

			SceneReadContext unknownContext;
			unknownContext.Assets = &registry;
			unknownContext.SourceName = "Assets/Prefabs/Crate.oxprefab";
			const Result<Ref<const Prefab>> unknown =
				Prefab::Load(ParseDocument(MakeCratePrefab("Builtin/Meshes/Cub")), unknownContext);
			REQUIRE_FALSE(unknown.IsOk());
			CHECK(unknown.GetError().Code == ErrorCode::NotFound);
			CHECK(unknown.GetError().Pointer == "/Entities/0/Components/MeshRenderer/Mesh");
		}

		TEST_CASE("Prefab: the same generator seed gives the same UUIDs" * OX_TEST_PENDING("3.4"))
		{
			const Ref<const Prefab> prefab = LoadPrefab(TurretPrefab);
			std::vector<std::string> documents;
			for (uint32_t run = 0; run < 2; run++)
			{
				Scene scene("Main");
				UUIDGenerator generator(Random(1234).GetState());
				InstantiateOptions options;
				options.Generator = &generator;
				const Entity first = scene.Instantiate(*prefab, Entity(), options);
				const Entity second = scene.Instantiate(*prefab, Entity(), options);
				REQUIRE(first.IsValid());
				REQUIRE(second.IsValid());
				CHECK(first.GetUUID() != second.GetUUID());
				documents.push_back(WriteCanonical(SceneSerializer::Serialize(scene)));
			}
			CHECK(documents[0] == documents[1]);

			// A caller-chosen root ID: the generator draws only the descendants' UUIDs, in template scene order
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			options.RootID = UUID(0x5555555555555555);
			const Entity root = scene.Instantiate(*prefab, Entity(), options);
			REQUIRE(root.IsValid());
			CHECK(root.GetUUID() == UUID(0x5555555555555555));
			const Entity barrel = GetFirstChild(scene, root);
			UUIDGenerator reference(Random(1234).GetState());
			CHECK(barrel.GetUUID() == reference.Next());
		}

		TEST_CASE("Prefab: PreserveUUIDs restores a destroyed subtree to identical JSON" * OX_TEST_PENDING("3.4"))
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity level = scene.CreateEntity("Level", generator.Next());
			const Entity floor = scene.CreateEntity("Floor", generator.Next());
			Entity crate = scene.CreateEntity("Crate", generator.Next());
			Entity lid = scene.CreateEntity("Lid", generator.Next());
			const Entity wall = scene.CreateEntity("Wall", generator.Next());
			REQUIRE(scene.SetParent(floor, level, false).IsOk());
			REQUIRE(scene.SetParent(crate, level, false).IsOk());
			REQUIRE(scene.SetParent(wall, level, false).IsOk());
			REQUIRE(scene.SetParent(lid, crate, false).IsOk());
			crate.AddComponent<BoxColliderComponent>();
			crate.GetComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
			CHECK(crate.AddTag("Loot"));
			lid.SetActive(false);
			const std::string before = WriteCanonical(SceneSerializer::Serialize(scene));
			const uint32_t siblingIndex = scene.GetSiblingIndex(crate);

			// The undo snapshot: the subtree as a prefab, captured before the destruction
			SceneReadContext context;
			context.SourceName = "Undo";
			const Result<Ref<const Prefab>> snapshot = Prefab::Load(SceneSerializer::SerializeSubtree(crate), context);
			REQUIRE(snapshot.IsOk());
			scene.DestroyEntity(crate);
			const std::string destroyed = WriteCanonical(SceneSerializer::Serialize(scene));
			REQUIRE(destroyed != before);

			InstantiateOptions options;
			options.PreserveUUIDs = true;
			options.SiblingIndex = siblingIndex;
			const Entity restored = scene.Instantiate(*snapshot.GetValue(), level, options);
			REQUIRE(restored.IsValid());
			const std::string after = WriteCanonical(SceneSerializer::Serialize(scene));
			CHECK(after == before);
		}

		TEST_CASE("Scene: Instantiate fails cleanly at MaxEntities" * OX_TEST_PENDING("3.4"))
		{
			// The million-entity case of WP 3.4; CreateEntity's is WP 3.3's (Scene: CreateEntity fails cleanly at
			// MaxEntities)
			const Ref<const Prefab> turret = LoadPrefab(TurretPrefab);
			const Ref<const Prefab> crate = LoadPrefab(CratePrefab);
			Scene scene("Capacity");
			UUIDGenerator generator(Random(1234).GetState());
			for (uint32_t index = 0; index + 1 < Scene::MaxEntities; index++)
				scene.CreateEntity("Filler", generator.Next());
			REQUIRE(scene.GetEntityCount() == Scene::MaxEntities - 1);

			Testing::LogCapture capture;
			capture.Expect(LogLevel::Error, "MaxEntities", 3);
			InstantiateOptions options;
			options.Generator = &generator;
			// The two-entity prefab would exceed the cap: nothing of it is created
			CHECK_FALSE(scene.Instantiate(*turret, Entity(), options).IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities - 1);
			// The one-entity prefab fills the last slot; another copy, or a duplicate, is refused the same way
			const Entity last = scene.Instantiate(*crate, Entity(), options);
			REQUIRE(last.IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			CHECK_FALSE(scene.Instantiate(*crate, Entity(), options).IsValid());
			CHECK_FALSE(scene.DuplicateEntity(last, options).IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE(
			"Scene: Instantiate, DuplicateEntity and InstantiateModel refuse a dying parent" * OX_TEST_PENDING("3.4"))
		{
			// Inside OnEntitiesDestroying each creating call whose parent is being destroyed returns an invalid Entity
			// and logs one error, so nothing is attached to an entity about to go (Scene.md section 7)
			const Ref<const Prefab> crate = LoadPrefab(CratePrefab);
			const ModelData model = MakeHullModel();
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity doomed = scene.CreateEntity("Doomed", generator.Next());
			const Entity child = scene.CreateEntity("Child", generator.Next());
			const Entity survivor = scene.CreateEntity("Survivor", generator.Next());
			REQUIRE(scene.SetParent(child, doomed, false).IsOk());
			DyingParentObserver observer(scene, *crate, model, generator);
			scene.SetObserver(&observer);
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "", 3);
				scene.DestroyEntity(doomed);
			}
			scene.SetObserver(nullptr);

			CHECK(observer.GetResults() == std::vector<bool>{ false, false, false });
			CHECK_FALSE(doomed.IsValid());
			CHECK_FALSE(child.IsValid());
			CHECK(scene.GetEntityCount() == 1);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ survivor });
			CHECK(scene.GetChildren(survivor).empty());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Prefab: a UUID drawn twice in one call is drawn again" * OX_TEST_PENDING("3.4"))
		{
			// xoshiro256** returns rotl(s1 x 5, 7) x 9 and keeps s1 through a step when s0 equals s2, so this state
			// draws one UUID twice in a row. Every UUID of a call is drawn before any entity exists, so a UUID that
			// repeats one drawn earlier in the same call is drawn again (Scene.md section 7), for each creating call.
			const RandomState repeating = { .Words = { 0x0123456789abcdefull, 0x2545f4914f6cdd1dull,
												0x0123456789abcdefull, 0x9e3779b97f4a7c15ull } };
			UUIDGenerator reference(repeating);
			const UUID first = reference.Next();
			const UUID second = reference.Next();
			const UUID third = reference.Next();
			REQUIRE(first == second);
			REQUIRE(third != first);
			const RandomState afterThird = reference.GetState();
			const Ref<const Prefab> turret = LoadPrefab(TurretPrefab);
			Scene scene("Main");
			UUIDGenerator generator(repeating);
			InstantiateOptions options;
			options.Generator = &generator;

			SUBCASE("Instantiate")
			{
				const Entity root = scene.Instantiate(*turret, Entity(), options);
				REQUIRE(root.IsValid());
				CHECK(root.GetUUID() == first);
				const Entity barrel = GetFirstChild(scene, root);
				CHECK(barrel.GetUUID() == third);
			}
			SUBCASE("DuplicateEntity")
			{
				InstantiateOptions preserved;
				preserved.PreserveUUIDs = true;
				const Entity original = scene.Instantiate(*turret, Entity(), preserved);
				REQUIRE(original.IsValid());
				const Entity copy = scene.DuplicateEntity(original, options);
				REQUIRE(copy.IsValid());
				CHECK(copy.GetUUID() == first);
				const Entity copyBarrel = GetFirstChild(scene, copy);
				CHECK(copyBarrel.GetUUID() == third);
			}
			SUBCASE("InstantiateModel")
			{
				const Entity root = scene.InstantiateModel(MakeHullModel(), "Ship", Entity(), options);
				REQUIRE(root.IsValid());
				CHECK(root.GetUUID() == first);
				const Entity hull = GetFirstChild(scene, root);
				CHECK(hull.GetUUID() == third);
			}

			// The repeat was drawn again exactly once
			CHECK(generator.GetState() == afterThird);
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Prefab: a Name that differs from the root name fails at /Name" * OX_TEST_PENDING("3.4"))
		{
			// A prefab's name is its root's name (Scene.md section 6.1), so a document whose Name differs is a
			// ParseError at /Name whose hint names the root's name
			constexpr std::string_view RenamedPrefab = R"({
				"Entities": [{"ID": "3333333333333333", "Name": "Crate"}],
				"FormatVersion": 1,
				"Name": "Barrel",
				"Type": "Prefab"
			})";
			SceneReadContext context;
			context.SourceName = "Assets/Prefabs/Barrel.oxprefab";
			const Result<Ref<const Prefab>> renamed = Prefab::Load(ParseDocument(RenamedPrefab), context);
			REQUIRE_FALSE(renamed.IsOk());
			CHECK(renamed.GetError().Code == ErrorCode::ParseError);
			CHECK(renamed.GetError().Pointer == "/Name");
			CHECK(renamed.GetError().Hint.find("Crate") != std::string::npos);

			// The same document with the root's name loads
			const Ref<const Prefab> crate = LoadPrefab(CratePrefab);
			CHECK(crate != nullptr);
		}

		TEST_CASE("Prefab: an asset path that names no registered asset is NotFound" * OX_TEST_PENDING("3.4"))
		{
			// NotFound under either code of the context (Scene.md section 4), for a file path and a sub-asset path
			// alike, while the other content errors of a reference carry the context's code
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				const auto load = [&registry, code](std::string_view mesh) {
					SceneReadContext context;
					context.Assets = &registry;
					context.Code = code;
					context.SourceName = "Assets/Prefabs/Crate.oxprefab";
					return Prefab::Load(ParseDocument(MakeCratePrefab(mesh)), context);
				};
				for (const std::string_view path :
					{ "Assets/Models/Missing.gltf", "Assets/Models/Ship.gltf/Mesh/Hull" })
				{
					CAPTURE(path);
					const Result<Ref<const Prefab>> missing = load(path);
					REQUIRE_FALSE(missing.IsOk());
					CHECK(missing.GetError().Code == ErrorCode::NotFound);
					CHECK(missing.GetError().Pointer == "/Entities/0/Components/MeshRenderer/Mesh");
				}

				// Malformed reference text and a registered asset of another type
				for (const std::string_view mesh : { "Crate mesh", "Builtin/Materials/Default" })
				{
					CAPTURE(mesh);
					const Result<Ref<const Prefab>> invalid = load(mesh);
					REQUIRE_FALSE(invalid.IsOk());
					CHECK(invalid.GetError().Code == code);
					CHECK(invalid.GetError().Pointer == "/Entities/0/Components/MeshRenderer/Mesh");
				}

				// A registered path still reads as its handle
				const Result<Ref<const Prefab>> cube = load("Builtin/Meshes/Cube");
				CHECK(cube.IsOk());
			}
		}
	}

}
