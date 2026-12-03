#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Log.h"

#include <cstdint>

// What LogRing::log stamps on an entry besides its Seq (Core.md §2.2). Log owns these values (Log.cpp) and the ring
// reads them on the logging thread, so Log.h needs no public accessor for them.
namespace Onyx::Detail {

	// Steady-clock milliseconds since Log::Init, or since the log's first use before Init. Thread-safe.
	uint64_t GetLogTimeMs();
	// The value of the latest Log::SetFrame call, 0 before any. Thread-safe.
	uint64_t GetLogFrame();
	// The context of the Log::WriteWithContext call that runs on this thread, or nullptr outside one
	const LogContext* GetThreadLogContext();

}
