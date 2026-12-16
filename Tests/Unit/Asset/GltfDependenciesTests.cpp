#include "oxpch.h"

#include "Onyx/Asset/CookKey.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <cgltf.h>
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view SourcePath = "Assets/Models/Ship.gltf";

		// A .gltf document with one buffer whose uri is uri
		std::string MakeBufferDocument(std::string_view uri)
		{
			return R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": 1, "uri": ")" + std::string(uri)
				+ R"("}]})";
		}

		// The dependency list of text as a .gltf at SourcePath; a failed check when it is an error
		std::vector<std::string> FindDependencies(std::string_view text)
		{
			const Result<std::vector<std::string>> dependencies = FindGltfDependencies(Buffer::Copy(text), SourcePath);
			if (!dependencies.IsOk())
			{
				FAIL_CHECK(dependencies.GetError().ToString());
				return {};
			}
			return dependencies.GetValue();
		}

		void AppendUInt32(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		// A .glb file: the 12-byte header, a JSON chunk padded with spaces and a BIN chunk of binarySize zero bytes
		std::vector<std::byte> MakeGlb(std::string_view json, uint32_t binarySize)
		{
			std::string paddedJSON(json);
			while (paddedJSON.size() % 4 != 0)
				paddedJSON.push_back(' ');
			const uint32_t jsonSize = static_cast<uint32_t>(paddedJSON.size());
			std::vector<std::byte> bytes;
			AppendUInt32(bytes, 0x46546C67); // "glTF"
			AppendUInt32(bytes, 2);
			AppendUInt32(bytes, 12 + 8 + jsonSize + 8 + binarySize);
			AppendUInt32(bytes, jsonSize);
			AppendUInt32(bytes, 0x4E4F534A); // "JSON"
			for (const char character : paddedJSON)
				bytes.push_back(static_cast<std::byte>(character));
			AppendUInt32(bytes, binarySize);
			AppendUInt32(bytes, 0x004E4942); // "BIN"
			bytes.resize(bytes.size() + binarySize, std::byte{ 0 });
			return bytes;
		}

		void WriteUInt32At(std::vector<std::byte>& bytes, size_t offset, uint32_t value)
		{
			for (uint32_t index = 0; index < 4; ++index)
				bytes[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xffu);
		}

		// uri decoded by cgltf's own function, the reference of FindGltfDependencies
		std::string DecodeLikeCgltf(std::string_view uri)
		{
			std::string decoded(uri);
			const cgltf_size size = cgltf_decode_uri(decoded.data());
			decoded.resize(size);
			return decoded;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("GltfDependencies: buffers then images, de-duplicated" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<std::string> dependencies = FindDependencies(
				R"({"asset": {"version": "2.0"}, )"
				R"("buffers": [{"byteLength": 4, "uri": "Ship.bin"}, {"byteLength": 1, "uri": "data:;base64,AA=="}], )"
				R"("images": [{"uri": "Textures/Wood%20Grain.png"}, {"uri": "Ship.bin"}, )"
				R"({"uri": "Textures/Wood%20Grain.png"}, {"bufferView": 0, "mimeType": "image/png"}]})");
			const std::vector<std::string> expected = { "Assets/Models/Ship.bin",
				"Assets/Models/Textures/Wood Grain.png" };
			CHECK(dependencies == expected);

			// A .glb reads its JSON chunk; its BIN chunk is no dependency
			const std::vector<std::byte> glb = MakeGlb(
				R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": 4}], "images": [{"uri": "Wood.png"}]})", 4);
			const Result<std::vector<std::string>> glbDependencies =
				FindGltfDependencies(Buffer::Copy(glb), "Assets/Models/Ship.glb");
			REQUIRE(glbDependencies.IsOk());
			CHECK(glbDependencies.GetValue() == std::vector<std::string>{ "Assets/Models/Wood.png" });

			// A file without external data has no dependencies
			CHECK(FindDependencies(R"({"asset": {"version": "2.0"}})").empty());
		}

		TEST_CASE("GltfDependencies: rejects '..', absolute and https URIs" * OX_TEST_PENDING("3.1"))
		{
			for (const std::string_view uri :
				{ "../Outside.bin", "Textures/../../Outside.bin", "%2e%2e/Outside.bin", "/etc/passwd",
					"C:/Windows/win.ini", "//server/share/a.bin", "https://example.com/a.bin", "file:///etc/passwd" })
			{
				CAPTURE(uri);
				const Result<std::vector<std::string>> dependencies =
					FindGltfDependencies(Buffer::Copy(MakeBufferDocument(uri)), SourcePath);
				REQUIRE_FALSE(dependencies.IsOk());
				CHECK(dependencies.GetError().Code == ErrorCode::PathOutsideProject);
				CHECK(dependencies.GetError().Pointer == "/buffers/0/uri");
				CHECK(dependencies.GetError().Message.find(SourcePath) != std::string::npos);
			}

			// Images report their own pointer
			const Result<std::vector<std::string>> image = FindGltfDependencies(
				Buffer::Copy(R"({"asset": {"version": "2.0"}, "images": [{"uri": "Wood.png"}, {"uri": "../x.png"}]})"),
				SourcePath);
			REQUIRE_FALSE(image.IsOk());
			CHECK(image.GetError().Pointer == "/images/1/uri");
		}

		TEST_CASE("GltfDependencies: ignores data: URIs" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<std::string> dependencies = FindDependencies(
				R"({"asset": {"version": "2.0"}, )"
				R"("buffers": [{"byteLength": 3, "uri": "data:application/octet-stream;base64,AAAA"}], )"
				R"("images": [{"uri": "data:image/png;base64,iVBORw0KGgo="}]})");
			CHECK(dependencies.empty());
		}

		TEST_CASE("GltfDependencies: rejects bad .glb chunk bounds" * OX_TEST_PENDING("3.1"))
		{
			const std::string_view json = R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": 8}]})";
			const std::vector<std::byte> valid = MakeGlb(json, 8);
			REQUIRE(FindGltfDependencies(Buffer::Copy(valid), "Assets/Models/Ship.glb").IsOk());

			std::vector<std::byte> broken = valid;
			SUBCASE("Shorter than its header")
			{
				broken.resize(11);
			}
			SUBCASE("A header length beyond the file")
			{
				WriteUInt32At(broken, 8, static_cast<uint32_t>(valid.size()) + 4);
			}
			SUBCASE("A JSON chunk beyond the file")
			{
				WriteUInt32At(broken, 12, static_cast<uint32_t>(valid.size()));
			}
			SUBCASE("A JSON chunk length that overflows 32 bits with its header")
			{
				WriteUInt32At(broken, 12, 0xFFFFFFFCu);
			}
			SUBCASE("A first chunk that is not JSON")
			{
				WriteUInt32At(broken, 16, 0x004E4942);
			}
			SUBCASE("A BIN chunk beyond the file")
			{
				broken.resize(broken.size() - 4);
				WriteUInt32At(broken, 8, static_cast<uint32_t>(broken.size()));
			}
			const Result<std::vector<std::string>> dependencies =
				FindGltfDependencies(Buffer::Copy(broken), "Assets/Models/Ship.glb");
			REQUIRE_FALSE(dependencies.IsOk());
			CHECK(dependencies.GetError().Code == ErrorCode::ParseError);
			CHECK(dependencies.GetError().Message.find("Assets/Models/Ship.glb") != std::string::npos);
		}

		TEST_CASE("GltfDependencies: percent-decoding equals cgltf_decode_uri on a corpus" * OX_TEST_PENDING("3.1"))
		{
			for (const std::string_view uri :
				{ "Wood.png", "Wood%20Grain.png", "%41%62c.png", "100%25.png", "bad%zz.png", "trailing%2", "trailing%",
					"%e2%82%ac.png", "plus+sign.png", "Sub%2FFolder.png", "%7e%7E.png", "Textures/%57ood.png" })
			{
				CAPTURE(uri);
				const std::vector<std::string> dependencies = FindDependencies(MakeBufferDocument(uri));
				REQUIRE(dependencies.size() == 1);
				CHECK(dependencies[0] == "Assets/Models/" + DecodeLikeCgltf(uri));
			}
		}
	}

}
