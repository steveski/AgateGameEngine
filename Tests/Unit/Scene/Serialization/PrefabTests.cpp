#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONOrder.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Internal/Serialization/EntityReferenceRemapper.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>

#include <compare>
#include <cstdint>
#include <optional>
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

		Ref<const Prefab> LoadPrefab(
			std::string_view text, const ScriptFieldTypeResolver& resolver = &ResolveTurretField)
		{
			SceneReadContext context;
			context.SourceName = "Assets/Prefabs/Turret.oxprefab";
			context.ResolveScriptFieldType = resolver;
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

		// "<Kind> <UUID> <UUID> ...": one callback and the entities that it names, in its order
		std::string DescribeEvent(std::string_view kind, std::span<const Entity> entities)
		{
			std::string event(kind);
			for (const Entity entity : entities)
				event += " " + entity.GetUUID().ToString();
			return event;
		}

		// The events of several callbacks, one per line
		std::string JoinEvents(const std::vector<std::string>& events)
		{
			std::string joined;
			for (const std::string& event : events)
				joined += event + "\n";
			return joined;
		}

		// Records every callback in order (DescribeEvent). On request it also deactivates the last entity of the next
		// OnEntitiesCreated, a request that the scene queues during the callback and the end-of-call flush applies.
		class RecordingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override
			{
				m_Events.push_back(DescribeEvent("Created", entities));
				if (m_DeactivatesNextCreated && !entities.empty())
				{
					m_DeactivatesNextCreated = false;
					Entity last = entities.back();
					last.SetActive(false);
				}
			}
			void OnComponentAdded(Entity entity, const ComponentDescriptor&) override
			{
				m_Events.push_back(DescribeEvent("ComponentAdded", std::span<const Entity>(&entity, 1)));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				m_Events.push_back(DescribeEvent("Destroying", entities));
			}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor&) override
			{
				m_Events.push_back(DescribeEvent("ComponentRemoving", std::span<const Entity>(&entity, 1)));
			}
			void OnParentChanged(Entity entity) override
			{
				m_Events.push_back(DescribeEvent("ParentChanged", std::span<const Entity>(&entity, 1)));
			}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				m_Events.push_back(DescribeEvent("ActiveChanged", entities));
			}

			void DeactivateNextCreated() { m_DeactivatesNextCreated = true; }
			// The events since the previous call, one per line (JoinEvents)
			std::string TakeEvents() { return JoinEvents(std::exchange(m_Events, {})); }
		private:
			std::vector<std::string> m_Events;
			bool m_DeactivatesNextCreated = false;
		};

		// root's subtree in scene order: root, then each child's subtree in sibling order
		std::vector<Entity> GetSubtree(const Scene& scene, Entity root)
		{
			std::vector<Entity> subtree;
			std::vector<Entity> pending = { root };
			while (!pending.empty())
			{
				const Entity entity = pending.back();
				pending.pop_back();
				subtree.push_back(entity);
				const std::vector<Entity> children = scene.GetChildren(entity);
				pending.insert(pending.end(), children.rbegin(), children.rend());
			}
			return subtree;
		}

		std::vector<std::string> GetNames(const std::vector<Entity>& entities)
		{
			std::vector<std::string> names;
			names.reserve(entities.size());
			for (const Entity entity : entities)
				names.push_back(entity.GetName());
			return names;
		}

		// Each entity's own Active flag
		std::vector<bool> GetActiveFlags(const std::vector<Entity>& entities)
		{
			std::vector<bool> flags;
			flags.reserve(entities.size());
			for (const Entity entity : entities)
				flags.push_back(entity.IsActive());
			return flags;
		}

		// Whether each entity is active in the hierarchy
		std::vector<bool> GetActiveInHierarchy(const std::vector<Entity>& entities)
		{
			std::vector<bool> states;
			states.reserve(entities.size());
			for (const Entity entity : entities)
				states.push_back(entity.IsActiveInHierarchy());
			return states;
		}

		// A prefab built from a scene: Tower with the children Gate (inactive, with the point light and the child Bolt,
		// which has a box collider) and Flag, so a copy adds components to entities of every active state
		Ref<const Prefab> MakeTowerPrefab()
		{
			Scene source("Source");
			UUIDGenerator generator(Random(1235).GetState());
			const Entity tower = source.CreateEntity("Tower", generator.Next());
			Entity gate = source.CreateEntity("Gate", generator.Next());
			Entity bolt = source.CreateEntity("Bolt", generator.Next());
			const Entity flag = source.CreateEntity("Flag", generator.Next());
			REQUIRE(source.SetParent(gate, tower, false).IsOk());
			REQUIRE(source.SetParent(bolt, gate, false).IsOk());
			REQUIRE(source.SetParent(flag, tower, false).IsOk());
			gate.AddComponent<PointLightComponent>();
			bolt.AddComponent<BoxColliderComponent>();
			gate.SetActive(false);
			SceneReadContext context;
			context.SourceName = "Assets/Prefabs/Tower.oxprefab";
			Result<Ref<const Prefab>> prefab = Prefab::Load(SceneSerializer::SerializeSubtree(tower), context);
			REQUIRE(prefab.IsOk());
			return std::move(prefab).GetValue();
		}

		// A model of the nodes Hull, Mast (Hull's child) and Keel
		ModelData MakeRigModel()
		{
			ModelData model = MakeHullModel();
			ModelNode mast;
			mast.Name = "Mast";
			mast.Parent = 0;
			model.Nodes.push_back(std::move(mast));
			ModelNode keel;
			keel.Name = "Keel";
			model.Nodes.push_back(std::move(keel));
			return model;
		}

		// The root's script fields: Ally aims inside the prefab, Owner outside, Nobody nowhere; Label is a string that
		// happens to hold the UUID of Buddy, and Speed a number
		constexpr std::string_view ScoutPrefab = R"({
			"Entities": [
				{
					"Components": {
						"Script": {
							"Fields": {
								"Ally": "2222222222222222",
								"Label": "2222222222222222",
								"Nobody": null,
								"Owner": "7777777777777777",
								"Speed": 2
							},
							"Script": "c3d4e5f60718293a"
						}
					},
					"ID": "1111111111111111",
					"Name": "Scout"
				},
				{"ID": "2222222222222222", "Name": "Buddy", "Parent": "1111111111111111"}
			],
			"FormatVersion": 1,
			"Name": "Scout",
			"Type": "Prefab"
		})";

		ScriptFieldType ResolveScoutField(AssetHandle, std::string_view field)
		{
			if (field == "Ally" || field == "Nobody" || field == "Owner")
				return ScriptFieldType::Entity;
			if (field == "Label")
				return ScriptFieldType::String;
			return field == "Speed" ? ScriptFieldType::Number : ScriptFieldType::Unknown;
		}

		// Test-only reflected types with every kind of entity reference that the generic walk visits, since no v1
		// component has one: a link with an optional fallback, nested by value and in a list
		struct TestLink
		{
			UUID Target = {};
			std::optional<UUID> Fallback = {};
		};

		struct TestLinks
		{
			UUID Leader = {};
			std::vector<UUID> Members = {};
			std::optional<UUID> Spare = {};
			TestLink Main = {};
			std::vector<TestLink> Extra = {};
			AssetHandle Icon = {};
			float Weight = 1.0f;
		};

		// Its only references are inside the elements of a list
		struct TestLinkTable
		{
			std::vector<TestLink> Rows = {};
			std::string Title = {};
		};

	}

	template<>
	void DescribeType(TypeBuilder<TestLink>& type)
	{
		type.Name("TestLink").Documentation("A test link to an entity with an optional fallback.");
		type.Field("Target", &TestLink::Target, "Entity that the link points at.");
		type.Field("Fallback", &TestLink::Fallback, "Entity used while the target is missing.");
	}

	template<>
	void DescribeType(TypeBuilder<TestLinks>& type)
	{
		type.Name("TestLinks").Documentation("Test entity references of every kind that the generic walk visits.");
		type.Field("Leader", &TestLinks::Leader, "Leading entity.");
		type.Field("Members", &TestLinks::Members, "Member entities.");
		type.Field("Spare", &TestLinks::Spare, "Optional spare entity.");
		type.Field("Main", &TestLinks::Main, "Main link.");
		type.Field("Extra", &TestLinks::Extra, "Further links.");
		type.Field("Icon", &TestLinks::Icon, "An asset handle, which no entity remap touches.");
		type.Field("Weight", &TestLinks::Weight, "A plain number.");
	}

	template<>
	void DescribeType(TypeBuilder<TestLinkTable>& type)
	{
		type.Name("TestLinkTable").Documentation("A test table of links.");
		type.Field("Rows", &TestLinkTable::Rows, "Links, one per row.");
		type.Field("Title", &TestLinkTable::Title, "Caption of the table.");
	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Prefab: instantiation remaps internal references, Script Entity fields included, and keeps external "
				  "ones")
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

		TEST_CASE("Prefab: documents with zero or two roots fail")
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

		TEST_CASE(
			"Prefab: an asset path reads as its handle, and a path that names no asset is NotFound at its pointer")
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

		TEST_CASE("Prefab: the same generator seed gives the same UUIDs")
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

		TEST_CASE("Prefab: PreserveUUIDs restores a destroyed subtree to identical JSON")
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

		TEST_CASE("Scene: Instantiate fails cleanly at MaxEntities")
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

		TEST_CASE("Scene: Instantiate, DuplicateEntity and InstantiateModel refuse a dying parent")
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

		TEST_CASE("Prefab: a UUID drawn twice in one call is drawn again")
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

		TEST_CASE("Prefab: a Name that differs from the root name fails at /Name")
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

		TEST_CASE("Prefab: an asset path that names no registered asset is NotFound")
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

		TEST_CASE("Prefab: Instantiate, DuplicateEntity and InstantiateModel send one OnEntitiesCreated in scene order "
				  "and no callback before it")
		{
			// Each copy is built silently (Scene.md section 7): SetParent, the active refresh and the component copies
			// notify nobody while its entities are unannounced, so the call's only callback is one OnEntitiesCreated
			// with the whole copy in scene order, for inactive template entities and an inactive parent too
			const Ref<const Prefab> tower = MakeTowerPrefab();
			const ModelData rig = MakeRigModel();
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity holder = scene.CreateEntity("Holder", generator.Next());
			const Entity stage = scene.CreateEntity("Stage", generator.Next());
			holder.SetActive(false);
			RecordingObserver observer;
			scene.SetObserver(&observer);
			InstantiateOptions options;
			options.Generator = &generator;

			// Under the inactive parent no entity of a copy is active in the hierarchy, and each keeps its own flag
			const Entity first = scene.Instantiate(*tower, holder, options);
			REQUIRE(first.IsValid());
			const std::vector<Entity> firstCopy = GetSubtree(scene, first);
			CHECK(GetNames(firstCopy) == std::vector<std::string>{ "Tower", "Gate", "Bolt", "Flag" });
			CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("Created", firstCopy) }));
			CHECK(GetActiveFlags(firstCopy) == std::vector<bool>{ true, false, true, true });
			CHECK(GetActiveInHierarchy(firstCopy) == std::vector<bool>{ false, false, false, false });
			CHECK(firstCopy[1].HasComponent<PointLightComponent>());
			CHECK(firstCopy[2].HasComponent<BoxColliderComponent>());

			const Entity duplicate = scene.DuplicateEntity(first, options);
			REQUIRE(duplicate.IsValid());
			const std::vector<Entity> duplicateCopy = GetSubtree(scene, duplicate);
			CHECK(GetNames(duplicateCopy) == std::vector<std::string>{ "Tower", "Gate", "Bolt", "Flag" });
			CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("Created", duplicateCopy) }));
			CHECK(GetActiveFlags(duplicateCopy) == std::vector<bool>{ true, false, true, true });
			CHECK(GetActiveInHierarchy(duplicateCopy) == std::vector<bool>{ false, false, false, false });

			const Entity ship = scene.InstantiateModel(rig, "Ship", holder, options);
			REQUIRE(ship.IsValid());
			const std::vector<Entity> shipCopy = GetSubtree(scene, ship);
			CHECK(GetNames(shipCopy) == std::vector<std::string>{ "Ship", "Hull", "Mast", "Keel" });
			CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("Created", shipCopy) }));
			CHECK(GetActiveInHierarchy(shipCopy) == std::vector<bool>{ false, false, false, false });
			CHECK(scene.GetChildren(holder) == std::vector<Entity>{ first, duplicate, ship });

			// Under an active parent only the inactive template entity and its subtree are inactive in the hierarchy
			const Entity second = scene.Instantiate(*tower, stage, options);
			REQUIRE(second.IsValid());
			const std::vector<Entity> secondCopy = GetSubtree(scene, second);
			CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("Created", secondCopy) }));
			CHECK(GetActiveInHierarchy(secondCopy) == std::vector<bool>{ true, false, false, true });

			// The copies hold the state that the active refresh expects: activating their parent flips exactly the
			// entities whose own flags and ancestors are active, in scene order
			holder.SetActive(true);
			const std::vector<Entity> flipped = { holder, first, firstCopy[3], duplicate, duplicateCopy[3], shipCopy[0],
				shipCopy[1], shipCopy[2], shipCopy[3] };
			CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("ActiveChanged", flipped) }));

			// A request that OnEntitiesCreated makes is applied by the end-of-call flush, after the announcement
			observer.DeactivateNextCreated();
			const Entity third = scene.Instantiate(*tower, stage, options);
			REQUIRE(third.IsValid());
			const std::vector<Entity> thirdCopy = GetSubtree(scene, third);
			CHECK(observer.TakeEvents()
				== JoinEvents({ DescribeEvent("Created", thirdCopy),
					DescribeEvent("ActiveChanged", std::vector<Entity>{ thirdCopy[3] }) }));
			CHECK_FALSE(thirdCopy[3].IsActive());
			scene.SetObserver(nullptr);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Prefab: DuplicateEntity places the copy right after its source, keeps names, remaps internal "
				  "references, keeps external ones and honours RootID")
		{
			Scene scene("Main");
			UUIDGenerator sceneGenerator(Random(1235).GetState());
			const Entity owner = scene.CreateEntity("Owner", OwnerID);
			const Entity squad = scene.CreateEntity("Squad", sceneGenerator.Next());
			Entity alpha = scene.CreateEntity("Alpha", sceneGenerator.Next());
			const Entity bravo = scene.CreateEntity("Bravo", sceneGenerator.Next());
			Entity scope = scene.CreateEntity("Scope", sceneGenerator.Next());
			REQUIRE(scene.SetParent(alpha, squad, false).IsOk());
			REQUIRE(scene.SetParent(bravo, squad, false).IsOk());
			REQUIRE(scene.SetParent(scope, alpha, false).IsOk());
			// Sight, Holder and Self point into Alpha's subtree; Owner and Peer point outside it
			alpha.AddComponent<ScriptComponent>().Fields["Sight"] = scope.GetUUID().ToString();
			JSON& scopeFields = scope.AddComponent<ScriptComponent>().Fields;
			scopeFields["Holder"] = alpha.GetUUID().ToString();
			scopeFields["Owner"] = OwnerID.ToString();
			scopeFields["Peer"] = bravo.GetUUID().ToString();
			scopeFields["Self"] = scope.GetUUID().ToString();

			// RootID equals the generator's first draw, which is therefore drawn again for Scope's copy
			UUIDGenerator reference(Random(1234).GetState());
			const UUID firstDraw = reference.Next();
			const UUID secondDraw = reference.Next();
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			options.RootID = firstDraw;
			options.SiblingIndex = 0; // Ignored: the copy goes right after its source
			options.ResolveScriptFieldType = &ResolveTurretField;
			const Entity copy = scene.DuplicateEntity(alpha, options);
			REQUIRE(copy.IsValid());
			CHECK(copy.GetUUID() == firstDraw);
			CHECK(scene.GetChildren(squad) == std::vector<Entity>{ alpha, copy, bravo });
			CHECK(copy.GetName() == "Alpha");
			const Entity copyScope = GetFirstChild(scene, copy);
			CHECK(copyScope.GetName() == "Scope");
			CHECK(copyScope.GetUUID() == secondDraw);
			CHECK(generator.GetState() == reference.GetState());
			CHECK(copyScope.GetComponent<RelationshipComponent>().Parent == firstDraw);

			CHECK(copy.GetComponent<ScriptComponent>().Fields.value("Sight", JSON()) == copyScope.GetUUID().ToString());
			const JSON& copyFields = copyScope.GetComponent<ScriptComponent>().Fields;
			CHECK(copyFields.value("Holder", JSON()) == firstDraw.ToString());
			CHECK(copyFields.value("Self", JSON()) == copyScope.GetUUID().ToString());
			CHECK(copyFields.value("Owner", JSON()) == OwnerID.ToString());
			CHECK(copyFields.value("Peer", JSON()) == bravo.GetUUID().ToString());
			// The source keeps its own references
			CHECK(alpha.GetComponent<ScriptComponent>().Fields.value("Sight", JSON()) == scope.GetUUID().ToString());
			CHECK(scope.GetComponent<ScriptComponent>().Fields.value("Holder", JSON()) == alpha.GetUUID().ToString());

			// A root's copy follows it among the roots; a draw that is in use is drawn again
			UUIDGenerator replay(Random(1234).GetState());
			InstantiateOptions rootOptions;
			rootOptions.Generator = &replay;
			const Entity ownerCopy = scene.DuplicateEntity(owner, rootOptions);
			REQUIRE(ownerCopy.IsValid());
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ owner, ownerCopy, squad });
			CHECK(ownerCopy.GetName() == "Owner");
			CHECK(ownerCopy.GetUUID() == reference.Next());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Prefab: the generic walk remaps EntityRef, EntityRefList, Optional and nested Struct fields and "
				  "keeps external ones")
		{
			// No v1 component has an entity reference, so the walk that Instantiate and DuplicateEntity run over each
			// component type with one is proven on test-only reflected types
			constexpr UUID Leader = UUID(0x1000000000000001);
			constexpr UUID Member = UUID(0x1000000000000002);
			constexpr UUID Outsider = UUID(0x7000000000000007);
			constexpr UUID LeaderCopy = UUID(0x2000000000000001);
			constexpr UUID MemberCopy = UUID(0x2000000000000002);
			Utils::EntityReferenceRemapper remapper;
			remapper.Add(Leader, LeaderCopy);
			remapper.Add(Member, MemberCopy);
			CHECK(remapper.Remap(Leader) == LeaderCopy);
			CHECK(remapper.Remap(Outsider) == Outsider);
			CHECK(remapper.Remap(UUID()) == UUID());

			TestLinks links;
			links.Leader = Leader;
			links.Members = { Member, Outsider, UUID(), Leader };
			links.Spare = Member;
			links.Main = TestLink{ .Target = Outsider, .Fallback = Leader };
			links.Extra = { TestLink{ .Target = Member, .Fallback = std::nullopt },
				TestLink{ .Target = UUID(), .Fallback = Outsider } };
			links.Icon = AssetHandle(0x1000000000000001); // The bits of Leader, but an asset handle
			remapper.RemapFields(GetTypeInfo<TestLinks>(), &links);

			CHECK(links.Leader == LeaderCopy);
			CHECK(links.Members == std::vector<UUID>{ MemberCopy, Outsider, UUID(), LeaderCopy });
			CHECK(links.Spare == std::optional<UUID>(MemberCopy));
			CHECK(links.Main.Target == Outsider);
			CHECK(links.Main.Fallback == std::optional<UUID>(LeaderCopy));
			REQUIRE(links.Extra.size() == 2);
			CHECK(links.Extra[0].Target == MemberCopy);
			CHECK_FALSE(links.Extra[0].Fallback.has_value());
			CHECK(links.Extra[1].Target == UUID());
			CHECK(links.Extra[1].Fallback == std::optional<UUID>(Outsider));
			CHECK(links.Icon == AssetHandle(0x1000000000000001));
			CHECK(links.Weight == 1.0f);

			// An empty optional stays empty
			TestLink empty;
			remapper.RemapFields(GetTypeInfo<TestLink>(), &empty);
			CHECK(empty.Target == UUID());
			CHECK_FALSE(empty.Fallback.has_value());

			// The per-type judgement that lets the walk skip component types: a reference at any depth counts
			CHECK(Utils::EntityReferenceRemapper::HasEntityReferences(GetTypeInfo<TestLinks>()));
			CHECK(Utils::EntityReferenceRemapper::HasEntityReferences(GetTypeInfo<TestLinkTable>()));
			CHECK_FALSE(Utils::EntityReferenceRemapper::HasEntityReferences(GetTypeInfo<TransformComponent>()));
			CHECK_FALSE(Utils::EntityReferenceRemapper::HasEntityReferences(GetTypeInfo<MeshRendererComponent>()));
		}

		TEST_CASE("Prefab: Script Entity fields are remapped with a resolver and kept verbatim without one")
		{
			// Only the script's declarations type the entries of Script.Fields (Scripting.md section 5.2), so a copy
			// remaps the entries that the resolver types as Entity, and every entry stays as it is without a resolver
			const Ref<const Prefab> scout = LoadPrefab(ScoutPrefab, &ResolveScoutField);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			options.ResolveScriptFieldType = &ResolveScoutField;
			const Entity remapped = scene.Instantiate(*scout, Entity(), options);
			REQUIRE(remapped.IsValid());
			const Entity buddy = GetFirstChild(scene, remapped);
			const JSON& fields = remapped.GetComponent<ScriptComponent>().Fields;
			CHECK(fields.value("Ally", JSON()) == buddy.GetUUID().ToString());
			CHECK(fields.value("Owner", JSON()) == OwnerID.ToString());
			CHECK(fields.value("Nobody", JSON("unset")).is_null());
			CHECK(fields.value("Label", JSON()) == BarrelID.ToString());
			CHECK(fields.value("Speed", JSON()) == 2);

			// DuplicateEntity remaps the same entries
			const Entity duplicate = scene.DuplicateEntity(remapped, options);
			REQUIRE(duplicate.IsValid());
			const Entity duplicateBuddy = GetFirstChild(scene, duplicate);
			const JSON& duplicateFields = duplicate.GetComponent<ScriptComponent>().Fields;
			CHECK(duplicateFields.value("Ally", JSON()) == duplicateBuddy.GetUUID().ToString());
			CHECK(duplicateFields.value("Label", JSON()) == BarrelID.ToString());

			// Without a resolver the fields are the template's, byte for byte, internal references included
			const JSON templateFields = ParseDocument(R"({"Ally": "2222222222222222", "Label": "2222222222222222",
				"Nobody": null, "Owner": "7777777777777777", "Speed": 2})");
			InstantiateOptions untyped;
			untyped.Generator = &generator;
			const Entity verbatim = scene.Instantiate(*scout, Entity(), untyped);
			REQUIRE(verbatim.IsValid());
			CHECK(std::is_eq(Utils::CompareJSON(verbatim.GetComponent<ScriptComponent>().Fields, templateFields)));
			const Entity verbatimDuplicate = scene.DuplicateEntity(verbatim, untyped);
			REQUIRE(verbatimDuplicate.IsValid());
			CHECK(std::is_eq(
				Utils::CompareJSON(verbatimDuplicate.GetComponent<ScriptComponent>().Fields, templateFields)));
		}

		TEST_CASE("Prefab: DuplicateEntity and InstantiateModel at MaxEntities log one error each and create nothing")
		{
			// As for Instantiate (Scene: Instantiate fails cleanly at MaxEntities), a copy that would exceed
			// MaxEntities is refused whole before anything is drawn, created or announced, with one error naming
			// MaxEntities
			Scene scene("Capacity");
			UUIDGenerator generator(Random(1234).GetState());
			for (uint32_t index = 0; index + 4 < Scene::MaxEntities; index++)
				scene.CreateEntity("Filler", generator.Next());
			const Entity group = scene.CreateEntity("Group", generator.Next());
			const Entity left = scene.CreateEntity("Left", generator.Next());
			const Entity right = scene.CreateEntity("Right", generator.Next());
			REQUIRE(scene.SetParent(left, group, false).IsOk());
			REQUIRE(scene.SetParent(right, group, false).IsOk());
			REQUIRE(scene.GetEntityCount() == Scene::MaxEntities - 1);

			RecordingObserver observer;
			scene.SetObserver(&observer);
			InstantiateOptions options;
			options.Generator = &generator;
			ModelData empty;
			empty.Name = "Scene 0";
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxEntities", 4);
				capture.Expect(LogLevel::Error, "a duplicate of 'Group' (3 entities)");
				capture.Expect(LogLevel::Error, "an instance of model 'Ship' (2 entities)");
				capture.Expect(LogLevel::Error, "a duplicate of 'Left' (1 entity)");
				capture.Expect(LogLevel::Error, "an instance of model 'Raft' (1 entity)");

				// One slot is free: the three-entity subtree and the two-entity model do not fit
				const RandomState before = generator.GetState();
				CHECK_FALSE(scene.DuplicateEntity(group, options).IsValid());
				CHECK_FALSE(scene.InstantiateModel(MakeHullModel(), "Ship", Entity(), options).IsValid());
				CHECK(scene.GetEntityCount() == Scene::MaxEntities - 1);
				CHECK(generator.GetState() == before);
				CHECK(observer.TakeEvents().empty());

				// A model without nodes is its root alone, which fills the last slot; after it nothing fits
				const Entity raft = scene.InstantiateModel(empty, "Raft", Entity(), options);
				REQUIRE(raft.IsValid());
				CHECK(scene.GetEntityCount() == Scene::MaxEntities);
				CHECK(observer.TakeEvents() == JoinEvents({ DescribeEvent("Created", std::vector<Entity>{ raft }) }));
				CHECK_FALSE(scene.DuplicateEntity(left, options).IsValid());
				CHECK_FALSE(scene.InstantiateModel(empty, "Raft", group, options).IsValid());
				CHECK(scene.GetEntityCount() == Scene::MaxEntities);
				CHECK(observer.TakeEvents().empty());
			}
			scene.SetObserver(nullptr);
			CHECK(scene.GetChildren(group) == std::vector<Entity>{ left, right });

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}
	}

}
