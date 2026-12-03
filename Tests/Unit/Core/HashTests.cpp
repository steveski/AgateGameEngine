#include "oxpch.h"

#include "Onyx/Core/Hash.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		std::string GetSHA256Hex(std::string_view first, std::string_view second = {})
		{
			SHA256 sha256;
			sha256.Update(first);
			sha256.Update(second);
			return ToHex(sha256.Finalize());
		}

		struct SHA256Vector
		{
			std::string_view Message = {};
			std::string_view Digest = {};
		};

		// FIPS 180-4 examples (NIST CSRC "SHA256.pdf" and "SHA2_Additional.pdf"): "abc", the 448-bit and 896-bit
		// messages, which push the padding into an extra block, and the empty message
		constexpr std::array<SHA256Vector, 4> ShortSHA256Vectors = {
			SHA256Vector{ "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
			SHA256Vector{ "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
			SHA256Vector{ "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
				"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
			SHA256Vector{
				"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmn"
				"opqrstnopqrstu",
				"cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1" },
		};

		constexpr std::string_view MillionADigest = "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("FNV1a64: \"\", \"a\", \"foobar\" give cbf29ce484222325, af63dc4c8601ec8c, 85944171f73967e8")
		{
			FNV1a64 empty;
			CHECK(empty.GetHash() == 0xcbf29ce484222325u);
			CHECK(empty.GetHash() == FNV1a64::OffsetBasis);

			FNV1a64 letter;
			letter.Update(std::string_view("a"));
			CHECK(letter.GetHash() == 0xaf63dc4c8601ec8cu);

			FNV1a64 word;
			word.Update(std::string_view("foobar"));
			CHECK(word.GetHash() == 0x85944171f73967e8u);
			CHECK(ToHex64(word.GetHash()) == "85944171f73967e8");

			// Updating continues the hash: "foo" then "bar" equals "foobar"
			FNV1a64 split;
			split.Update(std::string_view("foo"));
			split.Update(std::string_view("bar"));
			CHECK(split.GetHash() == word.GetHash());

			const std::array<std::byte, 6> bytes = { std::byte{ 'f' }, std::byte{ 'o' }, std::byte{ 'o' },
				std::byte{ 'b' }, std::byte{ 'a' }, std::byte{ 'r' } };
			FNV1a64 raw;
			raw.Update(std::span<const std::byte>(bytes));
			CHECK(raw.GetHash() == word.GetHash());
		}

		TEST_CASE("FNV1a64: integers are little-endian and strings carry their length")
		{
			FNV1a64 integer32;
			integer32.UpdateUInt32(0x04030201u);
			FNV1a64 bytes32;
			bytes32.Update(std::string_view("\x01\x02\x03\x04", 4));
			CHECK(integer32.GetHash() == bytes32.GetHash());

			FNV1a64 integer64;
			integer64.UpdateUInt64(0x0807060504030201u);
			FNV1a64 bytes64;
			bytes64.Update(std::string_view("\x01\x02\x03\x04\x05\x06\x07\x08", 8));
			CHECK(integer64.GetHash() == bytes64.GetHash());

			// UpdateString prefixes the u64 length, so ("ab", "c") and ("a", "bc") differ
			FNV1a64 prefixed;
			prefixed.UpdateString("ab");
			FNV1a64 manual;
			manual.UpdateUInt64(2);
			manual.Update(std::string_view("ab"));
			CHECK(prefixed.GetHash() == manual.GetHash());

			FNV1a64 first;
			first.UpdateString("ab");
			first.UpdateString("c");
			FNV1a64 second;
			second.UpdateString("a");
			second.UpdateString("bc");
			CHECK(first.GetHash() != second.GetHash());
		}

		TEST_CASE("CRC32: \"123456789\" gives cbf43926 for every split")
		{
			const std::string_view check = "123456789";
			CRC32 whole;
			whole.Update(check);
			CHECK(whole.GetValue() == 0xcbf43926u);
			CHECK(CRC32().GetValue() == 0u);

			// Two and three pieces at every split, so the 8-byte slices start at every offset
			for (size_t first = 0; first <= check.size(); ++first)
			{
				for (size_t second = first; second <= check.size(); ++second)
				{
					CAPTURE(first);
					CAPTURE(second);
					CRC32 pieces;
					pieces.Update(check.substr(0, first));
					pieces.Update(check.substr(first, second - first));
					pieces.Update(check.substr(second));
					CHECK(pieces.GetValue() == 0xcbf43926u);
				}
			}

			// A longer message through the slices, whole and byte by byte
			const std::string_view fox = "The quick brown fox jumps over the lazy dog";
			CRC32 foxWhole;
			foxWhole.Update(fox);
			CHECK(foxWhole.GetValue() == 0x414fa339u);
			CRC32 foxBytes;
			for (const char character : fox)
				foxBytes.Update(std::string_view(&character, 1));
			CHECK(foxBytes.GetValue() == 0x414fa339u);
		}

		TEST_CASE("SHA256: NIST vectors")
		{
			for (const SHA256Vector& vector : ShortSHA256Vectors)
			{
				CAPTURE(vector.Message);
				CHECK(GetSHA256Hex(vector.Message) == vector.Digest);
				for (size_t split = 0; split <= vector.Message.size(); ++split)
				{
					CAPTURE(split);
					CHECK(GetSHA256Hex(vector.Message.substr(0, split), vector.Message.substr(split)) == vector.Digest);
				}
			}

			// 1,000,000 × "a": whole, byte by byte, in chunks that cross the block boundaries at every phase, and split
			// at every point of the first and the last block: the buffered length repeats every 64 bytes, so a split
			// anywhere else meets the same buffer states
			const std::string millionA(1000000, 'a');
			CHECK(GetSHA256Hex(millionA) == MillionADigest);

			SHA256 byteByByte;
			for (size_t index = 0; index < millionA.size(); ++index)
				byteByByte.Update(std::string_view(millionA).substr(index, 1));
			CHECK(ToHex(byteByByte.Finalize()) == MillionADigest);

			for (const size_t chunk : { size_t{ 3 }, size_t{ 55 }, size_t{ 56 }, size_t{ 63 }, size_t{ 64 },
					 size_t{ 65 }, size_t{ 127 }, size_t{ 1000 }, size_t{ 65536 } })
			{
				CAPTURE(chunk);
				SHA256 chunked;
				for (size_t offset = 0; offset < millionA.size(); offset += chunk)
					chunked.Update(std::string_view(millionA).substr(offset, chunk));
				CHECK(ToHex(chunked.Finalize()) == MillionADigest);
			}

			std::vector<size_t> splits;
			for (size_t split = 0; split <= 64; ++split)
			{
				splits.push_back(split);
				splits.push_back(millionA.size() - split);
			}
			for (const size_t split : splits)
			{
				CAPTURE(split);
				const std::string_view message = millionA;
				CHECK(GetSHA256Hex(message.substr(0, split), message.substr(split)) == MillionADigest);
			}
		}

		TEST_CASE("SHA256: Update and Finalize after Finalize assert")
		{
			SHA256 sha256;
			sha256.Update(std::string_view("abc"));
			const std::array<std::byte, SHA256::DigestSize> digest = sha256.Finalize();
			CHECK(ToHex(digest) == ShortSHA256Vectors[1].Digest);
			CHECK_THROWS_AS(sha256.Update(std::string_view("d")), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(sha256.Finalize()), Testing::AssertionFailure);
		}

		TEST_CASE("ToHex64: 16 lowercase digits that ParseHex64 reads back exactly")
		{
			CHECK(ToHex64(0) == "0000000000000000");
			CHECK(ToHex64(0x10000) == "0000000000010000");
			CHECK(ToHex64(0x0123456789abcdefu) == "0123456789abcdef");
			CHECK(ToHex64(UINT64_MAX) == "ffffffffffffffff");
			for (const uint64_t value : { uint64_t{ 0 }, uint64_t{ 1 }, uint64_t{ 0xfedcba9876543210u }, UINT64_MAX })
				CHECK(ParseHex64(ToHex64(value)) == value);

			CHECK(ParseHex64("0123456789ABCDEF") == std::nullopt);  // Upper case
			CHECK(ParseHex64("123456789abcdef") == std::nullopt);   // 15 digits
			CHECK(ParseHex64("00123456789abcdef") == std::nullopt); // 17 digits
			CHECK(ParseHex64("0123456789abcdeg") == std::nullopt);
			CHECK(ParseHex64("0x23456789abcdef") == std::nullopt);
			CHECK(ParseHex64(" 123456789abcdef") == std::nullopt);
			CHECK(ParseHex64("") == std::nullopt);

			const std::array<std::byte, 4> bytes = { std::byte{ 0x00 }, std::byte{ 0x0f }, std::byte{ 0xa0 },
				std::byte{ 0xff } };
			CHECK(ToHex(bytes) == "000fa0ff");
			CHECK(ToHex(std::span<const std::byte>()).empty());
		}
	}

}
