#include "oxpch.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Termination.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

// Termination.h on Windows (Design/Core.md §3.3, Automation.md §19): a console control handler, which the system runs
// on a thread of its own for Ctrl+C, Ctrl+Break, closing the console, logoff and shutdown. It deletes the prepared
// paths and ends the process with TerminateProcess, so no DLL detach or CRT shutdown runs, as POSIX's _exit.
namespace Onyx::Termination {

	namespace {

		// What one Install call prepared for the handler; immutable once published
		struct TerminationState
		{
			std::vector<std::wstring> Files = {}; // Extended-length UTF-16 paths
			int ExitCode = 0;
		};

		using TerminationStates = std::vector<Scope<TerminationState>>;

		// The state that the handler acts on
		std::atomic<const TerminationState*> s_State = nullptr;

		std::mutex s_InstallMutex;
		bool s_IsHandlerInstalled = false; // Guarded by s_InstallMutex

		// Every published state, kept until the process ends: the handler may still read a state that a later Install
		// replaced, also while static destructors run, so the list is never destroyed
		TerminationStates& GetRetainedStates()
		{
			alignas(TerminationStates) static std::array<std::byte, sizeof(TerminationStates)> s_Storage;
			static TerminationStates* const States = new (s_Storage.data()) TerminationStates();
			return *States;
		}

		// Every console control event ends the process: Ctrl+C, Ctrl+Break, closing the console, logoff, shutdown
		BOOL WINAPI HandleConsoleControl(DWORD)
		{
			const TerminationState* state = s_State.load(std::memory_order_acquire);
			if (state == nullptr)
				return FALSE;
			for (const std::wstring& file : state->Files)
				::DeleteFileW(file.c_str());
			::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(state->ExitCode));
			return TRUE;
		}

	}

	Result<void> Install(std::vector<std::string> filesToRemove, int exitCode)
	{
		Scope<TerminationState> state = CreateScope<TerminationState>();
		state->Files.reserve(filesToRemove.size());
		for (const std::string& file : filesToRemove)
		{
			Result<std::wstring> path = Utils::ToExtendedPath(file);
			if (!path.IsOk())
				return path.GetError();
			// The test write guard (Platform/TestWriteGuard.h) checks the files here: the handler that deletes them
			// does no other work
			NativeFileSystem::CheckTreeChange("Termination::Install", file, NativeFileSystem::TreeChange::Entry);
			state->Files.push_back(std::move(path).GetValue());
		}
		state->ExitCode = exitCode;

		const std::scoped_lock lock(s_InstallMutex);
		// Published before the handler is installed, so the handler never finds no state
		s_State.store(state.get(), std::memory_order_release);
		GetRetainedStates().push_back(std::move(state));
		if (s_IsHandlerInstalled)
			return {};
		if (::SetConsoleCtrlHandler(&HandleConsoleControl, TRUE) == FALSE)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot install the console control handler: {}",
					Utils::GetWindowsErrorMessage(::GetLastError())) };
		}
		// A process started with CREATE_NEW_PROCESS_GROUP ignores Ctrl+C until it says otherwise; every console
		// control event is a termination request here, Ctrl+C included
		::SetConsoleCtrlHandler(nullptr, FALSE);
		s_IsHandlerInstalled = true;
		return {};
	}

}
