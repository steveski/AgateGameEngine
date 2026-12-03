#include "oxpch.h"

#include "Onyx/Platform/SecureRandom.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the OS random number generator. Both functions report Unsupported; there is never a PRNG fallback.
namespace Onyx::SecureRandom {

	namespace {

		// The result of every stubbed operation
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform random number generator is a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	Result<void> Fill(std::span<std::byte> bytes)
	{
		return MakeStubError(fmt::format("SecureRandom::Fill({} bytes)", bytes.size()));
	}

	Result<RandomState> GenerateRandomState()
	{
		return MakeStubError("SecureRandom::GenerateRandomState()");
	}

}
