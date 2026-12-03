#include "oxpch.h"

#include "Onyx/Core/Random.h"

#include "Onyx/Core/Assert.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

namespace Onyx {

	namespace {

		// 2^-53: Value() keeps the top 53 bits, the precision of a double (Lua 5.4's I2d)
		constexpr double UnitScale = 0x1.0p-53;
		constexpr unsigned int UnitShift = 64 - 53;

		// Only assertions call it, and Dist compiles them out
		[[maybe_unused]] bool IsAllZero(const RandomState& state)
		{
			return state.Words[0] == 0 && state.Words[1] == 0 && state.Words[2] == 0 && state.Words[3] == 0;
		}

		// SplitMix64 (Steele, Lea, Flood 2014), the seeding that the xoshiro authors recommend
		uint64_t NextSplitMix64(uint64_t& counter)
		{
			counter += 0x9e3779b97f4a7c15u;
			uint64_t value = counter;
			value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9u;
			value = (value ^ (value >> 27u)) * 0x94d049bb133111ebu;
			return value ^ (value >> 31u);
		}

		// Lua 5.4's 'project' (lmathlib.c): maps the draw onto [0, span] without bias. A span of the form 2^b - 1
		// masks; any other masks with the smallest such value above it and draws again until the result fits.
		uint64_t Project(uint64_t draw, uint64_t span, Random& random)
		{
			if ((span & (span + 1)) == 0)
				return draw & span;
			uint64_t mask = span;
			mask |= mask >> 1u;
			mask |= mask >> 2u;
			mask |= mask >> 4u;
			mask |= mask >> 8u;
			mask |= mask >> 16u;
			mask |= mask >> 32u;
			while ((draw &= mask) > span)
				draw = random.NextUInt64();
			return draw;
		}

		// Integer's projection of an existing draw, shared with LuaMathRandom, which draws before it checks its
		// arguments. Unsigned arithmetic wraps exactly like Lua's lua_Unsigned.
		int64_t ProjectInteger(uint64_t draw, int64_t minimum, int64_t maximum, Random& random)
		{
			const uint64_t span = static_cast<uint64_t>(maximum) - static_cast<uint64_t>(minimum);
			return static_cast<int64_t>(Project(draw, span, random) + static_cast<uint64_t>(minimum));
		}

		double ToUnitInterval(uint64_t draw)
		{
			return static_cast<double>(draw >> UnitShift) * UnitScale;
		}

		std::optional<UUIDGenerator>& GetEditTimeGenerator()
		{
			static std::optional<UUIDGenerator> s_EditTimeGenerator;
			return s_EditTimeGenerator;
		}

	}

	Random::Random()
		: Random(0)
	{}

	Random::Random(uint64_t seed)
	{
		uint64_t counter = seed;
		for (uint64_t& word : m_State.Words)
			word = NextSplitMix64(counter);
		// SplitMix64 is a bijection of its counter, so at most one of four consecutive outputs is zero
		OX_CORE_ASSERT(!IsAllZero(m_State), "SplitMix64 produced an all-zero state from seed {}", seed);
	}

	Random Random::FromState(const RandomState& state)
	{
		Random random;
		random.SetState(state);
		return random;
	}

	uint64_t Random::NextUInt64()
	{
		// xoshiro256** 1.0 (Blackman, Vigna 2018)
		std::array<uint64_t, 4>& words = m_State.Words;
		const uint64_t result = std::rotl(words[1] * 5, 7) * 9;
		const uint64_t shifted = words[1] << 17u;
		words[2] ^= words[0];
		words[3] ^= words[1];
		words[1] ^= words[2];
		words[0] ^= words[3];
		words[2] ^= shifted;
		words[3] = std::rotl(words[3], 45);
		return result;
	}

	double Random::Value()
	{
		return ToUnitInterval(NextUInt64());
	}

	double Random::Range(double minimum, double maximum)
	{
		OX_CORE_ASSERT(minimum <= maximum, "Random::Range({}, {}) has an empty interval", minimum, maximum);
		const double fraction = Value();
		if (minimum == maximum)
			return minimum;
		const double span = maximum - minimum;
		// A span beyond the double range (minimum near -DBL_MAX, maximum near DBL_MAX) interpolates without overflow
		const double value =
			std::isfinite(span) ? minimum + span * fraction : minimum * (1.0 - fraction) + maximum * fraction;
		return value < maximum ? value : std::nextafter(maximum, minimum);
	}

	int64_t Random::Integer(int64_t minimum, int64_t maximum)
	{
		OX_CORE_ASSERT(minimum <= maximum, "Random::Integer({}, {}) has an empty interval", minimum, maximum);
		return ProjectInteger(NextUInt64(), minimum, maximum, *this);
	}

	void Random::SetState(const RandomState& state)
	{
		OX_CORE_ASSERT(!IsAllZero(state), "A xoshiro256** state cannot be all zero");
		m_State = state;
	}

	UUIDGenerator::UUIDGenerator(const RandomState& state)
		: m_Random(Random::FromState(state))
	{}

	UUID UUIDGenerator::Next()
	{
		// Values below FirstGenerated are the null UUID and the built-in handle range (Arch §9.1): draw again
		uint64_t value = m_Random.NextUInt64();
		while (value < AssetHandle::FirstGenerated)
			value = m_Random.NextUInt64();
		return UUID(value);
	}

	void UUIDGenerator::SetState(const RandomState& state)
	{
		m_Random.SetState(state);
	}

	void UUIDGenerator::InitializeEditTime(const RandomState& state)
	{
		GetEditTimeGenerator().emplace(state);
	}

	UUIDGenerator& UUIDGenerator::GetEditTime()
	{
		std::optional<UUIDGenerator>& generator = GetEditTimeGenerator();
		OX_CORE_ASSERT(generator.has_value(), "UUIDGenerator::GetEditTime before UUIDGenerator::InitializeEditTime");
		return *generator; // NOLINT(bugprone-unchecked-optional-access): asserted above
	}

	Result<std::variant<int64_t, double>> LuaMathRandom(Random& random, std::span<const int64_t> arguments)
	{
		using LuaNumber = std::variant<int64_t, double>;

		// lmathlib.c's math_random draws before it looks at its arguments, so a failed call advances the state too
		const uint64_t draw = random.NextUInt64();
		int64_t minimum = 1;
		int64_t maximum = 0;
		switch (arguments.size())
		{
			case 0:
				return LuaNumber(ToUnitInterval(draw));
			case 1:
				maximum = arguments[0];
				if (maximum == 0)
					return LuaNumber(static_cast<int64_t>(draw)); // math.random(0): all 64 bits
				break;
			case 2:
				minimum = arguments[0];
				maximum = arguments[1];
				break;
			default:
				return Error{ .Code = ErrorCode::InvalidArgument, .Message = "wrong number of arguments" };
		}
		if (minimum > maximum)
			return Error{ .Code = ErrorCode::InvalidArgument, .Message = "interval is empty" };
		return LuaNumber(ProjectInteger(draw, minimum, maximum, random));
	}

}
