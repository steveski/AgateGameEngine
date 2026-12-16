#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"
#include "Unit/Scene/Core/ComponentLabels.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// "OK", "InvalidArgument" or "Other error": the outcome of a SetParent call
		std::string DescribeOutcome(const Result<void>& result)
		{
			if (result.IsOk())
				return "OK";
			return result.GetError().Code == ErrorCode::InvalidArgument ? "InvalidArgument" : "Other error";
		}

		// Whether text contains part; never throws, so a CHECK may call it
		bool Contains(std::string_view text, std::string_view part)
		{
			return text.find(part) != std::string_view::npos;
		}

		// Records every notification as one line, as RecordingObserver does, and whether the scene held a deferral
		// level in every callback; then runs the test's hook for the callback, if one is set. The hooks tell entities
		// and components apart by identity; the names only label the record.
		class HookObserver final : public SceneObserver
		{
		public:
			using EntitiesHook = std::function<void(std::span<const Entity>)>;
			using EntityHook = std::function<void(Entity)>;
			using ComponentHook = std::function<void(Entity, const ComponentDescriptor&)>;

			explicit HookObserver(const Scene& scene)
				: m_Scene(scene)
			{}

			void OnEntitiesCreated(std::span<const Entity> entities) override
			{
				Record("Created", entities);
				if (m_CreatedHook)
					m_CreatedHook(entities);
			}
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				Record("Added " + entity.GetName() + " " + Testing::GetComponentLabel(component));
				if (m_AddedHook)
					m_AddedHook(entity, component);
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				Record("Destroying", entities);
				if (m_DestroyingHook)
					m_DestroyingHook(entities);
			}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				Record("Removing " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnParentChanged(Entity entity) override
			{
				Record("Parent " + entity.GetName());
				if (m_ParentChangedHook)
					m_ParentChangedHook(entity);
			}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override { Record("Active", entities); }

			void SetCreatedHook(EntitiesHook hook) { m_CreatedHook = std::move(hook); }
			void SetAddedHook(ComponentHook hook) { m_AddedHook = std::move(hook); }
			void SetDestroyingHook(EntitiesHook hook) { m_DestroyingHook = std::move(hook); }
			void SetParentChangedHook(EntityHook hook) { m_ParentChangedHook = std::move(hook); }

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
			// Whether every callback so far ran while the scene held a deferral level
			bool HasAlwaysDeferred() const { return m_HasAlwaysDeferred; }
		private:
			void Record(std::string event)
			{
				m_HasAlwaysDeferred = m_HasAlwaysDeferred && m_Scene.IsDeferring();
				m_Events.push_back(std::move(event));
			}
			void Record(std::string_view callback, std::span<const Entity> entities)
			{
				std::string event(callback);
				for (const Entity entity : entities)
				{
					event += ' ';
					event += entity.GetName();
				}
				Record(std::move(event));
			}
		private:
			const Scene& m_Scene;
			std::vector<std::string> m_Events;
			EntitiesHook m_CreatedHook;
			ComponentHook m_AddedHook;
			EntitiesHook m_DestroyingHook;
			EntityHook m_ParentChangedHook;
			bool m_HasAlwaysDeferred = true;
		};

		// Counts the flips and destructions reported, without recording names, for the cases with tens of thousands of
		// callbacks; notes how many flips came before the first destruction and whether its first entity was active
		// then
		class CountingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				if (m_DestroyedCount == 0)
				{
					m_FlipCountAtDestruction = m_FlipCount;
					m_IsFirstDestroyedActive = entities.front().IsActive();
				}
				m_DestroyedCount += entities.size();
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				m_FlipCount += entities.size();
			}

			size_t GetFlipCount() const { return m_FlipCount; }
			size_t GetDestroyedCount() const { return m_DestroyedCount; }
			// The flips reported before the first destruction
			size_t GetFlipCountAtDestruction() const { return m_FlipCountAtDestruction; }
			// Whether the first entity of the first destruction had its own Active flag set when it was reported
			bool IsFirstDestroyedActive() const { return m_IsFirstDestroyedActive; }
		private:
			size_t m_FlipCount = 0;
			size_t m_DestroyedCount = 0;
			size_t m_FlipCountAtDestruction = 0;
			bool m_IsFirstDestroyedActive = false;
		};

		// Records every notification as one line: the callback, then the names of its entities in the order received
		class RecordingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override { Record("Created", entities); }
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override { Record("Destroying", entities); }
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + Testing::GetComponentLabel(component));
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

		// Requests structural changes from inside the flush, as runtime systems do: destroying the spawner requests the
		// destruction of its target, and while respawning every destroyed entity creates an "Echo" and requests its
		// destruction, so those requests never end. It tells entities apart by handle, never by name; the names only
		// label the record.
		class RequestingObserver final : public SceneObserver
		{
		public:
			RequestingObserver(Scene& scene, UUIDGenerator& generator)
				: m_Scene(scene), m_Generator(generator)
			{}

			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				for (const Entity entity : entities)
				{
					m_Destroyed.push_back(entity.GetName());
					if (m_Spawner.IsValid() && entity == m_Spawner)
					{
						m_Scene.DestroyEntity(m_Target);
						m_Spawner = {};
					}
					else if (m_IsRespawning)
					{
						m_Scene.DestroyEntity(m_Scene.CreateEntity("Echo", m_Generator.Next()));
					}
				}
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			// The next destruction of spawner requests the destruction of target
			void SetSpawner(Entity spawner, Entity target)
			{
				m_Spawner = spawner;
				m_Target = target;
			}
			void SetRespawning(bool isRespawning) { m_IsRespawning = isRespawning; }
			std::vector<std::string> TakeDestroyed() { return std::exchange(m_Destroyed, {}); }
		private:
			Scene& m_Scene;
			UUIDGenerator& m_Generator;
			std::vector<std::string> m_Destroyed;
			Entity m_Spawner;
			Entity m_Target;
			bool m_IsRespawning = false;
		};

		// Requests the destruction of every entity that a creating call announces while destroying created entities,
		// and of every entity that gains a component while destroying on add; records the destroyed names and whether
		// the scene held a deferral level in every callback
		class DestroyRequestingObserver final : public SceneObserver
		{
		public:
			explicit DestroyRequestingObserver(Scene& scene)
				: m_Scene(scene)
			{}

			void OnEntitiesCreated(std::span<const Entity> entities) override
			{
				RecordCallback();
				if (!m_DestroysCreated)
					return;
				for (const Entity entity : entities)
					m_Scene.DestroyEntity(entity);
			}
			void OnComponentAdded(Entity entity, const ComponentDescriptor&) override
			{
				RecordCallback();
				if (m_DestroysOnAdd)
					m_Scene.DestroyEntity(entity);
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				RecordCallback();
				for (const Entity entity : entities)
					m_Destroyed.push_back(entity.GetName());
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override { RecordCallback(); }
			void OnParentChanged(Entity) override { RecordCallback(); }
			void OnActiveInHierarchyChanged(std::span<const Entity>) override { RecordCallback(); }

			void SetDestroysCreated(bool destroysCreated) { m_DestroysCreated = destroysCreated; }
			void SetDestroysOnAdd(bool destroysOnAdd) { m_DestroysOnAdd = destroysOnAdd; }
			std::vector<std::string> TakeDestroyed() { return std::exchange(m_Destroyed, {}); }
			// Whether every callback so far ran while the scene held a deferral level
			bool HasAlwaysDeferred() const { return m_HasAlwaysDeferred; }
		private:
			void RecordCallback() { m_HasAlwaysDeferred = m_HasAlwaysDeferred && m_Scene.IsDeferring(); }
		private:
			Scene& m_Scene;
			std::vector<std::string> m_Destroyed;
			bool m_DestroysCreated = false;
			bool m_DestroysOnAdd = false;
			bool m_HasAlwaysDeferred = true;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("DestroyQueue: requests apply at the flush in request order")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity crate = scene.CreateEntity("Crate", generator.Next());
			const Entity wall = scene.CreateEntity("Wall", generator.Next());
			Entity lamp = scene.CreateEntity("Lamp", generator.Next());
			Entity robot = scene.CreateEntity("Robot", generator.Next());
			crate.AddComponent<BoxColliderComponent>();
			robot.AddComponent<ScriptComponent>();
			RecordingObserver observer;
			scene.SetObserver(&observer);

			scene.BeginDeferral();
			scene.BeginDeferral();
			CHECK(scene.IsDeferring());
			crate.RemoveComponent<BoxColliderComponent>();
			scene.DestroyEntity(wall);
			lamp.SetActive(false);
			robot.ReplaceComponent<ScriptComponent>();
			// A repeat is a no-op at the flush
			scene.DestroyEntity(wall);

			// Nothing changes before the flush: queries still see every entity and component
			CHECK(crate.HasComponent<BoxColliderComponent>());
			CHECK(wall.IsValid());
			CHECK(lamp.IsActive());
			CHECK(scene.GetEntityCount() == 4);
			CHECK(observer.TakeEvents().empty());
			scene.EndDeferral();
			CHECK(scene.IsDeferring());
			scene.EndDeferral();
			CHECK_FALSE(scene.IsDeferring());
			// EndDeferral applies nothing: the owner flushes
			CHECK(wall.IsValid());

			scene.FlushStructuralChanges();
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Removing Crate BoxCollider", "Destroying Wall", "Active Lamp",
					"Removing Robot Script", "Added Robot Script" });
			CHECK_FALSE(crate.HasComponent<BoxColliderComponent>());
			CHECK_FALSE(wall.IsValid());
			CHECK_FALSE(lamp.IsActive());
			CHECK_FALSE(lamp.IsActiveInHierarchy());
			CHECK(robot.HasComponent<ScriptComponent>());
			CHECK(scene.GetEntityCount() == 3);

			// A removal requested before a replacement wins, and requests for an entity destroyed earlier are skipped
			{
				const DeferralScope deferral(scene);
				robot.RemoveComponent<ScriptComponent>();
				robot.ReplaceComponent<ScriptComponent>();
				scene.DestroyEntity(lamp);
				lamp.SetActive(true);
			}
			scene.FlushStructuralChanges();
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Removing Robot Script", "Destroying Lamp" });
			CHECK_FALSE(robot.HasComponent<ScriptComponent>());
			CHECK_FALSE(lamp.IsValid());

			// Without a deferral level a request applies at once
			crate.AddComponent<BoxColliderComponent>();
			crate.RemoveComponent<BoxColliderComponent>();
			CHECK_FALSE(crate.HasComponent<BoxColliderComponent>());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Added Crate BoxCollider", "Removing Crate BoxCollider" });

			// SetActive requests apply one by one in request order: the last one wins, every one that changes the flag
			// reports its own flip, and one that finds the flag already equal is a no-op
			{
				const DeferralScope deferral(scene);
				crate.SetActive(false);
				crate.SetActive(true);
				crate.SetActive(true);
				CHECK(crate.IsActive());
			}
			CHECK(observer.TakeEvents().empty());
			scene.FlushStructuralChanges();
			CHECK(crate.IsActive());
			CHECK(crate.IsActiveInHierarchy());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Active Crate", "Active Crate" });

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("DestroyQueue: callback requests join the flush and the cap leaves the rest queued")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			RequestingObserver observer(scene, generator);
			scene.SetObserver(&observer);
			const Entity spawner = scene.CreateEntity("Spawner", generator.Next());
			const Entity target = scene.CreateEntity("Target", generator.Next());
			const Entity bystander = scene.CreateEntity("Bystander", generator.Next());
			observer.SetSpawner(spawner, target);

			// The callback's request joins the same flush, after the requests made before it
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(spawner);
				scene.DestroyEntity(bystander);
			}
			scene.FlushStructuralChanges();
			CHECK(observer.TakeDestroyed() == std::vector<std::string>{ "Spawner", "Bystander", "Target" });
			CHECK_FALSE(target.IsValid());
			CHECK(scene.GetEntityCount() == 0);

			// Requests that never end: the flush stops after MaxRequestsPerFlush of them with one error log, and the
			// rest wait for the next flush instead of hanging the frame
			observer.SetRespawning(true);
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxRequestsPerFlush");
				scene.DestroyEntity(scene.CreateEntity("Echo", generator.Next()));
			}
			CHECK(observer.TakeDestroyed().size() == Scene::MaxRequestsPerFlush);
			CHECK(scene.GetEntityCount() == 1);

			observer.SetRespawning(false);
			scene.FlushStructuralChanges();
			CHECK(observer.TakeDestroyed() == std::vector<std::string>{ "Echo" });
			CHECK(scene.GetEntityCount() == 0);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE(
			"DestroyQueue: a creating call flushes the requests of its callbacks only when no deferral level is held")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity crate = scene.CreateEntity("Crate", generator.Next());
			const Entity barrel = scene.CreateEntity("Barrel", generator.Next());
			const Entity lamp = scene.CreateEntity("Lamp", generator.Next());
			DestroyRequestingObserver observer(scene);
			scene.SetObserver(&observer);

			// Callbacks run inside the scene's own deferral level, so their requests queue; the creating call then ends
			// with one flush of the whole FIFO in request order, the request made before the call first
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(barrel);
			}
			CHECK(barrel.IsValid());
			observer.SetDestroysCreated(true);
			const Entity doomed = scene.CreateEntity("Doomed", generator.Next());
			CHECK_FALSE(doomed.IsValid());
			CHECK_FALSE(barrel.IsValid());
			CHECK(observer.TakeDestroyed() == std::vector<std::string>{ "Barrel", "Doomed" });

			// Under the caller's deferral level the call does not flush: the request waits for the owner's flush
			Entity held;
			{
				const DeferralScope deferral(scene);
				held = scene.CreateEntity("Held", generator.Next());
				CHECK(held.IsValid());
			}
			CHECK(held.IsValid());
			CHECK(observer.TakeDestroyed().empty());
			scene.FlushStructuralChanges();
			CHECK_FALSE(held.IsValid());
			CHECK(observer.TakeDestroyed() == std::vector<std::string>{ "Held" });

			// A call whose callbacks queue nothing does not flush the requests made before it
			observer.SetDestroysCreated(false);
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(lamp);
			}
			const Entity quiet = scene.CreateEntity("Quiet", generator.Next());
			CHECK(quiet.IsValid());
			CHECK(lamp.IsValid());

			// AddComponent never flushes, because it reads the component after OnComponentAdded returns
			observer.SetDestroysOnAdd(true);
			crate.AddComponent<BoxColliderComponent>();
			CHECK(crate.IsValid());
			CHECK(crate.HasComponent<BoxColliderComponent>());
			CHECK(observer.TakeDestroyed().empty());
			scene.FlushStructuralChanges();
			CHECK(observer.TakeDestroyed() == std::vector<std::string>{ "Lamp", "Crate" });
			CHECK_FALSE(lamp.IsValid());
			CHECK_FALSE(crate.IsValid());
			CHECK(observer.HasAlwaysDeferred());

			// A call that notifies nobody never flushes
			scene.SetObserver(nullptr);
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(quiet);
			}
			const Entity unobserved = scene.CreateEntity("Unobserved", generator.Next());
			CHECK(quiet.IsValid());
			scene.FlushStructuralChanges();
			CHECK_FALSE(quiet.IsValid());
			CHECK(unobserved.IsValid());
			CHECK(scene.GetEntityCount() == 1);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("DestroyQueue: callbacks run deferred and the scene flushes their requests when its call ends")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity crate = scene.CreateEntity("Crate", generator.Next());
			Entity barrel = scene.CreateEntity("Barrel", generator.Next());
			const Entity shelf = scene.CreateEntity("Shelf", generator.Next());
			HookObserver observer(scene);
			scene.SetObserver(&observer);

			// OnParentChanged toggles the moved entity's own flag: the request queues inside the callback, where the
			// scene defers, and SetParent applies it before it returns
			bool isAlwaysQueued = true;
			observer.SetParentChangedHook([&scene, &isAlwaysQueued](Entity entity) {
				const bool wasActive = entity.IsActive();
				scene.SetActive(entity, !wasActive);
				isAlwaysQueued = isAlwaysQueued && entity.IsActive() == wasActive;
			});
			REQUIRE(scene.SetParent(crate, shelf, false).IsOk());
			CHECK_FALSE(scene.IsDeferring());
			CHECK_FALSE(crate.IsActive());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Parent Crate", "Active Crate" });

			// A move within one parent ends with the same flush
			REQUIRE(scene.SetParent(barrel, shelf, false).IsOk());
			REQUIRE(scene.SetParent(barrel, shelf, false, 0).IsOk());
			CHECK(scene.GetChildren(shelf) == std::vector<Entity>{ barrel, crate });
			CHECK(barrel.IsActive());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Parent Barrel", "Active Barrel", "Parent Barrel", "Active Barrel" });

			// Under the caller's deferral level the call does not flush: the request waits for the owner's flush
			{
				const DeferralScope deferral(scene);
				REQUIRE(scene.SetParent(crate, Entity(), false).IsOk());
				CHECK_FALSE(crate.IsActive());
			}
			CHECK_FALSE(crate.IsActive());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Parent Crate" });
			scene.FlushStructuralChanges();
			CHECK(crate.IsActive());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Active Crate" });
			CHECK(isAlwaysQueued);

			// OnComponentAdded removes an added BoxCollider again. AddComponent reads the component after the callback
			// returns, so the removal stays queued until the next flush.
			observer.SetParentChangedHook({});
			observer.SetAddedHook([](Entity entity, const ComponentDescriptor& component) {
				if (&component == &ComponentRegistry::Get<BoxColliderComponent>())
					entity.RemoveComponent<BoxColliderComponent>();
			});
			const BoxColliderComponent& box = crate.AddComponent<BoxColliderComponent>();
			CHECK(&box == crate.TryGetComponent<BoxColliderComponent>());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Added Crate BoxCollider" });
			scene.FlushStructuralChanges();
			CHECK_FALSE(crate.HasComponent<BoxColliderComponent>());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Removing Crate BoxCollider" });

			// The next immediate request flushes too, and the FIFO applies the queued removal first
			barrel.AddComponent<BoxColliderComponent>();
			CHECK(barrel.HasComponent<BoxColliderComponent>());
			scene.SetActive(barrel, false);
			CHECK_FALSE(barrel.HasComponent<BoxColliderComponent>());
			CHECK_FALSE(barrel.IsActive());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{
					"Added Barrel BoxCollider", "Removing Barrel BoxCollider", "Active Barrel" });

			// The scene held a deferral level in every callback and holds none now
			CHECK(observer.HasAlwaysDeferred());
			CHECK_FALSE(scene.IsDeferring());
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("DestroyQueue: a request after a capped flush applies after the leftovers")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity lamp = scene.CreateEntity("Lamp", generator.Next());
			CountingObserver observer;
			scene.SetObserver(&observer);

			// One request more than a flush takes, each of which flips the lamp: off, on, off and so on, ending off
			constexpr uint32_t RequestCount = Scene::MaxRequestsPerFlush + 1;
			{
				const DeferralScope deferral(scene);
				for (uint32_t request = 0; request < RequestCount; request++)
					lamp.SetActive(request % 2 == 1);
			}
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxRequestsPerFlush");
				scene.FlushStructuralChanges();
				const std::vector<LogEntry> errors = capture.GetEntries(LogLevel::Error);
				REQUIRE(errors.size() == 1);
				CHECK(Contains(errors.front().Message, "1 queued request waits"));
			}
			// The flush took an even number of flips, so the lamp is on again, and the last request still waits
			CHECK(observer.GetFlipCount() == Scene::MaxRequestsPerFlush);
			CHECK(lamp.IsActive());

			// An immediate request joins the FIFO behind the leftover, so the lamp goes off before it is destroyed
			scene.DestroyEntity(lamp);
			CHECK_FALSE(lamp.IsValid());
			CHECK(observer.GetDestroyedCount() == 1);
			CHECK(observer.GetFlipCountAtDestruction() == RequestCount);
			CHECK_FALSE(observer.IsFirstDestroyedActive());
			CHECK(scene.GetEntityCount() == 0);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("DestroyQueue: reparenting into or out of a subtree being destroyed fails and changes nothing")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity doomed = scene.CreateEntity("Doomed", generator.Next());
			const Entity arm = scene.CreateEntity("Arm", generator.Next());
			const Entity hand = scene.CreateEntity("Hand", generator.Next());
			const Entity leg = scene.CreateEntity("Leg", generator.Next());
			const Entity survivor = scene.CreateEntity("Survivor", generator.Next());
			const Entity pet = scene.CreateEntity("Pet", generator.Next());
			REQUIRE(scene.SetParent(arm, doomed, false).IsOk());
			REQUIRE(scene.SetParent(hand, arm, false).IsOk());
			REQUIRE(scene.SetParent(leg, doomed, false).IsOk());
			REQUIRE(scene.SetParent(pet, survivor, false).IsOk());
			HookObserver observer(scene);
			scene.SetObserver(&observer);

			// Inside OnEntitiesDestroying every move out of the batch, into it and within it fails, the hierarchy and
			// the invariants stay as they were, and the requests made for the batch find it gone at their turn
			std::vector<std::string> outcomes;
			bool isUnchanged = false;
			bool holdsInvariants = false;
			std::string callbackFailure;
			observer.SetDestroyingHook([&](std::span<const Entity>) {
				outcomes = { DescribeOutcome(scene.SetParent(hand, survivor, false)),
					DescribeOutcome(scene.SetParent(arm, Entity(), true)),
					DescribeOutcome(scene.SetParent(pet, arm, false)),
					DescribeOutcome(scene.SetParent(survivor, doomed, true, 0)),
					DescribeOutcome(scene.SetParent(leg, arm, false)),
					DescribeOutcome(scene.SetParent(leg, doomed, false, 0)) };
				isUnchanged = scene.GetChildren(doomed) == std::vector<Entity>{ arm, leg }
					&& scene.GetChildren(arm) == std::vector<Entity>{ hand }
					&& scene.GetChildren(survivor) == std::vector<Entity>{ pet }
					&& scene.GetRootEntities() == std::vector<Entity>{ doomed, survivor };
				holdsInvariants = scene.CheckInvariants(callbackFailure);
				scene.SetActive(hand, false);
				scene.DestroyEntity(leg);
			});
			scene.DestroyEntity(doomed);
			CHECK(outcomes == std::vector<std::string>(6, "InvalidArgument"));
			CHECK(isUnchanged);
			CHECK_MESSAGE(holdsInvariants, callbackFailure);
			// One destruction in post-order, and neither a move nor a flip
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Destroying Hand Arm Leg Doomed" });
			CHECK(scene.GetEntityCount() == 2);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ survivor });
			CHECK(scene.GetChildren(survivor) == std::vector<Entity>{ pet });

			// Only the batch is refused: while a branch goes, its surviving parent moves and takes another child
			const Entity base = scene.CreateEntity("Base", generator.Next());
			const Entity limb = scene.CreateEntity("Limb", generator.Next());
			const Entity tip = scene.CreateEntity("Tip", generator.Next());
			REQUIRE(scene.SetParent(limb, base, false).IsOk());
			REQUIRE(scene.SetParent(tip, limb, false).IsOk());
			static_cast<void>(observer.TakeEvents());
			observer.SetDestroyingHook([&scene, &outcomes, base, tip, survivor, pet](std::span<const Entity>) {
				outcomes = { DescribeOutcome(scene.SetParent(base, survivor, false)),
					DescribeOutcome(scene.SetParent(pet, base, false)),
					DescribeOutcome(scene.SetParent(tip, base, false)) };
			});
			scene.DestroyEntity(limb);
			CHECK(outcomes == std::vector<std::string>{ "OK", "OK", "InvalidArgument" });
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Destroying Tip Limb", "Parent Base", "Parent Pet" });
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ survivor });
			CHECK(scene.GetChildren(survivor) == std::vector<Entity>{ base });
			CHECK(scene.GetChildren(base) == std::vector<Entity>{ pet });
			CHECK(scene.GetEntityCount() == 3);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("DestroyQueue: flushing, changing the observer or ending an unopened deferral asserts")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity crate = scene.CreateEntity("Crate", generator.Next());
			HookObserver observer(scene);

			// An EndDeferral without its BeginDeferral asserts and leaves no level behind
			CHECK_THROWS_AS(scene.EndDeferral(), Testing::AssertionFailure);
			CHECK_FALSE(scene.IsDeferring());

			// While a deferral level is held, flushing and changing the observer assert before anything changes
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(crate);
				CHECK_THROWS_AS(scene.FlushStructuralChanges(), Testing::AssertionFailure);
				CHECK_THROWS_AS(scene.SetObserver(&observer), Testing::AssertionFailure);
				CHECK(crate.IsValid());
			}
			// The request waits for the owner's flush, which no observer hears of, since none was attached
			CHECK(crate.IsValid());
			scene.FlushStructuralChanges();
			CHECK_FALSE(crate.IsValid());
			CHECK(observer.TakeEvents().empty());

			// Inside a callback the scene holds its own level, which is not the callback's to end: the same calls
			// assert there, while a level that the callback begins it may end
			scene.SetObserver(&observer);
			uint32_t hookCount = 0;
			observer.SetCreatedHook([&scene, &hookCount](std::span<const Entity>) {
				hookCount++;
				CHECK(scene.IsDeferring());
				CHECK_THROWS_AS(scene.FlushStructuralChanges(), Testing::AssertionFailure);
				CHECK_THROWS_AS(scene.SetObserver(nullptr), Testing::AssertionFailure);
				CHECK_THROWS_AS(scene.EndDeferral(), Testing::AssertionFailure);
				scene.BeginDeferral();
				scene.EndDeferral();
				CHECK(scene.IsDeferring());
			});
			const Entity barrel = scene.CreateEntity("Barrel", generator.Next());
			CHECK(hookCount == 1);
			CHECK(barrel.IsValid());
			CHECK_FALSE(scene.IsDeferring());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Created Barrel" });

			// The scene stays consistent: the observer is still attached, and a request applies at once
			scene.DestroyEntity(barrel);
			CHECK_FALSE(barrel.IsValid());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Destroying Barrel" });
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}
	}

}
