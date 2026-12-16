#pragma once

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

// The cooked-format writers (Design/Assets.md §4, Arch §8.3), the counterparts of the readers in
// Onyx/Asset/CookedFormats.h. Each returns the whole file: the 32-byte common header (magic "OXCK", AssetType, the
// CookedFormatVersion of the type, reserved 0, payload size, the payload's CRC-32, reserved 0) and the payload, except
// materials, which are plain .oxmat JSON. Bytes are written field by field, little-endian, never as a struct with
// padding, and hold no timestamp, path or host value, so equal data gives equal bytes (§5 determinism). Each writer
// first checks every rule its reader checks and fails with InvalidArgument naming the rule, so every file it writes
// reads back to equal data. Pure; any thread.
namespace Onyx {

	// .oxmesh: VertexCount, IndexCount, SubmeshCount, Reserved 0 (u32); BoundsMin, BoundsMax, SphereCenter (f32 × 3),
	// SphereRadius (f32); per submesh IndexOffset, IndexCount, MaterialIndex, Reserved 0 (u32); the position stream
	// (f32 × 3 per vertex); the 52-byte attribute stream (Normal f32 × 3 @0, Tangent f32 × 4 @12, TexCoord0 f32 × 2
	// @28, TexCoord1 f32 × 2 @36, Color RGBA16 UNORM @44); the indices (u32). Size 56 + 16S + 64V + 4I. Bounds are
	// written as given (the importer computes them by the §4 rule); DefaultMaterials is not written. InvalidArgument
	// unless Positions and Attributes have one element per vertex, the counts are within MaxMeshVertices and
	// MaxMeshIndices, the index count is a multiple of 3, every index is below the vertex count, every submesh range
	// lies inside the indices with IndexOffset and IndexCount multiples of 3, and every float is finite with
	// SphereRadius >= 0.
	Result<Buffer> WriteCookedMesh(const MeshData& mesh);
	// .oxtex: Width, Height, Format (the TextureFormat value), MipCount (u32), then Pixels, the mips 0 to MipCount - 1
	// with rows top first. InvalidArgument unless Width and Height are in 1-MaxTextureDimension, MipCount is in 1 to
	// GetFullMipCount(Width, Height) and Pixels holds exactly the mips' GetMipLevelSize bytes.
	Result<Buffer> WriteCookedTexture(const TextureData& texture);
	// .oxenv: Width, Height, Format EnvironmentFormatRGBA16Float, Reserved 0 (u32), then Pixels, row 0 the zenith.
	// InvalidArgument unless Width and Height are in 1-MaxTextureDimension, Pixels holds exactly Width × Height × 8
	// bytes and every half is finite.
	Result<Buffer> WriteCookedEnvironment(const EnvironmentData& environment);
	// .oxmodel: the canonical JSON document (Core/JSONWriter.h) Type "Model", FormatVersion CookedFormatVersion::Model,
	// Name and Nodes, each node with Camera, Light, Materials, Mesh, Name, Parent, Rotation, Scale and Translation (§4;
	// null for an absent camera, light, mesh or parent; handles as 16 hex digits; enumerators by name). InvalidArgument
	// unless the model has at most MaxGltfNodes nodes, each Parent names an earlier node and every number is finite;
	// WriteJSON's InvalidArgument, with the value's JSON Pointer, for a name that is not well-formed UTF-8.
	Result<Buffer> WriteCookedModel(const ModelData& model);
	// The cooked form of a glTF material: SerializeMaterial's .oxmat document as WriteJSON's canonical text, without a
	// cooked header, so one reader (DeserializeMaterial) serves authored and imported materials (§5). InvalidArgument,
	// with the field's JSON Pointer ("/Roughness"), for a value that is not finite or lies outside the range that
	// DeserializeMaterial accepts.
	Result<Buffer> WriteCookedMaterial(const MaterialAsset& material);
	// .oxclip: LengthFrames, SourceFrames (u64), SourceRate, Channels (u32): a 24-byte payload (Arch D59).
	// InvalidArgument unless every field is non-zero and LengthFrames equals ceil(SourceFrames × 48000 / SourceRate).
	Result<Buffer> WriteCookedClipInfo(const CookedClipInfo& clipInfo);

}
