#include "oxpch.h"

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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
				  "cameras (Primary false)")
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

		TEST_CASE(
			"ModelInstantiation: invalid names become Node <i> and out-of-range lights and cameras are clamped with "
			"warnings")
		{
			// An .oxmodel is data that its reader checks for structure only, so instantiation checks each record again
			// and never asserts (Scene.md section 8): a name that ValidateEntityName rejects becomes "Node <i>", i
			// being the node's index in ModelData, and each record outside the component rules is clamped as the
			// importer clamps it (Assets.md section 3.2), with one warning naming its node
			ModelData model;
			model.Name = "Scene 0";
			ModelNode lamp = MakeNode("Lamp", std::nullopt);
			lamp.Light = ModelLight{
				.Type = ModelLightType::Point, .Color = { 2.0f, -1.0f, 0.5f }, .Intensity = 400.0f, .Range = -1.0f
			};
			model.Nodes.push_back(std::move(lamp));
			model.Nodes.push_back(MakeNode("", 0));
			model.Nodes.push_back(MakeNode("Tab\tName", std::nullopt));
			ModelNode eye = MakeNode("Eye", std::nullopt);
			eye.Camera = ModelCamera{ .Projection = CameraProjection::Perspective,
				.VerticalFieldOfView = 200.0f,
				.NearClip = 1.0e35f,
				.FarClip = 5.0f };
			model.Nodes.push_back(std::move(eye));
			ModelNode spot = MakeNode("Spot", std::nullopt);
			spot.Light = ModelLight{ .Type = ModelLightType::Spot,
				.Intensity = 2.0e7f,
				.Range = 10.0f,
				.InnerConeAngle = 100.0f,
				.OuterConeAngle = 120.0f };
			model.Nodes.push_back(std::move(spot));
			model.Nodes.push_back(MakeNode(std::string(257, 'x'), std::nullopt));
			ModelNode sun = MakeNode("Sun", std::nullopt);
			sun.Light = ModelLight{ .Type = ModelLightType::Directional, .Intensity = -5.0f };
			model.Nodes.push_back(std::move(sun));
			ModelNode calm = MakeNode("Calm", std::nullopt);
			calm.Light =
				ModelLight{ .Type = ModelLightType::Point, .Color = { 0.5f, 0.5f, 0.5f }, .Intensity = 100.0f };
			model.Nodes.push_back(std::move(calm));

			Scene scene("Main");
			CreationObserver observer;
			scene.SetObserver(&observer);
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			Entity root;
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "Lamp");
				capture.Expect(LogLevel::Warning, "Eye");
				capture.Expect(LogLevel::Warning, "Spot");
				capture.Expect(LogLevel::Warning, "Sun");
				root = scene.InstantiateModel(model, "Ship", Entity(), options);
			}
			scene.SetObserver(nullptr);
			REQUIRE(root.IsValid());
			CHECK(observer.GetCreations()
				== std::vector<std::vector<std::string>>{
					{ "Ship", "Lamp", "Node 1", "Node 2", "Eye", "Spot", "Node 5", "Sun", "Calm" } });

			const std::vector<Entity> nodes = scene.GetChildren(root);
			REQUIRE(GetNames(nodes)
				== std::vector<std::string>{ "Lamp", "Node 2", "Eye", "Spot", "Node 5", "Sun", "Calm" });
			// Color per channel to [0, 1], and a Range that is not positive replaced by sqrt(400 cd / 0.01 lx) = 200 m
			const PointLightComponent& lampLight = nodes[0].GetComponent<PointLightComponent>();
			CHECK(lampLight.Color == glm::vec3(1.0f, 0.0f, 0.5f));
			CHECK(lampLight.Intensity == 400.0f);
			CHECK(lampLight.Range == doctest::Approx(200.0));
			// The vertical field of view to [1, 179] deg, NearClip to at most 1e30 m, and a FarClip that is not above
			// NearClip replaced by max(1000, 1000 x NearClip)
			const CameraComponent& eyeCamera = nodes[2].GetComponent<CameraComponent>();
			CHECK(eyeCamera.VerticalFieldOfView == 179.0f);
			CHECK(eyeCamera.NearClip == 1.0e30f);
			CHECK(eyeCamera.FarClip == doctest::Approx(1.0e33).epsilon(1.0e-6));
			CHECK_FALSE(eyeCamera.Primary);
			// Intensity to [0, 1e7] cd, OuterConeAngle to [1, 89] deg and InnerConeAngle to [0, OuterConeAngle - 1]
			const SpotLightComponent& spotLight = nodes[3].GetComponent<SpotLightComponent>();
			CHECK(spotLight.Intensity == 1.0e7f);
			CHECK(spotLight.Range == 10.0f);
			CHECK(spotLight.OuterConeAngle == 89.0f);
			CHECK(spotLight.InnerConeAngle == 88.0f);
			// Intensity to [0, 1e6] lux
			CHECK(nodes[5].GetComponent<DirectionalLightComponent>().Intensity == 0.0f);
			// A valid record is copied as it is
			const PointLightComponent& calmLight = nodes[6].GetComponent<PointLightComponent>();
			CHECK(calmLight.Color == glm::vec3(0.5f));
			CHECK(calmLight.Intensity == 100.0f);
			CHECK(calmLight.Range == 10.0f);

			// The per-record predicates behind the warnings
			for (const size_t index : { size_t{ 0 }, size_t{ 4 }, size_t{ 6 } })
			{
				CAPTURE(index);
				const std::optional<ModelLight>& light = model.Nodes[index].Light;
				REQUIRE(light.has_value());
				CHECK(IsModelLightClamped(light.value_or(ModelLight())));
			}
			const std::optional<ModelLight>& calmRecord = model.Nodes[7].Light;
			REQUIRE(calmRecord.has_value());
			CHECK_FALSE(IsModelLightClamped(calmRecord.value_or(ModelLight())));
			const std::optional<ModelCamera>& eyeRecord = model.Nodes[3].Camera;
			REQUIRE(eyeRecord.has_value());
			CHECK(IsModelCameraClamped(eyeRecord.value_or(ModelCamera())));
			CHECK_FALSE(IsModelCameraClamped(ModelCamera()));

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("ModelInstantiation: a name that ValidateEntityName rejects becomes Node <i> with one warning and no "
				  "assert")
		{
			// The cooked reader does not check names against the entity name rule, so instantiation does (Scene.md
			// section 8): the empty name, a control character, invalid UTF-8 and 257 code points fall back to
			// "Node <i>", while 256 code points and a valid name that equals a fallback are kept
			ModelData model;
			model.Name = "Scene 0";
			model.Nodes.push_back(MakeNode("Keel", std::nullopt));
			model.Nodes.push_back(MakeNode("", 0));
			model.Nodes.push_back(MakeNode("Bell\x07", 0));
			model.Nodes.push_back(MakeNode("Broken \xc3\x28", std::nullopt));
			model.Nodes.push_back(MakeNode(std::string(257, 'x'), 3));
			model.Nodes.push_back(MakeNode(std::string(256, 'y'), 3));
			model.Nodes.push_back(MakeNode("Node 1", std::nullopt));

			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			Entity root;
			std::vector<LogEntry> warnings;
			{
				// One warning per renamed node, naming its index, its new name and the rule that its name breaks
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "is no valid entity name", 4);
				for (const size_t index : { size_t{ 1 }, size_t{ 2 }, size_t{ 3 }, size_t{ 4 } })
				{
					const Result<void> valid = Scene::ValidateEntityName(model.Nodes[index].Name);
					REQUIRE_FALSE(valid.IsOk());
					capture.Expect(LogLevel::Warning,
						fmt::format(
							"node {} is named 'Node {}' instead, since its own name is no valid entity name. {}", index,
							index, valid.GetError().Message));
				}
				root = scene.InstantiateModel(model, "Wreck", Entity(), options);
				warnings = capture.GetEntries(LogLevel::Warning);
			}
			REQUIRE(root.IsValid());
			CHECK(GetNames(scene.GetSceneOrder())
				== std::vector<std::string>{
					"Wreck", "Keel", "Node 1", "Node 2", "Node 3", "Node 4", std::string(256, 'y'), "Node 1" });
			// The warnings never repeat the rejected bytes
			for (const LogEntry& warning : warnings)
			{
				CAPTURE(warning.Message);
				CHECK(warning.Message.find("Bell") == std::string::npos);
				CHECK(warning.Message.find("Broken") == std::string::npos);
				CHECK(warning.Message.find("xxxx") == std::string::npos);
			}

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("ModelInstantiation: an empty model gives only the root")
		{
			ModelData model;
			model.Name = "Scene 0";
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity dock = scene.CreateEntity("Dock", generator.Next());
			CreationObserver observer;
			scene.SetObserver(&observer);
			InstantiateOptions options;
			options.Generator = &generator;
			const Entity root = scene.InstantiateModel(model, "Raft", dock, options);
			scene.SetObserver(nullptr);

			REQUIRE(root.IsValid());
			CHECK(root.GetName() == "Raft");
			CHECK(root.GetParent() == dock);
			CHECK(scene.GetChildren(root).empty());
			CHECK(scene.GetEntityCount() == 2);
			CHECK(observer.GetCreations() == std::vector<std::vector<std::string>>{ { "Raft" } });
			CHECK(GetMappedComponents(root).empty());
			const TransformComponent& transform = root.GetComponent<TransformComponent>();
			CHECK(transform.Translation == glm::vec3(0.0f));
			CHECK(transform.Rotation == glm::vec3(0.0f));
			CHECK(transform.Scale == glm::vec3(1.0f));
			CHECK(root.IsActive());
			CHECK(root.IsActiveInHierarchy());
		}

		TEST_CASE("ModelInstantiation: RootID, the sibling index and the root overrides apply to the root only")
		{
			const ModelData model = MakeShip();
			Scene scene("Main");
			UUIDGenerator sceneGenerator(Random(1235).GetState());
			const Entity dock = scene.CreateEntity("Dock", sceneGenerator.Next());
			const Entity buoy = scene.CreateEntity("Buoy", sceneGenerator.Next());
			REQUIRE(scene.SetParent(buoy, dock, false).IsOk());

			// RootID equals the generator's first draw, which the nodes therefore draw again
			UUIDGenerator reference(Random(1234).GetState());
			const UUID rootID = reference.Next();
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			options.RootID = rootID;
			options.SiblingIndex = 0;
			options.Translation = glm::vec3(4.0f, 5.0f, 6.0f);
			options.Rotation = glm::vec3(0.0f, 90.0f, 0.0f);
			Entity root;
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "Speck");
				root = scene.InstantiateModel(model, "Ship", dock, options);
			}
			REQUIRE(root.IsValid());
			CHECK(root.GetUUID() == rootID);
			CHECK(scene.GetChildren(dock) == std::vector<Entity>{ root, buoy });
			const TransformComponent& rootTransform = root.GetComponent<TransformComponent>();
			CHECK(rootTransform.Translation == glm::vec3(4.0f, 5.0f, 6.0f));
			CHECK(rootTransform.Rotation == glm::vec3(0.0f, 90.0f, 0.0f));
			CHECK(rootTransform.Scale == glm::vec3(1.0f));

			// The nodes keep their own transforms and draw their UUIDs in node order, which is scene order
			const std::vector<Entity> order = scene.GetSceneOrder();
			REQUIRE(order.size() == 3 + model.Nodes.size());
			CHECK(GetNames(order)
				== std::vector<std::string>{ "Dock", "Ship", "Hull", "Lamp", "Spot", "Eye", "Sun", "Speck", "Buoy" });
			CHECK(order[2].GetComponent<TransformComponent>().Translation == glm::vec3(1.0f, 2.0f, 3.0f));
			for (size_t index = 2; index < 2 + model.Nodes.size(); index++)
			{
				CAPTURE(order[index].GetName());
				CHECK(order[index].GetUUID() == reference.Next());
			}
			CHECK(generator.GetState() == reference.GetState());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("ModelInstantiation: the light and camera mappings clamp out-of-range and non-finite values as an "
				  "import does")
		{
			// Assets.md section 3.2's rules, which the cooked records may break: each value outside its component rule
			// is clamped, NaN takes the component's default and an infinity the bound (a Range or FarClip that is not
			// usable is derived instead), and the values that a light's type does not use are ignored
			constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
			constexpr float Infinity = std::numeric_limits<float>::infinity();

			const ModelLight flare = {
				.Type = ModelLightType::Point, .Color = { NaN, 1.5f, -0.5f }, .Intensity = NaN, .Range = Infinity
			};
			const PointLightComponent flareLight = MapModelPointLight(flare);
			CHECK(flareLight.Color == glm::vec3(1.0f, 1.0f, 0.0f));
			CHECK(flareLight.Intensity == PointLightComponent().Intensity);
			CHECK(flareLight.Range == doctest::Approx(std::sqrt(1000.0 / 0.01)));
			CHECK(IsModelLightClamped(flare));

			const ModelLight glare = { .Type = ModelLightType::Point, .Intensity = Infinity, .Range = 0.0f };
			CHECK(MapModelPointLight(glare).Intensity == 1.0e7f);
			CHECK(MapModelPointLight(glare).Range == doctest::Approx(std::sqrt(1.0e7 / 0.01)));
			const ModelLight dark = { .Type = ModelLightType::Point, .Intensity = 0.0f, .Range = -Infinity };
			CHECK(MapModelPointLight(dark).Range == doctest::Approx(0.1));

			// Spot cones: Outer to [1, 89] (NaN: the default 45), then Inner to [0, Outer - 1]
			const ModelLight wide = {
				.Type = ModelLightType::Spot, .Intensity = 10.0f, .InnerConeAngle = 50.0f, .OuterConeAngle = NaN
			};
			CHECK(MapModelSpotLight(wide).OuterConeAngle == 45.0f);
			CHECK(MapModelSpotLight(wide).InnerConeAngle == 44.0f);
			const ModelLight narrow = {
				.Type = ModelLightType::Spot, .Intensity = 10.0f, .InnerConeAngle = -3.0f, .OuterConeAngle = 0.5f
			};
			CHECK(MapModelSpotLight(narrow).OuterConeAngle == 1.0f);
			CHECK(MapModelSpotLight(narrow).InnerConeAngle == 0.0f);
			const ModelLight close = {
				.Type = ModelLightType::Spot, .Intensity = 10.0f, .InnerConeAngle = 29.5f, .OuterConeAngle = 30.0f
			};
			CHECK(MapModelSpotLight(close).InnerConeAngle == 29.0f);
			CHECK(IsModelLightClamped(close));

			// A directional light uses neither Range nor the cones, so their values do not count
			const ModelLight sun = {
				.Type = ModelLightType::Directional, .Intensity = -Infinity, .Range = -1.0f, .InnerConeAngle = 200.0f
			};
			CHECK(MapModelDirectionalLight(sun).Intensity == 0.0f);
			CHECK(IsModelLightClamped(sun));
			const ModelLight moon = { .Type = ModelLightType::Directional,
				.Intensity = 0.5f,
				.Range = -1.0f,
				.InnerConeAngle = 200.0f,
				.OuterConeAngle = -5.0f };
			CHECK_FALSE(IsModelLightClamped(moon));
			CHECK(MapModelDirectionalLight(moon).Intensity == 0.5f);
			const ModelLight bulb = {
				.Type = ModelLightType::Point, .Intensity = 5.0f, .Range = 2.0f, .InnerConeAngle = -1.0f
			};
			CHECK_FALSE(IsModelLightClamped(bulb));

			// Cameras: the field of view to [1, 179], OrthographicSize above 0 (not above 0 or NaN: the default; +Inf:
			// the largest float), NearClip to [0.001, 1e30], and a FarClip that is not finite and above NearClip
			// becomes max(1000, 1000 x NearClip)
			const ModelCamera blurred = {
				.VerticalFieldOfView = NaN, .OrthographicSize = 0.0f, .NearClip = NaN, .FarClip = NaN
			};
			const CameraComponent blurredCamera = MapModelCamera(blurred);
			CHECK(blurredCamera.VerticalFieldOfView == 60.0f);
			CHECK(blurredCamera.OrthographicSize == 10.0f);
			CHECK(blurredCamera.NearClip == 0.1f);
			CHECK(blurredCamera.FarClip == 1000.0f);
			CHECK(IsModelCameraClamped(blurred));
			const ModelCamera narrowCamera = {
				.VerticalFieldOfView = 0.5f, .OrthographicSize = -3.0f, .NearClip = 0.0f, .FarClip = Infinity
			};
			const CameraComponent narrowComponent = MapModelCamera(narrowCamera);
			CHECK(narrowComponent.VerticalFieldOfView == 1.0f);
			CHECK(narrowComponent.OrthographicSize == 10.0f);
			CHECK(narrowComponent.NearClip == 0.001f);
			CHECK(narrowComponent.FarClip == 1000.0f);
			const ModelCamera vast = {
				.VerticalFieldOfView = Infinity, .OrthographicSize = Infinity, .NearClip = Infinity, .FarClip = 2.0e30f
			};
			const CameraComponent vastCamera = MapModelCamera(vast);
			CHECK(vastCamera.VerticalFieldOfView == 179.0f);
			CHECK(vastCamera.OrthographicSize == std::numeric_limits<float>::max());
			CHECK(vastCamera.NearClip == 1.0e30f);
			CHECK(vastCamera.FarClip == 2.0e30f);
			const ModelCamera tiny = { .Projection = CameraProjection::Orthographic, .OrthographicSize = 1.0e-30f };
			CHECK_FALSE(IsModelCameraClamped(tiny));
			CHECK(MapModelCamera(tiny).OrthographicSize == 1.0e-30f);
			CHECK(MapModelCamera(tiny).Projection == CameraProjection::Orthographic);

			// Through InstantiateModel: one warning per clamped record, naming the node and the clamped fields
			ModelData model;
			model.Name = "Scene 0";
			ModelNode flareNode = MakeNode("Flare", std::nullopt);
			flareNode.Light = flare;
			model.Nodes.push_back(std::move(flareNode));
			ModelNode moonNode = MakeNode("Moon", std::nullopt);
			moonNode.Light = moon;
			model.Nodes.push_back(std::move(moonNode));
			ModelNode lensNode = MakeNode("Lens", std::nullopt);
			lensNode.Camera = narrowCamera;
			model.Nodes.push_back(std::move(lensNode));
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			std::vector<LogEntry> warnings;
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning,
					"node 0 'Flare' has PointLight values outside the component's rules "
					"(Color, Intensity and Range)");
				capture.Expect(LogLevel::Warning,
					"node 2 'Lens' has Camera values outside the component's rules "
					"(VerticalFieldOfView, OrthographicSize, NearClip and FarClip)");
				REQUIRE(scene.InstantiateModel(model, "Sky", Entity(), options).IsValid());
				warnings = capture.GetEntries(LogLevel::Warning);
			}
			CHECK(warnings.size() == 2);
			const Entity lens = scene.FindEntityByName("Lens");
			REQUIRE(lens.IsValid());
			CHECK(lens.GetComponent<CameraComponent>().NearClip == 0.001f);
			CHECK_FALSE(lens.GetComponent<CameraComponent>().Primary);
			const Entity moonEntity = scene.FindEntityByName("Moon");
			REQUIRE(moonEntity.IsValid());
			CHECK(moonEntity.GetComponent<DirectionalLightComponent>().Intensity == 0.5f);
		}
	}

}
