#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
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
#include <vector>

namespace Onyx {

	namespace {

		// Little-endian field writer for cooked payloads (Design/Assets.md §4)
		class ByteWriter
		{
		public:
			void WriteUInt16(uint16_t value) { Write(value, 2); }
			void WriteUInt32(uint32_t value) { Write(value, 4); }
			void WriteUInt64(uint64_t value) { Write(value, 8); }
			void WriteFloat(float value) { WriteUInt32(std::bit_cast<uint32_t>(value)); }
			void WriteBytes(std::span<const std::byte> bytes)
			{
				m_Bytes.insert(m_Bytes.end(), bytes.begin(), bytes.end());
			}

			const std::vector<std::byte>& GetBytes() const { return m_Bytes; }
		private:
			void Write(uint64_t value, uint32_t size)
			{
				for (uint32_t index = 0; index < size; ++index)
					m_Bytes.push_back(static_cast<std::byte>((value >> (8 * index)) & 0xffu));
			}
		private:
			std::vector<std::byte> m_Bytes;
		};

		// A cooked file: the 32-byte common header with the payload's size and CRC, then the payload
		std::vector<std::byte> MakeCookedFile(AssetType type, uint32_t version, std::span<const std::byte> payload)
		{
			CRC32 crc;
			crc.Update(payload);
			ByteWriter file;
			file.WriteBytes(CookedMagic);
			file.WriteUInt32(static_cast<uint32_t>(type));
			file.WriteUInt32(version);
			file.WriteUInt32(0);
			file.WriteUInt64(payload.size());
			file.WriteUInt32(crc.GetValue());
			file.WriteUInt32(0);
			file.WriteBytes(payload);
			REQUIRE(file.GetBytes().size() == CookedHeaderSize + payload.size());
			return file.GetBytes();
		}

		// The .oxclip of 44,100 stereo frames at 44.1 kHz: one second, 48,000 frames at 48 kHz
		std::vector<std::byte> MakeClipPayload()
		{
			ByteWriter payload;
			payload.WriteUInt64(48000);
			payload.WriteUInt64(44100);
			payload.WriteUInt32(44100);
			payload.WriteUInt32(2);
			return payload.GetBytes();
		}

		// One triangle in the xy plane, with the fields that the robustness cases break
		struct TriangleMesh
		{
			std::array<glm::vec3, 3> Positions = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
				glm::vec3(0.0f, 1.0f, 0.0f) };
			std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			uint32_t SubmeshIndexCount = 3;
		};

		std::vector<std::byte> MakeMeshPayload(const TriangleMesh& mesh)
		{
			ByteWriter payload;
			payload.WriteUInt32(3); // VertexCount
			payload.WriteUInt32(3); // IndexCount
			payload.WriteUInt32(1); // SubmeshCount
			payload.WriteUInt32(0);
			for (const float value : { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.5f, 0.5f, 0.0f, 0.70710677f })
				payload.WriteFloat(value); // BoundsMin, BoundsMax, SphereCenter, SphereRadius
			payload.WriteUInt32(0);
			payload.WriteUInt32(mesh.SubmeshIndexCount);
			payload.WriteUInt32(DefaultMaterialIndex);
			payload.WriteUInt32(0);
			for (const glm::vec3& position : mesh.Positions)
			{
				payload.WriteFloat(position.x);
				payload.WriteFloat(position.y);
				payload.WriteFloat(position.z);
			}
			for (const glm::vec3& position : mesh.Positions)
			{
				// Normal +Z, tangent +X with w = +1, both UV sets equal to xy, white
				for (const float value :
					{ 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, position.x, position.y, position.x, position.y })
					payload.WriteFloat(value);
				payload.WriteUInt32(0xFFFFFFFFu);
				payload.WriteUInt32(0xFFFFFFFFu);
			}
			for (const uint32_t index : mesh.Indices)
				payload.WriteUInt32(index);
			return payload.GetBytes();
		}

		// A 2 × 2 RGBA8 texture whose header claims mipCount levels, with data for every claimed level
		std::vector<std::byte> MakeTexturePayload(uint32_t mipCount)
		{
			ByteWriter payload;
			payload.WriteUInt32(2);
			payload.WriteUInt32(2);
			payload.WriteUInt32(static_cast<uint32_t>(TextureFormat::RGBA8UNORM));
			payload.WriteUInt32(mipCount);
			for (uint32_t mip = 0; mip < mipCount; ++mip)
			{
				const uint32_t texelCount = mip == 0 ? 4 : 1;
				for (uint32_t texel = 0; texel < texelCount; ++texel)
					payload.WriteUInt32(0xFF8040C0u);
			}
			return payload.GetBytes();
		}

		void CheckParseError(const Result<MeshData>& mesh)
		{
			REQUIRE_FALSE(mesh.IsOk());
			CHECK(mesh.GetError().Code == ErrorCode::ParseError);
		}

