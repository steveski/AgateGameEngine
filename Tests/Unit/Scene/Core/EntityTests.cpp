#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/Testing.h"
#include "Unit/Scene/Core/ComponentLabels.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Records component additions and removals and active-state flips, one line each
		class ComponentObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnEntitiesDestroying(std::span<const Entity>) override {}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				for (const Entity entity : entities)
					m_Events.push_back("Active " + entity.GetName());
			}

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
		private:
			std::vector<std::string> m_Events;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Entity: a handle stops resolving after its slot is recycled 4,096 times")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity original = scene.CreateEntity("Recycled", generator.Next());
			const EntityHandle handle = original.GetEntityHandle();
			const uint32_t index = scene.GetEntityIndex(original);
			CHECK(handle.Handle == static_cast<entt::entity>(original));
			CHECK(handle.ID == original.GetUUID());
			CHECK(scene.Resolve(handle) == original);
			scene.DestroyEntity(original);
			CHECK_FALSE(scene.Resolve(handle).IsValid());

			// EnTT's 12-bit version wraps after 4095 recycles, so the cached EnTT entity comes back: only the UUID
			// tells the new entity from the old one (Sim D8)
			bool isSameEnTTEntity = false;
			for (uint32_t recycle = 1; recycle <= 4096; recycle++)
			{
				CAPTURE(recycle);
				const Entity entity = scene.CreateEntity("Recycled", generator.Next());
				REQUIRE(scene.GetEntityIndex(entity) == index);
				isSameEnTTEntity = isSameEnTTEntity || static_cast<entt::entity>(entity) == handle.Handle;
				CHECK_FALSE(scene.Resolve(handle).IsValid());
				CHECK(scene.Resolve(entity.GetEntityHandle()) == entity);
				scene.DestroyEntity(entity);
			}
			CHECK(isSameEnTTEntity);
		}

		TEST_CASE(
			"Entity: AddComponent notifies the observer, while names, tags and the active flag follow their rules")
		{
			const Entity none;
			CHECK_FALSE(none.IsValid());
			CHECK_FALSE(static_cast<bool>(none));
			CHECK(none.GetScene() == nullptr);
			const entt::entity nullEntity = entt::null;
			CHECK(static_cast<entt::entity>(none) == nullEntity);

			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Player", generator.Next());
			ComponentObserver observer;
			scene.SetObserver(&observer);

			// Aggregate initialization from the arguments; the rest keeps its defaults
			const CameraComponent& camera = entity.AddComponent<CameraComponent>(CameraProjection::Orthographic, 50.0f);
			CHECK(camera.Projection == CameraProjection::Orthographic);
			CHECK(camera.VerticalFieldOfView == 50.0f);
			CHECK(camera.FarClip == 1000.0f);
			CHECK(entity.TryGetComponent<CameraComponent>() == &entity.GetComponent<CameraComponent>());
			CHECK(entity.TryGetComponent<PointLightComponent>() == nullptr);
			// An empty component has no instance, only presence
			entity.AddComponent<AudioListenerComponent>();
			CHECK(entity.HasComponent<AudioListenerComponent>());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Added Player Camera", "Added Player AudioListener" });

			entity.SetName("Hero");
			CHECK(entity.GetName() == "Hero");
			CHECK(entity.GetComponent<NameComponent>().Name == "Hero");
			CHECK(scene.FindEntityByName("Hero") == entity);
			CHECK_FALSE(scene.FindEntityByName("Player").IsValid());

			// The first tag adds TagComponent; RemoveTag keeps it, even empty
			CHECK_FALSE(entity.HasComponent<TagComponent>());
			CHECK(entity.AddTag("Enemy"));
			CHECK_FALSE(entity.AddTag("Enemy"));
			CHECK(entity.AddTag("Boss"));
			CHECK(entity.HasTag("Enemy"));
			CHECK(entity.GetComponent<TagComponent>().Tags == std::vector<std::string>{ "Enemy", "Boss" });
			CHECK(scene.FindAllWithTag("Boss") == std::vector<Entity>{ entity });
			CHECK(entity.RemoveTag("Enemy"));
			CHECK_FALSE(entity.RemoveTag("Enemy"));
			CHECK(entity.RemoveTag("Boss"));
			CHECK_FALSE(entity.HasTag("Boss"));
			CHECK(entity.HasComponent<TagComponent>());
			CHECK(entity.GetComponent<TagComponent>().Tags.empty());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Added Hero Tag" });

			// The own flag is DisabledComponent; a removal without a deferral level applies at once
			entity.SetActive(false);
			CHECK_FALSE(entity.IsActive());
			CHECK(entity.HasComponent<DisabledComponent>());
			CHECK_FALSE(entity.IsActiveInHierarchy());
			entity.SetActive(true);
			CHECK(entity.IsActiveInHierarchy());
			entity.RemoveComponent<CameraComponent>();
			CHECK_FALSE(entity.HasComponent<CameraComponent>());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Active Hero", "Active Hero", "Removing Hero Camera" });

			scene.SetObserver(nullptr);
		}

		TEST_CASE("Entity: ReplaceComponent applied at once reports a removal, then an addition, and keeps the data")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity robot = scene.CreateEntity("Robot", generator.Next());
			robot.AddComponent<ScriptComponent>().Fields["Speed"] = 4;
			ComponentObserver observer;
			scene.SetObserver(&observer);

			robot.ReplaceComponent<ScriptComponent>();
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Removing Robot Script", "Added Robot Script" });
			REQUIRE(robot.HasComponent<ScriptComponent>());
			CHECK(robot.GetComponent<ScriptComponent>().Fields == JSON{ { "Speed", 4 } });

			// A removal applies at once as well; a later replacement of the absent component asserts
			robot.RemoveComponent<ScriptComponent>();
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Removing Robot Script" });
			CHECK_FALSE(robot.HasComponent<ScriptComponent>());
			CHECK_THROWS_AS(robot.ReplaceComponent<ScriptComponent>(), Testing::AssertionFailure);
			CHECK(observer.TakeEvents().empty());

			scene.SetObserver(nullptr);
		}
	}

}
