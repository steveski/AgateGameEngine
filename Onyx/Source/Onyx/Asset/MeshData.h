#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"

#include <glm/ext/vector_uint4_sized.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <vector>

// The CPU form of a mesh (Design/Assets.md §4, §7): the .oxmesh streams, uploaded unchanged by the Renderer and read
// by Physics for mesh colliders. Plain values; thread-compatible.
namespace Onyx {

	// One element of the attribute stream: 52 bytes, every offset a multiple of 4 (MoltenVK's vertex stride rule)
	struct MeshVertexAttributes
	{
		glm::vec3 Normal = { 0.0f, 1.0f, 0.0f };
		glm::vec4 Tangent = { 1.0f, 0.0f, 0.0f, 1.0f }; // xyz unit; w = ±1; bitangent = w × cross(Normal, xyz)
		glm::vec2 TexCoord0 = { 0.0f, 0.0f };
		glm::vec2 TexCoord1 = { 0.0f, 0.0f };                // TexCoord0 when the source has no second set
		glm::u16vec4 Color = { 65535, 65535, 65535, 65535 }; // Linear RGBA16 UNORM (glTF COLOR_0), white when absent
	};
	static_assert(sizeof(MeshVertexAttributes) == 52);

	// A range of the index stream drawn with one material
	struct Submesh
	{
		uint32_t IndexOffset = 0;                      // First index, a multiple of 3
		uint32_t IndexCount = 0;                       // A multiple of 3
		uint32_t MaterialIndex = DefaultMaterialIndex; // The parent model's Material sub-asset Index
	};

	// A mesh (AssetManager::Get<MeshData>, BuiltinAssets::CreateMesh). Positions and Attributes have one element per
	// vertex; an empty mesh has no vertices, indices or submeshes.
	struct MeshData
	{
		static constexpr AssetType StaticType = AssetType::Mesh;

		std::vector<glm::vec3> Positions = {};             // Position stream, m, 12 bytes per vertex
		std::vector<MeshVertexAttributes> Attributes = {}; // Attribute stream
		std::vector<uint32_t> Indices = {};                // Triangle lists, counter-clockwise front faces
		std::vector<Submesh> Submeshes = {};
		std::vector<AssetHandle> DefaultMaterials = {}; // One per submesh, resolved at load (§6)
		glm::vec3 BoundsMin = { 0.0f, 0.0f, 0.0f };     // The positions' AABB
		glm::vec3 BoundsMax = { 0.0f, 0.0f, 0.0f };
		glm::vec3 SphereCenter = { 0.0f, 0.0f, 0.0f }; // The AABB's center
		float SphereRadius = 0.0f;                     // Through the farthest vertex
	};

}
