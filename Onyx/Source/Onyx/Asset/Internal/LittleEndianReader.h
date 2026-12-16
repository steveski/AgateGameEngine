#pragma once

#include "Onyx/Core/Base.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

// Little-endian field reads of the cooked formats and the .glb container (Design/Assets.md §4, §5). The value is
// assembled byte by byte, so it is the same on every host, and every read is bounds-checked, so a forged count or
// offset never reads outside the bytes. Module-private (Arch D28); pure; thread-compatible.
namespace Onyx::Utils {

	// A cursor over bytes, which must outlive it. Each read returns the field at the cursor and moves past it. A read
	// that would pass the end returns 0, leaves the cursor where it is and marks the reader overrun, after which every
	// read returns 0: callers check sizes first and IsOverrun once after a run of reads.
	class LittleEndianReader
	{
	public:
		// A cursor at offset; an offset beyond the end makes an overrun reader at the end
		explicit LittleEndianReader(std::span<const std::byte> bytes, size_t offset = 0)
			: m_Bytes(bytes),
			  m_Offset(offset <= bytes.size() ? offset : bytes.size()),
			  m_IsOverrun(offset > bytes.size())
		{}

		uint16_t ReadUInt16() { return static_cast<uint16_t>(Read(2)); }
		uint32_t ReadUInt32() { return static_cast<uint32_t>(Read(4)); }
		uint64_t ReadUInt64() { return Read(8); }
		// The IEEE 754 binary32 value of the next 4 bytes, NaN payloads included
		float ReadFloat() { return std::bit_cast<float>(ReadUInt32()); }

		// Bytes before the cursor
		size_t GetOffset() const { return m_Offset; }
		// Bytes from the cursor to the end
		size_t GetRemainingSize() const { return m_Bytes.size() - m_Offset; }
		// True once a read has failed, or when the reader started beyond the end
		bool IsOverrun() const { return m_IsOverrun; }
	private:
		// The size-byte little-endian value at the cursor (size <= 8)
		uint64_t Read(size_t size)
		{
			if (m_IsOverrun || size > m_Bytes.size() - m_Offset)
			{
				m_IsOverrun = true;
				return 0;
			}
			uint64_t value = 0;
			for (size_t index = 0; index < size; ++index)
				value |= static_cast<uint64_t>(std::to_integer<uint8_t>(m_Bytes[m_Offset + index])) << (8 * index);
			m_Offset += size;
			return value;
		}
	private:
		std::span<const std::byte> m_Bytes;
		size_t m_Offset = 0;
		bool m_IsOverrun = false;
	};

}
