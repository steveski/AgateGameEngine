#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"

#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/Internal/LittleEndianReader.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The payload layouts (§4); every field is 4 or 8 bytes, little-endian
		constexpr size_t MeshHeaderSize = 56; // The four counts, BoundsMin, BoundsMax, SphereCenter and SphereRadius
		constexpr size_t SubmeshSize = 16;    // IndexOffset, IndexCount, MaterialIndex, Reserved
		constexpr size_t PositionSize = 12;
		constexpr size_t AttributeSize = 52;
		constexpr size_t AttributeFloatCount = 11; // Normal, Tangent, TexCoord0 and TexCoord1, then Color (RGBA16)
		constexpr size_t IndexSize = 4;
		constexpr size_t TextureHeaderSize = 16;     // Width, Height, Format, MipCount
		constexpr size_t EnvironmentHeaderSize = 16; // Width, Height, Format, Reserved
		constexpr size_t EnvironmentTexelSize = 8;   // RGBA16_SFLOAT
		constexpr size_t ClipPayloadSize = 24;       // LengthFrames, SourceFrames, SourceRate, Channels
		constexpr uint64_t ClipFrameRate = 48000;    // Hz: LengthFrames counts frames at this rate (Arch D59)

		static_assert(AttributeSize == sizeof(MeshVertexAttributes));
		static_assert(AttributeFloatCount * 4 + 8 == AttributeSize);

		// The names of the TextureFormat values, for messages
		constexpr std::array<std::string_view, 3> TextureFormatNames = { "RGBA8UNORM", "RGBA8SRGB", "RGBA16UNORM" };

		// A reader failure (§4): ParseError naming the product type and the rule that the bytes break
		Error MakeReadError(AssetType productType, std::string_view rule, std::string pointer = {})
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("Cooked {}: {}", GetAssetTypeName(productType), rule),
				.Pointer = std::move(pointer) };
		}

		// error, from a reader of the document inside a cooked product, with the product type in its message
		Error AddProductType(AssetType productType, const Error& error)
		{
			Error named = error;
			named.Code = ErrorCode::ParseError;
			named.Message = fmt::format("Cooked {}: {}", GetAssetTypeName(productType), error.Message);
			return named;
		}

		// IEEE 754 bits whose exponent is all ones are an infinity or a NaN
		bool IsFiniteFloatBits(uint32_t bits)
		{
			return (bits & 0x7F800000u) != 0x7F800000u;
		}

		bool IsFiniteHalfBits(uint16_t bits)
		{
			return (bits & 0x7C00u) != 0x7C00u;
		}

		// A texture or environment side: 1-MaxTextureDimension texels
		Result<void> CheckTextureSide(AssetType productType, std::string_view name, uint32_t side)
		{
			if (side >= 1 && side <= MaxTextureDimension)
				return {};
			return MakeReadError(productType, fmt::format("{} is {}, not in 1-{}", name, side, MaxTextureDimension));
		}

		// ceil(frames × 48000 / rate) in 64 bits, without a 128-bit type: frames = q × rate + r gives q × 48000 +
		// ceil(r × 48000 / rate), where r × 48000 stays below 2^48; nullopt when the length exceeds UINT64_MAX
		std::optional<uint64_t> GetLengthAt48kHz(uint64_t frames, uint32_t rate)
		{
			constexpr uint64_t MaxValue = std::numeric_limits<uint64_t>::max();
			const uint64_t quotient = frames / rate;
			const uint64_t remainder = frames % rate;
			if (quotient > MaxValue / ClipFrameRate)
				return std::nullopt;
			const uint64_t whole = quotient * ClipFrameRate;
			const uint64_t part = (remainder * ClipFrameRate + rate - 1) / rate;
			if (part > MaxValue - whole)
				return std::nullopt;
			return whole + part;
		}

		glm::vec3 ReadVector3(Utils::LittleEndianReader& reader)
		{
			const float x = reader.ReadFloat();
			const float y = reader.ReadFloat();
			const float z = reader.ReadFloat();
			return { x, y, z };
		}

		// The rules of a .oxmesh payload past its header (§4), over the bytes alone so that nothing is allocated for
		// a payload that breaks one
		Result<void> CheckMeshPayload(std::span<const std::byte> payload)
		{
			constexpr AssetType Type = AssetType::Mesh;
			if (payload.size() < MeshHeaderSize)
			{
				return MakeReadError(Type,
					fmt::format("the payload is {} bytes, shorter than the {}-byte mesh header", payload.size(),
						MeshHeaderSize));
			}

			Utils::LittleEndianReader header(payload);
			const uint32_t vertexCount = header.ReadUInt32();
			const uint32_t indexCount = header.ReadUInt32();
			const uint32_t submeshCount = header.ReadUInt32();
			const uint32_t reserved = header.ReadUInt32();
			if (vertexCount > MaxMeshVertices)
			{
				return MakeReadError(
					Type, fmt::format("VertexCount {} exceeds MaxMeshVertices ({})", vertexCount, MaxMeshVertices));
			}
			if (indexCount > MaxMeshIndices)
			{
				return MakeReadError(
					Type, fmt::format("IndexCount {} exceeds MaxMeshIndices ({})", indexCount, MaxMeshIndices));
			}
			if (reserved != 0)
				return MakeReadError(Type, fmt::format("the Reserved field after SubmeshCount is {}, not 0", reserved));

			// 56 + 16S + 64V + 4I in 64 bits: at most 2^36 + 2^30 + 2^30 bytes, so it cannot wrap
			const uint64_t expectedSize = MeshHeaderSize + uint64_t{ SubmeshSize } * submeshCount
				+ uint64_t{ PositionSize + AttributeSize } * vertexCount + uint64_t{ IndexSize } * indexCount;
			if (payload.size() != expectedSize)
			{
				return MakeReadError(Type,
					fmt::format(
						"the payload is {} bytes, not the {} that {} submeshes, {} vertices and {} indices take "
						"(56 + 16 per submesh + 64 per vertex + 4 per index)",
						payload.size(), expectedSize, submeshCount, vertexCount, indexCount));
			}
			if (indexCount % 3 != 0)
				return MakeReadError(Type, fmt::format("IndexCount {} is not a multiple of 3", indexCount));

			constexpr std::array<std::string_view, 4> BoundsNames = { "BoundsMin", "BoundsMax", "SphereCenter",
				"SphereRadius" };
			for (size_t component = 0; component < 10; ++component)
			{
				if (!IsFiniteFloatBits(header.ReadUInt32()))
				{
					return MakeReadError(Type, fmt::format("{} is not finite", BoundsNames[component / 3]));
				}
			}
			const float sphereRadius = Utils::LittleEndianReader(payload, MeshHeaderSize - 4).ReadFloat();
			if (sphereRadius < 0.0f)
				return MakeReadError(Type, fmt::format("SphereRadius {} is negative", sphereRadius));

			Utils::LittleEndianReader submeshes(payload, MeshHeaderSize);
			for (uint32_t submesh = 0; submesh < submeshCount; ++submesh)
			{
				const uint32_t indexOffset = submeshes.ReadUInt32();
				const uint32_t submeshIndexCount = submeshes.ReadUInt32();
				submeshes.ReadUInt32(); // MaterialIndex: any value names a Material sub-asset Index (§2.3)
				const uint32_t submeshReserved = submeshes.ReadUInt32();
				if (indexOffset % 3 != 0 || submeshIndexCount % 3 != 0)
				{
					return MakeReadError(Type,
						fmt::format("submesh {} has IndexOffset {} and IndexCount {}; both must be multiples of 3",
							submesh, indexOffset, submeshIndexCount));
				}
				if (uint64_t{ indexOffset } + submeshIndexCount > indexCount)
				{
					return MakeReadError(Type,
						fmt::format("submesh {} draws indices {} to {}, beyond IndexCount {}", submesh, indexOffset,
							uint64_t{ indexOffset } + submeshIndexCount, indexCount));
				}
				if (submeshReserved != 0)
				{
					return MakeReadError(
						Type, fmt::format("the Reserved field of submesh {} is {}, not 0", submesh, submeshReserved));
				}
			}

			Utils::LittleEndianReader positions(payload, submeshes.GetOffset());
			for (uint32_t vertex = 0; vertex < vertexCount; ++vertex)
			{
				for (size_t component = 0; component < 3; ++component)
				{
					if (!IsFiniteFloatBits(positions.ReadUInt32()))
						return MakeReadError(Type, fmt::format("the position of vertex {} is not finite", vertex));
				}
			}

			Utils::LittleEndianReader attributes(payload, positions.GetOffset());
			for (uint32_t vertex = 0; vertex < vertexCount; ++vertex)
			{
				for (size_t component = 0; component < AttributeFloatCount; ++component)
				{
					if (!IsFiniteFloatBits(attributes.ReadUInt32()))
						return MakeReadError(Type, fmt::format("an attribute of vertex {} is not finite", vertex));
				}
				attributes.ReadUInt64(); // Color: every RGBA16 UNORM value is valid
			}

			Utils::LittleEndianReader indices(payload, attributes.GetOffset());
			for (uint32_t index = 0; index < indexCount; ++index)
			{
				const uint32_t vertex = indices.ReadUInt32();
				if (vertex >= vertexCount)
				{
					return MakeReadError(
						Type, fmt::format("index {} is {}, not below VertexCount {}", index, vertex, vertexCount));
				}
			}

			OX_CORE_ASSERT(!header.IsOverrun() && !submeshes.IsOverrun() && !positions.IsOverrun()
					&& !attributes.IsOverrun() && !indices.IsOverrun() && indices.GetRemainingSize() == 0,
				"The .oxmesh checks read outside the {}-byte payload that they sized", payload.size());
			return {};
		}

		// The mesh of a payload that CheckMeshPayload accepted
		MeshData DecodeMeshPayload(std::span<const std::byte> payload)
		{
			Utils::LittleEndianReader reader(payload);
			const uint32_t vertexCount = reader.ReadUInt32();
			const uint32_t indexCount = reader.ReadUInt32();
			const uint32_t submeshCount = reader.ReadUInt32();
			reader.ReadUInt32(); // Reserved

			MeshData mesh;
			mesh.BoundsMin = ReadVector3(reader);
			mesh.BoundsMax = ReadVector3(reader);
			mesh.SphereCenter = ReadVector3(reader);
			mesh.SphereRadius = reader.ReadFloat();

			mesh.Submeshes.resize(submeshCount);
			for (Submesh& submesh : mesh.Submeshes)
			{
				submesh.IndexOffset = reader.ReadUInt32();
				submesh.IndexCount = reader.ReadUInt32();
				submesh.MaterialIndex = reader.ReadUInt32();
				reader.ReadUInt32(); // Reserved
			}

			mesh.Positions.resize(vertexCount);
			for (glm::vec3& position : mesh.Positions)
				position = ReadVector3(reader);

			mesh.Attributes.resize(vertexCount);
			for (MeshVertexAttributes& attributes : mesh.Attributes)
			{
				attributes.Normal = ReadVector3(reader);
				for (glm::length_t component = 0; component < 4; ++component)
					attributes.Tangent[component] = reader.ReadFloat();
				for (glm::length_t component = 0; component < 2; ++component)
					attributes.TexCoord0[component] = reader.ReadFloat();
				for (glm::length_t component = 0; component < 2; ++component)
					attributes.TexCoord1[component] = reader.ReadFloat();
				for (glm::length_t component = 0; component < 4; ++component)
					attributes.Color[component] = reader.ReadUInt16();
			}

			mesh.Indices.resize(indexCount);
			for (uint32_t& index : mesh.Indices)
				index = reader.ReadUInt32();

			OX_CORE_ASSERT(!reader.IsOverrun() && reader.GetRemainingSize() == 0,
				"The .oxmesh decoder disagrees with the checks on the {}-byte payload", payload.size());
			return mesh;
		}

		// The .oxmodel document (§4) as reflection reads it: ModelData with its envelope, and with each node's Light
		// and Camera kept as JSON until ReadModelLight and ReadModelCamera read them, because reflection has no
		// optional struct. The types are private, so their reflection cannot clash with another module's.
		struct ModelLightDocument
		{
			ModelLightType Type = ModelLightType::Point;
			glm::vec3 Color = { 1.0f, 1.0f, 1.0f };
			float Intensity = 1.0f;
			float Range = 10.0f;
			float InnerConeAngle = 0.0f;
			float OuterConeAngle = 45.0f;
		};

		struct ModelCameraDocument
		{
			CameraProjection Projection = CameraProjection::Perspective;
			float VerticalFieldOfView = 60.0f;
			float OrthographicSize = 10.0f;
			float NearClip = 0.1f;
			float FarClip = 1000.0f;
		};

		struct ModelNodeDocument
		{
			std::string Name = {};
			std::optional<uint32_t> Parent = {};
			glm::vec3 Translation = { 0.0f, 0.0f, 0.0f };
			glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };
			glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };
			AssetHandle Mesh = {};
			std::vector<AssetHandle> Materials = {};
			JSON Light = nullptr;
			JSON Camera = nullptr;
		};

		struct ModelDocument
		{
			uint32_t FormatVersion = 0;
			std::string Name = {};
			std::vector<ModelNodeDocument> Nodes = {};
			std::string Type = {};
		};

	}

	template<>
	void DescribeType(TypeBuilder<ModelLightDocument>& type)
	{
		type.Name("ModelLight").Documentation("A node's light in a cooked Model (Design/Assets.md §4).");
		type.Field("Type", &ModelLightDocument::Type, "The light component that the node gets.").Required();
		type.Field("Color", &ModelLightDocument::Color, "sRGB; the cooked reader checks structure only (Q-g).")
			.Required();
		type.Field("Intensity", &ModelLightDocument::Intensity, "lux for Directional, cd for Point and Spot.")
			.Required();
		type.Field("Range", &ModelLightDocument::Range, "m, with the Model Scale baked in.").Required();
		type.Field("InnerConeAngle", &ModelLightDocument::InnerConeAngle, "deg, half-angle of a Spot.").Required();
		type.Field("OuterConeAngle", &ModelLightDocument::OuterConeAngle, "deg, half-angle of a Spot.").Required();
	}

	template<>
	void DescribeType(TypeBuilder<ModelCameraDocument>& type)
	{
		type.Name("ModelCamera").Documentation("A node's camera in a cooked Model (Design/Assets.md §4).");
		type.Field("Projection", &ModelCameraDocument::Projection, "Perspective or Orthographic.").Required();
		type.Field("VerticalFieldOfView", &ModelCameraDocument::VerticalFieldOfView, "deg (glTF yfov).").Required();
		type.Field("OrthographicSize", &ModelCameraDocument::OrthographicSize, "m, the full height.").Required();
		type.Field("NearClip", &ModelCameraDocument::NearClip, "m.").Required();
		type.Field("FarClip", &ModelCameraDocument::FarClip, "m.").Required();
	}

	template<>
	void DescribeType(TypeBuilder<ModelNodeDocument>& type)
	{
		type.Name("ModelNode").Documentation("One glTF scene node of a cooked Model (Design/Assets.md §4).");
		type.Field("Name", &ModelNodeDocument::Name, "The entity name.").Required();
		type.Field("Parent", &ModelNodeDocument::Parent, "The index of an earlier node; null for a root.").Required();
		type.Field("Translation", &ModelNodeDocument::Translation, "m, with the Model Scale baked in.").Required();
		type.Field("Rotation", &ModelNodeDocument::Rotation, "Euler degrees (Arch §10.3).").Required();
		type.Field("Scale", &ModelNodeDocument::Scale, "The node's scale.").Required();
		type.Field("Mesh", &ModelNodeDocument::Mesh, "The Mesh sub-asset; null when the node has none.").Required();
		type.Field("Materials", &ModelNodeDocument::Materials, "One Material sub-asset per submesh of Mesh.")
			.Required();
		type.Field("Light", &ModelNodeDocument::Light, "A ModelLight object, or null.").Required();
		type.Field("Camera", &ModelNodeDocument::Camera, "A ModelCamera object, or null.").Required();
	}

	template<>
	void DescribeType(TypeBuilder<ModelDocument>& type)
	{
		type.Name("Model").Documentation("A cooked Model's node tree (.oxmodel payload, Design/Assets.md §4).");
		type.Field("FormatVersion", &ModelDocument::FormatVersion, "The header's format version.").Required();
		type.Field("Name", &ModelDocument::Name, "The glTF scene's name or empty: metadata only.").Required();
		type.Field("Nodes", &ModelDocument::Nodes, "Depth-first pre-order: a parent precedes its children.")
			.Count(0, MaxGltfNodes)
			.Required();
		type.Field("Type", &ModelDocument::Type, "Always \"Model\".").Required();
	}

	namespace {

		// The Light of the node at nodePointer: nullopt for null, else the strictly read ModelLight object
		Result<std::optional<ModelLight>> ReadModelLight(const JSON& value, const std::string& nodePointer)
		{
			if (value.is_null())
				return std::optional<ModelLight>();
			const std::string pointer = AppendJSONPointer(nodePointer, "Light");
			if (!value.is_object())
			{
				return MakeReadError(AssetType::Model,
					fmt::format("ModelNode.Light must be null or an object, not {}", value.type_name()), pointer);
			}
			ModelLightDocument light;
			const Result<void> read = FromJSON(GetTypeInfo<ModelLightDocument>(), value, &light,
				JSONReadOptions{ .Code = ErrorCode::ParseError, .PointerPrefix = pointer });
			if (!read.IsOk())
				return AddProductType(AssetType::Model, read.GetError());
			return std::optional<ModelLight>(ModelLight{ .Type = light.Type,
				.Color = light.Color,
				.Intensity = light.Intensity,
				.Range = light.Range,
				.InnerConeAngle = light.InnerConeAngle,
				.OuterConeAngle = light.OuterConeAngle });
		}

		// The Camera of the node at nodePointer: nullopt for null, else the strictly read ModelCamera object
		Result<std::optional<ModelCamera>> ReadModelCamera(const JSON& value, const std::string& nodePointer)
		{
			if (value.is_null())
				return std::optional<ModelCamera>();
			const std::string pointer = AppendJSONPointer(nodePointer, "Camera");
			if (!value.is_object())
			{
				return MakeReadError(AssetType::Model,
					fmt::format("ModelNode.Camera must be null or an object, not {}", value.type_name()), pointer);
			}
			ModelCameraDocument camera;
			const Result<void> read = FromJSON(GetTypeInfo<ModelCameraDocument>(), value, &camera,
				JSONReadOptions{ .Code = ErrorCode::ParseError, .PointerPrefix = pointer });
			if (!read.IsOk())
				return AddProductType(AssetType::Model, read.GetError());
			return std::optional<ModelCamera>(ModelCamera{ .Projection = camera.Projection,
				.VerticalFieldOfView = camera.VerticalFieldOfView,
				.OrthographicSize = camera.OrthographicSize,
				.NearClip = camera.NearClip,
				.FarClip = camera.FarClip });
		}

	}

	std::optional<uint32_t> GetImporterVersion(AssetType sourceType)
	{
		switch (sourceType)
		{
			case AssetType::Texture:
				return ImporterVersion::Texture;
			case AssetType::Environment:
				return ImporterVersion::Environment;
			case AssetType::Model:
				return ImporterVersion::Model;
			case AssetType::AudioClip:
				return ImporterVersion::AudioClip;
			default:
				return std::nullopt;
		}
	}

	std::optional<uint32_t> GetCookedFormatVersion(AssetType productType)
	{
		switch (productType)
		{
			case AssetType::Texture:
				return CookedFormatVersion::Texture;
			case AssetType::Environment:
				return CookedFormatVersion::Environment;
			case AssetType::Model:
				return CookedFormatVersion::Model;
			case AssetType::Mesh:
				return CookedFormatVersion::Mesh;
			case AssetType::Material:
				return CookedFormatVersion::Material;
			case AssetType::AudioClip:
				return CookedFormatVersion::AudioClip;
			default:
				return std::nullopt;
		}
	}

	std::string_view GetCookedExtension(AssetType productType)
	{
		switch (productType)
		{
			case AssetType::Texture:
				return ".oxtex";
			case AssetType::Environment:
				return ".oxenv";
			case AssetType::Model:
				return ".oxmodel";
			case AssetType::Mesh:
				return ".oxmesh";
			case AssetType::Material:
				return ".oxmat";
			case AssetType::AudioClip:
				return ".oxclip";
			default:
				return {};
		}
	}

	Result<std::span<const std::byte>> ReadCookedPayload(std::span<const std::byte> bytes, AssetType productType)
	{
		// Every product type with a cooked format has the common header except Material (.oxmat documents)
		const std::optional<uint32_t> formatVersion = GetCookedFormatVersion(productType);
		OX_CORE_ASSERT(formatVersion.has_value() && productType != AssetType::Material,
			"ReadCookedPayload reads Texture, Environment, Model, Mesh and AudioClip products, not AssetType {}",
			static_cast<uint32_t>(productType));
		const uint32_t expectedVersion = formatVersion.value_or(0);

		if (bytes.size() < CookedHeaderSize)
		{
			return MakeReadError(productType,
				fmt::format("the file is {} bytes, shorter than the {}-byte header", bytes.size(), CookedHeaderSize));
		}
		if (!std::equal(CookedMagic.begin(), CookedMagic.end(), bytes.begin()))
			return MakeReadError(productType, "the file does not start with the magic \"OXCK\"");

		Utils::LittleEndianReader header(bytes, CookedMagic.size());
		const uint32_t type = header.ReadUInt32();
		const uint32_t version = header.ReadUInt32();
		const uint32_t reserved = header.ReadUInt32();
		const uint64_t payloadSize = header.ReadUInt64();
		const uint32_t crc = header.ReadUInt32();
		const uint32_t lastReserved = header.ReadUInt32();
		if (type != static_cast<uint32_t>(productType))
		{
			return MakeReadError(productType,
				fmt::format("the header's AssetType is {}, not {} ({})", type, static_cast<uint32_t>(productType),
					GetAssetTypeName(productType)));
		}
		// Cooked data is re-cooked, never migrated (§4)
		if (version != expectedVersion)
		{
			return MakeReadError(productType,
				fmt::format("the format version is {}; this build reads version {}", version, expectedVersion));
		}
		if (reserved != 0)
			return MakeReadError(
				productType, fmt::format("the reserved header word at offset 12 is {}, not 0", reserved));
		if (lastReserved != 0)
		{
			return MakeReadError(
				productType, fmt::format("the reserved header word at offset 28 is {}, not 0", lastReserved));
		}
		const uint64_t actualPayloadSize = bytes.size() - CookedHeaderSize;
		if (payloadSize != actualPayloadSize)
		{
			return MakeReadError(productType,
				fmt::format("the header declares a {}-byte payload, but {} bytes follow the header", payloadSize,
					actualPayloadSize));
		}

		const std::span<const std::byte> payload = bytes.subspan(CookedHeaderSize);
		CRC32 payloadCRC;
		payloadCRC.Update(payload);
		if (payloadCRC.GetValue() != crc)
		{
			return MakeReadError(productType,
				fmt::format("the payload's CRC-32 is {:08x}, not the header's {:08x}", payloadCRC.GetValue(), crc));
		}
		return payload;
	}

	Result<MeshData> ReadCookedMesh(const Buffer& bytes)
	{
		const Result<std::span<const std::byte>> payload = ReadCookedPayload(bytes.GetBytes(), AssetType::Mesh);
		if (!payload.IsOk())
			return payload.GetError();
		OX_TRY(CheckMeshPayload(payload.GetValue()));
		return DecodeMeshPayload(payload.GetValue());
	}

	Result<TextureData> ReadCookedTexture(const Buffer& bytes)
	{
		constexpr AssetType Type = AssetType::Texture;
		const Result<std::span<const std::byte>> read = ReadCookedPayload(bytes.GetBytes(), Type);
		if (!read.IsOk())
			return read.GetError();
		const std::span<const std::byte> payload = read.GetValue();
		if (payload.size() < TextureHeaderSize)
		{
			return MakeReadError(Type,
				fmt::format("the payload is {} bytes, shorter than the {}-byte texture header", payload.size(),
					TextureHeaderSize));
		}

		Utils::LittleEndianReader header(payload);
		const uint32_t width = header.ReadUInt32();
		const uint32_t height = header.ReadUInt32();
		const uint32_t format = header.ReadUInt32();
		const uint32_t mipCount = header.ReadUInt32();
		OX_TRY(CheckTextureSide(Type, "Width", width));
		OX_TRY(CheckTextureSide(Type, "Height", height));
		if (format >= TextureFormatNames.size())
		{
			return MakeReadError(Type,
				fmt::format("Format {} is no TextureFormat (0 {}, 1 {}, 2 {})", format, TextureFormatNames[0],
					TextureFormatNames[1], TextureFormatNames[2]));
		}
		const TextureFormat textureFormat = static_cast<TextureFormat>(format);
		const uint32_t fullMipCount = GetFullMipCount(width, height);
		if (mipCount < 1 || mipCount > fullMipCount)
		{
			return MakeReadError(Type,
				fmt::format("MipCount {} is not in 1-{}, the full chain of a {} × {} texture", mipCount, fullMipCount,
					width, height));
		}

		uint64_t expectedSize = TextureHeaderSize;
		for (uint32_t mip = 0; mip < mipCount; ++mip)
			expectedSize += GetMipLevelSize(width, height, textureFormat, mip);
		if (payload.size() != expectedSize)
		{
			return MakeReadError(Type,
				fmt::format("the payload is {} bytes, not the {} that {} mips of a {} × {} {} texture take",
					payload.size(), expectedSize, mipCount, width, height, TextureFormatNames[format]));
		}

		return TextureData{ .Width = width,
			.Height = height,
			.MipCount = mipCount,
			.Format = textureFormat,
			.Pixels = Buffer::Copy(payload.subspan(TextureHeaderSize)) };
	}

	Result<EnvironmentData> ReadCookedEnvironment(const Buffer& bytes)
	{
		constexpr AssetType Type = AssetType::Environment;
		const Result<std::span<const std::byte>> read = ReadCookedPayload(bytes.GetBytes(), Type);
		if (!read.IsOk())
			return read.GetError();
		const std::span<const std::byte> payload = read.GetValue();
		if (payload.size() < EnvironmentHeaderSize)
		{
			return MakeReadError(Type,
				fmt::format("the payload is {} bytes, shorter than the {}-byte environment header", payload.size(),
					EnvironmentHeaderSize));
		}

		Utils::LittleEndianReader header(payload);
		const uint32_t width = header.ReadUInt32();
		const uint32_t height = header.ReadUInt32();
		const uint32_t format = header.ReadUInt32();
		const uint32_t reserved = header.ReadUInt32();
		OX_TRY(CheckTextureSide(Type, "Width", width));
		OX_TRY(CheckTextureSide(Type, "Height", height));
		if (format != EnvironmentFormatRGBA16Float)
		{
			return MakeReadError(
				Type, fmt::format("Format {} is not RGBA16_SFLOAT ({})", format, EnvironmentFormatRGBA16Float));
		}
		if (reserved != 0)
			return MakeReadError(Type, fmt::format("the Reserved field after Format is {}, not 0", reserved));

		const uint64_t expectedSize = EnvironmentHeaderSize + uint64_t{ width } * height * EnvironmentTexelSize;
		if (payload.size() != expectedSize)
		{
			return MakeReadError(Type,
				fmt::format("the payload is {} bytes, not the {} that {} × {} RGBA16_SFLOAT texels take",
					payload.size(), expectedSize, width, height));
		}

		Utils::LittleEndianReader texels(payload, EnvironmentHeaderSize);
		const uint64_t channelCount = uint64_t{ width } * height * 4;
		for (uint64_t channel = 0; channel < channelCount; ++channel)
		{
			if (!IsFiniteHalfBits(texels.ReadUInt16()))
			{
				return MakeReadError(Type,
					fmt::format(
						"channel {} of texel {} is not finite (a half with exponent 31)", channel % 4, channel / 4));
			}
		}

		return EnvironmentData{
			.Width = width, .Height = height, .Pixels = Buffer::Copy(payload.subspan(EnvironmentHeaderSize))
		};
	}

	Result<ModelData> ReadCookedModel(const Buffer& bytes)
	{
		constexpr AssetType Type = AssetType::Model;
		const Result<std::span<const std::byte>> read = ReadCookedPayload(bytes.GetBytes(), Type);
		if (!read.IsOk())
			return read.GetError();
		const uint32_t headerVersion = Utils::LittleEndianReader(bytes.GetBytes(), 8).ReadUInt32();

		// A model of MaxGltfNodes nodes outgrows ParseJSON's default bound, so the bound is the source limit's
		const std::span<const std::byte> payload = read.GetValue();
		const Result<JSON> parsed =
			ParseJSON(std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()),
				JSONParseOptions{ .SourceName = "Cooked Model payload", .MaxBytes = MaxSourceFileSize });
		if (!parsed.IsOk())
			return parsed.GetError();
		const JSON& root = parsed.GetValue();
		if (!root.is_object())
			return MakeReadError(Type, fmt::format("the payload must be a JSON object, not {}", root.type_name()));

		// The envelope first, so that a document of another type or version is not read on
		const auto type = root.find("Type");
		if (type == root.end() || !type->is_string() || type->get_ref<const JSON::string_t&>() != "Model")
			return MakeReadError(Type, "the document's Type must be \"Model\"", "/Type");
		const auto version = root.find("FormatVersion");
		if (version == root.end() || !version->is_number_unsigned() || version->get<uint64_t>() != headerVersion)
		{
			return MakeReadError(Type,
				fmt::format("the document's FormatVersion must be {}, the header's", headerVersion), "/FormatVersion");
		}

		ModelDocument document;
		const Result<void> documentRead =
			FromJSON(GetTypeInfo<ModelDocument>(), root, &document, JSONReadOptions{ .Code = ErrorCode::ParseError });
		if (!documentRead.IsOk())
			return AddProductType(Type, documentRead.GetError());

		ModelData model;
		model.Name = std::move(document.Name);
		model.Nodes.reserve(document.Nodes.size());
		for (size_t index = 0; index < document.Nodes.size(); ++index)
		{
			ModelNodeDocument& node = document.Nodes[index];
			const std::string nodePointer = AppendJSONPointer("/Nodes", index);
			if (node.Parent.has_value() && *node.Parent >= index)
			{
				return MakeReadError(Type,
					fmt::format("node {}'s Parent is {}, not the index of an earlier node", index, *node.Parent),
					AppendJSONPointer(nodePointer, "Parent"));
			}
			Result<std::optional<ModelLight>> light = ReadModelLight(node.Light, nodePointer);
			if (!light.IsOk())
				return light.GetError();
			Result<std::optional<ModelCamera>> camera = ReadModelCamera(node.Camera, nodePointer);
			if (!camera.IsOk())
				return camera.GetError();
			model.Nodes.push_back(ModelNode{ .Name = std::move(node.Name),
				.Parent = node.Parent,
				.Translation = node.Translation,
				.Rotation = node.Rotation,
				.Scale = node.Scale,
				.Mesh = node.Mesh,
				.Materials = std::move(node.Materials),
				.Light = std::move(light).GetValue(),
				.Camera = std::move(camera).GetValue() });
		}
		return model;
	}

	Result<CookedClipInfo> ReadCookedClipInfo(const Buffer& bytes)
	{
		constexpr AssetType Type = AssetType::AudioClip;
		const Result<std::span<const std::byte>> read = ReadCookedPayload(bytes.GetBytes(), Type);
		if (!read.IsOk())
			return read.GetError();
		const std::span<const std::byte> payload = read.GetValue();
		if (payload.size() != ClipPayloadSize)
		{
			return MakeReadError(Type, fmt::format("the payload is {} bytes, not {}", payload.size(), ClipPayloadSize));
		}

		Utils::LittleEndianReader reader(payload);
		CookedClipInfo info;
		info.LengthFrames = reader.ReadUInt64();
		info.SourceFrames = reader.ReadUInt64();
		info.SourceRate = reader.ReadUInt32();
		info.Channels = reader.ReadUInt32();
		if (info.LengthFrames == 0 || info.SourceFrames == 0 || info.SourceRate == 0 || info.Channels == 0)
		{
			return MakeReadError(Type,
				fmt::format("LengthFrames {}, SourceFrames {}, SourceRate {} and Channels {} must all be non-zero",
					info.LengthFrames, info.SourceFrames, info.SourceRate, info.Channels));
		}

		const std::optional<uint64_t> lengthAt48kHz = GetLengthAt48kHz(info.SourceFrames, info.SourceRate);
		if (!lengthAt48kHz.has_value())
		{
			return MakeReadError(Type,
				fmt::format(
					"{} frames at {} Hz last more than 2^64 - 1 frames at 48 kHz", info.SourceFrames, info.SourceRate));
		}
		if (info.LengthFrames != *lengthAt48kHz)
		{
			return MakeReadError(Type,
				fmt::format("LengthFrames is {}, not ceil(SourceFrames × 48000 / SourceRate) = {}", info.LengthFrames,
					*lengthAt48kHz));
		}
		return info;
	}

}
