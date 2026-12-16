#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Collects the entities that OnActiveInHierarchyChanged reports, in the order reported
		class FlipRecorder final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity>) override {}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				for (const Entity entity : entities)
					m_Flipped.push_back(entity.GetUUID());
			}

			std::vector<UUID> TakeFlipped() { return std::exchange(m_Flipped, {}); }
		private:
			std::vector<UUID> m_Flipped;
		};

		// The brute-force reference of Design/Scene.md §5.2: the entity and every ancestor are active
		bool IsActiveByReference(Entity entity)
		{
			for (Entity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (!current.IsActive())
					return false;
			}
			return true;
		}

		Entity PickEntity(Random& random, const std::vector<Entity>& entities)
		{
			return entities[static_cast<size_t>(random.Integer(0, static_cast<int64_t>(entities.size()) - 1))];
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ActiveState: InactiveInHierarchy matches a brute-force reference over 1,000 seeded edits"
			* OX_TEST_PENDING("3.3"))
		{
			constexpr uint64_t Seed = 1234;
			CAPTURE(Seed);
			Random random(Seed);
			UUIDGenerator generator(Random(Seed + 1).GetState());
			Scene scene("Main");
			FlipRecorder recorder;
			scene.SetObserver(&recorder);
			for (uint32_t index = 0; index < 50; index++)
			{
				const std::vector<Entity> existing = scene.GetSceneOrder();
				const Entity entity = scene.CreateEntity("Node", generator.Next());
				if (!existing.empty() && random.Value() < 0.8)
					REQUIRE(scene.SetParent(entity, PickEntity(random, existing), false).IsOk());
			}
			static_cast<void>(recorder.TakeFlipped());

			for (uint32_t edit = 0; edit < 1000; edit++)
			{
				CAPTURE(edit);
				const std::vector<Entity> entities = scene.GetSceneOrder();
				std::map<UUID, bool> before;
				for (const Entity entity : entities)
					before.emplace(entity.GetUUID(), entity.IsActiveInHierarchy());

				const double kind = random.Value();
				bool reportsFlips = true;
				if (kind < 0.5)
				{
					Entity entity = PickEntity(random, entities);
					entity.SetActive(!entity.IsActive());
				}
				else if (kind < 0.85)
				{
					const Entity child = PickEntity(random, entities);
					const Entity parent = random.Value() < 0.2 ? Entity() : PickEntity(random, entities);
					if (parent.IsValid() && (parent == child || scene.IsDescendantOf(parent, child)))
						continue;
					REQUIRE(scene.SetParent(child, parent, false).IsOk());
				}
				else
				{
					// A new entity under a possibly inactive parent starts with the right state; it is not a flip
					const Entity created = scene.CreateEntity("Node", generator.Next());
					REQUIRE(scene.SetParent(created, PickEntity(random, entities), false).IsOk());
					reportsFlips = false;
				}

				// Every stored state equals the reference, and the observer saw exactly the flips in scene order
				std::vector<UUID> expectedFlips;
				for (const Entity entity : scene.GetSceneOrder())
				{
					const bool isActive = IsActiveByReference(entity);
					CHECK(entity.IsActiveInHierarchy() == isActive);
					CHECK(entity.HasComponent<InactiveInHierarchyComponent>() == !isActive);
					const auto previous = before.find(entity.GetUUID());
					if (previous != before.end() && previous->second != isActive)
						expectedFlips.push_back(entity.GetUUID());
				}
				const std::vector<UUID> flipped = recorder.TakeFlipped();
				if (reportsFlips)
					CHECK(flipped == expectedFlips);
			}
			scene.SetObserver(nullptr);
		}
	}

}
