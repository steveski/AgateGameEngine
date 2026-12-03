#include "oxpch.h"

#include "Onyx/Core/Buffer.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		bool IsAligned(const std::byte* data)
		{
			return reinterpret_cast<uintptr_t>(data) % 16 == 0;
		}

		// An aggregate with a Buffer member, which takes "= {}" (CodeStyle §4)
		struct Readback
		{
			uint32_t Width = 0;
			Buffer Pixels = {};
		};

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Buffer: a moved-from buffer is empty")
		{
			Buffer source = Buffer::Copy(std::string_view("Onyx"));
			REQUIRE(source.GetSize() == 4);
			CHECK(source.GetText() == "Onyx");
			const std::byte* data = source.GetBytes().data();

			Buffer moved(std::move(source));
			CHECK(moved.GetText() == "Onyx");
			CHECK(moved.GetBytes().data() == data);
			Buffer assigned;
			assigned = std::move(moved);
			CHECK(assigned.GetText() == "Onyx");
			CHECK(assigned.GetBytes().data() == data);

			// NOLINTBEGIN(bugprone-use-after-move): the moved-from state is what this case checks
			CHECK(source.GetSize() == 0);
			CHECK(source.GetBytes().empty());
			CHECK(source.GetText().empty());
			CHECK(moved.GetSize() == 0);
			CHECK(moved.GetBytes().empty());
			CHECK(moved.GetText().empty());
			// NOLINTEND(bugprone-use-after-move)

			// Moving into a buffer that owns bytes releases them
			Buffer target(64);
			target = std::move(assigned);
			CHECK(target.GetText() == "Onyx");
		}

		TEST_CASE("Buffer: copies own their bytes, aligned to 16")
		{
			const std::array<std::byte, 5> bytes = { std::byte{ 1 }, std::byte{ 2 }, std::byte{ 3 }, std::byte{ 4 },
				std::byte{ 5 } };
			const Buffer copy = Buffer::Copy(std::span<const std::byte>(bytes));
			REQUIRE(copy.GetSize() == bytes.size());
			CHECK(copy.GetBytes().data() != bytes.data());
			CHECK(std::equal(bytes.begin(), bytes.end(), copy.GetBytes().begin()));
			CHECK(IsAligned(copy.GetBytes().data()));

			Buffer sized(100);
			CHECK(sized.GetSize() == 100);
			CHECK(IsAligned(sized.GetBytes().data()));
			sized.GetBytes()[99] = std::byte{ 7 };
			CHECK(sized.GetBytes()[99] == std::byte{ 7 });

			// Empty buffers: default, zero-sized and copies of nothing
			const Buffer empty;
			CHECK(empty.GetSize() == 0);
			CHECK(empty.GetText().empty());
			CHECK(Buffer(0).GetBytes().empty());
			CHECK(Buffer::Copy(std::span<const std::byte>()).GetSize() == 0);
			CHECK(Buffer::Copy(std::string_view()).GetSize() == 0);

			const Readback readback = { .Width = 2 };
			CHECK(readback.Pixels.GetSize() == 0);
		}
	}

}
