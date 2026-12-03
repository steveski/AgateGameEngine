#pragma once

#include "Onyx/Core/Base.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Streaming hashes with byte-exact results on every host (Core.md §2.4). Each object is one computation owned by one
// thread; the free functions are thread-safe.
namespace Onyx {

	// FNV-1a 64 (StateHash, CommandsHash, sub-asset handles, CoverageDump.UniverseHash): offset basis
	// 0xcbf29ce484222325, prime 0x100000001b3, integers fed little-endian on every host
	class FNV1a64
	{
	public:
		static constexpr uint64_t OffsetBasis = 0xcbf29ce484222325;
		static constexpr uint64_t Prime = 0x100000001b3;

		// The raw bytes
		void Update(std::span<const std::byte> bytes);
		// The raw bytes of text, without a length
		void Update(std::string_view text);
		// The length as a little-endian u64, then the bytes, so concatenated strings stay unambiguous
		void UpdateString(std::string_view text);
		void UpdateUInt32(uint32_t value); // 4 bytes, little-endian
		void UpdateUInt64(uint64_t value); // 8 bytes, little-endian
		// The hash of everything fed so far; updating may continue
		uint64_t GetHash() const { return m_Hash; }
	private:
		uint64_t m_Hash = OffsetBasis;
	};

	// CRC-32 IEEE for paks and cooked-file headers: reflected polynomial 0xEDB88320, initial value and final XOR
	// 0xFFFFFFFF (slicing-by-8); "123456789" gives 0xcbf43926
	class CRC32
	{
	public:
		// The raw bytes
		void Update(std::span<const std::byte> bytes);
		void Update(std::string_view text); // The raw bytes of text
		// The CRC of everything fed so far; updating may continue
		uint32_t GetValue() const { return m_State ^ 0xFFFFFFFFu; }
	private:
		uint32_t m_State = 0xFFFFFFFFu;
	};

	// SHA-256 (FIPS 180-4) for cook keys and manifests
	class SHA256
	{
	public:
		static constexpr size_t DigestSize = 32;

		void Update(std::span<const std::byte> bytes); // Asserts that Finalize has not run
		void Update(std::string_view text);            // The raw bytes of text; asserts that Finalize has not run
		// The digest of everything fed; the object is spent afterwards (Update and Finalize assert)
		std::array<std::byte, DigestSize> Finalize();
	private:
		std::array<uint32_t, 8> m_State = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu,
			0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
		std::array<std::byte, 64> m_Block = {}; // Bytes of the current, incomplete block
		size_t m_BlockLength = 0;               // Valid bytes in m_Block
		uint64_t m_MessageLength = 0;           // Bytes fed so far
		bool m_Finalized = false;
	};

	// Lowercase hex, two digits per byte (cook keys: 64 characters for a SHA-256 digest)
	std::string ToHex(std::span<const std::byte> bytes);
	// 16 lowercase hex digits, zero-padded (UUIDs, handles, StateHash)
	std::string ToHex64(uint64_t value);
	// Exactly 16 lowercase hex digits ("^[0-9a-f]{16}$"), else nullopt
	std::optional<uint64_t> ParseHex64(std::string_view text);

}
