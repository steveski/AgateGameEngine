#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The name of the component that descriptor describes, found by its address: Get<T> returns one descriptor
		// per component at a fixed address, while ComponentDescriptor::Name stays empty until WP 3.4 registers the
		// components (Arch D109), and these WP 3.3 cases run before that
		std::string GetComponentName(const ComponentDescriptor& descriptor)
		{
			if (&descriptor == &ComponentRegistry::Get<BoxColliderComponent>())
				return "BoxCollider";
			if (&descriptor == &ComponentRegistry::Get<ScriptComponent>())
				return "Script";
			return "UnlistedComponent";
		}

		// Records every notification as one line: the callback, then the names of its entities in the order received
		class RecordingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override { Record("Created", entities); }
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + GetComponentName(component));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override { Record("Destroying", entities); }
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + GetComponentName(component));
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

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("DestroyQueue: requests apply at the flush in request order" * OX_TEST_PENDING("3.3"))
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

		TEST_CASE("DestroyQueue: callback requests join the flush and the cap leaves the rest queued"
			* OX_TEST_PENDING("3.3"))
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
	}

}
