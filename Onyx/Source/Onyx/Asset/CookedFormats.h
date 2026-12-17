#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// The cooked runtime formats (Design/Assets.md §4, §5, §10; Arch §8.3): their versions, header layout and limits, and
// the readers. The writers are OnyxTools' (OT/Cook/CookedWriters.h); the player computes cook keys too, so the
// versions live in Onyx. Every cooked file is a 32-byte little-endian header followed by a tightly packed payload:
// magic "OXCK" @0; AssetType u32 @4; format version u32 @8; reserved 0 @12; payload size u64 @16 (file size - 32);
// CRC-32 (IEEE, Core's CRC32) of the payload u32 @24; reserved 0 @28. Cooked bytes are identical only within one
// environment (Arch §14, D94) and are re-cooked, never migrated.
namespace Onyx {

	struct EnvironmentData;
	struct MeshData;
	struct ModelData;
	struct TextureData;

	// The version of an importer's output, in every cook key: bump it when an importer's products can change for the
	// same input (§5). Texture and Model are 2 since 3.amend-9, whose BMP and TGA end checks, top-down BMPs and glTF
	// node-depth limit change their products (docs/Decisions.md, X-v).
	struct ImporterVersion
	{
		static constexpr uint32_t Texture = 2, Environment = 1, Model = 2, AudioClip = 1;
	};

	// The version of each cooked product format, in every cook key; readers accept exactly these values (§5)
	struct CookedFormatVersion
	{
		static constexpr uint32_t Texture = 1, Environment = 1, Model = 1, Mesh = 1, AudioClip = 1;
		static constexpr uint32_t Material = MaterialFormatVersion; // Cooked glTF materials are .oxmat documents
	};

	// The common header (§4)
	inline constexpr std::array<std::byte, 4> CookedMagic = { std::byte{ 0x4F }, std::byte{ 0x58 }, std::byte{ 0x43 },
		std::byte{ 0x4B } }; // "OXCK"
	inline constexpr size_t CookedHeaderSize = 32;

	// A submesh's MaterialIndex (and a Material sub-asset Index) naming the glTF default material, or
	// Builtin/Materials/Default for a mesh without a parent (§2.3, §4)
	inline constexpr uint32_t DefaultMaterialIndex = 0xffffffff;

	// The .oxenv Format field: RGBA16_SFLOAT, its only v1 value (the .oxtex Format field holds a TextureFormat)
	inline constexpr uint32_t EnvironmentFormatRGBA16Float = 0;

	// Limits (§10): sources are rejected above them and readers refuse files that exceed them
	inline constexpr uint64_t MaxSourceFileSize = 2147483647; // Bytes, 2 GiB - 1 (stb takes int sizes)
	inline constexpr uint32_t MaxTextureDimension = 16384;    // Texels per side (STBI_MAX_DIMENSIONS)
	inline constexpr uint32_t MaxTextureMipCount = 15;        // The full chain of a 16384 side
	inline constexpr uint32_t MaxGltfNodes = 1u << 20u;       // Nodes of one glTF file
	// A glTF node's depth is the number of nodes on its path from a root of the node forest, the root included (a
	// root has depth 1). An import refuses a file that has a deeper node or whose parent links form a cycle, before
	// cgltf_validate, whose parent walk then costs at most MaxGltfNodes × MaxGltfNodeDepth steps.
	inline constexpr uint32_t MaxGltfNodeDepth = 1024;
	inline constexpr uint32_t MaxSubAssets = 1u << 20u;                          // Sub-assets of one glTF file
	inline constexpr uint64_t MaxGltfAllocationSize = 4ull * 1024 * 1024 * 1024; // Bytes cgltf may allocate per file
	inline constexpr uint32_t MaxMeshVertices = 16777215;              // Vulkan's guaranteed maxDrawIndexedIndexValue
	inline constexpr uint32_t MaxMeshIndices = 1u << 28u;              // Indices of one mesh
	inline constexpr uint64_t MaxFontFileSize = 64ull * 1024 * 1024;   // Bytes
	inline constexpr uint64_t MaxScriptFileSize = 16ull * 1024 * 1024; // Bytes

	// The payload of a .oxclip product (§4, Arch D59): the clip's length from ProbeAudioClip's full decode
	struct CookedClipInfo
	{
		uint64_t LengthFrames = 0; // ceil(SourceFrames × 48000 / SourceRate): the length in 48 kHz frames, never 0
		uint64_t SourceFrames = 0; // PCM frames at the source rate
		uint32_t SourceRate = 0;   // Hz
		uint32_t Channels = 0;
	};

	// The ImporterVersion of a source type (Texture, Environment, Model, AudioClip); nullopt for the types that are
	// not cooked. Pure; any thread.
	std::optional<uint32_t> GetImporterVersion(AssetType sourceType);
	// The CookedFormatVersion of a product type (Texture, Environment, Model, Mesh, Material, AudioClip); nullopt for
	// the others. Pure; any thread.
	std::optional<uint32_t> GetCookedFormatVersion(AssetType productType);
	// The cache-entry extension of a product type: ".oxtex", ".oxenv", ".oxmodel", ".oxmesh", ".oxmat" (glTF
	// materials) or ".oxclip"; empty for the others. Pure; any thread.
	std::string_view GetCookedExtension(AssetType productType);

	// The payload of a cooked file of productType after the header checks: magic, AssetType, exactly
	// GetCookedFormatVersion(productType), both reserved fields 0, payload size equal to the rest of bytes, and CRC-32.
	// ParseError naming the failed check otherwise. Asserts that productType has a header format (not Material). The
	// span views bytes. Pure; any thread.
	Result<std::span<const std::byte>> ReadCookedPayload(std::span<const std::byte> bytes, AssetType productType);

	// The readers (§4): fully validated, so the result is safe to upload or simulate; any failure is ParseError naming
	// the check. Pure; any thread.
	// .oxmesh: counts within MaxMeshVertices and MaxMeshIndices, the exact size 56 + 16S + 64V + 4I, IndexCount % 3
	// == 0, every index < VertexCount, every submesh range inside the indices (each IndexOffset and IndexCount a
	// multiple of 3), Reserved fields 0, finite positions, attributes, bounds and sphere (SphereRadius >= 0).
	// DefaultMaterials stays empty (AssetManager fills it).
	Result<MeshData> ReadCookedMesh(const Buffer& bytes);
	// .oxtex: Width and Height in 1-MaxTextureDimension, a known Format, MipCount in 1 to the full chain's count, and
	// the exact size of every mip
	Result<TextureData> ReadCookedTexture(const Buffer& bytes);
	// .oxenv: Width and Height in 1-MaxTextureDimension, Format EnvironmentFormatRGBA16Float, Reserved 0, the exact
	// size, and finite texels
	Result<EnvironmentData> ReadCookedEnvironment(const Buffer& bytes);
	// .oxmodel: the payload is a canonical JSON document Type "Model" whose FormatVersion equals the header's, read
	// strictly (at most MaxGltfNodes nodes, each Parent an earlier node's index, finite numbers, known enumerator
	// names)
	Result<ModelData> ReadCookedModel(const Buffer& bytes);
	// .oxclip: a 24-byte payload whose fields are all non-zero and whose LengthFrames equals
	// ceil(SourceFrames × 48000 / SourceRate)
	Result<CookedClipInfo> ReadCookedClipInfo(const Buffer& bytes);

}
