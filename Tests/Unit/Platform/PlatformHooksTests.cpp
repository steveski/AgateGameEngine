#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/PlatformHooks.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#endif

// Core's platform hooks as Platform defines them (Arch D29; Design/Core.md §2.1, §2.2, §6): debugger detection and
// break, and the append-only log file with its rollover. Log::SetFile's use of the hook is in LogFileTests.cpp.
namespace Onyx {

	namespace {

		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// "Trap": BreakIntoDebugger without a debugger, which ends the process
		OX_TEST_HELPER(Trap)
		{
			Detail::BreakIntoDebugger();
			return 0;
		}

		// "ReportDebugger": prints "attached" or "detached" (Detail::IsDebuggerAttached)
		OX_TEST_HELPER(ReportDebugger)
		{
#if defined(_WIN32)
			// Binary: text mode would write "\r\n"
			::_setmode(::_fileno(stdout), _O_BINARY);
#endif
			std::fputs(Detail::IsDebuggerAttached() ? "attached\n" : "detached\n", stdout);
			std::fflush(stdout);
			return 0;
		}

		ProcessResult RunHelper(std::string_view helper)
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
			const Result<ProcessResult> result =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), std::string(helper) } },
					30000);
			REQUIRE_MESSAGE(result.IsOk(), DescribeError(result));
			return result.GetValue();
		}

		// Opens path through the hook, appends text and closes it
		void Append(std::string_view path, uint64_t rolloverBytes, std::string_view text)
		{
			Result<Detail::FileHandle> file = Detail::OpenFileForAppend(path, rolloverBytes);
			REQUIRE_MESSAGE(file.IsOk(), DescribeError(file));
			REQUIRE(std::fwrite(text.data(), 1, text.size(), file.GetValue().get()) == text.size());
		}

		// The whole file as text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string ReadText(std::string_view path)
		{
			const Result<Buffer> content = FileSystem::ReadFile(path);
			if (!content.IsOk())
				return "<" + content.GetError().ToString() + ">";
			return std::string(content.GetValue().GetText());
		}

		void WriteText(std::string_view path, std::string_view text)
		{
			const Buffer content = Buffer::Copy(text);
			const Result<void> written = FileSystem::WriteFileAtomic(path, content.GetBytes());
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("PlatformHooks: OpenFileForAppend creates parent directories and appends bytes unchanged")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Logs/Editor/Hook.log");
			// Binary: "\n" stays one byte on Windows too
			Append(path, 0, "one\n");
			Append(path, 0, "two\r\n");
			CHECK(ReadText(path) == "one\ntwo\r\n");
		}

		TEST_CASE("PlatformHooks: OpenFileForAppend opens the file close-on-exec")
		{
			const Testing::TempDirectory directory;
			Result<Detail::FileHandle> file = Detail::OpenFileForAppend(JoinPath(directory.GetPath(), "Hook.log"), 0);
			REQUIRE_MESSAGE(file.IsOk(), DescribeError(file));
#if defined(_WIN32)
			// The Windows form: a handle that no child inherits
			const auto handle = reinterpret_cast<HANDLE>(::_get_osfhandle(::_fileno(file.GetValue().get())));
			DWORD flags = 0;
			REQUIRE(::GetHandleInformation(handle, &flags) != FALSE);
			CHECK((flags & HANDLE_FLAG_INHERIT) == 0);
#else
			const int flags = ::fcntl(::fileno(file.GetValue().get()), F_GETFD);
			REQUIRE(flags >= 0);
			CHECK((static_cast<unsigned int>(flags) & static_cast<unsigned int>(FD_CLOEXEC)) != 0);
#endif
		}

		TEST_CASE("PlatformHooks: OpenFileForAppend rolls a file over at rolloverBytes or more, and never with 0")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Hook.log");
			const std::string old = path + ".old";
			const std::string hundredBytes(100, 'x');
			WriteText(path, hundredBytes);
			// 0 never rolls over, and a smaller file is appended to
			Append(path, 0, "");
			Append(path, 101, "");
			CHECK_FALSE(FileSystem::Exists(old));
			CHECK(ReadText(path) == hundredBytes);
			// At the limit the file becomes "<path>.old", replacing an older one, and a new file starts
			WriteText(old, "older");
			Append(path, 100, "new\n");
			CHECK(ReadText(old) == hundredBytes);
			CHECK(ReadText(path) == "new\n");
		}

		TEST_CASE("PlatformHooks: OpenFileForAppend fails with IOError naming a directory at the path")
		{
			const Testing::TempDirectory directory;
			const Result<Detail::FileHandle> file = Detail::OpenFileForAppend(directory.GetPath(), 0);
			REQUIRE_FALSE(file.IsOk());
			CHECK(file.GetError().Code == ErrorCode::IOError);
			CHECK(file.GetError().Message.find(directory.GetPath()) != std::string::npos);
		}

		TEST_CASE("PlatformHooks: IsDebuggerAttached is false in a process that no debugger traces")
		{
			const ProcessResult run = RunHelper("ReportDebugger");
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout == "detached\n");
		}

#if !defined(_WIN32)
		// POSIX only: on Windows an unhandled breakpoint may start a registered just-in-time debugger instead of
		// ending the process, so review checks the __debugbreak there
		TEST_CASE("PlatformHooks: BreakIntoDebugger without a debugger ends the process with SIGTRAP")
		{
			const ProcessResult run = RunHelper("Trap");
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGTRAP));
		}
#endif
	}

}
