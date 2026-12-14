#include "oxpch.h"

#include "Onyx/Platform/SecureRandom.h"

#include <stdlib.h>

#include <cstddef>
#include <span>

// SecureRandom::Fill on macOS (Design/Core.md §6): arc4random_buf, the kernel-seeded CSPRNG of libSystem, which cannot
// fail and needs no file descriptor. Thread-safe.
namespace Onyx::SecureRandom {

	Result<void> Fill(std::span<std::byte> bytes)
	{
		if (!bytes.empty())
			::arc4random_buf(bytes.data(), bytes.size());
		return {};
	}

}
