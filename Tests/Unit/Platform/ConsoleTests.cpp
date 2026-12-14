#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Console.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

// Platform's Console.h (Design/Core.md §3.3, §9; Runtime.md §13). On Windows a helper child becomes what a
// WIN32_EXECUTABLE player started from a terminal is: it leaves the console that it shares with this test process and
// loses its stdin and stderr, while its stdout stays the pipe of Process. On Linux and macOS both functions are no-ops,
// which the case checks on the standard streams of this process.
namespace Onyx {

	namespace {

#if defined(_WIN32)
		// "ConsoleStreams": AttachToParent after FreeConsole with stdin and stderr absent (one null, one invalid);
		// prints what became of each stream to the stdout pipe, which must stay untouched
		OX_TEST_HELPER(ConsoleStreams)
		{
			// Binary: text mode would write "\r\n"
			::_setmode(::_fileno(stdout), _O_BINARY);
			const HANDLE pipe = ::GetStdHandle(STD_OUTPUT_HANDLE);
			if (::GetFileType(pipe) != FILE_TYPE_PIPE)
				return 1;
			::FreeConsole();
			::SetStdHandle(STD_INPUT_HANDLE, nullptr);
			::SetStdHandle(STD_ERROR_HANDLE, INVALID_HANDLE_VALUE);

			Console::AttachToParent();

			const auto describe = [](DWORD standard) {
				const HANDLE handle = ::GetStdHandle(standard);
				if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
					return "absent";
				return ::GetFileType(handle) == FILE_TYPE_CHAR ? "console" : "other";
			};
			const bool isPipeKept = ::GetStdHandle(STD_OUTPUT_HANDLE) == pipe;
			std::fprintf(stdout, "stdin %s\nstdout %s\nstderr %s\n", describe(STD_INPUT_HANDLE),
				isPipeKept ? "pipe" : "replaced", describe(STD_ERROR_HANDLE));
			std::fflush(stdout);
			return 0;
		}
#else
		// The device and inode of descriptor
		std::array<uint64_t, 2> GetIdentity(int descriptor)
		{
			struct stat information = {};
			if (::fstat(descriptor, &information) != 0)
				return { 0, 0 };
			return { static_cast<uint64_t>(information.st_dev), static_cast<uint64_t>(information.st_ino) };
		}
#endif

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE(
			"Console: AttachToParent reopens only absent streams and leaves a redirected stdout writing to its pipe")
		{
#if defined(_WIN32)
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE(executable.IsOk());
			const Result<ProcessResult> result =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), "ConsoleStreams" } },
					30000);
			REQUIRE(result.IsOk());
			const ProcessResult& run = result.GetValue();
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			// The text crossed the pipe: stdout was never touched; the absent streams reached the console
			CHECK(run.Stdout == "stdin console\nstdout pipe\nstderr console\n");
#else
			// A no-op: every standard stream is the same file afterwards
			const std::array<std::array<uint64_t, 2>, 3> before = { GetIdentity(STDIN_FILENO),
				GetIdentity(STDOUT_FILENO), GetIdentity(STDERR_FILENO) };
			Console::AttachToParent();
			Console::DetachIfSoleOwner();
			const std::array<std::array<uint64_t, 2>, 3> after = { GetIdentity(STDIN_FILENO),
				GetIdentity(STDOUT_FILENO), GetIdentity(STDERR_FILENO) };
			CHECK(before == after);
#endif
		}
	}

}
