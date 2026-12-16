#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The node tree of a glTF model, the CPU form of its .oxmodel product (Design/Assets.md §4, §7). Every value arrives
// converted to Onyx units and conventions at import (Arch D35, A15), which also makes every name a valid entity name
// and every light and camera value one that its component accepts (§3.2), so Scene::InstantiateModel maps each record
// one to one. The cooked reader checks structure only, so instantiation checks those values again (Scene.md §8).
// Plain values; thread-compatible.
namespace Onyx {

	// The light component that a node light becomes (KHR_lights_punctual type)
	enum class ModelLightType : uint8_t
	{
		Directional = 0, // DirectionalLightComponent
		Point,           // PointLightComponent
		Spot             // SpotLightComponent
	};

	// A node's light, named like the light components' fields (Arch §10.3)
	struct ModelLight
	{
		ModelLightType Type = ModelLightType::Point;
		// sRGB-encoded: the linear glTF color clamped to [0, 1] per channel, then the exact OETF
		glm::vec3 Color = { 1.0f, 1.0f, 1.0f };
		float Intensity = 1.0f; // lux for Directional, candela for Point and Spot; clamped to §10.3
		// m, Model Scale baked in: range × Scale when that product is positive and finite (a finite range whose product
		// overflows takes the default), else max(sqrt(Intensity / 0.01 lx), 0.1)
		float Range = 10.0f;
		float InnerConeAngle = 0.0f;  // deg, half-angle; Spot, in [0, OuterConeAngle - 1]
		float OuterConeAngle = 45.0f; // deg, half-angle; Spot, in [1, 89]
	};

	// A node's camera, named like CameraComponent's fields; instantiated with Primary = false (A8)
	struct ModelCamera
	{
		CameraProjection Projection = CameraProjection::Perspective;
		float VerticalFieldOfView = 60.0f; // deg (glTF yfov)
		// m, full height: 2 × ymag × Model Scale; a finite ymag whose product overflows is clamped to FLT_MAX, the
		// largest finite float, with one warning
		float OrthographicSize = 10.0f;
		float NearClip = 0.1f; // m: znear × Model Scale clamped to [0.001, 1e30]
		// m: zfar × Model Scale when that product is finite and above NearClip, else (glTF's infinite zfar included)
		// max(1000, 1000 × NearClip); a finite zfar whose product overflows takes the latter with one warning
		float FarClip = 1000.0f;
	};

	// One glTF scene node: one entity under the instantiated root
	struct ModelNode
	{
		// The first of the node's name, its mesh's name and "Node <i>" (i: the node's index in Nodes) that
		// Scene::ValidateEntityName accepts; the importer skips a present name that it rejects with one warning
		// (Assets.md §3.2)
		std::string Name = {};
		std::optional<uint32_t> Parent = {}; // Index of an earlier node in Nodes; nullopt for a root of the scene
		glm::vec3 Translation = { 0.0f, 0.0f, 0.0f }; // m, Model Scale baked in
		glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };    // Euler degrees, the canonical form of Arch §10.3
		glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };
		AssetHandle Mesh = {};                   // The Mesh sub-asset; null when the node has none
		std::vector<AssetHandle> Materials = {}; // One Material sub-asset per submesh of Mesh; empty without one
		std::optional<ModelLight> Light = {};    // With ModelImportSettings::ImportLights
		std::optional<ModelCamera> Camera = {};  // With ModelImportSettings::ImportCameras
	};

	// A Model asset's node tree (AssetManager::Get<ModelData>)
	struct ModelData
	{
		static constexpr AssetType StaticType = AssetType::Model;

		std::string Name = {}; // The glTF scene's name or empty, never the file's: metadata only (asset.get)
		std::vector<ModelNode> Nodes = {}; // Depth-first pre-order: a parent precedes its children
	};

	// The enumerator names, index = value (the .oxmodel "Type" names)
	template<>
	std::span<const std::string_view> GetEnumNames<ModelLightType>();

}
