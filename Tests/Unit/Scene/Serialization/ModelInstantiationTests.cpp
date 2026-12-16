#include "oxpch.h"

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/ModelInstantiation.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr AssetHandle HullMesh = AssetHandle(0x1000000000000001);
		constexpr AssetHandle PaintMaterial = AssetHandle(0x1000000000000002);
		constexpr AssetHandle GlassMaterial = AssetHandle(0x1000000000000003);

		// Records the entity names of each OnEntitiesCreated
		class CreationObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override
			{
				std::vector<std::string> names;
				for (const Entity entity : entities)
					names.push_back(entity.GetName());
				m_Creations.push_back(std::move(names));
			}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity>) override {}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			const std::vector<std::vector<std::string>>& GetCreations() const { return m_Creations; }
		private:
			std::vector<std::vector<std::string>> m_Creations;
		};

		ModelNode MakeNode(std::string name, std::optional<uint32_t> parent)
		{
			ModelNode node;
			node.Name = std::move(name);
			node.Parent = parent;
			return node;
		}

		// A converted two-root glTF scene in node order: Hull (mesh with two materials) with the children Lamp (point
		// light), Spot (spot light) and Eye (camera), then Sun (directional light) with Speck, whose scale is clamped
		ModelData MakeShip()
		{
			ModelData model;
			model.Name = "Scene 0";

			ModelNode hull = MakeNode("Hull", std::nullopt);
			hull.Translation = { 1.0f, 2.0f, 3.0f };
			hull.Rotation = { 10.0f, 20.0f, 30.0f };
			hull.Scale = { 2.0f, 2.0f, 2.0f };
			hull.Mesh = HullMesh;
			hull.Materials = { PaintMaterial, GlassMaterial };
			model.Nodes.push_back(std::move(hull));

			ModelNode lamp = MakeNode("Lamp", 0);
			lamp.Translation = { 0.0f, 1.0f, 0.0f };
			lamp.Light = ModelLight{
				.Type = ModelLightType::Point, .Color = { 1.0f, 0.5f, 0.25f }, .Intensity = 800.0f, .Range = 12.0f
			};
			model.Nodes.push_back(std::move(lamp));

			ModelNode spot = MakeNode("Spot", 0);
			spot.Light = ModelLight{ .Type = ModelLightType::Spot,
				.Color = { 0.2f, 0.4f, 0.6f },
				.Intensity = 1200.0f,
				.Range = 20.0f,
				.InnerConeAngle = 15.0f,
				.OuterConeAngle = 40.0f };
			model.Nodes.push_back(std::move(spot));

			ModelNode eye = MakeNode("Eye", 0);
			eye.Camera = ModelCamera{ .Projection = CameraProjection::Orthographic,
				.VerticalFieldOfView = 45.0f,
				.OrthographicSize = 8.0f,
				.NearClip = 0.5f,
				.FarClip = 250.0f };
			model.Nodes.push_back(std::move(eye));

			ModelNode sun = MakeNode("Sun", std::nullopt);
			sun.Rotation = { -45.0f, 30.0f, 0.0f };
			sun.Light =
				ModelLight{ .Type = ModelLightType::Directional, .Color = { 1.0f, 0.9f, 0.8f }, .Intensity = 50000.0f };
			model.Nodes.push_back(std::move(sun));

			ModelNode speck = MakeNode("Speck", 4);
			speck.Scale = { 0.0f, -1e-9f, 1.0f };
			model.Nodes.push_back(std::move(speck));
			return model;
		}

		std::vector<std::string> GetNames(const std::vector<Entity>& entities)
		{
			std::vector<std::string> names;
			names.reserve(entities.size());
			for (const Entity entity : entities)
				names.push_back(entity.GetName());
			return names;
		}

		// The light and camera components that a model entity may carry, by name
		std::vector<std::string> GetMappedComponents(Entity entity)
		{
			std::vector<std::string> names;
			if (entity.HasComponent<MeshRendererComponent>())
				names.emplace_back("MeshRenderer");
			if (entity.HasComponent<DirectionalLightComponent>())
				names.emplace_back("DirectionalLight");
			if (entity.HasComponent<PointLightComponent>())
				names.emplace_back("PointLight");
			if (entity.HasComponent<SpotLightComponent>())
				names.emplace_back("SpotLight");
			if (entity.HasComponent<CameraComponent>())
				names.emplace_back("Camera");
			return names;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ModelInstantiation: one root plus one entity per node, with TRS, MeshRenderer materials, lights and "
				  "cameras (Primary false)"
			* OX_TEST_PENDING("3.4"))
		{
			const ModelData model = MakeShip();
			Scene scene("Main");
			CreationObserver observer;
			scene.SetObserver(&observer);
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;

			Testing::LogCapture capture;
			capture.Expect(LogLevel::Warning, "Speck");
			const Entity root = scene.InstantiateModel(model, "Ship", Entity(), options);
			REQUIRE(root.IsValid());
			scene.SetObserver(nullptr);

			// The caller's root name, an identity transform and the node tree beneath it, all announced at once
			CHECK(root.GetName() == "Ship");
			CHECK(root.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f));
			CHECK(root.GetComponent<TransformComponent>().Rotation == glm::vec3(0.0f));
			CHECK(root.GetComponent<TransformComponent>().Scale == glm::vec3(1.0f));
			CHECK(GetMappedComponents(root).empty());
			CHECK(scene.GetEntityCount() == 1 + model.Nodes.size());
			CHECK(observer.GetCreations()
				== std::vector<std::vector<std::string>>{ { "Ship", "Hull", "Lamp", "Spot", "Eye", "Sun", "Speck" } });
			REQUIRE(scene.GetChildren(root).size() == 2);
			const Entity hull = scene.GetChildren(root)[0];
			const Entity sun = scene.GetChildren(root)[1];
			CHECK(GetNames({ hull, sun }) == std::vector<std::string>{ "Hull", "Sun" });
			const std::vector<Entity> hullChildren = scene.GetChildren(hull);
			REQUIRE(GetNames(hullChildren) == std::vector<std::string>{ "Lamp", "Spot", "Eye" });
			const std::vector<Entity> sunChildren = scene.GetChildren(sun);
			REQUIRE(GetNames(sunChildren) == std::vector<std::string>{ "Speck" });
			const Entity lamp = hullChildren[0];
			const Entity spot = hullChildren[1];
			const Entity eye = hullChildren[2];
			const Entity speck = sunChildren[0];

			// UUIDs from the generator in scene order
			UUIDGenerator reference(Random(1234).GetState());
			for (const Entity entity : { root, hull, lamp, spot, eye, sun, speck })
			{
				CAPTURE(entity.GetName());
				CHECK(entity.GetUUID() == reference.Next());
			}

			// TRS as stored, the mesh with its materials, one light or camera per node
			const TransformComponent& hullTransform = hull.GetComponent<TransformComponent>();
			CHECK(hullTransform.Translation == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(hullTransform.Rotation == glm::vec3(10.0f, 20.0f, 30.0f));
			CHECK(hullTransform.Scale == glm::vec3(2.0f));
			CHECK(sun.GetComponent<TransformComponent>().Rotation == glm::vec3(-45.0f, 30.0f, 0.0f));
			CHECK(GetMappedComponents(hull) == std::vector<std::string>{ "MeshRenderer" });
			const MeshRendererComponent& meshRenderer = hull.GetComponent<MeshRendererComponent>();
			CHECK(meshRenderer.Mesh == HullMesh);
			CHECK(meshRenderer.Materials == std::vector<AssetHandle>{ PaintMaterial, GlassMaterial });
			CHECK(meshRenderer.Tint == glm::vec4(1.0f));
			CHECK(meshRenderer.Visible);

			CHECK(GetMappedComponents(lamp) == std::vector<std::string>{ "PointLight" });
			const PointLightComponent& pointLight = lamp.GetComponent<PointLightComponent>();
			CHECK(pointLight.Color == glm::vec3(1.0f, 0.5f, 0.25f));
			CHECK(pointLight.Intensity == 800.0f);
			CHECK(pointLight.Range == 12.0f);

			CHECK(GetMappedComponents(spot) == std::vector<std::string>{ "SpotLight" });
			const SpotLightComponent& spotLight = spot.GetComponent<SpotLightComponent>();
			CHECK(spotLight.Color == glm::vec3(0.2f, 0.4f, 0.6f));
			CHECK(spotLight.Intensity == 1200.0f);
			CHECK(spotLight.Range == 20.0f);
			CHECK(spotLight.InnerConeAngle == 15.0f);
			CHECK(spotLight.OuterConeAngle == 40.0f);
			CHECK_FALSE(spotLight.CastShadows);

			CHECK(GetMappedComponents(sun) == std::vector<std::string>{ "DirectionalLight" });
			const DirectionalLightComponent& directionalLight = sun.GetComponent<DirectionalLightComponent>();
			CHECK(directionalLight.Color == glm::vec3(1.0f, 0.9f, 0.8f));
			CHECK(directionalLight.Intensity == 50000.0f);
			CHECK(directionalLight.ShadowDistance == DirectionalLightComponent().ShadowDistance);

			// An imported camera never takes over the game camera
			CHECK(GetMappedComponents(eye) == std::vector<std::string>{ "Camera" });
			const CameraComponent& camera = eye.GetComponent<CameraComponent>();
			CHECK(camera.Projection == CameraProjection::Orthographic);
			CHECK(camera.VerticalFieldOfView == 45.0f);
			CHECK(camera.OrthographicSize == 8.0f);
			CHECK(camera.NearClip == 0.5f);
			CHECK(camera.FarClip == 250.0f);
			CHECK_FALSE(camera.Primary);
			CHECK_FALSE(scene.FindPrimaryCamera().IsValid());

			// A scale below MinimumScale keeps its sign at MinimumScale, and zero becomes positive
			CHECK(GetMappedComponents(speck).empty());
			CHECK(speck.GetComponent<TransformComponent>().Scale
				== glm::vec3(TransformComponent::MinimumScale, -TransformComponent::MinimumScale, 1.0f));

			// The per-record mapping on its own
			CHECK(IsModelScaleClamped(model.Nodes[5]));
			CHECK_FALSE(IsModelScaleClamped(model.Nodes[0]));
			CHECK(MapModelTransform(model.Nodes[5]).Scale == speck.GetComponent<TransformComponent>().Scale);
			CHECK(MapModelTransform(model.Nodes[0]).Translation == hullTransform.Translation);
			CHECK(MapModelMeshRenderer(model.Nodes[0]).Materials == meshRenderer.Materials);
			const std::optional<ModelCamera>& modelCamera = model.Nodes[3].Camera;
			REQUIRE(modelCamera.has_value());
			CHECK_FALSE(MapModelCamera(modelCamera.value_or(ModelCamera())).Primary);
			const std::optional<ModelLight>& modelLight = model.Nodes[1].Light;
			REQUIRE(modelLight.has_value());
			CHECK(MapModelPointLight(modelLight.value_or(ModelLight())).Range == 12.0f);
		}
	}

}
