#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <span>

// The OS's cryptographically secure random number generator (Core.md §3.3, §6): getrandom (looping on EINTR and short
// reads), BCryptGenRandom with BCRYPT_USE_SYSTEM_PREFERRED_RNG, arc4random_buf. There is never a PRNG fallback: a
// failure is an IOError. Thread-safe. Lua and RPC never reach it; the deterministic generators are Core's Random and
// UUIDGenerator (Arch §14).
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then both functions return Unsupported.
namespace Onyx::SecureRandom {

	// Fills bytes with OS random bytes (the automation session token, Automation.md §10.3)
	Result<void> Fill(std::span<std::byte> bytes);
	// A xoshiro256** state from Fill, redrawn while all four words are zero: the seed of the edit-time UUIDGenerator
	// (UUIDGenerator::InitializeEditTime, Core.md §2.4)
	Result<RandomState> GenerateRandomState();

}
