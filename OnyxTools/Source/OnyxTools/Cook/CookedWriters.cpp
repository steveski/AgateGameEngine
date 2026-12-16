#include "oxpch.h"

#include "OnyxTools/Cook/CookedWriters.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// The cooked-format writers (Design/Assets.md §4). Each applies the rules of its reader in CookedFormats.cpp, in the
// reader's order, before it allocates anything; then it sizes the file exactly, writes the payload field by field and
// writes the header last, over the payload's CRC-32.
namespace Onyx {

	// Onyx runs on little-endian hosts only (Assets.md §13). The fields below are spelled out byte by byte, but the
	// texel buffers, which hold little-endian values, are copied verbatim.
	static_assert(std::endian::native == std::endian::little, "Cooked files are written on little-endian hosts only");

	namespace {

		// The payload layouts (§4), as CookedFormats.cpp reads them
		constexpr uint64_t MeshHeaderSize = 56;  // The four counts, BoundsMin, BoundsMax, SphereCenter and SphereRadius
		constexpr uint64_t SubmeshSize = 16;     // IndexOffset, IndexCount, MaterialIndex, Reserved
		constexpr uint64_t VertexSize = 12 + 52; // A position and its attributes
		constexpr uint64_t IndexSize = 4;
		constexpr uint64_t TextureHeaderSize = 16;     // Width, Height, Format, MipCount
		constexpr uint64_t EnvironmentHeaderSize = 16; // Width, Height, Format, Reserved
		constexpr uint64_t EnvironmentTexelSize = 8;   // RGBA16_SFLOAT
		constexpr uint64_t ClipPayloadSize = 24;       // LengthFrames, SourceFrames, SourceRate, Channels
		constexpr uint64_t ClipFrameRate = 48000;      // Hz: LengthFrames counts frames at this rate (Arch D59)

		static_assert(VertexSize == sizeof(glm::vec3) + sizeof(MeshVertexAttributes));

		// The names of the TextureFormat values, for messages
		constexpr std::array<std::string_view, 3> TextureFormatNames = { "RGBA8UNORM", "RGBA8SRGB", "RGBA16UNORM" };

		// Writes little-endian fields one after another into bytes, which the caller sized for exactly what it writes
		class LittleEndianWriter
		{
		public:
			explicit LittleEndianWriter(std::span<std::byte> bytes)
				: m_Bytes(bytes)
			{}

			void WriteUInt16(uint16_t value) { WriteInteger(value, 2); }
			void WriteUInt32(uint32_t value) { WriteInteger(value, 4); }
			void WriteUInt64(uint64_t value) { WriteInteger(value, 8); }
			void WriteFloat(float value) { WriteUInt32(std::bit_cast<uint32_t>(value)); }

			template<glm::length_t Length>
			void WriteVector(const glm::vec<Length, float, glm::defaultp>& vector)
			{
				for (glm::length_t component = 0; component < Length; ++component)
					WriteFloat(vector[component]);
			}

			void WriteBytes(std::span<const std::byte> bytes)
			{
				OX_CORE_ASSERT(bytes.size() <= m_Bytes.size() - m_Offset,
					"A cooked writer writes {} bytes at offset {} of its {}-byte span", bytes.size(), m_Offset,
					m_Bytes.size());
				std::ranges::copy(bytes, m_Bytes.subspan(m_Offset).begin());
				m_Offset += bytes.size();
			}

			// Whether every byte of the span has been written
			bool IsFull() const { return m_Offset == m_Bytes.size(); }
		private:
			void WriteInteger(uint64_t value, size_t size)
			{
				OX_CORE_ASSERT(size <= m_Bytes.size() - m_Offset,
					"A cooked writer writes {} bytes at offset {} of its {}-byte span", size, m_Offset, m_Bytes.size());
				for (size_t index = 0; index < size; ++index)
					m_Bytes[m_Offset + index] = static_cast<std::byte>((value >> (8u * index)) & 0xFFu);
				m_Offset += size;
			}
		private:
			std::span<std::byte> m_Bytes;
			size_t m_Offset = 0;
		};

