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

		// Overwrites the 4 bytes at offset, little-endian. Its REQUIRE stops the case when they lie past the end, so
		// it is called as a statement, never inside a CHECK; the bound also keeps GCC's -Warray-bounds at -O3 from
		// reporting a write into an empty vector
		void WriteUInt32At(std::vector<std::byte>& bytes, size_t offset, uint32_t value)
		{
			REQUIRE(offset + 4 <= bytes.size());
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

		std::vector<std::byte> ToBytes(std::string_view text)
		{
			std::vector<std::byte> bytes;
			for (const char character : text)
				bytes.push_back(static_cast<std::byte>(character));
			return bytes;
		}

		// A .glb file whose JSON chunk holds jsonData and, when hasBinaryChunk, whose BIN chunk holds binaryData, both
		// without padding; the header length is the file size
		std::vector<std::byte> MakeUnpaddedGlb(
			std::string_view jsonData, bool hasBinaryChunk = false, std::string_view binaryData = {})
		{
			std::vector<std::byte> bytes;
			AppendUInt32(bytes, 0x46546C67); // "glTF"
			AppendUInt32(bytes, 2);
			AppendUInt32(bytes, 0);
			AppendUInt32(bytes, static_cast<uint32_t>(jsonData.size()));
			AppendUInt32(bytes, 0x4E4F534A); // "JSON"
			for (const std::byte byte : ToBytes(jsonData))
				bytes.push_back(byte);
			if (hasBinaryChunk)
			{
				AppendUInt32(bytes, static_cast<uint32_t>(binaryData.size()));
				AppendUInt32(bytes, 0x004E4942); // "BIN"
				for (const std::byte byte : ToBytes(binaryData))
					bytes.push_back(byte);
			}
			WriteUInt32At(bytes, 8, static_cast<uint32_t>(bytes.size()));
			return bytes;
		}

		// Whether cgltf_parse with default options, the importer's reader, accepts bytes
		bool IsAcceptedByCgltf(const std::vector<std::byte>& bytes)
		{
			const cgltf_options options = {};
			cgltf_data* data = nullptr;
			const cgltf_result result = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
			cgltf_free(data);
			return result == cgltf_result_success;
		}

		// A .gltf document whose "extras" member nests arrayCount arrays, so its deepest container is at depth
		// arrayCount + 1
		std::string MakeNestedDocument(size_t arrayCount)
		{
			return R"({"asset": {"version": "2.0"}, "extras": )" + std::string(arrayCount, '[')
				+ std::string(arrayCount, ']') + "}";
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("GltfDependencies: buffers then images, de-duplicated")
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

		TEST_CASE("GltfDependencies: rejects '..', absolute and https URIs")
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

		TEST_CASE("GltfDependencies: ignores data: URIs")
		{
			const std::vector<std::string> dependencies = FindDependencies(
				R"({"asset": {"version": "2.0"}, )"
				R"("buffers": [{"byteLength": 3, "uri": "data:application/octet-stream;base64,AAAA"}], )"
				R"("images": [{"uri": "data:image/png;base64,iVBORw0KGgo="}]})");
			CHECK(dependencies.empty());
		}

		TEST_CASE("GltfDependencies: rejects bad .glb chunk bounds")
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

		TEST_CASE("GltfDependencies: percent-decoding equals cgltf_decode_uri on a corpus")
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

		TEST_CASE(
			"GltfDependencies: a non-string uri and nesting deeper than 64 levels are ParseError at their pointer")
		{
			struct MalformedCase
			{
				std::string_view Text = {};
				std::string_view Pointer = {};
			};
			for (const MalformedCase& malformed : {
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": 1, "uri": 7}]})",
						 "/buffers/0/uri" },
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "images": [{"uri": "Wood.png"}, {"uri": null}]})",
						 "/images/1/uri" },
					 MalformedCase{
						 R"({"asset": {"version": "2.0"}, "images": [{"uri": ["Wood.png"]}]})", "/images/0/uri" },
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "images": [{"uri": {"path": "Wood.png"}}]})",
						 "/images/0/uri" },
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "buffers": {"uri": "Ship.bin"}})", "/buffers" },
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "images": "Wood.png"})", "/images" },
					 MalformedCase{ R"({"asset": {"version": "2.0"}, "images": [{"uri": "Wood.png"}, "Grain.png"]})",
						 "/images/1" },
				 })
			{
				CAPTURE(malformed.Text);
				const Result<std::vector<std::string>> dependencies =
					FindGltfDependencies(Buffer::Copy(malformed.Text), SourcePath);
				REQUIRE_FALSE(dependencies.IsOk());
				CHECK(dependencies.GetError().Code == ErrorCode::ParseError);
				CHECK(dependencies.GetError().Pointer == malformed.Pointer);
				CHECK(dependencies.GetError().Message.find(SourcePath) != std::string::npos);
			}

			// A document that is no JSON object
			const Result<std::vector<std::string>> array =
				FindGltfDependencies(Buffer::Copy("[1, 2, 3, 4, 5, 6]"), SourcePath);
			REQUIRE_FALSE(array.IsOk());
			CHECK(array.GetError().Code == ErrorCode::ParseError);
			CHECK(array.GetError().Message.find(SourcePath) != std::string::npos);

			// 64 levels read; the container at level 65 fails at its own pointer, before anything is built
			CHECK(FindDependencies(MakeNestedDocument(63)).empty());
			const Result<std::vector<std::string>> nested =
				FindGltfDependencies(Buffer::Copy(MakeNestedDocument(64)), SourcePath);
			REQUIRE_FALSE(nested.IsOk());
			CHECK(nested.GetError().Code == ErrorCode::ParseError);
			std::string deepestPointer = "/extras";
			for (size_t level = 0; level < 63; ++level)
				deepestPointer += "/0";
			CHECK(nested.GetError().Pointer == deepestPointer);
			CHECK(nested.GetError().Message.find(SourcePath) != std::string::npos);

			// A .glb's JSON chunk follows the same rules
			const Result<std::vector<std::string>> glb = FindGltfDependencies(
				Buffer::Copy(MakeGlb(R"({"asset": {"version": "2.0"}, "images": [{"uri": false}]})", 0)),
				"Assets/Models/Ship.glb");
			REQUIRE_FALSE(glb.IsOk());
			CHECK(glb.GetError().Code == ErrorCode::ParseError);
			CHECK(glb.GetError().Pointer == "/images/0/uri");
		}

		TEST_CASE("GltfDependencies: .glb container acceptance equals cgltf_parse on a corpus")
		{
			// Each entry's expectation is cgltf_parse's, so a change of either side fails here
			const std::string json = R"({"asset": {"version": "2.0"}, "images": [{"uri": "Wood.png"}]})";
			std::string oddJSON = json;
			if (oddJSON.size() % 4 == 0)
				oddJSON.push_back(' ');
			const std::vector<std::byte> valid = MakeGlb(json, 8);
			const size_t binaryHeaderOffset = valid.size() - 16;
			std::vector<std::byte> jsonOnly = MakeGlb(json, 0);
			jsonOnly.resize(jsonOnly.size() - 8);
			WriteUInt32At(jsonOnly, 8, static_cast<uint32_t>(jsonOnly.size()));

			struct ContainerCase
			{
				std::string_view Name = {};
				std::vector<std::byte> Bytes = {};
				std::string_view Path = "Assets/Models/Ship.glb";
				bool IsAccepted = false;
			};
			std::vector<ContainerCase> corpus;
			corpus.push_back({ .Name = "JSON and BIN chunks", .Bytes = valid, .IsAccepted = true });
			corpus.push_back({ .Name = "a JSON chunk alone", .Bytes = jsonOnly, .IsAccepted = true });
			corpus.push_back({ .Name = ".glb bytes at a .gltf path",
				.Bytes = valid,
				.Path = "Assets/Models/Ship.gltf",
				.IsAccepted = true });
			corpus.push_back({ .Name = ".gltf text at a .glb path", .Bytes = ToBytes(json), .IsAccepted = true });
			corpus.push_back({ .Name = "an unpadded JSON chunk",
				.Bytes = MakeUnpaddedGlb(oddJSON, true, "BIN!"),
				.IsAccepted = true });
			corpus.push_back({ .Name = "a JSON chunk padded with NUL bytes",
				.Bytes = MakeUnpaddedGlb(oddJSON + std::string(3, '\0')),
				.IsAccepted = true });
			corpus.push_back({ .Name = "an empty JSON chunk", .Bytes = MakeUnpaddedGlb(""), .IsAccepted = false });
			corpus.push_back({ .Name = "an empty BIN chunk", .Bytes = MakeGlb(json, 0), .IsAccepted = true });

			std::vector<std::byte> shortHeaderLength = valid;
			WriteUInt32At(shortHeaderLength, 8, 12);
			corpus.push_back(
				{ .Name = "a header length below the file size", .Bytes = shortHeaderLength, .IsAccepted = true });
			std::vector<std::byte> zeroHeaderLength = valid;
			WriteUInt32At(zeroHeaderLength, 8, 0);
			corpus.push_back({ .Name = "a header length of 0", .Bytes = zeroHeaderLength, .IsAccepted = true });

			for (const size_t trailing : { size_t{ 1 }, size_t{ 4 }, size_t{ 7 } })
			{
				std::vector<std::byte> bytes = jsonOnly;
				bytes.resize(bytes.size() + trailing, std::byte{ 0x20 });
				corpus.push_back(
					{ .Name = "fewer than 8 bytes after the JSON chunk", .Bytes = bytes, .IsAccepted = true });
			}
			std::vector<std::byte> zeroChunk = jsonOnly;
			zeroChunk.resize(zeroChunk.size() + 8, std::byte{ 0 });
			corpus.push_back({ .Name = "8 zero bytes after the JSON chunk", .Bytes = zeroChunk, .IsAccepted = false });
			std::vector<std::byte> textChunk = jsonOnly;
			for (const std::byte byte : ToBytes("trailing bytes"))
				textChunk.push_back(byte);
			corpus.push_back({ .Name = "14 text bytes after the JSON chunk", .Bytes = textChunk, .IsAccepted = false });
			for (const size_t trailing : { size_t{ 1 }, size_t{ 3 }, size_t{ 8 }, size_t{ 100 } })
			{
				std::vector<std::byte> bytes = valid;
				bytes.resize(bytes.size() + trailing, std::byte{ 0xAB });
				corpus.push_back({ .Name = "bytes after the BIN chunk", .Bytes = bytes, .IsAccepted = true });
			}

			for (const uint32_t version : { 1u, 3u })
			{
				std::vector<std::byte> bytes = valid;
				WriteUInt32At(bytes, 4, version);
				corpus.push_back({ .Name = "a version other than 2", .Bytes = bytes, .IsAccepted = false });
			}
			std::vector<std::byte> headerOnly(valid.begin(), valid.begin() + 12);
			WriteUInt32At(headerOnly, 8, 12);
			corpus.push_back({ .Name = "a 12-byte header without chunks", .Bytes = headerOnly, .IsAccepted = false });
			corpus.push_back({ .Name = "11 bytes",
				.Bytes = std::vector<std::byte>(valid.begin(), valid.begin() + 11),
				.IsAccepted = false });
			corpus.push_back({ .Name = "a .gltf shorter than 12 bytes",
				.Bytes = ToBytes(R"({"a": 1})"),
				.Path = "Assets/Models/Ship.gltf",
				.IsAccepted = false });
			std::vector<std::byte> longJSON = jsonOnly;
			WriteUInt32At(longJSON, 12, static_cast<uint32_t>(jsonOnly.size() - 19));
			corpus.push_back({ .Name = "a JSON chunk 1 byte beyond the file", .Bytes = longJSON, .IsAccepted = false });
			std::vector<std::byte> longBinary = valid;
			WriteUInt32At(longBinary, binaryHeaderOffset, 9);
			corpus.push_back(
				{ .Name = "a BIN chunk 1 byte beyond the file", .Bytes = longBinary, .IsAccepted = false });
			std::vector<std::byte> otherType = valid;
			WriteUInt32At(otherType, binaryHeaderOffset + 4, 0x4E4F534A);
			corpus.push_back({ .Name = "a second chunk that is not BIN", .Bytes = otherType, .IsAccepted = false });

			for (const ContainerCase& entry : corpus)
			{
				CAPTURE(entry.Name);
				CAPTURE(entry.Bytes.size());
				CHECK(IsAcceptedByCgltf(entry.Bytes) == entry.IsAccepted);
				const Result<std::vector<std::string>> dependencies =
					FindGltfDependencies(Buffer::Copy(entry.Bytes), entry.Path);
				CHECK(dependencies.IsOk() == entry.IsAccepted);
				if (dependencies.IsOk())
					CHECK(dependencies.GetValue() == std::vector<std::string>{ "Assets/Models/Wood.png" });
				else
				{
					CHECK(dependencies.GetError().Code == ErrorCode::ParseError);
					CHECK(dependencies.GetError().Message.find(entry.Path) != std::string::npos);
				}
			}
		}
	}

}
