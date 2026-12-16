#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Records component additions and removals, one line each
		class ComponentObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnEntitiesDestroying(std::span<const Entity>) override {}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
		private:
			std::vector<std::string> m_Events;
		};

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE(
			"ComponentRegistry: Transform cannot be removed and a second collider is rejected" * OX_TEST_PENDING("3.4"))
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity entity = scene.CreateEntity("Crate", generator.Next());

			const ComponentDescriptor& transform = ComponentRegistry::Get<TransformComponent>();
			CHECK(transform.Name == "Transform");
			CHECK_FALSE(transform.Removable);
			const Result<void> removed = transform.Remove(entity);
			REQUIRE_FALSE(removed.IsOk());
			CHECK(removed.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(entity.HasComponent<TransformComponent>());

			const ComponentDescriptor& box = ComponentRegistry::Get<BoxColliderComponent>();
			const ComponentDescriptor& sphere = ComponentRegistry::Get<SphereColliderComponent>();
			CHECK(box.IsCollider);
			CHECK(sphere.IsCollider);
			CHECK_FALSE(transform.IsCollider);
			const Result<void> firstCollider = box.Add(entity);
			REQUIRE(firstCollider.IsOk());
			const Result<void> secondCollider = sphere.Add(entity);
			REQUIRE_FALSE(secondCollider.IsOk());
			CHECK(secondCollider.GetError().Code == ErrorCode::InvalidArgument);
			CHECK_FALSE(entity.HasComponent<SphereColliderComponent>());
			const Result<void> again = box.Add(entity);
			REQUIRE_FALSE(again.IsOk());
			CHECK(again.GetError().Code == ErrorCode::InvalidArgument);

			// The read path reports the second collider at its pointer
			SceneReadContext context;
			const bool isStored = sphere.FromJSON(entity, JSON::object(), "/Components/SphereCollider", context);
			CHECK_FALSE(isStored);
			REQUIRE(context.Diagnostics.Errors.size() == 1);
			CHECK(context.Diagnostics.Errors[0].Pointer == "/Components/SphereCollider");
			CHECK_FALSE(entity.HasComponent<SphereColliderComponent>());

			// Removing an absent component through a descriptor is a no-op, like an RFC 7396 null
			const Result<void> absentRemoved = sphere.Remove(entity);
			CHECK(absentRemoved.IsOk());
			const Result<void> boxRemoved = box.Remove(entity);
			CHECK(boxRemoved.IsOk());
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());

			// The first active one wins only for Environment, PostProcess and AudioListener
			CHECK(ComponentRegistry::Get<EnvironmentComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Get<PostProcessComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Get<AudioListenerComponent>().FirstActiveWins);
			CHECK_FALSE(ComponentRegistry::Get<CameraComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Find("RigidBody") == &ComponentRegistry::Get<RigidBodyComponent>());
			CHECK(ComponentRegistry::Find("Rigidbody") == nullptr);
		}

		TEST_CASE("ComponentRegistry: ApplyComponentsPatch swaps collider types and is all-or-nothing"
			* OX_TEST_PENDING("3.4"))
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<BoxColliderComponent>(glm::vec3(1.0f, 2.0f, 3.0f));
			entity.AddComponent<CameraComponent>();
			ComponentObserver observer;
			scene.SetObserver(&observer);

			// Removals apply before additions, so one patch swaps the collider type
			const JSON swapPatch = ParseDocument(R"({"BoxCollider": null, "SphereCollider": {"Radius": 2}})");
			SceneReadContext swap;
			const bool isSwapped = ComponentRegistry::ApplyComponentsPatch(entity, swapPatch, "/Components", swap);
			REQUIRE(isSwapped);
			CHECK(swap.Diagnostics.Errors.empty());
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());
			CHECK(entity.GetComponent<SphereColliderComponent>().Radius == 2.0f);
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Removing Crate BoxCollider", "Added Crate SphereCollider" });

			// A merge patch of a present component: null resets a field, the rest stays
			entity.GetComponent<CameraComponent>().NearClip = 0.5f;
			const JSON mergePatch = ParseDocument(R"({"Camera": {"FarClip": 2000, "NearClip": null}})");
			SceneReadContext merge;
			const bool isMerged = ComponentRegistry::ApplyComponentsPatch(entity, mergePatch, "/Components", merge);
			REQUIRE(isMerged);
			CHECK(entity.GetComponent<CameraComponent>().FarClip == 2000.0f);
			CHECK(entity.GetComponent<CameraComponent>().NearClip == 0.1f);
			CHECK(observer.TakeEvents().empty());

			// One invalid part rejects the whole patch: nothing changes and the observer hears nothing
			const JSON invalidPatch =
				ParseDocument(R"({"Camera": {"FarClip": 3000}, "PointLight": {"Range": -1}, "SphereCollider": null})");
			SceneReadContext invalid;
			const bool isInvalidApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, invalidPatch, "/Components", invalid);
			CHECK_FALSE(isInvalidApplied);
			REQUIRE(invalid.Diagnostics.Errors.size() == 1);
			CHECK(invalid.Diagnostics.Errors[0].Pointer == "/Components/PointLight/Range");
			CHECK(entity.GetComponent<CameraComponent>().FarClip == 2000.0f);
			CHECK_FALSE(entity.HasComponent<PointLightComponent>());
			CHECK(entity.HasComponent<SphereColliderComponent>());
			CHECK(observer.TakeEvents().empty());

			// Transform is never removed, and an unknown component fails with a suggestion
			const JSON transformPatch = ParseDocument(R"({"Transform": null})");
			SceneReadContext transform;
			const bool isTransformRemoved =
				ComponentRegistry::ApplyComponentsPatch(entity, transformPatch, "/Components", transform);
			CHECK_FALSE(isTransformRemoved);
			REQUIRE(transform.Diagnostics.Errors.size() == 1);
			CHECK(transform.Diagnostics.Errors[0].Pointer == "/Components/Transform");
			const JSON unknownPatch = ParseDocument(R"({"PointLite": {}})");
			SceneReadContext unknown;
			const bool isUnknownApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, unknownPatch, "/Components", unknown);
			CHECK_FALSE(isUnknownApplied);
			REQUIRE(unknown.Diagnostics.Errors.size() == 1);
			CHECK(unknown.Diagnostics.Errors[0].Pointer == "/Components/PointLite");
			CHECK(unknown.Diagnostics.Errors[0].Message.find("did you mean 'PointLight'?") != std::string::npos);
			CHECK(entity.HasComponent<TransformComponent>());

			scene.SetObserver(nullptr);
		}
	}

}
