#include "oxpch.h"

#include "Onyx/Core/Hash.h"

#include "Onyx/Core/Assert.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		constexpr std::string_view HexDigits = "0123456789abcdef";

		// CRC-32 IEEE, reflected: table 0 is the classic byte table; table k advances a byte through k more zero bytes,
		// so eight bytes fold into one lookup each (slicing-by-8)
		constexpr uint32_t CRC32Polynomial = 0xEDB88320u;
		constexpr size_t CRC32SliceCount = 8;

		using CRC32Tables = std::array<std::array<uint32_t, 256>, CRC32SliceCount>;

		constexpr CRC32Tables MakeCRC32Tables()
		{
			CRC32Tables tables = {};
			for (uint32_t byte = 0; byte < 256; ++byte)
			{
				uint32_t crc = byte;
				for (int bit = 0; bit < 8; ++bit)
					crc = (crc & 1u) != 0 ? (crc >> 1u) ^ CRC32Polynomial : crc >> 1u;
				tables[0][byte] = crc;
			}
			for (size_t slice = 1; slice < CRC32SliceCount; ++slice)
			{
				for (size_t byte = 0; byte < 256; ++byte)
				{
					const uint32_t previous = tables[slice - 1][byte];
					tables[slice][byte] = (previous >> 8u) ^ tables[0][previous & 0xFFu];
				}
			}
			return tables;
		}

		constexpr CRC32Tables CRC32Table = MakeCRC32Tables();

		// Little-endian on every host, so the slices read the same bytes everywhere
		uint32_t LoadUInt32LittleEndian(const std::byte* bytes)
		{
			return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8u)
				| (static_cast<uint32_t>(bytes[2]) << 16u) | (static_cast<uint32_t>(bytes[3]) << 24u);
		}

		// SHA-256 (FIPS 180-4 §4.2.2, §6.2): the first 32 bits of the fractional parts of the cube roots of the first
		// 64 primes
		constexpr std::array<uint32_t, 64> SHA256RoundConstants = { 0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
			0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
			0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
			0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
			0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
			0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
			0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
			0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
			0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u };

		constexpr size_t SHA256BlockSize = 64;
		constexpr size_t SHA256LengthOffset = SHA256BlockSize - 8; // The message length fills a block's last 8 bytes

		uint32_t LoadUInt32BigEndian(const std::byte* bytes)
		{
			return (static_cast<uint32_t>(bytes[0]) << 24u) | (static_cast<uint32_t>(bytes[1]) << 16u)
				| (static_cast<uint32_t>(bytes[2]) << 8u) | static_cast<uint32_t>(bytes[3]);
		}

		// Folds one 64-byte block into state (FIPS 180-4 §6.2.2)
		void ProcessSHA256Block(std::array<uint32_t, 8>& state, const std::byte* block)
		{
			std::array<uint32_t, 64> schedule = {};
			for (size_t index = 0; index < 16; ++index)
				schedule[index] = LoadUInt32BigEndian(block + index * 4);
			for (size_t index = 16; index < 64; ++index)
			{
				const uint32_t previous15 = schedule[index - 15];
				const uint32_t previous2 = schedule[index - 2];
				const uint32_t sigma0 = std::rotr(previous15, 7) ^ std::rotr(previous15, 18) ^ (previous15 >> 3u);
				const uint32_t sigma1 = std::rotr(previous2, 17) ^ std::rotr(previous2, 19) ^ (previous2 >> 10u);
				schedule[index] = schedule[index - 16] + sigma0 + schedule[index - 7] + sigma1;
			}

			uint32_t a = state[0];
			uint32_t b = state[1];
			uint32_t c = state[2];
			uint32_t d = state[3];
			uint32_t e = state[4];
			uint32_t f = state[5];
			uint32_t g = state[6];
			uint32_t h = state[7];
			for (size_t index = 0; index < 64; ++index)
			{
				const uint32_t sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
				const uint32_t choice = (e & f) ^ (~e & g);
				const uint32_t temporary1 = h + sum1 + choice + SHA256RoundConstants[index] + schedule[index];
				const uint32_t sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
				const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
				const uint32_t temporary2 = sum0 + majority;
				h = g;
				g = f;
				f = e;
				e = d + temporary1;
				d = c;
				c = b;
				b = a;
				a = temporary1 + temporary2;
			}
			state[0] += a;
			state[1] += b;
			state[2] += c;
			state[3] += d;
			state[4] += e;
			state[5] += f;
			state[6] += g;
			state[7] += h;
		}

		std::span<const std::byte> GetBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

	}

	void FNV1a64::Update(std::span<const std::byte> bytes)
	{
		uint64_t hash = m_Hash;
		for (const std::byte byte : bytes)
		{
			hash ^= static_cast<uint64_t>(byte);
			hash *= Prime;
		}
		m_Hash = hash;
	}

	void FNV1a64::Update(std::string_view text)
	{
		Update(GetBytes(text));
	}

	void FNV1a64::UpdateString(std::string_view text)
	{
		UpdateUInt64(static_cast<uint64_t>(text.size()));
		Update(text);
	}

	void FNV1a64::UpdateUInt32(uint32_t value)
	{
		std::array<std::byte, 4> bytes = {};
		for (size_t index = 0; index < bytes.size(); ++index)
			bytes[index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
		Update(bytes);
	}

	void FNV1a64::UpdateUInt64(uint64_t value)
	{
		std::array<std::byte, 8> bytes = {};
		for (size_t index = 0; index < bytes.size(); ++index)
			bytes[index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
		Update(bytes);
	}

	void CRC32::Update(std::span<const std::byte> bytes)
	{
		uint32_t crc = m_State;
		const std::byte* data = bytes.data();
		size_t remaining = bytes.size();
		while (remaining >= CRC32SliceCount)
		{
			const uint32_t low = LoadUInt32LittleEndian(data) ^ crc;
			const uint32_t high = LoadUInt32LittleEndian(data + 4);
			crc = CRC32Table[7][low & 0xFFu] ^ CRC32Table[6][(low >> 8u) & 0xFFu] ^ CRC32Table[5][(low >> 16u) & 0xFFu]
				^ CRC32Table[4][low >> 24u] ^ CRC32Table[3][high & 0xFFu] ^ CRC32Table[2][(high >> 8u) & 0xFFu]
				^ CRC32Table[1][(high >> 16u) & 0xFFu] ^ CRC32Table[0][high >> 24u];
			data += CRC32SliceCount;
			remaining -= CRC32SliceCount;
		}
		for (; remaining > 0; --remaining, ++data)
			crc = (crc >> 8u) ^ CRC32Table[0][(crc ^ static_cast<uint32_t>(*data)) & 0xFFu];
		m_State = crc;
	}

	void CRC32::Update(std::string_view text)
	{
		Update(GetBytes(text));
	}

	void SHA256::Update(std::span<const std::byte> bytes)
	{
		OX_CORE_ASSERT(!m_Finalized, "SHA256::Update after Finalize");
		m_MessageLength += bytes.size();

		size_t offset = 0;
		if (m_BlockLength > 0)
		{
			// Complete the buffered block first
			const size_t count = std::min(bytes.size(), SHA256BlockSize - m_BlockLength);
			std::copy_n(bytes.data(), count, m_Block.data() + m_BlockLength);
			m_BlockLength += count;
			offset = count;
			if (m_BlockLength < SHA256BlockSize)
				return;
			ProcessSHA256Block(m_State, m_Block.data());
			m_BlockLength = 0;
		}
		for (; bytes.size() - offset >= SHA256BlockSize; offset += SHA256BlockSize)
			ProcessSHA256Block(m_State, bytes.data() + offset);

		const size_t rest = bytes.size() - offset;
		std::copy_n(bytes.data() + offset, rest, m_Block.data());
		m_BlockLength = rest;
	}

	void SHA256::Update(std::string_view text)
	{
		Update(GetBytes(text));
	}

	std::array<std::byte, SHA256::DigestSize> SHA256::Finalize()
	{
		OX_CORE_ASSERT(!m_Finalized, "SHA256::Finalize ran twice");
		m_Finalized = true;

		// Padding (FIPS 180-4 §5.1.1): one 1 bit, zeros up to 8 bytes before a block end, the bit length big-endian
		const uint64_t bitLength = m_MessageLength * 8;
		m_Block[m_BlockLength++] = std::byte{ 0x80 };
		if (m_BlockLength > SHA256LengthOffset)
		{
			std::fill(m_Block.begin() + static_cast<std::ptrdiff_t>(m_BlockLength), m_Block.end(), std::byte{ 0 });
			ProcessSHA256Block(m_State, m_Block.data());
			m_BlockLength = 0;
		}
		std::fill(m_Block.begin() + static_cast<std::ptrdiff_t>(m_BlockLength),
			m_Block.begin() + static_cast<std::ptrdiff_t>(SHA256LengthOffset), std::byte{ 0 });
		for (size_t index = 0; index < 8; ++index)
			m_Block[SHA256LengthOffset + index] = static_cast<std::byte>((bitLength >> (56 - 8 * index)) & 0xFFu);
		ProcessSHA256Block(m_State, m_Block.data());
		m_BlockLength = 0;

		std::array<std::byte, DigestSize> digest = {};
		for (size_t word = 0; word < m_State.size(); ++word)
		{
			for (size_t byte = 0; byte < 4; ++byte)
				digest[word * 4 + byte] = static_cast<std::byte>((m_State[word] >> (24 - 8 * byte)) & 0xFFu);
		}
		return digest;
	}

	std::string ToHex(std::span<const std::byte> bytes)
	{
		std::string text;
		text.reserve(bytes.size() * 2);
		for (const std::byte byte : bytes)
		{
			const auto value = static_cast<uint8_t>(byte);
			text += HexDigits[value >> 4u];
			text += HexDigits[value & 0x0Fu];
		}
		return text;
	}

	std::string ToHex64(uint64_t value)
	{
		std::string text(16, '0');
		for (size_t index = 0; index < text.size(); ++index)
			text[text.size() - 1 - index] = HexDigits[(value >> (4 * index)) & 0x0Fu];
		return text;
	}

	std::optional<uint64_t> ParseHex64(std::string_view text)
	{
		if (text.size() != 16)
			return std::nullopt;
		uint64_t value = 0;
		for (const char character : text)
		{
			// Lowercase digits only: the position in HexDigits is the digit's value
			const size_t digit = HexDigits.find(character);
			if (digit == std::string_view::npos)
				return std::nullopt;
			value = (value << 4u) | digit;
		}
		return value;
	}

}
