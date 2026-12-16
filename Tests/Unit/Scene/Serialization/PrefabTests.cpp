#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>

#include <cstdint>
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
	}

}