		// Checks that result is a ParseError at pointer whose message names productType, as every reader error does
		template<typename T>
		void CheckReadError(const Result<T>& result, AssetType productType, std::string_view pointer = {})
		{
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Code == ErrorCode::ParseError);
			CHECK(result.GetError().Pointer == pointer);
			CHECK(result.GetError().Message.find(GetAssetTypeName(productType)) != std::string::npos);
		}

		// A cooked file of type with its current format version around payload
		Buffer MakeCookedBuffer(AssetType type, std::span<const std::byte> payload)
		{
			const std::optional<uint32_t> version = GetCookedFormatVersion(type);
			REQUIRE(version.has_value());
			return Buffer::Copy(MakeCookedFile(type, version.value_or(0), payload));
		}

		// payload with the u32 at offset replaced by value
		std::vector<std::byte> WithUInt32(std::vector<std::byte> payload, size_t offset, uint32_t value)
		{
			REQUIRE(offset + 4 <= payload.size());
			for (size_t index = 0; index < 4; ++index)
				payload[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xffu);
			return payload;
		}

		std::vector<std::byte> WithFloat(std::vector<std::byte> payload, size_t offset, float value)
		{
			return WithUInt32(std::move(payload), offset, std::bit_cast<uint32_t>(value));
		}

		// A .oxtex payload of the given header fields followed by pixels
		std::vector<std::byte> MakeTextureFieldsPayload(
			uint32_t width, uint32_t height, uint32_t format, uint32_t mipCount, std::span<const std::byte> pixels)
		{
			ByteWriter payload;
			payload.WriteUInt32(width);
			payload.WriteUInt32(height);
			payload.WriteUInt32(format);
			payload.WriteUInt32(mipCount);
			payload.WriteBytes(pixels);
			return payload.GetBytes();
		}

		// size bytes of a pattern without long runs, so a misplaced byte shows
		std::vector<std::byte> MakePatternBytes(size_t size)
		{
			std::vector<std::byte> bytes(size);
			for (size_t index = 0; index < size; ++index)
				bytes[index] = static_cast<std::byte>((index * 7 + 1) & 0xffu);
			return bytes;
		}

		// A .oxenv payload of the given header fields followed by halves (RGBA16_SFLOAT channels)
		std::vector<std::byte> MakeEnvironmentPayload(uint32_t width, uint32_t height, std::span<const uint16_t> halves,
			uint32_t format = EnvironmentFormatRGBA16Float, uint32_t reserved = 0)
		{
			ByteWriter payload;
			payload.WriteUInt32(width);
			payload.WriteUInt32(height);
			payload.WriteUInt32(format);
			payload.WriteUInt32(reserved);
			for (const uint16_t half : halves)
				payload.WriteUInt16(half);
			return payload.GetBytes();
		}

		std::vector<std::byte> MakeClipInfoPayload(
			uint64_t lengthFrames, uint64_t sourceFrames, uint32_t sourceRate, uint32_t channels)
		{
			ByteWriter payload;
			payload.WriteUInt64(lengthFrames);
			payload.WriteUInt64(sourceFrames);
			payload.WriteUInt32(sourceRate);
			payload.WriteUInt32(channels);
			return payload.GetBytes();
		}

		// A ship of three nodes (Design/Assets.md §4): a hull with a mesh and two materials, a spot light under it and
		// an orthographic camera under the light
		JSON MakeModelDocument()
		{
			const Result<JSON> document = ParseJSON(R"({
				"FormatVersion": 1, "Name": "Ship", "Type": "Model", "Nodes": [
					{ "Camera": null, "Light": null, "Materials": ["be8d73ba35f9fef5", "7eae51859a74ba89"],
					  "Mesh": "ae7b8d32da1f0fff", "Name": "Hull", "Parent": null, "Rotation": [0, 0, 0],
					  "Scale": [1, 1, 1], "Translation": [0, 0, 0] },
					{ "Camera": null, "Light": { "Color": [1, 0.9, 0.8], "InnerConeAngle": 10, "Intensity": 800,
					  "OuterConeAngle": 45, "Range": 12, "Type": "Spot" }, "Materials": [], "Mesh": null,
					  "Name": "Lantern", "Parent": 0, "Rotation": [-90, 0, 0], "Scale": [1, 1, 1],
					  "Translation": [0, 2.5, -4] },
					{ "Camera": { "FarClip": 500, "NearClip": 0.25, "OrthographicSize": 12,
					  "Projection": "Orthographic", "VerticalFieldOfView": 50 }, "Light": null, "Materials": [],
					  "Mesh": null, "Name": "Deck Camera", "Parent": 1, "Rotation": [0, 180, 0], "Scale": [2, 2, 2],
					  "Translation": [1.5, 3, 7] } ] })");
			REQUIRE(document.IsOk());
			return document.GetValue();
		}

		// The .oxmodel payload of document: its canonical text, as the writer stores it
		std::vector<std::byte> MakeModelPayload(const JSON& document)
		{
			const Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			std::vector<std::byte> payload;
			for (const char character : text.GetValue())
				payload.push_back(static_cast<std::byte>(character));
			return payload;
		}

		Result<ModelData> ReadModelDocument(const JSON& document)
		{
			return ReadCookedModel(MakeCookedBuffer(AssetType::Model, MakeModelPayload(document)));
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("CookedReader: rejects bad magic, type, version, size and CRC")
		{
			const std::vector<std::byte> payload = MakeClipPayload();
			const std::vector<std::byte> valid =
				MakeCookedFile(AssetType::AudioClip, CookedFormatVersion::AudioClip, payload);
			const Result<CookedClipInfo> info = ReadCookedClipInfo(Buffer::Copy(valid));
			REQUIRE(info.IsOk());
			CHECK(info.GetValue().LengthFrames == 48000);
			CHECK(info.GetValue().SourceFrames == 44100);
			CHECK(info.GetValue().SourceRate == 44100);
			CHECK(info.GetValue().Channels == 2);
			const Result<std::span<const std::byte>> validPayload = ReadCookedPayload(valid, AssetType::AudioClip);
			REQUIRE(validPayload.IsOk());
			CHECK(validPayload.GetValue().size() == payload.size());

			std::vector<std::byte> broken = valid;
			SUBCASE("Magic")
			{
				broken[0] = std::byte{ 'X' };
			}
			SUBCASE("Type")
			{
				broken = MakeCookedFile(AssetType::Texture, CookedFormatVersion::AudioClip, payload);
			}
			SUBCASE("Version")
			{
				broken = MakeCookedFile(AssetType::AudioClip, CookedFormatVersion::AudioClip + 1, payload);
			}
			SUBCASE("Size: one byte appended")
			{
				broken.push_back(std::byte{ 0 });
			}
			SUBCASE("Size: one byte missing")
			{
				broken.pop_back();
			}
			SUBCASE("Size: shorter than the header")
			{
				broken.resize(CookedHeaderSize - 1);
			}
			SUBCASE("CRC")
			{
				broken.back() ^= std::byte{ 0x01 };
			}
			SUBCASE("Reserved fields")
			{
				broken[12] = std::byte{ 1 };
			}
			const Result<CookedClipInfo> brokenInfo = ReadCookedClipInfo(Buffer::Copy(broken));
			REQUIRE_FALSE(brokenInfo.IsOk());
			CHECK(brokenInfo.GetError().Code == ErrorCode::ParseError);
		}

		TEST_CASE("CookedReader: rejects truncation, an index >= VertexCount, an out-of-range submesh, a NaN position "
				  "and an excess MipCount")
		{
			const Result<MeshData> mesh = ReadCookedMesh(
				Buffer::Copy(MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, MakeMeshPayload({}))));
			REQUIRE(mesh.IsOk());
			CHECK(mesh.GetValue().Positions.size() == 3);
			CHECK(mesh.GetValue().Attributes.size() == 3);
			CHECK(mesh.GetValue().Indices == std::vector<uint32_t>{ 0, 1, 2 });
			REQUIRE(mesh.GetValue().Submeshes.size() == 1);
			CHECK(mesh.GetValue().Submeshes[0].MaterialIndex == DefaultMaterialIndex);
			CHECK(mesh.GetValue().Attributes[1].TexCoord0 == glm::vec2(1.0f, 0.0f));
			CHECK(mesh.GetValue().Attributes[2].Color == glm::u16vec4(65535, 65535, 65535, 65535));

			// Each payload below has a correct header, size and CRC, so only the content check can reject it
			std::vector<std::byte> truncated = MakeMeshPayload({});
			truncated.resize(truncated.size() - 4);
			CheckParseError(
				ReadCookedMesh(Buffer::Copy(MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, truncated))));

			TriangleMesh outOfRangeIndex;
			outOfRangeIndex.Indices[2] = 3;
			CheckParseError(ReadCookedMesh(Buffer::Copy(
				MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, MakeMeshPayload(outOfRangeIndex)))));

			TriangleMesh outOfRangeSubmesh;
			outOfRangeSubmesh.SubmeshIndexCount = 6;
			CheckParseError(ReadCookedMesh(Buffer::Copy(
				MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, MakeMeshPayload(outOfRangeSubmesh)))));

			TriangleMesh notANumber;
			notANumber.Positions[1].y = std::numeric_limits<float>::quiet_NaN();
			CheckParseError(ReadCookedMesh(
				Buffer::Copy(MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, MakeMeshPayload(notANumber)))));

			// A 2 × 2 texture has at most 2 mips
			REQUIRE(GetFullMipCount(2, 2) == 2);
			const Result<TextureData> texture = ReadCookedTexture(
				Buffer::Copy(MakeCookedFile(AssetType::Texture, CookedFormatVersion::Texture, MakeTexturePayload(2))));
			REQUIRE(texture.IsOk());
			CHECK(texture.GetValue().MipCount == 2);
			CHECK(texture.GetValue().Pixels.GetSize() == 20);
			const Result<TextureData> excessMips = ReadCookedTexture(
				Buffer::Copy(MakeCookedFile(AssetType::Texture, CookedFormatVersion::Texture, MakeTexturePayload(3))));
			REQUIRE_FALSE(excessMips.IsOk());
			CHECK(excessMips.GetError().Code == ErrorCode::ParseError);
		}

		TEST_CASE("CookedReader: a valid texture, environment, model and clip info read back field by field")
		{
			// A 3 × 2 RGBA16UNORM texture with its full chain: 48 bytes of mip 0, then 8 of the 1 × 1 mip 1
			REQUIRE(GetFullMipCount(3, 2) == 2);
			const std::vector<std::byte> pixels = MakePatternBytes(56);
			const Buffer textureFile = MakeCookedBuffer(AssetType::Texture,
				MakeTextureFieldsPayload(3, 2, static_cast<uint32_t>(TextureFormat::RGBA16UNORM), 2, pixels));
			const Result<TextureData> texture = ReadCookedTexture(textureFile);
			REQUIRE(texture.IsOk());
			CHECK(texture.GetValue().Width == 3);
			CHECK(texture.GetValue().Height == 2);
			CHECK(texture.GetValue().MipCount == 2);
			CHECK(texture.GetValue().Format == TextureFormat::RGBA16UNORM);
			CHECK(std::ranges::equal(texture.GetValue().Pixels.GetBytes(), pixels));

			// The largest side with its whole 15-mip chain, in sRGB
			uint64_t chainSize = 0;
			for (uint32_t mip = 0; mip < MaxTextureMipCount; ++mip)
				chainSize += uint64_t{ std::max(MaxTextureDimension >> mip, 1u) } * 4;
			const std::vector<std::byte> chain = MakePatternBytes(chainSize);
			const Buffer wideFile = MakeCookedBuffer(AssetType::Texture,
				MakeTextureFieldsPayload(MaxTextureDimension, 1, static_cast<uint32_t>(TextureFormat::RGBA8SRGB),
					MaxTextureMipCount, chain));
			const Result<TextureData> wide = ReadCookedTexture(wideFile);
			REQUIRE(wide.IsOk());
			CHECK(wide.GetValue().Width == MaxTextureDimension);
			CHECK(wide.GetValue().Height == 1);
			CHECK(wide.GetValue().MipCount == MaxTextureMipCount);
			CHECK(wide.GetValue().Format == TextureFormat::RGBA8SRGB);
			CHECK(std::ranges::equal(wide.GetValue().Pixels.GetBytes(), chain));

			// A 2 × 1 environment of finite halves: 1, 0.5, -2, the largest finite 65504, 0, the smallest subnormal
			const std::array<uint16_t, 8> halves = { 0x3C00, 0x3800, 0xC000, 0x3C00, 0x7BFF, 0x0000, 0x0001, 0x3C00 };
			const std::vector<std::byte> environmentPayload = MakeEnvironmentPayload(2, 1, halves);
			const Buffer environmentFile = MakeCookedBuffer(AssetType::Environment, environmentPayload);
			const Result<EnvironmentData> environment = ReadCookedEnvironment(environmentFile);
			REQUIRE(environment.IsOk());
			CHECK(environment.GetValue().Width == 2);
			CHECK(environment.GetValue().Height == 1);
			CHECK(std::ranges::equal(
				environment.GetValue().Pixels.GetBytes(), std::span(environmentPayload).subspan(16)));

			// The model: every node field, the light and the camera
			const Result<ModelData> model = ReadModelDocument(MakeModelDocument());
			REQUIRE(model.IsOk());
			CHECK(model.GetValue().Name == "Ship");
			REQUIRE(model.GetValue().Nodes.size() == 3);
			const ModelNode& hull = model.GetValue().Nodes[0];
			CHECK(hull.Name == "Hull");
			CHECK_FALSE(hull.Parent.has_value());
			CHECK(hull.Translation == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(hull.Rotation == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(hull.Scale == glm::vec3(1.0f, 1.0f, 1.0f));
			CHECK(hull.Mesh == AssetHandle(0xae7b8d32da1f0fff));
			CHECK(hull.Materials
				== std::vector<AssetHandle>{ AssetHandle(0xbe8d73ba35f9fef5), AssetHandle(0x7eae51859a74ba89) });
			CHECK_FALSE(hull.Light.has_value());
			CHECK_FALSE(hull.Camera.has_value());

			const ModelNode& lantern = model.GetValue().Nodes[1];
			CHECK(lantern.Name == "Lantern");
			CHECK(lantern.Parent == std::optional<uint32_t>(0));
			CHECK(lantern.Translation == glm::vec3(0.0f, 2.5f, -4.0f));
			CHECK(lantern.Rotation == glm::vec3(-90.0f, 0.0f, 0.0f));
			CHECK(lantern.Scale == glm::vec3(1.0f, 1.0f, 1.0f));
			CHECK(lantern.Mesh == AssetHandle());
			CHECK(lantern.Materials.empty());
			REQUIRE(lantern.Light.has_value());
			const ModelLight light = lantern.Light.value_or(ModelLight{});
			CHECK(light.Type == ModelLightType::Spot);
			CHECK(light.Color == glm::vec3(1.0f, 0.9f, 0.8f));
			CHECK(light.Intensity == 800.0f);
			CHECK(light.Range == 12.0f);
			CHECK(light.InnerConeAngle == 10.0f);
			CHECK(light.OuterConeAngle == 45.0f);
			CHECK_FALSE(lantern.Camera.has_value());

			const ModelNode& deckCamera = model.GetValue().Nodes[2];
			CHECK(deckCamera.Name == "Deck Camera");
			CHECK(deckCamera.Parent == std::optional<uint32_t>(1));
			CHECK(deckCamera.Translation == glm::vec3(1.5f, 3.0f, 7.0f));
			CHECK(deckCamera.Rotation == glm::vec3(0.0f, 180.0f, 0.0f));
			CHECK(deckCamera.Scale == glm::vec3(2.0f, 2.0f, 2.0f));
			CHECK(deckCamera.Mesh == AssetHandle());
			CHECK(deckCamera.Materials.empty());
			CHECK_FALSE(deckCamera.Light.has_value());
			REQUIRE(deckCamera.Camera.has_value());
			const ModelCamera camera = deckCamera.Camera.value_or(ModelCamera{});
			CHECK(camera.Projection == CameraProjection::Orthographic);
			CHECK(camera.VerticalFieldOfView == 50.0f);
			CHECK(camera.OrthographicSize == 12.0f);
			CHECK(camera.NearClip == 0.25f);
			CHECK(camera.FarClip == 500.0f);

			// Every light type by name
			for (const auto& [name, type] : { std::pair{ "Directional", ModelLightType::Directional },
					 std::pair{ "Point", ModelLightType::Point }, std::pair{ "Spot", ModelLightType::Spot } })
			{
				CAPTURE(name);
				JSON document = MakeModelDocument();
				document["Nodes"][1]["Light"]["Type"] = name;
				const Result<ModelData> typed = ReadModelDocument(document);
				REQUIRE(typed.IsOk());
				REQUIRE(typed.GetValue().Nodes[1].Light.has_value());
				CHECK(typed.GetValue().Nodes[1].Light.value_or(ModelLight{}).Type == type);
			}

			// An empty model
			const Result<ModelData> empty = ReadModelDocument(
				JSON{ { "FormatVersion", 1 }, { "Name", "" }, { "Nodes", JSON::array() }, { "Type", "Model" } });
			REQUIRE(empty.IsOk());
			CHECK(empty.GetValue().Name.empty());
			CHECK(empty.GetValue().Nodes.empty());

			// 1,000 mono frames at 22.05 kHz last ceil(1000 × 48000 / 22050) = 2177 frames at 48 kHz
			const Buffer clipFile = MakeCookedBuffer(AssetType::AudioClip, MakeClipInfoPayload(2177, 1000, 22050, 1));
			const Result<CookedClipInfo> clip = ReadCookedClipInfo(clipFile);
			REQUIRE(clip.IsOk());
			CHECK(clip.GetValue().LengthFrames == 2177);
			CHECK(clip.GetValue().SourceFrames == 1000);
			CHECK(clip.GetValue().SourceRate == 22050);
			CHECK(clip.GetValue().Channels == 1);
		}

		TEST_CASE("CookedReader: a non-finite environment texel, a model Parent that is not an earlier node and a "
				  "wrong 48 kHz length are ParseError")
		{
			// A half with exponent 31 is an infinity or a NaN, in any channel of any texel
			for (const uint16_t half :
				{ uint16_t{ 0x7C00 }, uint16_t{ 0xFC00 }, uint16_t{ 0x7E00 }, uint16_t{ 0x7C01 }, uint16_t{ 0xFFFF } })
			{
				for (size_t channel = 0; channel < 8; ++channel)
				{
					CAPTURE(half);
					CAPTURE(channel);
					std::array<uint16_t, 8> halves = { 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00 };
					halves[channel] = half;
					const Buffer file = MakeCookedBuffer(AssetType::Environment, MakeEnvironmentPayload(2, 1, halves));
					CheckReadError(ReadCookedEnvironment(file), AssetType::Environment);
				}
			}

			// A node's Parent is null or the index of an earlier node: never its own, a later one or none at all
			struct ParentCase
			{
				size_t Node = 0;
				JSON Parent = nullptr;
			};
			for (const ParentCase& parentCase : { ParentCase{ 0, JSON(0) }, ParentCase{ 1, JSON(1) },
					 ParentCase{ 1, JSON(2) }, ParentCase{ 2, JSON(3) }, ParentCase{ 2, JSON(-1) },
					 ParentCase{ 2, JSON(4294967296) }, ParentCase{ 2, JSON(0.5) }, ParentCase{ 2, JSON("0") } })
			{
				CAPTURE(parentCase.Node);
				CAPTURE(parentCase.Parent.dump());
				JSON document = MakeModelDocument();
				document["Nodes"][parentCase.Node]["Parent"] = parentCase.Parent;
				CheckReadError(ReadModelDocument(document), AssetType::Model,
					"/Nodes/" + std::to_string(parentCase.Node) + "/Parent");
			}

			// LengthFrames must be exactly ceil(SourceFrames × 48000 / SourceRate)
			for (const uint64_t length : { uint64_t{ 47999 }, uint64_t{ 48001 }, uint64_t{ 1 } })
			{
				CAPTURE(length);
				const Buffer file =
					MakeCookedBuffer(AssetType::AudioClip, MakeClipInfoPayload(length, 44100, 44100, 2));
				CheckReadError(ReadCookedClipInfo(file), AssetType::AudioClip);
			}

			// Near UINT64_MAX the length is computed without overflow: exact where it fits, an error where it does not
			constexpr uint64_t MaxFrames = std::numeric_limits<uint64_t>::max();
			struct LongClip
			{
				uint64_t LengthFrames = 0;
				uint64_t SourceFrames = 0;
				uint32_t SourceRate = 0;
				bool IsValid = false;
			};
			for (const LongClip& longClip : {
					 LongClip{ MaxFrames, MaxFrames, 48000, true },                  // Exactly UINT64_MAX
					 LongClip{ MaxFrames - 1, MaxFrames, 48000, false },             // One frame short
					 LongClip{ 9223372036854775807ull, MaxFrames - 1, 96000, true }, // (2^64 - 2) / 2
					 LongClip{ MaxFrames, MaxFrames, 44100, false },                 // Longer than UINT64_MAX
					 LongClip{ MaxFrames, MaxFrames, 1, false },                     // The quotient overflows
					 LongClip{ MaxFrames, 768614336404565, 2, false },               // The sum overflows
					 LongClip{ 18446744073709536000ull, 768614336404564, 2, true },  // Just below that
				 })
			{
				CAPTURE(longClip.LengthFrames);
				CAPTURE(longClip.SourceFrames);
				CAPTURE(longClip.SourceRate);
				const Buffer file = MakeCookedBuffer(AssetType::AudioClip,
					MakeClipInfoPayload(longClip.LengthFrames, longClip.SourceFrames, longClip.SourceRate, 2));
				const Result<CookedClipInfo> info = ReadCookedClipInfo(file);
				CHECK(info.IsOk() == longClip.IsValid);
				if (!longClip.IsValid)
					CheckReadError(info, AssetType::AudioClip);
			}

			// Every field is non-zero
			for (size_t zeroField = 0; zeroField < 4; ++zeroField)
			{
				CAPTURE(zeroField);
				const Buffer file = MakeCookedBuffer(AssetType::AudioClip,
					MakeClipInfoPayload(zeroField == 0 ? 0 : 48000, zeroField == 1 ? 0 : 44100,
						zeroField == 2 ? 0 : 44100, zeroField == 3 ? 0 : 2));
				CheckReadError(ReadCookedClipInfo(file), AssetType::AudioClip);
			}
		}

		TEST_CASE("CookedReader: a mesh reads back field by field with empty DefaultMaterials")
		{
			const Buffer file = MakeCookedBuffer(AssetType::Mesh, MakeMeshPayload({}));
			const Result<MeshData> read = ReadCookedMesh(file);
			REQUIRE(read.IsOk());
			const MeshData& mesh = read.GetValue();
			CHECK(mesh.BoundsMin == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(mesh.BoundsMax == glm::vec3(1.0f, 1.0f, 0.0f));
			CHECK(mesh.SphereCenter == glm::vec3(0.5f, 0.5f, 0.0f));
			CHECK(mesh.SphereRadius == 0.70710677f);
			REQUIRE(mesh.Submeshes.size() == 1);
			CHECK(mesh.Submeshes[0].IndexOffset == 0);
			CHECK(mesh.Submeshes[0].IndexCount == 3);
			CHECK(mesh.Submeshes[0].MaterialIndex == DefaultMaterialIndex);
			CHECK(mesh.DefaultMaterials.empty());
			const TriangleMesh triangle;
			REQUIRE(mesh.Positions.size() == 3);
			REQUIRE(mesh.Attributes.size() == 3);
			for (size_t vertex = 0; vertex < 3; ++vertex)
			{
				CAPTURE(vertex);
				const glm::vec3& position = triangle.Positions[vertex];
				CHECK(mesh.Positions[vertex] == position);
				CHECK(mesh.Attributes[vertex].Normal == glm::vec3(0.0f, 0.0f, 1.0f));
				CHECK(mesh.Attributes[vertex].Tangent == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
				CHECK(mesh.Attributes[vertex].TexCoord0 == glm::vec2(position.x, position.y));
				CHECK(mesh.Attributes[vertex].TexCoord1 == glm::vec2(position.x, position.y));
				CHECK(mesh.Attributes[vertex].Color == glm::u16vec4(65535, 65535, 65535, 65535));
			}
			CHECK(mesh.Indices == std::vector<uint32_t>{ 0, 1, 2 });

			// A submesh with its own material, and colors that are not white
			std::vector<std::byte> payload = WithUInt32(MakeMeshPayload({}), 64, 7);
			payload = WithUInt32(payload, 108 + 52 + 44, 0x00020001);
			payload = WithUInt32(payload, 108 + 52 + 48, 0xFFFF8000);
			const Buffer colored = MakeCookedBuffer(AssetType::Mesh, payload);
			const Result<MeshData> coloredRead = ReadCookedMesh(colored);
			REQUIRE(coloredRead.IsOk());
			CHECK(coloredRead.GetValue().Submeshes[0].MaterialIndex == 7);
			CHECK(coloredRead.GetValue().Attributes[1].Color == glm::u16vec4(1, 2, 0x8000, 0xFFFF));
			CHECK(coloredRead.GetValue().Attributes[0].Color == glm::u16vec4(65535, 65535, 65535, 65535));

			// An empty mesh: zero counts and zero bounds
			ByteWriter emptyPayload;
			for (size_t field = 0; field < 14; ++field)
				emptyPayload.WriteUInt32(0);
			const Buffer emptyFile = MakeCookedBuffer(AssetType::Mesh, emptyPayload.GetBytes());
			const Result<MeshData> empty = ReadCookedMesh(emptyFile);
			REQUIRE(empty.IsOk());
			CHECK(empty.GetValue().Positions.empty());
			CHECK(empty.GetValue().Attributes.empty());
			CHECK(empty.GetValue().Indices.empty());
			CHECK(empty.GetValue().Submeshes.empty());
		}

		TEST_CASE("CookedReader: a mesh with a non-zero Reserved field, a count above its limit, a misaligned submesh "
				  "or a non-finite value is ParseError")
		{
			// Offsets in the triangle's payload: the header @0, submesh 0 @56, positions @72, attributes @108 (52 bytes
			// per vertex), indices @264
			const std::vector<std::byte> triangle = MakeMeshPayload({});
			REQUIRE(triangle.size() == 276);
			struct BrokenMesh
			{
				std::string_view Name = {};
				std::vector<std::byte> Payload = {};
			};
			std::vector<std::byte> fourIndices = WithUInt32(triangle, 4, 4);
			fourIndices.resize(fourIndices.size() + 4, std::byte{ 0 });
			std::vector<std::byte> oneByteMore = triangle;
			oneByteMore.push_back(std::byte{ 0 });
			const std::vector<BrokenMesh> broken = {
				{ "header Reserved", WithUInt32(triangle, 12, 1) },
				{ "VertexCount above MaxMeshVertices", WithUInt32(triangle, 0, MaxMeshVertices + 1) },
				{ "IndexCount above MaxMeshIndices", WithUInt32(triangle, 4, MaxMeshIndices + 3) },
				{ "a size one byte longer", oneByteMore },
				{ "IndexCount 4", fourIndices },
				{ "BoundsMin not finite", WithFloat(triangle, 16, std::numeric_limits<float>::infinity()) },
				{ "BoundsMax not finite", WithFloat(triangle, 28, -std::numeric_limits<float>::infinity()) },
				{ "SphereCenter not finite", WithFloat(triangle, 48, std::numeric_limits<float>::quiet_NaN()) },
				{ "SphereRadius not finite", WithFloat(triangle, 52, std::numeric_limits<float>::infinity()) },
				{ "SphereRadius negative", WithFloat(triangle, 52, -1.0f) },
				{ "submesh IndexOffset 1", WithUInt32(WithUInt32(triangle, 56, 1), 60, 0) },
				{ "submesh IndexCount 2", WithUInt32(triangle, 60, 2) },
				{ "submesh beyond the indices", WithUInt32(triangle, 56, 3) },
				{ "submesh Reserved", WithUInt32(triangle, 68, 1) },
				{ "position not finite", WithFloat(triangle, 72 + 12 + 8, std::numeric_limits<float>::infinity()) },
				{ "normal not finite", WithFloat(triangle, 108, std::numeric_limits<float>::quiet_NaN()) },
				{ "tangent w not finite", WithFloat(triangle, 108 + 104 + 24, std::numeric_limits<float>::infinity()) },
				{ "TexCoord1 not finite", WithFloat(triangle, 108 + 36, std::numeric_limits<float>::quiet_NaN()) },
				{ "index at VertexCount", WithUInt32(triangle, 264 + 8, 3) },
			};
			for (const BrokenMesh& mesh : broken)
			{
				CAPTURE(mesh.Name);
				const Buffer file = MakeCookedBuffer(AssetType::Mesh, mesh.Payload);
				CheckReadError(ReadCookedMesh(file), AssetType::Mesh);
			}

			// A count above its limit fails before the size is even compared, so nothing is allocated for it
			const Buffer huge = MakeCookedBuffer(AssetType::Mesh, WithUInt32(triangle, 0, 0xFFFFFFFFu));
			const Result<MeshData> hugeRead = ReadCookedMesh(huge);
			REQUIRE_FALSE(hugeRead.IsOk());
			CHECK(hugeRead.GetError().Message.find("MaxMeshVertices") != std::string::npos);
		}

		TEST_CASE("CookedReader: a texture or environment with a bad side, Format, MipCount, Reserved field or size is "
				  "ParseError")
		{
			const std::vector<std::byte> pixels = MakePatternBytes(20);
			constexpr uint32_t RGBA8 = static_cast<uint32_t>(TextureFormat::RGBA8UNORM);
			struct BrokenTexture
			{
				std::string_view Name = {};
				std::vector<std::byte> Payload = {};
			};
			const std::vector<BrokenTexture> textures = {
				{ "Width 0", MakeTextureFieldsPayload(0, 2, RGBA8, 1, pixels) },
				{ "Height 0", MakeTextureFieldsPayload(2, 0, RGBA8, 1, pixels) },
				{ "Width above MaxTextureDimension",
					MakeTextureFieldsPayload(MaxTextureDimension + 1, 1, RGBA8, 1, pixels) },
				{ "Height above MaxTextureDimension",
					MakeTextureFieldsPayload(1, MaxTextureDimension + 1, RGBA8, 1, pixels) },
				{ "Format 3", MakeTextureFieldsPayload(2, 2, 3, 2, pixels) },
				{ "MipCount 0", MakeTextureFieldsPayload(2, 2, RGBA8, 0, {}) },
				{ "MipCount 3", MakeTextureFieldsPayload(2, 2, RGBA8, 3, MakePatternBytes(24)) },
				{ "one byte short", MakeTextureFieldsPayload(2, 2, RGBA8, 2, MakePatternBytes(19)) },
				{ "one byte long", MakeTextureFieldsPayload(2, 2, RGBA8, 2, MakePatternBytes(21)) },
				{ "the size of RGBA8 data in RGBA16UNORM",
					MakeTextureFieldsPayload(2, 2, static_cast<uint32_t>(TextureFormat::RGBA16UNORM), 2, pixels) },
				{ "shorter than the texture header", std::vector<std::byte>(15, std::byte{ 1 }) },
			};
			for (const BrokenTexture& texture : textures)
			{
				CAPTURE(texture.Name);
				const Buffer file = MakeCookedBuffer(AssetType::Texture, texture.Payload);
				CheckReadError(ReadCookedTexture(file), AssetType::Texture);
			}
			const Buffer validFile =
				MakeCookedBuffer(AssetType::Texture, MakeTextureFieldsPayload(2, 2, RGBA8, 2, pixels));
			CHECK(ReadCookedTexture(validFile).IsOk());

			const std::array<uint16_t, 8> halves = { 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0x3C00 };
			const std::vector<BrokenTexture> environments = {
				{ "Width 0", MakeEnvironmentPayload(0, 1, halves) },
				{ "Height 0", MakeEnvironmentPayload(2, 0, halves) },
				{ "Width above MaxTextureDimension", MakeEnvironmentPayload(MaxTextureDimension + 1, 1, halves) },
				{ "Format 1", MakeEnvironmentPayload(2, 1, halves, 1) },
				{ "Reserved 1", MakeEnvironmentPayload(2, 1, halves, EnvironmentFormatRGBA16Float, 1) },
				{ "one texel short", MakeEnvironmentPayload(2, 1, std::span(halves).first(4)) },
				{ "one half long", MakeEnvironmentPayload(1, 1, std::span(halves).first(5)) },
				{ "shorter than the environment header", std::vector<std::byte>(12, std::byte{ 1 }) },
			};
			for (const BrokenTexture& environment : environments)
			{
				CAPTURE(environment.Name);
				const Buffer file = MakeCookedBuffer(AssetType::Environment, environment.Payload);
				CheckReadError(ReadCookedEnvironment(file), AssetType::Environment);
			}
			const Buffer validEnvironment =
				MakeCookedBuffer(AssetType::Environment, MakeEnvironmentPayload(2, 1, halves));
			CHECK(ReadCookedEnvironment(validEnvironment).IsOk());
		}

		TEST_CASE("CookedReader: a model with an unknown key, a wrong envelope, an unknown enumerator, a malformed "
				  "handle or too many nodes is ParseError at its pointer")
		{
			struct BrokenModel
			{
				std::string_view Name = {};
				std::string_view Pointer = {};
				JSON Document = nullptr;
			};
			std::vector<BrokenModel> broken;
			const auto addBroken = [&broken](std::string_view name, std::string_view pointer, const auto& change) {
				JSON document = MakeModelDocument();
				change(document);
				broken.push_back({ .Name = name, .Pointer = pointer, .Document = std::move(document) });
			};
			addBroken("an unknown root key", "/Extra", [](JSON& document) { document["Extra"] = 1; });
			addBroken(
				"an unknown node key", "/Nodes/1/Parnet", [](JSON& document) { document["Nodes"][1]["Parnet"] = 0; });
			addBroken("an unknown light key", "/Nodes/1/Light/Colour",
				[](JSON& document) { document["Nodes"][1]["Light"]["Colour"] = JSON::array({ 1, 1, 1 }); });
			addBroken("Type Scene", "/Type", [](JSON& document) { document["Type"] = "Scene"; });
			addBroken("no Type", "/Type", [](JSON& document) { document.erase("Type"); });
			addBroken("FormatVersion 2", "/FormatVersion", [](JSON& document) { document["FormatVersion"] = 2; });
			addBroken(
				"FormatVersion as text", "/FormatVersion", [](JSON& document) { document["FormatVersion"] = "1"; });
			addBroken("no Name", "/Name", [](JSON& document) { document.erase("Name"); });
			addBroken("Nodes as an object", "/Nodes", [](JSON& document) { document["Nodes"] = JSON::object(); });
			addBroken("a node that is no object", "/Nodes/2", [](JSON& document) { document["Nodes"][2] = 7; });
			addBroken(
				"a node without Scale", "/Nodes/2/Scale", [](JSON& document) { document["Nodes"][2].erase("Scale"); });
			addBroken("a light type Area", "/Nodes/1/Light/Type",
				[](JSON& document) { document["Nodes"][1]["Light"]["Type"] = "Area"; });
			addBroken("a light without Intensity", "/Nodes/1/Light/Intensity",
				[](JSON& document) { document["Nodes"][1]["Light"].erase("Intensity"); });
			addBroken("a light that is text", "/Nodes/1/Light",
				[](JSON& document) { document["Nodes"][1]["Light"] = "Spot"; });
			addBroken("a camera projection Fisheye", "/Nodes/2/Camera/Projection",
				[](JSON& document) { document["Nodes"][2]["Camera"]["Projection"] = "Fisheye"; });
			addBroken("a camera that is an array", "/Nodes/2/Camera",
				[](JSON& document) { document["Nodes"][2]["Camera"] = JSON::array(); });
			addBroken("an upper-case mesh handle", "/Nodes/0/Mesh",
				[](JSON& document) { document["Nodes"][0]["Mesh"] = "AE7B8D32DA1F0FFF"; });
			addBroken("an all-zero mesh handle", "/Nodes/0/Mesh",
				[](JSON& document) { document["Nodes"][0]["Mesh"] = "0000000000000000"; });
			addBroken("a mesh path", "/Nodes/0/Mesh",
				[](JSON& document) { document["Nodes"][0]["Mesh"] = "Assets/Models/Ship.glb/Mesh/Hull"; });
			addBroken("a null material", "/Nodes/0/Materials/1",
				[](JSON& document) { document["Nodes"][0]["Materials"][1] = nullptr; });
			addBroken("a short material handle", "/Nodes/0/Materials/0",
				[](JSON& document) { document["Nodes"][0]["Materials"][0] = "be8d73ba35f9fef"; });
			addBroken("a translation of 2 numbers", "/Nodes/0/Translation",
				[](JSON& document) { document["Nodes"][0]["Translation"] = JSON::array({ 0, 0 }); });
			addBroken("a rotation beyond the float range", "/Nodes/1/Rotation/0",
				[](JSON& document) { document["Nodes"][1]["Rotation"][0] = 1e39; });
			addBroken("a color component that is text", "/Nodes/1/Light/Color/2",
				[](JSON& document) { document["Nodes"][1]["Light"]["Color"][2] = "0.8"; });
			addBroken("an intensity that is null", "/Nodes/1/Light/Intensity",
				[](JSON& document) { document["Nodes"][1]["Light"]["Intensity"] = nullptr; });
			addBroken(
				"a name that is a number", "/Nodes/0/Name", [](JSON& document) { document["Nodes"][0]["Name"] = 5; });
			for (const BrokenModel& model : broken)
			{
				CAPTURE(model.Name);
				CheckReadError(ReadModelDocument(model.Document), AssetType::Model, model.Pointer);
			}

			// A payload that is no JSON object, or no JSON at all
			for (const std::string_view text :
				{ std::string_view("[]"), std::string_view("{\"Type\": \"Model\""), std::string_view("") })
			{
				CAPTURE(text);
				std::vector<std::byte> payload;
				for (const char character : text)
					payload.push_back(static_cast<std::byte>(character));
				const Buffer file = MakeCookedBuffer(AssetType::Model, payload);
				const Result<ModelData> model = ReadCookedModel(file);
				REQUIRE_FALSE(model.IsOk());
				CHECK(model.GetError().Code == ErrorCode::ParseError);
				CHECK(model.GetError().Message.find("Model") != std::string::npos);
			}

			// MaxGltfNodes + 1 nodes fail on their count, before any node is read
			std::string tooMany = R"({"FormatVersion": 1, "Name": "", "Nodes": [0)";
			tooMany.reserve(tooMany.size() + 2 * size_t{ MaxGltfNodes } + 32);
			for (uint32_t node = 0; node < MaxGltfNodes; ++node)
				tooMany += ",0";
			tooMany += R"(], "Type": "Model"})";
			std::vector<std::byte> tooManyPayload(tooMany.size());
			std::transform(tooMany.begin(), tooMany.end(), tooManyPayload.begin(),
				[](char character) { return static_cast<std::byte>(character); });
			const Buffer tooManyFile = MakeCookedBuffer(AssetType::Model, tooManyPayload);
			CheckReadError(ReadCookedModel(tooManyFile), AssetType::Model, "/Nodes");
		}

		TEST_CASE("CookedReader: ReadCookedPayload asserts that the product type has the common header")
		{
			const std::vector<std::byte> file =
				MakeCookedFile(AssetType::AudioClip, CookedFormatVersion::AudioClip, MakeClipPayload());
			for (const AssetType type : { AssetType::Material, AssetType::Scene, AssetType::None, AssetType::Font })
			{
				CAPTURE(static_cast<uint32_t>(type));
				CHECK_THROWS_AS(static_cast<void>(ReadCookedPayload(file, type)), Testing::AssertionFailure);
			}
			for (const AssetType type :
				{ AssetType::Texture, AssetType::Environment, AssetType::Model, AssetType::Mesh, AssetType::AudioClip })
			{
				CAPTURE(static_cast<uint32_t>(type));
				const Result<std::span<const std::byte>> payload = ReadCookedPayload(file, type);
				CHECK(payload.IsOk() == (type == AssetType::AudioClip));
			}
		}
	}

}
