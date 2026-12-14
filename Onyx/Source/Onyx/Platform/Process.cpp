#include "oxpch.h"

#include "Onyx/Platform/Process.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

// The OS-independent part of Process.h (Design/Core.md §3.3): RunProcess on top of Process. The OS parts live in
// Platform/Posix/ProcessPosix.cpp with Platform/{Linux,MacOS}/Process<OS>.cpp, and Platform/Windows/ProcessWindows.cpp.
namespace Onyx {

	namespace {

		using SteadyClock = std::chrono::steady_clock;

		// RunProcess waits in Pump calls of at most this length, so it checks its deadline while output arrives
		constexpr uint32_t MaxPumpWaitMs = 1000;

	}

	Result<ProcessResult> RunProcess(const ProcessSpecification& specification, uint32_t timeoutMs)
	{
		Result<Scope<Process>> started = Process::Start(specification);
		if (!started.IsOk())
			return started.GetError();
		Process& process = *started.GetValue();
		process.CloseStdin();

		const SteadyClock::time_point deadline = SteadyClock::now() + std::chrono::milliseconds(timeoutMs);
		bool hasTimedOut = false;
		while (true)
		{
			uint32_t waitMs = MaxPumpWaitMs;
			if (timeoutMs != 0)
			{
				const SteadyClock::duration remaining = deadline - SteadyClock::now();
				if (remaining <= SteadyClock::duration::zero())
				{
					hasTimedOut = true;
					break;
				}
				const auto remainingMs = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
				waitMs = static_cast<uint32_t>(std::min<decltype(remainingMs)>(remainingMs, MaxPumpWaitMs));
			}
			if (process.Pump(waitMs))
				break;
		}
		if (hasTimedOut)
		{
			// The killed tree ends at once, and Pump ends a killed child's pipes once it has reaped it
			process.Kill();
			while (!process.Pump(MaxPumpWaitMs))
			{
			}
		}

		const std::optional<ProcessExit> exit = process.GetExit();
		OX_CORE_ASSERT(exit.has_value(), "Pump reported the end of \"{}\" without its exit", specification.Executable);
		ProcessResult result;
		result.Exit = hasTimedOut ? ProcessExit{ .Kind = ProcessExitKind::TimedOut } : exit.value_or(ProcessExit{});
		result.Stdout = process.TakeStdout();
		result.Stderr = process.TakeStderr();
		result.OutputTruncated = process.IsOutputTruncated();
		return result;
	}

}
