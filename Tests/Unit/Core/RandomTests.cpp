#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <span>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		constexpr uint64_t TestSeed = 1234;

		// The xoshiro256** reference state of the C reference implementation's documentation
		constexpr RandomState ReferenceState = { { 1, 2, 3, 4 } };

		Result<std::variant<int64_t, double>> CallLuaMathRandom(
			Random& random, std::initializer_list<int64_t> arguments)
		{
			const std::vector<int64_t> values(arguments);
			return LuaMathRandom(random, std::span<const int64_t>(values));
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Random: state {1,2,3,4} yields 11520, 0, 1509978240, 1215971899390074240")
		{
			Random random = Random::FromState(ReferenceState);
			CHECK(random.GetState() == ReferenceState);
			CHECK(random.NextUInt64() == 11520u);
			CHECK(random.NextUInt64() == 0u);
			CHECK(random.NextUInt64() == 1509978240u);
			CHECK(random.NextUInt64() == 1215971899390074240u);
		}

		TEST_CASE("Random: seeds expand through SplitMix64")
		{
			// SplitMix64's first outputs for seed 0 (its reference implementation), the state of Random() too
			const RandomState zero = Random(0).GetState();
			CHECK(zero.Words[0] == 0xe220a8397b1dcdafu);
			CHECK(zero.Words[1] == 0x6e789e6aa1b965f4u);
			CHECK(zero.Words[2] == 0x06c45d188009454fu);
			CHECK(zero.Words[3] == 0xf88bb8a8724c81ecu);
			CHECK(Random().GetState() == zero);

			Random first(TestSeed);
			Random second(TestSeed);
			for (int draw = 0; draw < 1000; ++draw)
				CHECK(first.NextUInt64() == second.NextUInt64());
			CHECK(Random(TestSeed).GetState() != Random(TestSeed + 1).GetState());

			CHECK_THROWS_AS(static_cast<void>(Random::FromState(RandomState{})), Testing::AssertionFailure);
		}

		TEST_CASE("Random: SetState resumes the sequence")
		{
			Random random(TestSeed);
			for (int draw = 0; draw < 17; ++draw)
				static_cast<void>(random.NextUInt64());
			const RandomState saved = random.GetState();
			std::vector<uint64_t> expected;
			expected.reserve(100);
			for (int draw = 0; draw < 100; ++draw)
				expected.push_back(random.NextUInt64());

			random.SetState(saved);
			for (const uint64_t value : expected)
				CHECK(random.NextUInt64() == value);

			Random resumed = Random::FromState(saved);
			for (const uint64_t value : expected)
				CHECK(resumed.NextUInt64() == value);

			CHECK_THROWS_AS(random.SetState(RandomState{}), Testing::AssertionFailure);
		}

		TEST_CASE("Random: Integer over 6 buckets passes chi-square at 1,000,000 draws")
		{
			constexpr size_t BucketCount = 6;
			constexpr size_t DrawCount = 1000000;
			// The chi-square quantile of 5 degrees of freedom at p = 0.001: a fair die exceeds it once in 1,000 seeds
			constexpr double CriticalValue = 20.515;

			Random random(TestSeed);
			std::array<size_t, BucketCount> counts = {};
			for (size_t draw = 0; draw < DrawCount; ++draw)
			{
				const int64_t value = random.Integer(1, 6);
				REQUIRE(value >= 1);
				REQUIRE(value <= 6);
				++counts[static_cast<size_t>(value - 1)];
			}
			const double expected = static_cast<double>(DrawCount) / static_cast<double>(BucketCount);
			double chiSquare = 0.0;
			for (const size_t count : counts)
			{
				const double difference = static_cast<double>(count) - expected;
				chiSquare += difference * difference / expected;
			}
			CAPTURE(chiSquare);
			CHECK(chiSquare < CriticalValue);
		}

		TEST_CASE("Random: Value, Range and Integer bounds")
		{
			Random random(TestSeed);
			for (int draw = 0; draw < 10000; ++draw)
			{
				const double value = random.Value();
				CHECK(value >= 0.0);
				CHECK(value < 1.0);
				const double ranged = random.Range(-2.5, 7.5);
				CHECK(ranged >= -2.5);
				CHECK(ranged < 7.5);
				const int64_t integer = random.Integer(-3, 3);
				CHECK(integer >= -3);
				CHECK(integer <= 3);
			}

			// Value keeps the top 53 bits: the reference state's fourth draw
			Random reference = Random::FromState(ReferenceState);
			for (int draw = 0; draw < 3; ++draw)
				static_cast<void>(reference.NextUInt64());
			CHECK(reference.Value() == static_cast<double>(1215971899390074240u >> 11u) * 0x1.0p-53);

			// minimum == maximum returns it after one draw; the full range and a single value work
			Random first(TestSeed);
			Random second(TestSeed);
			CHECK(first.Range(4.0, 4.0) == 4.0);
			static_cast<void>(second.NextUInt64());
			CHECK(first.GetState() == second.GetState());
			CHECK(first.Integer(9, 9) == 9);
			const double huge = first.Range(-std::numeric_limits<double>::max(), std::numeric_limits<double>::max());
			CHECK(std::isfinite(huge));
			static_cast<void>(first.Integer(std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()));

			CHECK_THROWS_AS(static_cast<void>(first.Range(1.0, 0.0)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(first.Integer(1, 0)), Testing::AssertionFailure);
		}

		TEST_CASE("UUIDGenerator: same state same sequence, never below 0x10000")
		{
			// The reference state's first two draws (11520 and 0) are below 0x10000, so Next draws a third
			UUIDGenerator reference(ReferenceState);
			CHECK(reference.Next().GetValue() == 1509978240u);

			const RandomState state = Random(TestSeed).GetState();
			UUIDGenerator first(state);
			UUIDGenerator second(state);
			for (int draw = 0; draw < 10000; ++draw)
			{
				const UUID uuid = first.Next();
				CHECK(uuid == second.Next());
				CHECK(uuid.GetValue() >= AssetHandle::FirstGenerated);
			}
			CHECK(first.GetState() == second.GetState());

			// The state resumes the sequence
			const RandomState saved = first.GetState();
			const UUID next = first.Next();
			second.SetState(saved);
			CHECK(second.Next() == next);

			UUIDGenerator::InitializeEditTime(state);
			UUIDGenerator fresh(state);
			CHECK(UUIDGenerator::GetEditTime().Next() == fresh.Next());

			CHECK_THROWS_AS(UUIDGenerator(RandomState{}), Testing::AssertionFailure);
			CHECK_THROWS_AS(second.SetState(RandomState{}), Testing::AssertionFailure);
		}

		TEST_CASE("LuaMathRandom: argument forms, empty interval, pre-check draw")
		{
			Random random(TestSeed);

			// () is Value()
			Random copy = random;
			Result<std::variant<int64_t, double>> result = CallLuaMathRandom(random, {});
			REQUIRE(result.IsOk());
			REQUIRE(std::holds_alternative<double>(result.GetValue()));
			CHECK(std::get<double>(result.GetValue()) == copy.Value());
			CHECK(random.GetState() == copy.GetState());

			// (0) is all 64 bits as an integer
			copy = random;
			result = CallLuaMathRandom(random, { 0 });
			REQUIRE(result.IsOk());
			REQUIRE(std::holds_alternative<int64_t>(result.GetValue()));
			CHECK(std::get<int64_t>(result.GetValue()) == static_cast<int64_t>(copy.NextUInt64()));

			// (m) is Integer(1, m) and (m, n) is Integer(m, n), draw for draw
			for (int call = 0; call < 1000; ++call)
			{
				copy = random;
				result = CallLuaMathRandom(random, { 6 });
				REQUIRE(result.IsOk());
				CHECK(std::get<int64_t>(result.GetValue()) == copy.Integer(1, 6));
				CHECK(random.GetState() == copy.GetState());

				copy = random;
				result = CallLuaMathRandom(random, { -3, 1000 });
				REQUIRE(result.IsOk());
				CHECK(std::get<int64_t>(result.GetValue()) == copy.Integer(-3, 1000));
				CHECK(random.GetState() == copy.GetState());
			}
			// The whole int64 range masks nothing: the draw plus the minimum, wrapping like lua_Unsigned
			copy = random;
			constexpr int64_t Lowest = std::numeric_limits<int64_t>::min();
			result = CallLuaMathRandom(random, { Lowest, std::numeric_limits<int64_t>::max() });
			REQUIRE(result.IsOk());
			CHECK(std::get<int64_t>(result.GetValue())
				== static_cast<int64_t>(copy.NextUInt64() + static_cast<uint64_t>(Lowest)));

			// Failed calls fail with Lua's messages and still draw once, as lmathlib.c does
			copy = random;
			result = CallLuaMathRandom(random, { 5, 1 });
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(result.GetError().Message == "interval is empty");
			static_cast<void>(copy.NextUInt64());
			CHECK(random.GetState() == copy.GetState());

			result = CallLuaMathRandom(random, { -1 });
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Message == "interval is empty");
			static_cast<void>(copy.NextUInt64());
			CHECK(random.GetState() == copy.GetState());

			result = CallLuaMathRandom(random, { 1, 2, 3 });
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(result.GetError().Message == "wrong number of arguments");
			static_cast<void>(copy.NextUInt64());
			CHECK(random.GetState() == copy.GetState());
		}
	}

}
