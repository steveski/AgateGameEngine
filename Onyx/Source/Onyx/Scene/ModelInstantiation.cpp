#include "oxpch.h"

#include "Onyx/Scene/ModelInstantiation.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Internal/Serialization/InstanceCreation.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"

#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Model instantiation (Design/Scene.md §8): the per-record mappings, which repeat the import's clamps of Assets.md
// §3.2 on records that the cooked reader checked for structure only, and Scene::InstantiateModel, which builds the node
// tree silently and announces it once, as Scene::Instantiate does (§7)
namespace Onyx {

	namespace {

		// The import's bounds (Assets.md §3.2, Arch §10.3)
		constexpr float MaximumDirectionalIntensity = 1.0e6f; // lux
		constexpr float MaximumPunctualIntensity = 1.0e7f;    // cd, Point and Spot
		constexpr float RangeIlluminance = 0.01f;      // lux: a light without a usable range ends where it falls below
		constexpr float MinimumRange = 0.1f;           // m
		constexpr float MinimumOuterConeAngle = 1.0f;  // deg
		constexpr float MaximumOuterConeAngle = 89.0f; // deg
		constexpr float MinimumConeGap = 1.0f;         // deg that InnerConeAngle stays below OuterConeAngle
		constexpr float MinimumFieldOfView = 1.0f;     // deg
		constexpr float MaximumFieldOfView = 179.0f;   // deg
		constexpr float MinimumNearClip = 0.001f;      // m
		constexpr float MaximumNearClip = 1.0e30f;     // m, so that FarClipPerNearClip × NearClip stays finite
		constexpr float MinimumFarClip = 1000.0f;      // m: the least far clip that replaces an unusable one
		constexpr float FarClipPerNearClip = 1000.0f;

		// value clamped to [minimum, maximum], NaN replaced by fallback first, as the import treats a number that is
		// not finite (Assets.md §3.2: NaN takes the field's default, an infinity the range bound)
		float ClampValue(float value, float minimum, float maximum, float fallback)
		{
			return std::clamp(std::isnan(value) ? fallback : value, minimum, maximum);
		}

		// Whether a Scale component's magnitude is below TransformComponent::MinimumScale (NaN included)
		bool IsBelowMinimumScale(float scale)
		{
			return !(std::abs(scale) >= TransformComponent::MinimumScale);
		}

		// The defaults of the light component of type, as a ModelLight: what a NaN value of a light of type becomes
		ModelLight GetComponentDefaults(ModelLightType type)
		{
			switch (type)
			{
				case ModelLightType::Directional:
				{
					const DirectionalLightComponent defaults;
					return ModelLight{ .Type = type, .Color = defaults.Color, .Intensity = defaults.Intensity };
				}
				case ModelLightType::Spot:
				{
					const SpotLightComponent defaults;
					return ModelLight{ .Type = type,
						.Color = defaults.Color,
						.Intensity = defaults.Intensity,
						.Range = defaults.Range,
						.InnerConeAngle = defaults.InnerConeAngle,
						.OuterConeAngle = defaults.OuterConeAngle };
				}
				case ModelLightType::Point:
				default:
				{
					const PointLightComponent defaults;
					return ModelLight{
						.Type = type, .Color = defaults.Color, .Intensity = defaults.Intensity, .Range = defaults.Range
					};
				}
			}
		}

		// light with the values that the component of its type takes clamped as the import clamps them (Assets.md
		// §3.2); the values that its type does not use stay as they are
		ModelLight ClampLight(const ModelLight& light)
		{
			const ModelLight defaults = GetComponentDefaults(light.Type);
			const bool isDirectional = light.Type == ModelLightType::Directional;
			ModelLight clamped = light;
			for (glm::length_t channel = 0; channel < 3; channel++)
				clamped.Color[channel] = ClampValue(light.Color[channel], 0.0f, 1.0f, defaults.Color[channel]);
			clamped.Intensity = ClampValue(light.Intensity, 0.0f,
				isDirectional ? MaximumDirectionalIntensity : MaximumPunctualIntensity, defaults.Intensity);
			if (isDirectional)
				return clamped;

			// A Range that is not positive and finite ends where the illuminance falls below RangeIlluminance
			if (!(std::isfinite(light.Range) && light.Range > 0.0f))
				clamped.Range = std::max(std::sqrt(clamped.Intensity / RangeIlluminance), MinimumRange);
			if (light.Type == ModelLightType::Spot)
			{
				clamped.OuterConeAngle = ClampValue(
					light.OuterConeAngle, MinimumOuterConeAngle, MaximumOuterConeAngle, defaults.OuterConeAngle);
				clamped.InnerConeAngle = ClampValue(
					light.InnerConeAngle, 0.0f, clamped.OuterConeAngle - MinimumConeGap, defaults.InnerConeAngle);
			}
			return clamped;
		}