		// A writer refusal (§4): InvalidArgument naming the product type and the rule of its reader that the data
		// breaks
		Error MakeWriteError(AssetType productType, std::string_view rule, std::string pointer = {})
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("Cannot write the cooked {}: {}", GetAssetTypeName(productType), rule),
				.Pointer = std::move(pointer) };
		}

		// IEEE 754 bits whose exponent is all ones are an infinity or a NaN; the readers test the same bits
		bool IsFinite(float value)
		{
			return (std::bit_cast<uint32_t>(value) & 0x7F800000u) != 0x7F800000u;
		}

		template<glm::length_t Length>
		bool IsFinite(const glm::vec<Length, float, glm::defaultp>& vector)
		{
			for (glm::length_t component = 0; component < Length; ++component)
			{
				if (!IsFinite(vector[component]))
					return false;
			}
			return true;
		}

		// A texture or environment side: 1-MaxTextureDimension texels
		Result<void> CheckTextureSide(AssetType productType, std::string_view name, uint32_t side)
		{
			if (side >= 1 && side <= MaxTextureDimension)
				return {};
			return MakeWriteError(productType, fmt::format("{} is {}, not in 1-{}", name, side, MaxTextureDimension));
		}

		// ceil(frames × 48000 / rate) in 64 bits, as CookedFormats.cpp computes it: frames = q × rate + r gives
		// q × 48000 + ceil(r × 48000 / rate), where r × 48000 stays below 2^48; nullopt when the length exceeds
		// UINT64_MAX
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

		// The payload of a cooked file: the bytes after the header
		std::span<std::byte> GetPayload(Buffer& file)
		{
			return file.GetBytes().subspan(CookedHeaderSize);
		}

		// Writes the header (§4) of file, whose payload writer has filled, and returns the file
		Buffer FinishCookedFile(Buffer file, AssetType productType, const LittleEndianWriter& writer)
		{
			OX_CORE_ASSERT(writer.IsFull(), "The cooked {} writer left bytes of its payload unwritten",
				GetAssetTypeName(productType));
			const std::optional<uint32_t> version = GetCookedFormatVersion(productType);
			OX_CORE_ASSERT(version.has_value() && productType != AssetType::Material,
				"The cooked header is written for Texture, Environment, Model, Mesh and AudioClip, not {}",
				GetAssetTypeName(productType));

			const std::span<const std::byte> payload = GetPayload(file);
			CRC32 crc;
			crc.Update(payload);
			LittleEndianWriter header(file.GetBytes().first(CookedHeaderSize));
			header.WriteBytes(CookedMagic);
			header.WriteUInt32(static_cast<uint32_t>(productType));
			header.WriteUInt32(version.value_or(0));
			header.WriteUInt32(0); // Reserved
			header.WriteUInt64(payload.size());
			header.WriteUInt32(crc.GetValue());
			header.WriteUInt32(0); // Reserved
			OX_CORE_ASSERT(header.IsFull(), "The cooked header is {} bytes", CookedHeaderSize);
			return file;
		}

		// An enumerator's name; nullopt for a value that has none, which no reader accepts
		template<typename T>
		std::optional<std::string> GetEnumeratorName(T value)
		{
			const std::span<const std::string_view> names = GetEnumNames<T>();
			const auto index = static_cast<size_t>(value);
			if (index >= names.size())
				return std::nullopt;
			return std::string(names[index]);
		}

		// The JSON array of a vector, each number as the reflected writer writes a float
		template<glm::length_t Length>
		JSON ToJSONArray(const glm::vec<Length, float, glm::defaultp>& vector)
		{
			JSON array = JSON::array();
			for (glm::length_t component = 0; component < Length; ++component)
				array.push_back(static_cast<double>(vector[component]));
			return array;
		}

		// A named number of a model node (§4)
		struct NamedNumber
		{
			std::string_view Name = {};
			float Value = 0.0f;
		};

		// Adds numbers to object, the JSON of what subject ("node 3's light") names at pointer, after the reader's
		// rule that every number is finite
		Result<void> AddNumbers(
			JSON& object, std::span<const NamedNumber> numbers, std::string_view subject, const std::string& pointer)
		{
			for (const NamedNumber& number : numbers)
			{
				if (!IsFinite(number.Value))
				{
					return MakeWriteError(AssetType::Model, fmt::format("{} {} is not finite", subject, number.Name),
						AppendJSONPointer(pointer, number.Name));
				}
				object[std::string(number.Name)] = static_cast<double>(number.Value);
			}
			return {};
		}

		// The ModelLight object of node index's light
		Result<JSON> ToJSONObject(const ModelLight& light, size_t index, const std::string& pointer)
		{
			constexpr AssetType Type = AssetType::Model;
			const std::string subject = fmt::format("node {}'s light", index);
			const std::optional<std::string> typeName = GetEnumeratorName(light.Type);
			if (!typeName.has_value())
			{
				return MakeWriteError(Type,
					fmt::format("{} has the ModelLightType value {}, which has no name", subject,
						static_cast<uint32_t>(light.Type)),
					AppendJSONPointer(pointer, "Type"));
			}
			if (!IsFinite(light.Color))
			{
				return MakeWriteError(
					Type, fmt::format("{} Color is not finite", subject), AppendJSONPointer(pointer, "Color"));
			}

			JSON object = JSON::object();
			object["Type"] = *typeName;
			object["Color"] = ToJSONArray(light.Color);
			const std::array<NamedNumber, 4> numbers = { NamedNumber{ "Intensity", light.Intensity },
				NamedNumber{ "Range", light.Range }, NamedNumber{ "InnerConeAngle", light.InnerConeAngle },
				NamedNumber{ "OuterConeAngle", light.OuterConeAngle } };
			OX_TRY(AddNumbers(object, numbers, subject, pointer));
			return object;
		}

		// The ModelCamera object of node index's camera
		Result<JSON> ToJSONObject(const ModelCamera& camera, size_t index, const std::string& pointer)
		{
			const std::string subject = fmt::format("node {}'s camera", index);
			const std::optional<std::string> projectionName = GetEnumeratorName(camera.Projection);
			if (!projectionName.has_value())
			{
				return MakeWriteError(AssetType::Model,
					fmt::format("{} has the CameraProjection value {}, which has no name", subject,
						static_cast<uint32_t>(camera.Projection)),
					AppendJSONPointer(pointer, "Projection"));
			}

			JSON object = JSON::object();
			object["Projection"] = *projectionName;
			const std::array<NamedNumber, 4> numbers = { NamedNumber{
															 "VerticalFieldOfView", camera.VerticalFieldOfView },
				NamedNumber{ "OrthographicSize", camera.OrthographicSize }, NamedNumber{ "NearClip", camera.NearClip },
				NamedNumber{ "FarClip", camera.FarClip } };
			OX_TRY(AddNumbers(object, numbers, subject, pointer));
			return object;
		}

		// The ModelNode object of node index of a model (§4), after the reader's rules for it
		Result<JSON> ToJSONObject(const ModelNode& node, size_t index)
		{
			constexpr AssetType Type = AssetType::Model;
			const std::string pointer = AppendJSONPointer("/Nodes", index);
			if (node.Parent.has_value() && *node.Parent >= index)
			{
				return MakeWriteError(Type,
					fmt::format("node {}'s Parent is {}, not the index of an earlier node", index, *node.Parent),
					AppendJSONPointer(pointer, "Parent"));
			}
			const std::array<std::pair<std::string_view, const glm::vec3*>, 3> transform = { std::pair{ "Translation",
																								 &node.Translation },
				std::pair{ "Rotation", &node.Rotation }, std::pair{ "Scale", &node.Scale } };
			for (const auto& [name, value] : transform)
			{
				if (!IsFinite(*value))
				{
					return MakeWriteError(
						Type, fmt::format("node {}'s {} is not finite", index, name), AppendJSONPointer(pointer, name));
				}
			}

			JSON materials = JSON::array();
			for (size_t material = 0; material < node.Materials.size(); ++material)
			{
				// The reader takes a handle or a path per element, never null
				if (!node.Materials[material].IsValid())
				{
					return MakeWriteError(Type,
						fmt::format("node {}'s material {} is the null handle; Materials lists Material sub-assets",
							index, material),
						AppendJSONPointer(AppendJSONPointer(pointer, "Materials"), material));
				}
				materials.push_back(node.Materials[material].ToString());
			}

			JSON object = JSON::object();
			object["Name"] = node.Name;
			object["Parent"] = node.Parent.has_value() ? JSON(*node.Parent) : JSON(nullptr);
			object["Translation"] = ToJSONArray(node.Translation);
			object["Rotation"] = ToJSONArray(node.Rotation);
			object["Scale"] = ToJSONArray(node.Scale);
			object["Mesh"] = node.Mesh.IsValid() ? JSON(node.Mesh.ToString()) : JSON(nullptr);
			object["Materials"] = std::move(materials);
			object["Light"] = nullptr;
			if (node.Light.has_value())
			{
				Result<JSON> light = ToJSONObject(*node.Light, index, AppendJSONPointer(pointer, "Light"));
				if (!light.IsOk())
					return light.GetError();
				object["Light"] = std::move(light).GetValue();
			}
			object["Camera"] = nullptr;
			if (node.Camera.has_value())
			{
				Result<JSON> camera = ToJSONObject(*node.Camera, index, AppendJSONPointer(pointer, "Camera"));
				if (!camera.IsOk())
					return camera.GetError();
				object["Camera"] = std::move(camera).GetValue();
			}
			return object;
		}

		// The value of one of a material's enum fields at pointer, checked against the names that the reader accepts
		template<typename T>
		Result<void> CheckMaterialEnum(T value, std::string_view typeName, std::string pointer)
		{
			if (GetEnumeratorName(value).has_value())
				return {};
			return MakeWriteError(AssetType::Material,
				fmt::format(
					"{} is the {} value {}, which has no name", pointer, typeName, static_cast<uint32_t>(value)),
				std::move(pointer));
		}

	}

	Result<Buffer> WriteCookedMesh(const MeshData& mesh)
	{
		constexpr AssetType Type = AssetType::Mesh;
		if (mesh.Positions.size() != mesh.Attributes.size())
		{
			return MakeWriteError(Type,
				fmt::format("Positions holds {} vertices and Attributes {}; the streams hold one element per vertex",
					mesh.Positions.size(), mesh.Attributes.size()));
		}
		if (mesh.Positions.size() > MaxMeshVertices)
		{
			return MakeWriteError(Type,
				fmt::format(
					"the vertex count {} exceeds MaxMeshVertices ({})", mesh.Positions.size(), MaxMeshVertices));
		}
		if (mesh.Indices.size() > MaxMeshIndices)
		{
			return MakeWriteError(Type,
				fmt::format("the index count {} exceeds MaxMeshIndices ({})", mesh.Indices.size(), MaxMeshIndices));
		}
		if (mesh.Submeshes.size() > std::numeric_limits<uint32_t>::max())
		{
			return MakeWriteError(
				Type, fmt::format("the submesh count {} does not fit the u32 SubmeshCount", mesh.Submeshes.size()));
		}
		const auto vertexCount = static_cast<uint32_t>(mesh.Positions.size());
		const auto indexCount = static_cast<uint32_t>(mesh.Indices.size());
		const auto submeshCount = static_cast<uint32_t>(mesh.Submeshes.size());
		if (indexCount % 3 != 0)
			return MakeWriteError(Type, fmt::format("the index count {} is not a multiple of 3", indexCount));

		const std::array<std::pair<std::string_view, const glm::vec3*>, 3> bounds = { std::pair{ "BoundsMin",
																						  &mesh.BoundsMin },
			std::pair{ "BoundsMax", &mesh.BoundsMax }, std::pair{ "SphereCenter", &mesh.SphereCenter } };
		for (const auto& [name, value] : bounds)
		{
			if (!IsFinite(*value))
				return MakeWriteError(Type, fmt::format("{} is not finite", name));
		}
		if (!IsFinite(mesh.SphereRadius))
			return MakeWriteError(Type, "SphereRadius is not finite");
		if (mesh.SphereRadius < 0.0f)
			return MakeWriteError(Type, fmt::format("SphereRadius {} is negative", mesh.SphereRadius));

		for (size_t submesh = 0; submesh < mesh.Submeshes.size(); ++submesh)
		{
			const uint32_t indexOffset = mesh.Submeshes[submesh].IndexOffset;
			const uint32_t submeshIndexCount = mesh.Submeshes[submesh].IndexCount;
			if (indexOffset % 3 != 0 || submeshIndexCount % 3 != 0)
			{
				return MakeWriteError(Type,
					fmt::format("submesh {} has IndexOffset {} and IndexCount {}; both must be multiples of 3", submesh,
						indexOffset, submeshIndexCount));
			}
			if (uint64_t{ indexOffset } + submeshIndexCount > indexCount)
			{
				return MakeWriteError(Type,
					fmt::format("submesh {} draws indices {} to {}, beyond the index count {}", submesh, indexOffset,
						uint64_t{ indexOffset } + submeshIndexCount, indexCount));
			}
		}

		for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
		{
			if (!IsFinite(mesh.Positions[vertex]))
				return MakeWriteError(Type, fmt::format("the position of vertex {} is not finite", vertex));
		}
		for (size_t vertex = 0; vertex < mesh.Attributes.size(); ++vertex)
		{
			const MeshVertexAttributes& attributes = mesh.Attributes[vertex];
			if (!IsFinite(attributes.Normal) || !IsFinite(attributes.Tangent) || !IsFinite(attributes.TexCoord0)
				|| !IsFinite(attributes.TexCoord1))
			{
				return MakeWriteError(Type, fmt::format("an attribute of vertex {} is not finite", vertex));
			}
		}
		for (size_t index = 0; index < mesh.Indices.size(); ++index)
		{
			if (mesh.Indices[index] >= vertexCount)
			{
				return MakeWriteError(Type,
					fmt::format(
						"index {} is {}, not below the vertex count {}", index, mesh.Indices[index], vertexCount));
			}
		}

		// 56 + 16S + 64V + 4I: at most 2^36 + 2^30 + 2^30 bytes past the header
		const uint64_t payloadSize =
			MeshHeaderSize + SubmeshSize * submeshCount + VertexSize * vertexCount + IndexSize * indexCount;
		Buffer file(static_cast<size_t>(CookedHeaderSize + payloadSize));
		LittleEndianWriter writer(GetPayload(file));
		writer.WriteUInt32(vertexCount);
		writer.WriteUInt32(indexCount);
		writer.WriteUInt32(submeshCount);
		writer.WriteUInt32(0); // Reserved
		writer.WriteVector(mesh.BoundsMin);
		writer.WriteVector(mesh.BoundsMax);
		writer.WriteVector(mesh.SphereCenter);
		writer.WriteFloat(mesh.SphereRadius);
		for (const Submesh& submesh : mesh.Submeshes)
		{
			writer.WriteUInt32(submesh.IndexOffset);
			writer.WriteUInt32(submesh.IndexCount);
			writer.WriteUInt32(submesh.MaterialIndex);
			writer.WriteUInt32(0); // Reserved
		}
		for (const glm::vec3& position : mesh.Positions)
			writer.WriteVector(position);
		for (const MeshVertexAttributes& attributes : mesh.Attributes)
		{
			writer.WriteVector(attributes.Normal);
			writer.WriteVector(attributes.Tangent);
			writer.WriteVector(attributes.TexCoord0);
			writer.WriteVector(attributes.TexCoord1);
			for (glm::length_t component = 0; component < 4; ++component)
				writer.WriteUInt16(attributes.Color[component]);
		}
		for (const uint32_t index : mesh.Indices)
			writer.WriteUInt32(index);
		return FinishCookedFile(std::move(file), Type, writer);
	}

	Result<Buffer> WriteCookedTexture(const TextureData& texture)
	{
		constexpr AssetType Type = AssetType::Texture;
		OX_TRY(CheckTextureSide(Type, "Width", texture.Width));
		OX_TRY(CheckTextureSide(Type, "Height", texture.Height));
		// Checked before GetMipLevelSize, which asserts a known format
		const auto format = static_cast<uint32_t>(texture.Format);
		if (format >= TextureFormatNames.size())
		{
			return MakeWriteError(Type,
				fmt::format("Format {} is no TextureFormat (0 {}, 1 {}, 2 {})", format, TextureFormatNames[0],
					TextureFormatNames[1], TextureFormatNames[2]));
		}
		const uint32_t fullMipCount = GetFullMipCount(texture.Width, texture.Height);
		if (texture.MipCount < 1 || texture.MipCount > fullMipCount)
		{
			return MakeWriteError(Type,
				fmt::format("MipCount {} is not in 1-{}, the full chain of a {} × {} texture", texture.MipCount,
					fullMipCount, texture.Width, texture.Height));
		}

		uint64_t pixelSize = 0;
		for (uint32_t mip = 0; mip < texture.MipCount; ++mip)
			pixelSize += GetMipLevelSize(texture.Width, texture.Height, texture.Format, mip);
		if (texture.Pixels.GetSize() != pixelSize)
		{
			return MakeWriteError(Type,
				fmt::format("Pixels holds {} bytes, not the {} that {} mips of a {} × {} {} texture take",
					texture.Pixels.GetSize(), pixelSize, texture.MipCount, texture.Width, texture.Height,
					TextureFormatNames[format]));
		}

		Buffer file(static_cast<size_t>(CookedHeaderSize + TextureHeaderSize + pixelSize));
		LittleEndianWriter writer(GetPayload(file));
		writer.WriteUInt32(texture.Width);
		writer.WriteUInt32(texture.Height);
		writer.WriteUInt32(format);
		writer.WriteUInt32(texture.MipCount);
		writer.WriteBytes(texture.Pixels.GetBytes());
		return FinishCookedFile(std::move(file), Type, writer);
	}

	Result<Buffer> WriteCookedEnvironment(const EnvironmentData& environment)
	{
		constexpr AssetType Type = AssetType::Environment;
		OX_TRY(CheckTextureSide(Type, "Width", environment.Width));
		OX_TRY(CheckTextureSide(Type, "Height", environment.Height));
		const uint64_t pixelSize = uint64_t{ environment.Width } * environment.Height * EnvironmentTexelSize;
		if (environment.Pixels.GetSize() != pixelSize)
		{
			return MakeWriteError(Type,
				fmt::format("Pixels holds {} bytes, not the {} that {} × {} RGBA16_SFLOAT texels take",
					environment.Pixels.GetSize(), pixelSize, environment.Width, environment.Height));
		}

		// A half's exponent is bits 10-14, which its little-endian high byte holds as 0x7C
		const std::span<const std::byte> pixels = environment.Pixels.GetBytes();
		for (size_t offset = 0; offset < pixels.size(); offset += 2)
		{
			if ((std::to_integer<uint32_t>(pixels[offset + 1]) & 0x7Cu) == 0x7Cu)
			{
				const size_t channel = offset / 2;
				return MakeWriteError(Type,
					fmt::format(
						"channel {} of texel {} is not finite (a half with exponent 31)", channel % 4, channel / 4));
			}
		}

		Buffer file(static_cast<size_t>(CookedHeaderSize + EnvironmentHeaderSize + pixelSize));
		LittleEndianWriter writer(GetPayload(file));
		writer.WriteUInt32(environment.Width);
		writer.WriteUInt32(environment.Height);
		writer.WriteUInt32(EnvironmentFormatRGBA16Float);
		writer.WriteUInt32(0); // Reserved
		writer.WriteBytes(pixels);
		return FinishCookedFile(std::move(file), Type, writer);
	}

	Result<Buffer> WriteCookedModel(const ModelData& model)
	{
		constexpr AssetType Type = AssetType::Model;
		if (model.Nodes.size() > MaxGltfNodes)
		{
			return MakeWriteError(Type,
				fmt::format("the model has {} nodes, more than MaxGltfNodes ({})", model.Nodes.size(), MaxGltfNodes),
				"/Nodes");
		}

		JSON nodes = JSON::array();
		for (size_t index = 0; index < model.Nodes.size(); ++index)
		{
			Result<JSON> node = ToJSONObject(model.Nodes[index], index);
			if (!node.IsOk())
				return node.GetError();
			nodes.push_back(std::move(node).GetValue());
		}
		JSON document = JSON::object();
		document["FormatVersion"] = CookedFormatVersion::Model;
		document["Name"] = model.Name;
		document["Nodes"] = std::move(nodes);
		document["Type"] = "Model";

		// WriteJSON refuses a name that is not well-formed UTF-8, with the name's JSON Pointer
		const Result<std::string> text = WriteJSON(document);
		if (!text.IsOk())
			return text.GetError();
		// The reader parses at most MaxSourceFileSize bytes
		const std::string& payload = text.GetValue();
		if (payload.size() > MaxSourceFileSize)
		{
			return MakeWriteError(Type,
				fmt::format("the document is {} bytes, more than the {} that the reader parses (MaxSourceFileSize)",
					payload.size(), MaxSourceFileSize));
		}

		Buffer file(CookedHeaderSize + payload.size());
		LittleEndianWriter writer(GetPayload(file));
		writer.WriteBytes(std::as_bytes(std::span(payload)));
		return FinishCookedFile(std::move(file), Type, writer);
	}

	Result<Buffer> WriteCookedMaterial(const MaterialAsset& material)
	{
		// The reflected writer asserts a named enumerator, so the enums are checked first
		OX_TRY(CheckMaterialEnum(material.ShadingModel, "ShadingModel", "/ShadingModel"));
		OX_TRY(CheckMaterialEnum(material.AlphaMode, "AlphaMode", "/AlphaMode"));
		const std::array<std::pair<std::string_view, const TextureSlot*>, 5> slots = { std::pair{ "BaseColorTexture",
																						   &material.BaseColorTexture },
			std::pair{ "EmissiveTexture", &material.EmissiveTexture },
			std::pair{ "MetallicRoughnessTexture", &material.MetallicRoughnessTexture },
			std::pair{ "OcclusionTexture", &material.OcclusionTexture },
			std::pair{ "NormalTexture", &material.NormalTexture } };
		for (const auto& [name, slot] : slots)
		{
			const std::string pointer = AppendJSONPointer("", name);
			OX_TRY(CheckMaterialEnum(slot->WrapU, "TextureWrap", AppendJSONPointer(pointer, "WrapU")));
			OX_TRY(CheckMaterialEnum(slot->WrapV, "TextureWrap", AppendJSONPointer(pointer, "WrapV")));
			OX_TRY(CheckMaterialEnum(slot->Filter, "TextureFilter", AppendJSONPointer(pointer, "Filter")));
		}

		// WriteJSON refuses a value that is not finite, with its JSON Pointer
		const Result<std::string> text = WriteJSON(SerializeMaterial(material));
		if (!text.IsOk())
			return text.GetError();

		// The material's reader then applies every other rule (ranges, the texture coordinate set) to the very text
		// that is written, so the cooked file reads back; its ParseError becomes InvalidArgument at the same pointer.
		// SerializeMaterial writes the document's Type and FormatVersion, so only field rules can fail here.
		const Result<JSON> document =
			ParseJSON(text.GetValue(), JSONParseOptions{ .SourceName = "Cannot write the cooked Material" });
		if (!document.IsOk())
			return document.GetError();
		const Result<MaterialAsset> read =
			DeserializeMaterial(document.GetValue(), "Cannot write the cooked Material", nullptr);
		if (!read.IsOk())
		{
			Error error = read.GetError();
			error.Code = ErrorCode::InvalidArgument;
			return error;
		}
		return Buffer::Copy(std::string_view(text.GetValue()));
	}

	Result<Buffer> WriteCookedClipInfo(const CookedClipInfo& clipInfo)
	{
		constexpr AssetType Type = AssetType::AudioClip;
		if (clipInfo.LengthFrames == 0 || clipInfo.SourceFrames == 0 || clipInfo.SourceRate == 0
			|| clipInfo.Channels == 0)
		{
			return MakeWriteError(Type,
				fmt::format("LengthFrames {}, SourceFrames {}, SourceRate {} and Channels {} must all be non-zero",
					clipInfo.LengthFrames, clipInfo.SourceFrames, clipInfo.SourceRate, clipInfo.Channels));
		}
		const std::optional<uint64_t> lengthAt48kHz = GetLengthAt48kHz(clipInfo.SourceFrames, clipInfo.SourceRate);
		if (!lengthAt48kHz.has_value())
		{
			return MakeWriteError(Type,
				fmt::format("{} frames at {} Hz last more than 2^64 - 1 frames at 48 kHz", clipInfo.SourceFrames,
					clipInfo.SourceRate));
		}
		if (clipInfo.LengthFrames != *lengthAt48kHz)
		{
			return MakeWriteError(Type,
				fmt::format("LengthFrames is {}, not ceil(SourceFrames × 48000 / SourceRate) = {}",
					clipInfo.LengthFrames, *lengthAt48kHz));
		}

		Buffer file(CookedHeaderSize + ClipPayloadSize);
		LittleEndianWriter writer(GetPayload(file));
		writer.WriteUInt64(clipInfo.LengthFrames);
		writer.WriteUInt64(clipInfo.SourceFrames);
		writer.WriteUInt32(clipInfo.SourceRate);
		writer.WriteUInt32(clipInfo.Channels);
		return FinishCookedFile(std::move(file), Type, writer);
	}

}
