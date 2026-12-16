#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Records every notification as one line: the callback, then the names of its entities in the order received
		class RecordingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override { Record("Created", entities); }
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				// Still valid while the observer sees them
				for (const Entity entity : entities)
					CHECK(entity.IsValid());
				Record("Destroying", entities);
			}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnParentChanged(Entity entity) override { m_Events.push_back("Parent " + entity.GetName()); }
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override { Record("Active", entities); }

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
		private:
			void Record(std::string_view callback, std::span<const Entity> entities)
			{
				std::string event(callback);
				for (const Entity entity : entities)
				{
					event += ' ';
					event += entity.GetName();
				}
				m_Events.push_back(std::move(event));
			}
		private:
			std::vector<std::string> m_Events;
		};

		// One of entities, drawn from random; entities is not empty
		Entity PickEntity(Random& random, const std::vector<Entity>& entities)
		{
			return entities[static_cast<size_t>(random.Integer(0, static_cast<int64_t>(entities.size()) - 1))];
		}

		std::string Repeat(std::string_view text, size_t count)
		{
			std::string repeated;
			for (size_t index = 0; index < count; index++)
				repeated += text;
			return repeated;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Scene: CreateEntity adds the core components and appends a root" * OX_TEST_PENDING("3.3"))
		{
			Scene scene("Main");
			CHECK(scene.GetName() == "Main");
			RecordingObserver observer;
			scene.SetObserver(&observer);
			UUIDGenerator generator(Random(1234).GetState());
			const UUID boardID = generator.Next();

			const Entity board = scene.CreateEntity("Board", boardID);
			REQUIRE(board.IsValid());
			CHECK(board.GetScene() == &scene);
			CHECK(board.HasComponent<IDComponent>());
			CHECK(board.HasComponent<NameComponent>());
			CHECK(board.HasComponent<RelationshipComponent>());
			CHECK(board.HasComponent<TransformComponent>());
			CHECK(board.HasComponent<WorldTransformComponent>());
			CHECK_FALSE(board.HasComponent<DisabledComponent>());
			CHECK_FALSE(board.HasComponent<InactiveInHierarchyComponent>());
			CHECK(board.GetUUID() == boardID);
			CHECK(board.GetComponent<IDComponent>().ID == boardID);
			CHECK(board.GetName() == "Board");
			CHECK(board.GetComponent<RelationshipComponent>().Parent.IsNull());
			CHECK(board.GetComponent<RelationshipComponent>().Children.empty());
			CHECK_FALSE(board.GetParent().IsValid());
			CHECK(board.IsActive());
			CHECK(board.IsActiveInHierarchy());
			CHECK(board.GetComponent<WorldTransformComponent>().Matrix == glm::mat4(1.0f));

			// Creation is immediate even while the scene defers, and each new entity is a root after the last one
			Entity block;
			{
				const DeferralScope deferral(scene);
				block = scene.CreateEntity("Block", generator.Next());
				CHECK(block.IsValid());
			}
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ board, block });
			CHECK(scene.GetSceneOrder() == std::vector<Entity>{ board, block });
			CHECK(scene.GetSiblingIndex(block) == 1);
			CHECK(scene.GetEntityCount() == 2);
			CHECK(scene.FindEntityByUUID(boardID) == board);
			CHECK(scene.FindEntityByName("Block") == block);
			CHECK(scene.Resolve(board.GetEntityHandle()) == board);
			// One notification per creating call
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Created Board", "Created Block" });

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("Scene: DestroyEntity destroys the subtree children first" * OX_TEST_PENDING("3.3"))
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity root = scene.CreateEntity("Root", generator.Next());
			const Entity arm = scene.CreateEntity("Arm", generator.Next());
			const Entity hand = scene.CreateEntity("Hand", generator.Next());
			const Entity finger = scene.CreateEntity("Finger", generator.Next());
			const Entity leg = scene.CreateEntity("Leg", generator.Next());
			const Entity other = scene.CreateEntity("Other", generator.Next());
			REQUIRE(scene.SetParent(arm, root, false).IsOk());
			REQUIRE(scene.SetParent(hand, arm, false).IsOk());
			REQUIRE(scene.SetParent(finger, arm, false).IsOk());
			REQUIRE(scene.SetParent(leg, root, false).IsOk());
			const UUID handID = hand.GetUUID();
			RecordingObserver observer;
			scene.SetObserver(&observer);

			scene.DestroyEntity(root);

			// One notification with the subtree in post-order while it is still valid, then the destruction
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Destroying Hand Finger Arm Leg Root" });
			for (const Entity destroyed : { root, arm, hand, finger, leg })
				CHECK_FALSE(destroyed.IsValid());
			CHECK(other.IsValid());
			CHECK(scene.GetEntityCount() == 1);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ other });
			CHECK_FALSE(scene.FindEntityByUUID(handID).IsValid());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("Scene: FindEntityByIndex returns the live entity of GetEntityIndex and nothing for a freed slot"
			* OX_TEST_PENDING("3.3"))
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity first = scene.CreateEntity("First", generator.Next());
			const Entity second = scene.CreateEntity("Second", generator.Next());
			const uint32_t firstIndex = scene.GetEntityIndex(first);

			CHECK(firstIndex == entt::to_entity(static_cast<entt::entity>(first)));
			CHECK(scene.FindEntityByIndex(firstIndex) == first);
			CHECK(scene.FindEntityByIndex(scene.GetEntityIndex(second)) == second);
			CHECK_FALSE(scene.FindEntityByIndex(Scene::MaxEntities).IsValid());

			scene.DestroyEntity(first);
			CHECK_FALSE(scene.FindEntityByIndex(firstIndex).IsValid());

			// EnTT recycles the freed slot with a new version: the index finds the new entity, never the old one
			const Entity third = scene.CreateEntity("Third", generator.Next());
			CHECK(scene.GetEntityIndex(third) == firstIndex);
			CHECK(scene.FindEntityByIndex(firstIndex) == third);
			CHECK(third != first);
		}

		TEST_CASE("Scene: ValidateEntityName and ValidateTag accept 1-256 and 1-64 code points without control "
				  "characters"
			* OX_TEST_PENDING("3.3"))
		{
			CHECK(Scene::ValidateEntityName("Board").IsOk());
			CHECK(Scene::ValidateEntityName("Grüne Kiste ✓").IsOk());
			CHECK(Scene::ValidateEntityName(Repeat("é", 256)).IsOk());
			CHECK_FALSE(Scene::ValidateEntityName(Repeat("é", 257)).IsOk());
			CHECK_FALSE(Scene::ValidateEntityName("Line\nBreak").IsOk());
			CHECK_FALSE(Scene::ValidateEntityName("\xff").IsOk());

			// Failures carry the caller's code and pointer
			const Result<void> empty = Scene::ValidateEntityName("", "/Entities/3/Name", ErrorCode::ParseError);
			REQUIRE_FALSE(empty.IsOk());
			CHECK(empty.GetError().Code == ErrorCode::ParseError);
			CHECK(empty.GetError().Pointer == "/Entities/3/Name");
			const Result<void> control = Scene::ValidateEntityName("Tab\tbed");
			REQUIRE_FALSE(control.IsOk());
			CHECK(control.GetError().Code == ErrorCode::InvalidArgument);

			CHECK(Scene::ValidateTag("Enemy").IsOk());
			CHECK(Scene::ValidateTag(Repeat("é", 64)).IsOk());
			CHECK_FALSE(Scene::ValidateTag(Repeat("a", 65)).IsOk());
			CHECK_FALSE(Scene::ValidateTag("").IsOk());
			const Result<void> tag = Scene::ValidateTag("Bell\a", "/Tags/0", ErrorCode::ParseError);
			REQUIRE_FALSE(tag.IsOk());
			CHECK(tag.GetError().Code == ErrorCode::ParseError);
			CHECK(tag.GetError().Pointer == "/Tags/0");
		}

		TEST_CASE("Scene: invariants hold after 1,000 seeded random operations" * OX_TEST_PENDING("3.3"))
		{
			constexpr uint64_t Seed = 1234;
			CAPTURE(Seed);
			Random random(Seed);
			UUIDGenerator generator(Random(Seed + 1).GetState());
			Scene scene("Property");

			for (uint32_t operation = 0; operation < 1000; operation++)
			{
				CAPTURE(operation);
				const std::vector<Entity> entities = scene.GetSceneOrder();
				const int64_t kind = entities.empty() ? 0 : random.Integer(0, 6);
				if (kind == 0)
				{
					// Create, as a root or under a random entity
					const bool isRoot = entities.empty() || random.Value() < 0.3;
					const Entity parent = isRoot ? Entity() : PickEntity(random, entities);
					const Entity created = scene.CreateEntity("Node", generator.Next());
					REQUIRE(created.IsValid());
					if (parent.IsValid())
						CHECK(scene.SetParent(created, parent, false).IsOk());
				}
				else if (kind == 1)
				{
					scene.DestroyEntity(PickEntity(random, entities));
				}
				else if (kind == 2)
				{
					// Reparent anywhere: cycles fail and change nothing
					const Entity child = PickEntity(random, entities);
					const Entity parent = random.Value() < 0.2 ? Entity() : PickEntity(random, entities);
					const bool isCycle = parent.IsValid() && (parent == child || scene.IsDescendantOf(parent, child));
					const auto siblingIndex = static_cast<uint32_t>(random.Integer(0, 4));
					const bool keepWorldTransform = random.Value() < 0.5;
					CHECK(scene.SetParent(child, parent, keepWorldTransform, siblingIndex).IsOk() == !isCycle);
				}
				else if (kind == 3)
				{
					Entity entity = PickEntity(random, entities);
					entity.SetActive(!entity.IsActive());
				}
				else if (kind == 4)
				{
					// At most one collider per entity
					Entity entity = PickEntity(random, entities);
					if (entity.HasComponent<BoxColliderComponent>())
						entity.RemoveComponent<BoxColliderComponent>();
					else
						entity.AddComponent<BoxColliderComponent>();
				}
				else if (kind == 5)
				{
					Entity entity = PickEntity(random, entities);
					const std::string tag = random.Value() < 0.5 ? "Red" : "Blue";
					if (!entity.AddTag(tag))
						CHECK(entity.RemoveTag(tag));
				}
				else
				{
					// Deferred requests change nothing until the flush (invariant 4)
					Entity target = PickEntity(random, entities);
					const bool wasActive = target.IsActive();
					const size_t count = scene.GetEntityCount();
					{
						const DeferralScope deferral(scene);
						target.SetActive(!wasActive);
						scene.DestroyEntity(PickEntity(random, entities));
						CHECK(target.IsActive() == wasActive);
						CHECK(scene.GetEntityCount() == count);
					}
					scene.FlushStructuralChanges();
				}

				std::string failure;
				REQUIRE_MESSAGE(scene.CheckInvariants(failure), failure);
			}
		}

		TEST_CASE("Scene: CreateEntity fails cleanly at MaxEntities" * OX_TEST_PENDING("3.3"))
		{
			// The million-entity case of WP 3.3; Instantiate's is WP 3.4's (Scene: Instantiate fails cleanly at
			// MaxEntities)
			Scene scene("Capacity");
			UUIDGenerator generator(Random(1234).GetState());
			for (uint32_t index = 0; index + 1 < Scene::MaxEntities; index++)
				scene.CreateEntity("Filler", generator.Next());
			REQUIRE(scene.GetEntityCount() == Scene::MaxEntities - 1);

			// The last slot fills; the next creation is refused with one error log and changes nothing
			const Entity last = scene.CreateEntity("Last", generator.Next());
			REQUIRE(last.IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			const UUID refusedID = generator.Next();
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxEntities");
				CHECK_FALSE(scene.CreateEntity("Overflow", refusedID).IsValid());
			}
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			CHECK_FALSE(scene.FindEntityByUUID(refusedID).IsValid());

			// A destroyed entity frees its slot for the next creation
			scene.DestroyEntity(last);
			CHECK(scene.GetEntityCount() == Scene::MaxEntities - 1);
			const Entity replacement = scene.CreateEntity("Replacement", refusedID);
			CHECK(replacement.IsValid());
			CHECK(scene.FindEntityByUUID(refusedID) == replacement);
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}
	}

}