		// The fields, by their component names, whose values the mapping of light's type clamps or replaces
		std::vector<std::string_view> GetClampedLightFields(const ModelLight& light)
		{
			const ModelLight clamped = ClampLight(light);
			std::vector<std::string_view> fields;
			for (glm::length_t channel = 0; channel < 3; channel++)
			{
				if (clamped.Color[channel] != light.Color[channel])
				{
					fields.emplace_back("Color");
					break;
				}
			}
			if (clamped.Intensity != light.Intensity)
				fields.emplace_back("Intensity");
			if (light.Type != ModelLightType::Directional && clamped.Range != light.Range)
				fields.emplace_back("Range");
			if (light.Type == ModelLightType::Spot && clamped.InnerConeAngle != light.InnerConeAngle)
				fields.emplace_back("InnerConeAngle");
			if (light.Type == ModelLightType::Spot && clamped.OuterConeAngle != light.OuterConeAngle)
				fields.emplace_back("OuterConeAngle");
			return fields;
		}

		// camera with its values clamped as the import clamps them (Assets.md §3.2)
		ModelCamera ClampCamera(const ModelCamera& camera)
		{
			const CameraComponent defaults;
			ModelCamera clamped = camera;
			clamped.VerticalFieldOfView = ClampValue(
				camera.VerticalFieldOfView, MinimumFieldOfView, MaximumFieldOfView, defaults.VerticalFieldOfView);
			// The component's range is open at 0, so a size that is not above 0 has no bound to take and takes the
			// default, as NaN does; an infinite size takes the largest finite float (docs/Decisions.md, T-t)
			clamped.OrthographicSize = camera.OrthographicSize > 0.0f
				? std::min(camera.OrthographicSize, std::numeric_limits<float>::max())
				: defaults.OrthographicSize;
			clamped.NearClip = ClampValue(camera.NearClip, MinimumNearClip, MaximumNearClip, defaults.NearClip);
			if (!(std::isfinite(camera.FarClip) && camera.FarClip > clamped.NearClip))
				clamped.FarClip = std::max(MinimumFarClip, FarClipPerNearClip * clamped.NearClip);
			return clamped;
		}

		// The fields, by their component names, whose values MapModelCamera clamps or replaces
		std::vector<std::string_view> GetClampedCameraFields(const ModelCamera& camera)
		{
			const ModelCamera clamped = ClampCamera(camera);
			std::vector<std::string_view> fields;
			if (clamped.VerticalFieldOfView != camera.VerticalFieldOfView)
				fields.emplace_back("VerticalFieldOfView");
			if (clamped.OrthographicSize != camera.OrthographicSize)
				fields.emplace_back("OrthographicSize");
			if (clamped.NearClip != camera.NearClip)
				fields.emplace_back("NearClip");
			if (clamped.FarClip != camera.FarClip)
				fields.emplace_back("FarClip");
			return fields;
		}

		// "a, b and c"
		std::string JoinFieldNames(std::span<const std::string_view> names)
		{
			std::string joined;
			for (size_t index = 0; index < names.size(); index++)
			{
				if (index > 0)
					joined += index + 1 == names.size() ? " and " : ", ";
				joined += names[index];
			}
			return joined;
		}

		// The entity name of the node at index: its Name, else "Node <i>" with one warning, since an .oxmodel is data
		// (Scene.md §8); modelName names the instance in the warning, which gives the rule that the name breaks but not
		// the name, whose bytes may be anything
		std::string GetNodeEntityName(const ModelNode& node, size_t index, std::string_view modelName)
		{
			const Result<void> valid = Scene::ValidateEntityName(node.Name);
			if (valid.IsOk())
				return node.Name;
			std::string name = fmt::format("Node {}", index);
			OX_CORE_WARN("Model '{}': node {} is named '{}' instead, since its own name is no valid entity name. {}",
				modelName, index, name, valid.GetError().Message);
			return name;
		}

