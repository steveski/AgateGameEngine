#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace Onyx {

	namespace {

		// Little-endian field writer for cooked payloads (Design/Assets.md §4)
		class ByteWriter
		{
		public:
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

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("CookedReader: rejects bad magic, type, version, size and CRC" * OX_TEST_PENDING("3.1"))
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
				  "and an excess MipCount"
			* OX_TEST_PENDING("3.1"))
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
	}

}
