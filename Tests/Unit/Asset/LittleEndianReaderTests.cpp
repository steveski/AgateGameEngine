#include "oxpch.h"

#include "Onyx/Asset/Internal/LittleEndianReader.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace Onyx {

	namespace {

		// A u32, a NaN with a payload, a u64 and a u16, little-endian, then one spare byte
		constexpr std::array<std::byte, 19> Fields = { std::byte{ 0x01 }, std::byte{ 0x02 }, std::byte{ 0x03 },
			std::byte{ 0x04 }, std::byte{ 0x01 }, std::byte{ 0x00 }, std::byte{ 0xC0 }, std::byte{ 0x7F },
			std::byte{ 0x11 }, std::byte{ 0x22 }, std::byte{ 0x33 }, std::byte{ 0x44 }, std::byte{ 0x55 },
			std::byte{ 0x66 }, std::byte{ 0x77 }, std::byte{ 0x88 }, std::byte{ 0xFE }, std::byte{ 0xFF },
			std::byte{ 0xAA } };

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("LittleEndianReader: reads little-endian fields and stops at the end")
		{
			Utils::LittleEndianReader reader(Fields);
			CHECK(reader.ReadUInt32() == 0x04030201u);
			CHECK(std::bit_cast<uint32_t>(reader.ReadFloat()) == 0x7FC00001u);
			CHECK(reader.ReadUInt64() == 0x8877665544332211ull);
			CHECK(reader.ReadUInt16() == 0xFFFEu);
			CHECK(reader.GetOffset() == 18);
			CHECK(reader.GetRemainingSize() == 1);
			CHECK_FALSE(reader.IsOverrun());

			// A read past the end returns 0, keeps the cursor and marks the reader
			CHECK(reader.ReadUInt16() == 0);
			CHECK(reader.IsOverrun());
			CHECK(reader.GetOffset() == 18);
			CHECK(reader.GetRemainingSize() == 1);

			// Once overrun, every read returns 0, even one that would fit
			Utils::LittleEndianReader overrun(Fields);
			overrun.ReadUInt64();
			overrun.ReadUInt64();
			CHECK(overrun.ReadUInt32() == 0);
			CHECK(overrun.IsOverrun());
			CHECK(overrun.ReadUInt16() == 0);
			CHECK(overrun.GetOffset() == 16);
		}

		TEST_CASE("LittleEndianReader: a reader at an offset starts there, and one beyond the end is overrun")
		{
			Utils::LittleEndianReader atFloat(Fields, 4);
			CHECK(std::bit_cast<uint32_t>(atFloat.ReadFloat()) == 0x7FC00001u);
			CHECK_FALSE(atFloat.IsOverrun());

			Utils::LittleEndianReader atEnd(Fields, Fields.size());
			CHECK_FALSE(atEnd.IsOverrun());
			CHECK(atEnd.GetRemainingSize() == 0);
			CHECK(atEnd.ReadUInt16() == 0);
			CHECK(atEnd.IsOverrun());

			Utils::LittleEndianReader beyond(Fields, Fields.size() + 1);
			CHECK(beyond.IsOverrun());
			CHECK(beyond.GetOffset() == Fields.size());
			CHECK(beyond.GetRemainingSize() == 0);
			CHECK(beyond.ReadUInt32() == 0);

			Utils::LittleEndianReader empty({});
			CHECK(empty.ReadUInt64() == 0);
			CHECK(empty.IsOverrun());
		}
	}

}
