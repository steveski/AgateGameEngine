#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/BuiltinAssets.h"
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
#include <glm/vec4.hpp>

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

		// Whether diagnostics hold an entry at pointer; never throws, so a CHECK may call it
		bool HasDiagnosticAt(const std::vector<Error>& diagnostics, std::string_view pointer)
		{
			for (const Error& diagnostic : diagnostics)
			{
				if (diagnostic.Pointer == pointer)
					return true;
			}
			return false;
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

		TEST_CASE("ComponentRegistry: with InvalidArgument a patch reports NotFound only for the handles it sets"
			* OX_TEST_PENDING("3.4"))
		{
			// Commands read with InvalidArgument (Scene.md section 4): a well-formed handle that names no registered
			// asset is NotFound only where the patch supplies it, so a handle that the component already held keeps its
			// warning and never fails an unrelated patch
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			constexpr AssetHandle HeldMesh = AssetHandle(0x6d6d6d6d6d6d6d6d);
			entity.AddComponent<MeshRendererComponent>().Mesh = HeldMesh;
			const auto makeContext = [&registry](ErrorCode code) {
				SceneReadContext context;
				context.Assets = &registry;
				context.Code = code;
				return context;
			};
			constexpr std::string_view MeshPointer = "/Components/MeshRenderer/Mesh";

			// A patch that sets another field applies, and the held handle only warns
			const JSON tintPatch = ParseDocument(R"({"MeshRenderer": {"Tint": [1, 0, 0, 1]}})");
			SceneReadContext tint = makeContext(ErrorCode::InvalidArgument);
			const bool isTinted = ComponentRegistry::ApplyComponentsPatch(entity, tintPatch, "/Components", tint);
			REQUIRE(isTinted);
			CHECK(tint.Diagnostics.Errors.empty());
			CHECK(HasDiagnosticAt(tint.Diagnostics.Warnings, MeshPointer));
			CHECK(entity.GetComponent<MeshRendererComponent>().Tint == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HeldMesh);

			// A patch that sets an unknown handle fails with NotFound at its pointer and changes nothing
			const JSON meshPatch = ParseDocument(R"({"MeshRenderer": {"Mesh": "0123456789abcdef"}})");
			SceneReadContext mesh = makeContext(ErrorCode::InvalidArgument);
			const bool isMeshSet = ComponentRegistry::ApplyComponentsPatch(entity, meshPatch, "/Components", mesh);
			CHECK_FALSE(isMeshSet);
			REQUIRE(mesh.Diagnostics.Errors.size() == 1);
			CHECK(mesh.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(mesh.Diagnostics.Errors[0].Pointer == MeshPointer);
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HeldMesh);

			// A component that the patch adds supplies every reference it holds
			const JSON clipPatch = ParseDocument(R"({"AudioSource": {"Clip": "0123456789abcdef"}})");
			SceneReadContext clip = makeContext(ErrorCode::InvalidArgument);
			const bool isClipAdded = ComponentRegistry::ApplyComponentsPatch(entity, clipPatch, "/Components", clip);
			CHECK_FALSE(isClipAdded);
			REQUIRE(clip.Diagnostics.Errors.size() == 1);
			CHECK(clip.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(clip.Diagnostics.Errors[0].Pointer == "/Components/AudioSource/Clip");
			CHECK_FALSE(entity.HasComponent<AudioSourceComponent>());

			// A path that names no registered asset is NotFound under either code
			const JSON pathPatch =
				ParseDocument(R"({"MeshRenderer": {"Mesh": "Assets/Models/Missing.gltf/Mesh/Hull"}})");
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				SceneReadContext path = makeContext(code);
				const bool isPathSet = ComponentRegistry::ApplyComponentsPatch(entity, pathPatch, "/Components", path);
				CHECK_FALSE(isPathSet);
				REQUIRE(path.Diagnostics.Errors.size() == 1);
				CHECK(path.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			}

			// With ParseError, the code of documents and undo restores, the unknown handle is kept with a warning
			SceneReadContext restore = makeContext(ErrorCode::ParseError);
			const bool isRestored = ComponentRegistry::ApplyComponentsPatch(entity, meshPatch, "/Components", restore);
			REQUIRE(isRestored);
			CHECK(restore.Diagnostics.Errors.empty());
			CHECK(HasDiagnosticAt(restore.Diagnostics.Warnings, MeshPointer));
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == AssetHandle(0x0123456789abcdef));

			// Validate reports an unknown handle as NotFound whatever the code
			SceneReadContext validation = makeContext(ErrorCode::ParseError);
			ComponentRegistry::Validate(entity, validation);
			REQUIRE(validation.Diagnostics.Errors.size() == 1);
			CHECK(validation.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(validation.Diagnostics.Errors[0].Pointer == MeshPointer);
		}
	}

}
