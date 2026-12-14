#include "oxpch.h"

#include "Onyx/Platform/SecureRandom.h"

// clang-format off: bcrypt.h needs the types that windows.h declares
#include <windows.h>
#include <bcrypt.h>
// clang-format on

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <span>

// BCryptGenRandom lives in bcrypt.dll; the static library's object asks every executable that links it for bcrypt.lib
#pragma comment(lib, "bcrypt.lib")

// SecureRandom::Fill on Windows (Design/Core.md §6): BCryptGenRandom with the system-preferred RNG, which needs no
// algorithm handle. Thread-safe.
namespace Onyx::SecureRandom {

	Result<void> Fill(std::span<std::byte> bytes)
	{
		size_t filled = 0;
		while (filled < bytes.size())
		{
			// BCryptGenRandom counts bytes in a ULONG
			const ULONG count = static_cast<ULONG>(std::min<size_t>(bytes.size() - filled, ULONG_MAX));
			const NTSTATUS status = ::BCryptGenRandom(
				nullptr, reinterpret_cast<PUCHAR>(bytes.data() + filled), count, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
			if (!BCRYPT_SUCCESS(status))
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("The OS random number generator (BCryptGenRandom) failed after {} of {} "
										   "bytes with NTSTATUS 0x{:08X}",
						filled, bytes.size(), static_cast<uint32_t>(status)) };
			}
			filled += count;
		}
		return {};
	}

}
