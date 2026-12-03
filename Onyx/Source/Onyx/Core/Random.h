#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <array>
#include <cstdint>
#include <span>
#include <variant>

// Deterministic random numbers (Arch §14, Core.md C2): one xoshiro256** generator with SplitMix64 seeding serves the
// session RNG, the UUID generators and Lua's math.random. Every result depends only on the generator's state.
namespace Onyx {

	// The four state words of a xoshiro256** generator; never all zero in a generator
	struct RandomState
	{
		std::array<uint64_t, 4> Words = {};

		bool operator==(const RandomState& other) const = default;
	};

	// xoshiro256** with Onyx-written distributions (std::*_distribution differs between standard libraries, Arch §14).
	// One instance per owner: the session RNG behind Lua's Random and math.random, the UUID generators. Main thread
	// (no locking).
	class Random
	{
	public:
		// The state of Random(0). Not explicit, so a Random member of an aggregate takes "= {}" (CodeStyle §4).
		Random();
		// The state is four SplitMix64 outputs of seed
		explicit Random(uint64_t seed);
		// Resumes a recorded state; asserts that it is not all zero
		static Random FromState(const RandomState& state);

		// The next raw xoshiro256** output
		uint64_t NextUInt64();
		// [0, 1): (NextUInt64() >> 11) * 2^-53, as Lua 5.4's math.random()
		double Value();
		// [minimum, maximum) from one Value(), clamped below maximum; minimum == maximum returns minimum. Asserts
		// minimum <= maximum (Lua callers check first).
		double Range(double minimum, double maximum);
		// Uniform in [minimum, maximum], both inclusive, without bias: lmathlib.c's 'project' rejection, so
		// math.random(m, n) equals Integer(m, n) on one state. Asserts minimum <= maximum (Lua callers check first).
		int64_t Integer(int64_t minimum, int64_t maximum);

		// The state, a StateHash input (Runtime.md §6)
		RandomState GetState() const { return m_State; }
		// Continues from state; asserts that it is not all zero
		void SetState(const RandomState& state);
	private:
		RandomState m_State = {};
	};

	// Draws entity and asset UUIDs from a Random: never null and never below AssetHandle::FirstGenerated (the built-in
	// handle range, Arch §9.1), redrawing until a value qualifies. Depends only on its state. Main thread.
	class UUIDGenerator
	{
	public:
		// Asserts that state is not all zero (runtime generators: Random(seed ^ salt).GetState(), Runtime.md §5)
		explicit UUIDGenerator(const RandomState& state);

		// The next UUID: draws until a value is at least AssetHandle::FirstGenerated
		UUID Next();
		// The state, a StateHash input (Runtime.md §6)
		RandomState GetState() const { return m_Random.GetState(); }
		// Continues from state; asserts that it is not all zero
		void SetState(const RandomState& state);

		// Seeds the process's edit-time generator (editor, importers, tools): SecureRandom::GenerateRandomState() at
		// startup, a fixed state in tests and with --uuid-seed (Arch §16.1). Calling it again reseeds. Main thread.
		static void InitializeEditTime(const RandomState& state);
		// The edit-time generator; asserts that InitializeEditTime ran. Main thread.
		static UUIDGenerator& GetEditTime();
	private:
		Random m_Random;
	};

	// Lua 5.4's math.random on random (Arch §11.1), argument for argument: () → Value(); (0) → all 64 bits of
	// NextUInt64() as an integer; (m) → Integer(1, m); (m, n) → Integer(m, n). Draws once before checking the
	// arguments, like lmathlib.c, so failed calls advance the state identically; errors are InvalidArgument with Lua's
	// messages "interval is empty" and "wrong number of arguments".
	Result<std::variant<int64_t, double>> LuaMathRandom(Random& random, std::span<const int64_t> arguments);

}
