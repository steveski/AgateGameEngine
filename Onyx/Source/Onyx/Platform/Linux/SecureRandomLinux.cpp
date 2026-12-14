#include "oxpch.h"

#include "Onyx/Platform/SecureRandom.h"

#include <sys/random.h>
#include <sys/types.h>

#include <cerrno>
#include <cstddef>
#include <span>
#include <system_error>

// SecureRandom::Fill on Linux (Design/Core.md §6): getrandom(2) from the kernel's CSPRNG, which blocks only until the
// pool is initialized at boot. Thread-safe.
namespace Onyx::SecureRandom {

	Result<void> Fill(std::span<std::byte> bytes)
	{
		size_t filled = 0;
		while (filled < bytes.size())
		{
			// A request above 256 bytes may return fewer bytes, or fail with EINTR, when a signal arrives
			const ssize_t count = ::getrandom(bytes.data() + filled, bytes.size() - filled, 0);
			if (count > 0)
			{
				filled += static_cast<size_t>(count);
				continue;
			}
			if (count < 0 && errno == EINTR)
				continue;
			const int error = count < 0 ? errno : EIO;
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("The OS random number generator (getrandom) failed after {} of {} bytes: {}",
					filled, bytes.size(), std::generic_category().message(error)) };
		}
		return {};
	}

}
