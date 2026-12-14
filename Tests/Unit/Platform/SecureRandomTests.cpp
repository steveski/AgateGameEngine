#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/SecureRandom.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Platform's SecureRandom.h (Design/Core.md §3.3, §9). The draws are not reproducible by design; every check holds
// except with a probability below 2^-1000, so the cases are deterministic in effect.
namespace Onyx {

	namespace {

		bool HasNonZeroByte(std::span<const std::byte> bytes)
		{
			return std::any_of(bytes.begin(), bytes.end(), [](std::byte byte) { return byte != std::byte{ 0 }; });
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("SecureRandom: two 1 MiB draws differ and are not all zero")
		{
			constexpr size_t DrawBytes = size_t{ 1024 } * 1024;
			std::vector<std::byte> first(DrawBytes);
			std::vector<std::byte> second(DrawBytes);
			REQUIRE(SecureRandom::Fill(first).IsOk());
			REQUIRE(SecureRandom::Fill(second).IsOk());
			CHECK(first != second);
			CHECK(HasNonZeroByte(first));
			CHECK(HasNonZeroByte(second));
			// Nothing to fill is no error
			CHECK(SecureRandom::Fill({}).IsOk());
		}

		TEST_CASE("SecureRandom: GenerateRandomState draws a state that is not all zero")
		{
			const Result<RandomState> first = SecureRandom::GenerateRandomState();
			const Result<RandomState> second = SecureRandom::GenerateRandomState();
			REQUIRE(first.IsOk());
			REQUIRE(second.IsOk());
			CHECK(first.GetValue() != second.GetValue());
			CHECK(HasNonZeroByte(std::as_bytes(std::span(first.GetValue().Words))));
			// The state drives Core's generator
			Random random;
			random.SetState(first.GetValue());
			CHECK(random.GetState() == first.GetValue());
		}
	}

}
