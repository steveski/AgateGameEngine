#include "oxpch.h"

#include "Onyx/Asset/Internal/GlbContainer.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view GlbPath = "Assets/Models/Ship.glb";

		void AppendUInt32(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		void AppendText(std::vector<std::byte>& bytes, std::string_view text)
		{
			for (const char character : text)
				bytes.push_back(static_cast<std::byte>(character));
		}

		// A .glb of the header fields as given, a JSON chunk of jsonData and a BIN chunk of binaryData
		std::vector<std::byte> MakeGlb(std::string_view jsonData, std::string_view binaryData, uint32_t version = 2,
			uint32_t jsonType = 0x4E4F534A)
		{
			std::vector<std::byte> bytes;
			AppendUInt32(bytes, 0x46546C67); // "glTF"
			AppendUInt32(bytes, version);
			AppendUInt32(bytes, static_cast<uint32_t>(12 + 8 + jsonData.size() + 8 + binaryData.size()));
			AppendUInt32(bytes, static_cast<uint32_t>(jsonData.size()));
			AppendUInt32(bytes, jsonType);
			AppendText(bytes, jsonData);
			AppendUInt32(bytes, static_cast<uint32_t>(binaryData.size()));
			AppendUInt32(bytes, 0x004E4942); // "BIN"
			AppendText(bytes, binaryData);
			return bytes;
		}

		// The message of the refusal of bytes, or "" when they are accepted
		std::string GetRefusal(const std::vector<std::byte>& bytes)
		{
			const Result<std::string_view> text = Utils::GetGltfJSONText(bytes, GlbPath);
			return text.IsOk() ? std::string() : text.GetError().Message;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("GlbContainer: GetGltfJSONText returns a .gltf's whole text and a .glb's JSON chunk data")
		{
			const std::string_view gltf = R"({"asset": {"version": "2.0"}})";
			const Result<std::string_view> gltfText =
				Utils::GetGltfJSONText(std::as_bytes(std::span(gltf.data(), gltf.size())), "Assets/Models/Ship.gltf");
			REQUIRE(gltfText.IsOk());
			CHECK(gltfText.GetValue() == gltf);

			// The chunk's data exactly, its padding included and the BIN chunk excluded
			const std::vector<std::byte> glb = MakeGlb(R"({"a":1}    )", "BINARY!!");
			const Result<std::string_view> glbText = Utils::GetGltfJSONText(glb, GlbPath);
			REQUIRE(glbText.IsOk());
			CHECK(glbText.GetValue() == R"({"a":1}    )");
			CHECK(glbText.GetValue().data() == reinterpret_cast<const char*>(glb.data() + 20));
		}

		TEST_CASE("GlbContainer: each refusal is a ParseError naming the source and the failed rule")
		{
			const std::vector<std::byte> valid = MakeGlb(R"({"a":1} )", "BINARY!!");
			REQUIRE(GetRefusal(valid).empty());

			std::vector<std::byte> tooLong = valid;
			tooLong[8] = std::byte{ 0xFF };
			std::vector<std::byte> jsonBeyond = valid;
			jsonBeyond[12] = std::byte{ 0xFF };
			std::vector<std::byte> binaryBeyond = valid;
			binaryBeyond[valid.size() - 16] = std::byte{ 9 };
			std::vector<std::byte> notBinary = valid;
			notBinary[valid.size() - 12] = std::byte{ 'X' };
			std::vector<std::byte> noChunkHeader(valid.begin(), valid.begin() + 16);
			noChunkHeader[8] = std::byte{ 16 };
			struct Refusal
			{
				std::string_view Name = {};
				std::vector<std::byte> Bytes = {};
				std::string_view Rule = {};
			};
			const std::vector<Refusal> refusals = {
				{ "11 bytes", std::vector<std::byte>(valid.begin(), valid.begin() + 11), "the file is 11 bytes" },
				{ "version 1", MakeGlb(R"({"a":1} )", "", 1), "version 1" },
				{ "a header length beyond the file", tooLong, "the .glb header declares" },
				{ "no JSON chunk header", noChunkHeader, "ends inside the header of its JSON chunk" },
				{ "a JSON chunk beyond the file", jsonBeyond, "the .glb JSON chunk declares" },
				{ "a first chunk that is not JSON", MakeGlb(R"({"a":1} )", "", 2, 0x004E4942), "not JSON" },
				{ "a BIN chunk beyond the file", binaryBeyond, "the .glb BIN chunk declares" },
				{ "a second chunk that is not BIN", notBinary, "not BIN" },
			};
			for (const Refusal& refusal : refusals)
			{
				CAPTURE(refusal.Name);
				const Result<std::string_view> text = Utils::GetGltfJSONText(refusal.Bytes, GlbPath);
				REQUIRE_FALSE(text.IsOk());
				CHECK(text.GetError().Code == ErrorCode::ParseError);
				CHECK(text.GetError().Message.starts_with(std::string(GlbPath) + ": "));
				CHECK(text.GetError().Message.find(refusal.Rule) != std::string::npos);
			}
		}
	}

}
