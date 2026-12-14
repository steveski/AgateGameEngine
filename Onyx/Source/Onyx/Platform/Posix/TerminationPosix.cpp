#include "oxpch.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Termination.h"

#include <signal.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <mutex>
#include <new>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// Termination.h on Linux and macOS (Design/Core.md §3.3, Automation.md §19): one handler for SIGINT, SIGTERM and
// SIGHUP that unlinks the prepared paths and calls _exit, both async-signal-safe, and does nothing else: no allocation,
// no lock and no standard library call but one lock-free atomic load.
namespace Onyx::Termination {

	namespace {

		// What one Install call prepared for the handler; immutable once published
		struct TerminationState
		{
			std::vector<std::string> Files = {}; // The storage of the paths
			std::vector<const char*> Paths = {}; // The C strings of Files, which the handler reads through PathArray
			const char* const* PathArray = nullptr;
			size_t PathCount = 0;
			int ExitCode = 0;
		};

		using TerminationStates = std::vector<Scope<TerminationState>>;

		constexpr std::array<int, 3> TerminationSignals = { SIGINT, SIGTERM, SIGHUP };

		// The state that the handler acts on
		std::atomic<const TerminationState*> s_State = nullptr;
		static_assert(std::atomic<const TerminationState*>::is_always_lock_free,
			"The signal handler reads the state through a lock-free atomic, the only signal-safe one");

		std::mutex s_InstallMutex;

		// Every published state, kept until the process ends: a handler may still read a state that a later Install
		// replaced, also while static destructors run, so the list is never destroyed (placement new into static
		// storage keeps it out of the destruction order, and its states stay reachable for LeakSanitizer)
		TerminationStates& GetRetainedStates()
		{
			alignas(TerminationStates) static std::array<std::byte, sizeof(TerminationStates)> s_Storage;
			static TerminationStates* const States = new (s_Storage.data()) TerminationStates();
			return *States;
		}

		// The signal handler: removes the files and ends the process with the code at once (Core.md §3.3)
		void HandleTerminationSignal(int)
		{
			const TerminationState* state = s_State.load(std::memory_order_acquire);
			if (state == nullptr)
				::_exit(1);
			for (size_t index = 0; index < state->PathCount; ++index)
				::unlink(state->PathArray[index]);
			::_exit(state->ExitCode);
		}

	}

	Result<void> Install(std::vector<std::string> filesToRemove, int exitCode)
	{
		// The test write guard (Platform/TestWriteGuard.h) checks the files here: the handler that unlinks them must
		// stay async-signal-safe
		for (const std::string& file : filesToRemove)
			NativeFileSystem::CheckTreeChange("Termination::Install", file, NativeFileSystem::TreeChange::Entry);
		Scope<TerminationState> state = CreateScope<TerminationState>();
		state->Files = std::move(filesToRemove);
		state->Paths.reserve(state->Files.size());
		for (const std::string& file : state->Files)
			state->Paths.push_back(file.c_str());
		state->PathArray = state->Paths.data();
		state->PathCount = state->Paths.size();
		state->ExitCode = exitCode;

		const std::scoped_lock lock(s_InstallMutex);
		// Published before the handlers are installed, so a handler never finds no state
		s_State.store(state.get(), std::memory_order_release);
		GetRetainedStates().push_back(std::move(state));

		struct sigaction action = {};
		action.sa_handler = &HandleTerminationSignal;
		// While the handler runs, the other termination signals wait: the first one ends the process anyway. The sigset
		// functions are called unqualified: macOS's <signal.h> also defines them as macros, which "::" would break.
		static_cast<void>(sigemptyset(&action.sa_mask));
		for (const int signalNumber : TerminationSignals)
			static_cast<void>(sigaddset(&action.sa_mask, signalNumber));
		for (const int signalNumber : TerminationSignals)
		{
			if (::sigaction(signalNumber, &action, nullptr) != 0)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("Cannot install the termination handler for signal {}: {}", signalNumber,
						std::generic_category().message(errno)) };
			}
		}
		return {};
	}

}