		// Adds the light component that light.Type selects to entity, with one warning naming the node when the
		// mapping clamped a value
		void AddModelLight(Entity entity, const ModelLight& light, size_t index, std::string_view modelName)
		{
			std::string_view component;
			switch (light.Type)
			{
				case ModelLightType::Directional:
					entity.AddComponent<DirectionalLightComponent>(MapModelDirectionalLight(light));
					component = ComponentRegistry::Get<DirectionalLightComponent>().Name;
					break;
				case ModelLightType::Point:
					entity.AddComponent<PointLightComponent>(MapModelPointLight(light));
					component = ComponentRegistry::Get<PointLightComponent>().Name;
					break;
				case ModelLightType::Spot:
					entity.AddComponent<SpotLightComponent>(MapModelSpotLight(light));
					component = ComponentRegistry::Get<SpotLightComponent>().Name;
					break;
				default:
					OX_CORE_ASSERT(
						false, "ModelLightType {} has no light component", static_cast<uint32_t>(light.Type));
					return;
			}
			if (const std::vector<std::string_view> fields = GetClampedLightFields(light); !fields.empty())
			{
				OX_CORE_WARN("Model '{}': node {} '{}' has {} values outside the component's rules ({}), clamped as an "
							 "import clamps them",
					modelName, index, entity.GetName(), component, JoinFieldNames(fields));
			}
		}

	}

	TransformComponent MapModelTransform(const ModelNode& node)
	{
		TransformComponent transform;
		transform.Translation = node.Translation;
		transform.Rotation = node.Rotation;
		transform.Scale = node.Scale;
		for (glm::length_t axis = 0; axis < 3; axis++)
		{
			// The sign is kept and zero becomes positive
			if (IsBelowMinimumScale(transform.Scale[axis]))
			{
				transform.Scale[axis] =
					transform.Scale[axis] < 0.0f ? -TransformComponent::MinimumScale : TransformComponent::MinimumScale;
			}
		}
		return transform;
	}

	bool IsModelScaleClamped(const ModelNode& node)
	{
		return IsBelowMinimumScale(node.Scale.x) || IsBelowMinimumScale(node.Scale.y)
			|| IsBelowMinimumScale(node.Scale.z);
	}

	MeshRendererComponent MapModelMeshRenderer(const ModelNode& node)
	{
		OX_CORE_ASSERT(node.Mesh.IsValid(), "MapModelMeshRenderer takes a node with a mesh");
		MeshRendererComponent meshRenderer;
		meshRenderer.Mesh = node.Mesh;
		meshRenderer.Materials = node.Materials;
		return meshRenderer;
	}

	DirectionalLightComponent MapModelDirectionalLight(const ModelLight& light)
	{
		OX_CORE_ASSERT(light.Type == ModelLightType::Directional, "MapModelDirectionalLight takes a Directional light");
		const ModelLight clamped = ClampLight(light);
		DirectionalLightComponent directionalLight;
		directionalLight.Color = clamped.Color;
		directionalLight.Intensity = clamped.Intensity;
		return directionalLight;
	}

	PointLightComponent MapModelPointLight(const ModelLight& light)
	{
		OX_CORE_ASSERT(light.Type == ModelLightType::Point, "MapModelPointLight takes a Point light");
		const ModelLight clamped = ClampLight(light);
		PointLightComponent pointLight;
		pointLight.Color = clamped.Color;
		pointLight.Intensity = clamped.Intensity;
		pointLight.Range = clamped.Range;
		return pointLight;
	}

	SpotLightComponent MapModelSpotLight(const ModelLight& light)
	{
		OX_CORE_ASSERT(light.Type == ModelLightType::Spot, "MapModelSpotLight takes a Spot light");
		const ModelLight clamped = ClampLight(light);
		SpotLightComponent spotLight;
		spotLight.Color = clamped.Color;
		spotLight.Intensity = clamped.Intensity;
		spotLight.Range = clamped.Range;
		spotLight.InnerConeAngle = clamped.InnerConeAngle;
		spotLight.OuterConeAngle = clamped.OuterConeAngle;
		return spotLight;
	}

	bool IsModelLightClamped(const ModelLight& light)
	{
		return !GetClampedLightFields(light).empty();
	}

	CameraComponent MapModelCamera(const ModelCamera& camera)
	{
		const ModelCamera clamped = ClampCamera(camera);
		CameraComponent cameraComponent;
		cameraComponent.Projection = clamped.Projection;
		cameraComponent.VerticalFieldOfView = clamped.VerticalFieldOfView;
		cameraComponent.OrthographicSize = clamped.OrthographicSize;
		cameraComponent.NearClip = clamped.NearClip;
		cameraComponent.FarClip = clamped.FarClip;
		// An import never takes over the game camera (Assets.md A8)
		cameraComponent.Primary = false;
		return cameraComponent;
	}

