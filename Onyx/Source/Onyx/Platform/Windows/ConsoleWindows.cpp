#include "oxpch.h"

#include "Onyx/Platform/Console.h"

#include <io.h>
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>

// Console.h on Windows (Design/Core.md §3.3, Automation.md §5, Runtime.md §13): the console-subsystem editor frees the
// console that Windows created for it alone, and the GUI-subsystem player attaches to its parent's console for the
// standard streams that it lacks, never touching a stream that a parent redirected.
namespace Onyx::Console {

	namespace {

		// One standard stream: its Win32 handle, its C stream and descriptor, and the console device that replaces it
		struct StandardStream
		{
			DWORD HandleID = 0;
			std::FILE* Stream = nullptr;
			int Descriptor = -1;
			const wchar_t* Device = nullptr;
			const wchar_t* Mode = nullptr;
		};

		// A stream is absent when it has no handle, an invalid one or one of no known type (Core.md §3.3)
		bool IsAbsent(DWORD handleID)
		{
			const HANDLE handle = ::GetStdHandle(handleID);
			return handle == nullptr || handle == INVALID_HANDLE_VALUE || ::GetFileType(handle) == FILE_TYPE_UNKNOWN;
		}

		// Reopens the C stream on the console device and makes its descriptor (0, 1 or 2) and the Win32 standard handle
		// follow it, so stdio, _write(1, ...) and GetStdHandle callers all reach the console
		void Reopen(const StandardStream& standard)
		{
			std::FILE* reopened = nullptr;
			if (::_wfreopen_s(&reopened, standard.Device, standard.Mode, standard.Stream) != 0 || reopened == nullptr)
				return;
			const int descriptor = ::_fileno(standard.Stream);
			if (descriptor >= 0 && descriptor != standard.Descriptor)
				::_dup2(descriptor, standard.Descriptor);
			const intptr_t handle = ::_get_osfhandle(standard.Descriptor);
			// -1 is no handle and -2 a descriptor without one (_NO_CONSOLE_FILENO)
			if (handle != -1 && handle != -2)
				::SetStdHandle(standard.HandleID, reinterpret_cast<HANDLE>(handle));
		}

	}

	void DetachIfSoleOwner()
	{
		// Two entries suffice: the count says whether another process shares the console
		std::array<DWORD, 2> processes = {};
		const DWORD count = ::GetConsoleProcessList(processes.data(), static_cast<DWORD>(processes.size()));
		if (count == 1)
			::FreeConsole();
	}

	void AttachToParent()
	{
		const std::array<StandardStream, 3> streams = {
			StandardStream{
				.HandleID = STD_INPUT_HANDLE, .Stream = stdin, .Descriptor = 0, .Device = L"CONIN$", .Mode = L"r" },
			StandardStream{
				.HandleID = STD_OUTPUT_HANDLE, .Stream = stdout, .Descriptor = 1, .Device = L"CONOUT$", .Mode = L"w" },
			StandardStream{
				.HandleID = STD_ERROR_HANDLE, .Stream = stderr, .Descriptor = 2, .Device = L"CONOUT$", .Mode = L"w" },
		};
		std::array<bool, 3> isAbsent = {};
		bool isAnyAbsent = false;
		for (size_t index = 0; index < streams.size(); ++index)
		{
			isAbsent[index] = IsAbsent(streams[index].HandleID);
			isAnyAbsent = isAnyAbsent || isAbsent[index];
		}
		if (!isAnyAbsent)
			return;
		// ERROR_ACCESS_DENIED: this process has a console already, on which the absent streams are reopened as well;
		// any other failure (no parent console, launched from Explorer) leaves the streams absent
		if (::AttachConsole(ATTACH_PARENT_PROCESS) == FALSE && ::GetLastError() != ERROR_ACCESS_DENIED)
			return;
		for (size_t index = 0; index < streams.size(); ++index)
		{
			if (isAbsent[index])
				Reopen(streams[index]);
		}
	}

}