	bool IsModelCameraClamped(const ModelCamera& camera)
	{
		return !GetClampedCameraFields(camera).empty();
	}

	Entity Scene::InstantiateModel(
		const ModelData& model, const std::string& rootName, Entity parent, const InstantiateOptions& options)
	{
		OX_CORE_ASSERT(
			ValidateEntityName(rootName).IsOk(), "'{}' is no valid entity name for a model's root", rootName);
		OX_CORE_ASSERT(parent.GetScene() == nullptr || (parent.GetScene() == this && parent.IsValid()),
			"InstantiateModel takes a live parent of this scene, or a default Entity for a root");
		OX_CORE_ASSERT(!options.PreserveUUIDs && options.Generator != nullptr,
			"InstantiateModel draws fresh UUIDs from options.Generator; PreserveUUIDs must be false");
		OX_CORE_ASSERT(options.RootID.IsNull() || !FindEntityByUUID(options.RootID).IsValid(),
			"RootID {} is in use in scene '{}'", options.RootID.ToString(), m_Name);

		constexpr std::string_view Kind = "an instance of model";
		if (parent.IsValid() && IsDying(parent))
		{
			Utils::LogDyingParentRefusal(*this, Kind, rootName, parent);
			return {};
		}
		const size_t entityCount = model.Nodes.size() + 1;
		if (!Utils::CheckInstanceCapacity(*this, entityCount, Kind, rootName))
			return {};

		// The root, then one entity per node in node order, which is the copy's scene order, since Nodes is depth-first
		// pre-order (Assets.md §4); built silently, as Instantiate builds a copy
		const std::vector<UUID> uuids = Utils::DrawInstanceUUIDs(*this, entityCount, options);
		const Entity root = CreateEntityUnannounced(rootName, uuids.front(), true);
		OX_CORE_VERIFY(SetParent(root, parent, false, options.SiblingIndex).IsOk(),
			"Linking the root of model '{}' failed", rootName);
		std::vector<Entity> nodes;
		nodes.reserve(model.Nodes.size());
		for (size_t index = 0; index < model.Nodes.size(); index++)
		{
			const ModelNode& node = model.Nodes[index];
			Entity entity = CreateEntityUnannounced(GetNodeEntityName(node, index, rootName), uuids[index + 1], true);
			// The cooked reader guarantees that a Parent names an earlier node (Assets.md §4), so another one is a
			// programmer's ModelData; its node then goes under the root rather than out of bounds
			Entity nodeParent = root;
			if (node.Parent.has_value())
			{
				const size_t parentIndex = *node.Parent;
				OX_CORE_ASSERT(parentIndex < index, "Model node {}'s Parent {} is no earlier node", index, parentIndex);
				if (parentIndex < index)
					nodeParent = nodes[parentIndex];
			}
			OX_CORE_VERIFY(
				SetParent(entity, nodeParent, false).IsOk(), "Linking node {} of model '{}' failed", index, rootName);

			entity.GetComponent<TransformComponent>() = MapModelTransform(node);
			if (IsModelScaleClamped(node))
			{
				OX_CORE_WARN(
					"Model '{}': node {} '{}' has a Scale value of a magnitude below {}, raised to {} with its "
					"sign kept",
					rootName, index, entity.GetName(), TransformComponent::MinimumScale,
					TransformComponent::MinimumScale);
			}
			if (node.Mesh.IsValid())
				entity.AddComponent<MeshRendererComponent>(MapModelMeshRenderer(node));
			if (node.Light.has_value())
				AddModelLight(entity, *node.Light, index, rootName);
			if (node.Camera.has_value())
			{
				const ModelCamera& camera = *node.Camera;
				entity.AddComponent<CameraComponent>(MapModelCamera(camera));
				if (const std::vector<std::string_view> fields = GetClampedCameraFields(camera); !fields.empty())
				{
					OX_CORE_WARN(
						"Model '{}': node {} '{}' has {} values outside the component's rules ({}), clamped as "
						"an import clamps them",
						rootName, index, entity.GetName(), ComponentRegistry::Get<CameraComponent>().Name,
						JoinFieldNames(fields));
				}
			}
			nodes.push_back(entity);
		}
		Utils::ApplyRootOverrides(root, options);
		AnnounceCreatedSubtree(root);
		return root;
	}

}
