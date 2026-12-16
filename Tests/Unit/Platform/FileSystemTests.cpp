#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/TestWriteGuard.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#if defined(_WIN32)
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
// After <windows.h>, whose types it uses
#include <aclapi.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The exit code of the AtomicWrite helper when its fault hook ends it before the chosen step
		constexpr int InterruptedExitCode = 42;
		// A child that cannot end in time fails its case with its output instead of CTest killing the parent at the
		// unit label's 60 s
		constexpr uint32_t HelperTimeoutMs = 30000;

		// What the tree-walk hook of the cases that swap a directory for a link does (SwapDirectoryForLink): once
		// RemoveTree or a recursive listing has listed ListedDirectory, it moves Swapped to MovedTo and puts a link to
		// Target in its place, as another process could. Main thread.
		struct SwapPlan
		{
			std::string ListedDirectory = {};
			std::string Swapped = {};
			std::string MovedTo = {};
			std::string Target = {};
			bool HasSwapped = false;
		};

		SwapPlan& GetSwapPlan()
		{
			static SwapPlan s_Plan;
			return s_Plan;
		}

		// Every step of an atomic write, in order (Design/Core.md §3.1)
		constexpr std::array<Detail::AtomicWriteStep, 5> AtomicWriteSteps = { Detail::AtomicWriteStep::Create,
			Detail::AtomicWriteStep::Write, Detail::AtomicWriteStep::Flush, Detail::AtomicWriteStep::Replace,
			Detail::AtomicWriteStep::SyncDirectory };

		std::string_view GetStepName(Detail::AtomicWriteStep step)
		{
			switch (step)
			{
				case Detail::AtomicWriteStep::Create:
					return "Create";
				case Detail::AtomicWriteStep::Write:
					return "Write";
				case Detail::AtomicWriteStep::Flush:
					return "Flush";
				case Detail::AtomicWriteStep::Replace:
					return "Replace";
				case Detail::AtomicWriteStep::SyncDirectory:
					return "SyncDirectory";
			}
			return "Unknown";
		}

		std::optional<Detail::AtomicWriteStep> FindStep(std::string_view name)
		{
			for (const Detail::AtomicWriteStep step : AtomicWriteSteps)
			{
				if (GetStepName(step) == name)
					return step;
			}
			return std::nullopt;
		}

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

		// The error of a failed result for a check's message, "" for a success
		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// The code that result failed with, nullopt for a success. It never throws, so a CHECK may compare it: a
		// throwing helper inside a CHECK has its REQUIRE caught, and the case goes on to its next call (Testing.md §3).
		template<typename T>
		std::optional<ErrorCode> GetErrorCode(const Result<T>& result)
		{
			if (result.IsOk())
				return std::nullopt;
			return result.GetError().Code;
		}

		// Stops the case unless result failed with InvalidArgument. Called as a statement, never inside a CHECK, which
		// would catch the REQUIRE and let the case go on to its next call.
		template<typename T>
		void RequireInvalidArgument(const Result<T>& result)
		{
			REQUIRE_FALSE(result.IsOk());
			REQUIRE(result.GetError().Code == ErrorCode::InvalidArgument);
		}

		void WriteText(
			std::string_view path, std::string_view text, FilePermissions permissions = FilePermissions::Default)
		{
			const Result<void> written = FileSystem::WriteFileAtomic(path, AsBytes(text), permissions);
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
		}

		// The whole file as text, or the error in angle brackets
		std::string ReadText(std::string_view path)
		{
			const Result<Buffer> contents = FileSystem::ReadFile(path);
			if (!contents.IsOk())
				return "<" + contents.GetError().ToString() + ">";
			return std::string(contents.GetValue().GetText());
		}

		// What an open File or VFSFile reads, its size at open from the start, as text, or the error in angle brackets;
		// it never throws, so a CHECK may compare it
		template<typename T>
		std::string ReadOpenedText(const T& file)
		{
			std::string text(static_cast<size_t>(file.GetSize()), '\0');
			const Result<size_t> read = file.ReadAt(0, std::as_writable_bytes(std::span<char>(text)));
			if (!read.IsOk())
				return "<" + read.GetError().ToString() + ">";
			text.resize(read.GetValue());
			return text;
		}

		void RequireDirectories(std::string_view path)
		{
			const Result<void> created = FileSystem::CreateDirectories(path);
			REQUIRE_MESSAGE(created.IsOk(), DescribeError(created));
		}

		// The entry paths of a listing in its order, or only the error in angle brackets; it never throws, so a CHECK
		// may compare it
		std::vector<std::string> ListPaths(std::string_view directory, bool recursive = false)
		{
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, recursive);
			if (!entries.IsOk())
				return { "<" + entries.GetError().ToString() + ">" };
			std::vector<std::string> paths;
			for (const DirectoryEntry& entry : entries.GetValue())
				paths.push_back(entry.Path);
			return paths;
		}

		// The names in directory that an atomic write of File.txt would give its temporary file, nullopt when the
		// directory cannot be listed; it never throws, so a CHECK may compare it
		std::optional<size_t> CountTemporaryFiles(std::string_view directory)
		{
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, false);
			if (!entries.IsOk())
				return std::nullopt;
			size_t count = 0;
			for (const DirectoryEntry& entry : entries.GetValue())
			{
				if (entry.Path.starts_with(".File.txt.") && entry.Path.ends_with(".tmp"))
					++count;
			}
			return count;
		}

		// A listing by entry path; at() fails the case for a missing one
		std::map<std::string, DirectoryEntry> MapEntries(const std::vector<DirectoryEntry>& entries)
		{
			std::map<std::string, DirectoryEntry> entriesByPath;
			for (const DirectoryEntry& entry : entries)
				entriesByPath.emplace(entry.Path, entry);
			return entriesByPath;
		}

		// The AtomicWrite helper's hook ends the process before s_InterruptedStep, as a crash would
		Detail::AtomicWriteStep s_InterruptedStep = Detail::AtomicWriteStep::Create;

		bool InterruptBeforeStep(Detail::AtomicWriteStep step)
		{
			if (step == s_InterruptedStep)
				std::_Exit(InterruptedExitCode);
			return false;
		}

		// "--onyx-helper AtomicWrite <path> <step>": replaces path with "new contents" atomically and ends the process
		// with InterruptedExitCode right before <step> (Design/Core.md §9)
		OX_TEST_HELPER(AtomicWrite)
		{
			const std::optional<Detail::AtomicWriteStep> step =
				arguments.size() == 2 ? FindStep(arguments[1]) : std::nullopt;
			if (!step.has_value())
			{
				std::fputs(
					"Usage: --onyx-helper AtomicWrite <path> <Create|Write|Flush|Replace|SyncDirectory>\n", stderr);
				return Testing::HelperUsageExitCode;
			}
			s_InterruptedStep = *step;
			Detail::SetAtomicWriteFaultHook(&InterruptBeforeStep);
			const Result<void> written = FileSystem::WriteFileAtomic(arguments[0], AsBytes("new contents"));
			Detail::SetAtomicWriteFaultHook(nullptr);
			Testing::Detail::ReportFailure(fmt::format(
				"The atomic write was not interrupted before its {} step: {}", arguments[1], DescribeError(written)));
			return 1;
		}

		// The in-process hook fails s_FailedStep
		Detail::AtomicWriteStep s_FailedStep = Detail::AtomicWriteStep::Create;

		bool FailStep(Detail::AtomicWriteStep step)
		{
			return step == s_FailedStep;
		}

		// Fails one step of every atomic write while it lives
		class ScopedStepFailure
		{
		public:
			explicit ScopedStepFailure(Detail::AtomicWriteStep step)
			{
				s_FailedStep = step;
				Detail::SetAtomicWriteFaultHook(&FailStep);
			}
			~ScopedStepFailure() { Detail::SetAtomicWriteFaultHook(nullptr); }

			ScopedStepFailure(const ScopedStepFailure&) = delete;
			ScopedStepFailure& operator=(const ScopedStepFailure&) = delete;
		};

		// What a crash or failure before step leaves at the target: the old bytes until the rename, the new ones after
		std::string_view GetContentsAfterFailure(Detail::AtomicWriteStep step)
		{
			return step == Detail::AtomicWriteStep::SyncDirectory ? "new contents" : "old contents";
		}

		// The names of the steps that atomic writes ran while a ScopedStepRecorder lives, in order
		std::vector<std::string> s_RecordedSteps;

		bool RecordStep(Detail::AtomicWriteStep step)
		{
			s_RecordedSteps.emplace_back(GetStepName(step));
			return false;
		}

		// Records the steps of every atomic write while it lives and fails none of them
		class ScopedStepRecorder
		{
		public:
			ScopedStepRecorder()
			{
				s_RecordedSteps.clear();
				Detail::SetAtomicWriteFaultHook(&RecordStep);
			}
			~ScopedStepRecorder() { Detail::SetAtomicWriteFaultHook(nullptr); }

			ScopedStepRecorder(const ScopedStepRecorder&) = delete;
			ScopedStepRecorder& operator=(const ScopedStepRecorder&) = delete;

			// The step names recorded so far, in order
			const std::vector<std::string>& GetSteps() const { return s_RecordedSteps; }
		};

		// The paths of the temporary files that atomic writes of File.txt left in directory, empty when the directory
		// cannot be listed; it never throws, so a CHECK may compare it
		std::vector<std::string> FindTemporaryFiles(std::string_view directory)
		{
			std::vector<std::string> paths;
			for (const std::string& name : ListPaths(directory))
			{
				if (name.starts_with(".File.txt.") && name.ends_with(".tmp"))
					paths.push_back(JoinPath(directory, name));
			}
			return paths;
		}

#if !defined(_WIN32)
		// Lowers this process's soft limit of open files to at most limit while it lives (POSIX RLIMIT_NOFILE; the hard
		// limit stays), so a writer that keeps its file open after AtomicFileWriter::Close fails visibly
		class ScopedOpenFileLimit
		{
		public:
			explicit ScopedOpenFileLimit(rlim_t limit)
			{
				REQUIRE(::getrlimit(RLIMIT_NOFILE, &m_Previous) == 0);
				rlimit lowered = m_Previous;
				lowered.rlim_cur = std::min(limit, m_Previous.rlim_cur);
				REQUIRE(::setrlimit(RLIMIT_NOFILE, &lowered) == 0);
			}
			~ScopedOpenFileLimit()
			{
				if (::setrlimit(RLIMIT_NOFILE, &m_Previous) != 0)
					Testing::Detail::ReportFailure("ScopedOpenFileLimit could not restore the open-file limit");
			}

			ScopedOpenFileLimit(const ScopedOpenFileLimit&) = delete;
			ScopedOpenFileLimit& operator=(const ScopedOpenFileLimit&) = delete;
		private:
			rlimit m_Previous = {};
		};
#endif

		// Symbolic links, which only tests create (an absolute or relative target, as stored)
		bool CreateSymlink(const std::string& target, const std::string& link, [[maybe_unused]] bool isDirectory)
		{
#if defined(_WIN32)
			std::optional<std::wstring> wideTarget = Utils::ToUTF16(target);
			const Result<std::wstring> wideLink = Utils::ToExtendedPath(link);
			if (!wideTarget.has_value() || !wideLink.IsOk())
				return false;
			for (wchar_t& character : *wideTarget)
			{
				if (character == L'/')
					character = L'\\';
			}
			DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
			if (isDirectory)
				flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
			return ::CreateSymbolicLinkW(wideLink.GetValue().c_str(), wideTarget->c_str(), flags) != 0;
#else
			return ::symlink(target.c_str(), link.c_str()) == 0;
#endif
		}

		// Makes the file at path read-only: FILE_ATTRIBUTE_READONLY on Windows; mode 0444 on POSIX, where only the
		// directory's permissions decide whether a file can be removed. False when that fails.
		bool MakeReadOnly(const std::string& path)
		{
#if defined(_WIN32)
			const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
			return widePath.IsOk() && ::SetFileAttributesW(widePath.GetValue().c_str(), FILE_ATTRIBUTE_READONLY) != 0;
#else
			return ::chmod(path.c_str(), 0444) == 0;
#endif
		}

		// The tree-walk hook that carries out GetSwapPlan() once
		void SwapDirectoryForLink(std::string_view directory)
		{
			SwapPlan& plan = GetSwapPlan();
			if (plan.HasSwapped || directory != plan.ListedDirectory)
				return;
			plan.HasSwapped =
				FileSystem::Move(plan.Swapped, plan.MovedTo).IsOk() && CreateSymlink(plan.Target, plan.Swapped, true);
		}

		// Installs the tree-walk hook for a scope
		struct ScopedTreeWalkHook
		{
			explicit ScopedTreeWalkHook(NativeFileSystem::TreeWalkHook hook)
			{
				NativeFileSystem::SetTreeWalkHook(hook);
			}
			~ScopedTreeWalkHook() { NativeFileSystem::SetTreeWalkHook(nullptr); }

			ScopedTreeWalkHook(const ScopedTreeWalkHook&) = delete;
			ScopedTreeWalkHook& operator=(const ScopedTreeWalkHook&) = delete;
		};

#if defined(_WIN32)
		// True when the DACL of path is protected and holds one ACE, which allows the OWNER RIGHTS SID full access
		bool HasOwnerOnlyDACL(const std::string& path)
		{
			const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
			if (!widePath.IsOk())
				return false;
			PACL dacl = nullptr;
			PSECURITY_DESCRIPTOR descriptor = nullptr;
			if (::GetNamedSecurityInfoW(widePath.GetValue().c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
					nullptr, &dacl, nullptr, &descriptor)
				!= ERROR_SUCCESS)
				return false;
			SECURITY_DESCRIPTOR_CONTROL control = 0;
			DWORD revision = 0;
			const bool isProtected = ::GetSecurityDescriptorControl(descriptor, &control, &revision) != 0
				&& (control & SE_DACL_PROTECTED) != 0;
			bool allowsOnlyOwner = false;
			void* ace = nullptr;
			if (dacl != nullptr && dacl->AceCount == 1 && ::GetAce(dacl, 0, &ace) != 0)
			{
				const auto* allowed = static_cast<const ACCESS_ALLOWED_ACE*>(ace);
				BYTE ownerRights[SECURITY_MAX_SID_SIZE] = {};
				DWORD size = sizeof(ownerRights);
				allowsOnlyOwner = allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE
					&& (allowed->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS
					&& ::CreateWellKnownSid(WinCreatorOwnerRightsSid, nullptr, ownerRights, &size) != 0
					&& ::EqualSid(const_cast<DWORD*>(&allowed->SidStart), ownerRights) != 0;
			}
			::LocalFree(descriptor);
			return isProtected && allowsOnlyOwner;
		}
#else
		// The permission bits of path, nullopt when stat fails; it never throws, so a CHECK may compare it
		std::optional<uint32_t> GetMode(const std::string& path)
		{
			struct stat status = {};
			if (::stat(path.c_str(), &status) != 0)
				return std::nullopt;
			return static_cast<uint32_t>(status.st_mode) & 0777u;
		}

		// Sets the process's umask for a scope, so the modes that files get are known
		class ScopedUmask
		{
		public:
			explicit ScopedUmask(mode_t mask)
				: m_Previous(::umask(mask))
			{}
			~ScopedUmask() { ::umask(m_Previous); }

			ScopedUmask(const ScopedUmask&) = delete;
			ScopedUmask& operator=(const ScopedUmask&) = delete;
		private:
			mode_t m_Previous = 0;
		};
#endif

		// Holds a file open: exclusively on Windows (share mode 0, as an indexer, antivirus scanner or running game
		// can), so renaming or removing it fails until Release; POSIX has no such lock, so there it only stays open
		class FileHolder
		{
		public:
			explicit FileHolder(const std::string& path)
			{
#if defined(_WIN32)
				const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
				REQUIRE(widePath.IsOk());
				m_Handle = ::CreateFileW(widePath.GetValue().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL, nullptr);
				REQUIRE(m_Handle != INVALID_HANDLE_VALUE);
#else
				m_Descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
				REQUIRE(m_Descriptor >= 0);
#endif
			}
			~FileHolder() { Release(); }

			FileHolder(const FileHolder&) = delete;
			FileHolder& operator=(const FileHolder&) = delete;

			void Release()
			{
#if defined(_WIN32)
				if (m_Handle != INVALID_HANDLE_VALUE)
					::CloseHandle(m_Handle);
				m_Handle = INVALID_HANDLE_VALUE;
#else
				if (m_Descriptor >= 0)
					::close(m_Descriptor);
				m_Descriptor = -1;
#endif
			}
		private:
#if defined(_WIN32)
			HANDLE m_Handle = INVALID_HANDLE_VALUE;
#else
			int m_Descriptor = -1;
#endif
		};

		// Releases holder 150 ms after the call on another thread, well within the 20 retries 50 ms apart
		std::thread ReleaseSoon(FileHolder& holder)
		{
			return std::thread([&holder]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(150));
				holder.Release();
			});
		}

		// Writes path with permissions through WriteFileAtomic, AtomicFileWriter and Copy, and returns the three paths.
		// Its REQUIREs stop the case, so it is called as a statement, never inside a CHECK.
		std::array<std::string, 3> WriteWithEachWriter(
			const Testing::TempDirectory& directory, FilePermissions permissions)
		{
			const std::string written = JoinPath(directory.GetPath(), "Written.bin");
			WriteText(written, "written", permissions);

			const std::string streamed = JoinPath(directory.GetPath(), "Streamed.bin");
			Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(streamed, permissions);
			REQUIRE_MESSAGE(writer.IsOk(), DescribeError(writer));
			REQUIRE(writer.GetValue()->Write(AsBytes("streamed")).IsOk());
			REQUIRE(writer.GetValue()->Commit().IsOk());

			const std::string copied = JoinPath(directory.GetPath(), "Copied.bin");
			const Result<void> copy = FileSystem::Copy(written, copied, permissions);
			REQUIRE_MESSAGE(copy.IsOk(), DescribeError(copy));
			return { written, streamed, copied };
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("FileSystem: ValidateProjectPath accepts and rejects the section 3.1 cases with their codes")
		{
			// Five segments of 204 bytes and four '/' make 1,024 bytes
			const std::string segment(204, 'a');
			const std::string longestPath = segment + "/" + segment + "/" + segment + "/" + segment + "/" + segment;
			const std::string longestSegment = "Assets/" + std::string(255, 's');
			for (const std::string_view path :
				{ std::string_view("Assets/Player.lua"), std::string_view("Assets/Scenes/Main.oxscene"),
					std::string_view("a"), std::string_view(".gitignore"), std::string_view("Assets/.hidden/a b.txt"),
					std::string_view("...a"), std::string_view("Château/Été.png"),
					std::string_view("日本/テクスチャ.png"), std::string_view("CONSOLE.txt"),
					std::string_view("COM10.txt"), std::string_view("LPT0"), std::string_view("Nul_.txt"),
					std::string_view("COM⁴.txt"), std::string_view("LPT¹0.txt"), std::string_view(longestPath),
					std::string_view(longestSegment) })
			{
				INFO(path);
				const Result<void> result = ValidateProjectPath(path);
				CHECK_MESSAGE(result.IsOk(), DescribeError(result));
			}

			struct Rejection
			{
				std::string Path = {};
				ErrorCode Code = ErrorCode::InvalidArgument;
			};

			const std::vector<Rejection> rejections = {
				// Relative: no leading '/', drive or "//"; no "." or ".." segment
				{ .Path = "/etc/passwd", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "C:/x", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "C:", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "c:\\x", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "//server/share", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "\\Windows\\x", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "Assets/../x", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "..", .Code = ErrorCode::PathOutsideProject },
				{ .Path = ".", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "./x", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "a/./b", .Code = ErrorCode::PathOutsideProject },
				{ .Path = "a/..", .Code = ErrorCode::PathOutsideProject },
				// Non-empty, at most 1,024 bytes and segments of 255; '/' only; no empty segment or trailing '/'
				{ .Path = "", .Code = ErrorCode::InvalidArgument },
				{ .Path = longestPath + "b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets/" + std::string(256, 's'), .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets\\A.lua", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a//b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets/", .Code = ErrorCode::InvalidArgument },
				// Well-formed UTF-8 without U+0000-U+001F, U+007F or < > : " | ? *
				{ .Path = "a\xFF", .Code = ErrorCode::InvalidArgument },
				{ .Path = "\xC0\xAF", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\xED\xA0\x80", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\xE6\x97", .Code = ErrorCode::InvalidArgument },
				{ .Path = std::string("a\0b", 3), .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\tb", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\x1F", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\x7F", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a<b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a>b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a:b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "c:x", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a\"b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a|b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a?b", .Code = ErrorCode::InvalidArgument },
				{ .Path = "a*b", .Code = ErrorCode::InvalidArgument },
				// No segment ending in '.' or a space; no device name in any case and with any extension
				{ .Path = "a.", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets/a ", .Code = ErrorCode::InvalidArgument },
				{ .Path = "nul.txt", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets/CON", .Code = ErrorCode::InvalidArgument },
				{ .Path = "prn.tar.gz", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Aux.lua", .Code = ErrorCode::InvalidArgument },
				{ .Path = "com1", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Com9.png", .Code = ErrorCode::InvalidArgument },
				{ .Path = "lpt1/a", .Code = ErrorCode::InvalidArgument },
				{ .Path = "LPT9.x", .Code = ErrorCode::InvalidArgument },
				{ .Path = "nul .txt", .Code = ErrorCode::InvalidArgument },
				// Windows reads the superscript digits ¹, ² and ³ as the digit of a COM or LPT name too
				{ .Path = "Assets/COM¹.txt", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Assets/lpt³", .Code = ErrorCode::InvalidArgument },
				{ .Path = "Com².lua", .Code = ErrorCode::InvalidArgument },
				{ .Path = "LPT¹", .Code = ErrorCode::InvalidArgument },
				{ .Path = "com³ .tar.gz", .Code = ErrorCode::InvalidArgument },
			};
			for (size_t index = 0; index < rejections.size(); ++index)
			{
				const Rejection& rejection = rejections[index];
				CAPTURE(index);
				const Result<void> result = ValidateProjectPath(rejection.Path);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == rejection.Code);
				// The message names the path; a path that is not printable is shown with \xNN escapes
				CHECK(result.GetError().Message.starts_with("The project path \""));
			}

			// The errors name the path and the rule
			const Result<void> backslash = ValidateProjectPath("Assets\\A.lua");
			REQUIRE_FALSE(backslash.IsOk());
			CHECK(backslash.GetError().Message == "The project path \"Assets\\A.lua\" contains '\\'");
			const Result<void> control = ValidateProjectPath(std::string_view("a\x01z"));
			REQUIRE_FALSE(control.IsOk());
			CHECK(control.GetError().Message == "The project path \"a\\x01z\" contains the control character U+0001");
			const Result<void> device = ValidateProjectPath("Assets/nul.txt");
			REQUIRE_FALSE(device.IsOk());
			CHECK(device.GetError().Message
				== "The project path \"Assets/nul.txt\" has the segment \"nul.txt\", which names a Windows device");
			const Result<void> superscript = ValidateProjectPath("Assets/COM¹.txt");
			REQUIRE_FALSE(superscript.IsOk());
			CHECK(superscript.GetError().Message
				== "The project path \"Assets/COM¹.txt\" has the segment \"COM¹.txt\", which names a Windows device");
		}

		TEST_CASE(
			"FileSystem: ProjectPathSet reports Assets/A.lua vs assets/a.LUA and non-ASCII names that differ only "
			"in case")
		{
			ProjectPathSet paths;
			REQUIRE(paths.Insert("Assets/A.lua").IsOk());
			const Result<void> collision = paths.Insert("assets/a.LUA");
			REQUIRE_FALSE(collision.IsOk());
			CHECK(collision.GetError().Code == ErrorCode::Conflict);
			CHECK(collision.GetError().Message
				== "The project path \"assets/a.LUA\" collides with \"Assets/A.lua\": they differ only in case");

			REQUIRE(paths.Insert("Château").IsOk());
			const Result<void> accented = paths.Insert("CHÂTEAU");
			REQUIRE_FALSE(accented.IsOk());
			CHECK(accented.GetError().Code == ErrorCode::Conflict);
			CHECK(accented.GetError().Message.find("\"CHÂTEAU\" collides with \"Château\"") != std::string::npos);

			// Contains is exact; FindEquivalent folds
			CHECK(paths.Contains("Assets/A.lua"));
			CHECK_FALSE(paths.Contains("assets/a.LUA"));
			CHECK_FALSE(paths.Contains("CHÂTEAU"));
			CHECK(paths.FindEquivalent("ASSETS/A.LUA") == std::optional<std::string_view>("Assets/A.lua"));
			CHECK(paths.FindEquivalent("château") == std::optional<std::string_view>("Château"));
			CHECK(paths.FindEquivalent("Assets/A.lua") == std::optional<std::string_view>("Assets/A.lua"));
			CHECK_FALSE(paths.FindEquivalent("Assets/B.lua").has_value());

			// A path that is already there is a Conflict too, and an invalid one fails with its own code
			CHECK(GetErrorCode(paths.Insert("Assets/A.lua")) == ErrorCode::Conflict);
			CHECK(GetErrorCode(paths.Insert("../A.lua")) == ErrorCode::PathOutsideProject);
			CHECK(GetErrorCode(paths.Insert("Assets/A.lua/")) == ErrorCode::InvalidArgument);

			// The ends of each folded range: ASCII, Latin-1 Supplement, Greek and both Cyrillic blocks
			for (const auto& [upper, lower] : std::vector<std::pair<std::string, std::string>>{ { "AZ", "az" },
					 { "À", "à" }, { "Þ", "þ" }, { "Α", "α" }, { "Ω", "ω" }, { "Ѐ", "ѐ" }, { "Џ", "џ" }, { "А", "а" },
					 { "Я", "я" }, { "Ёлка", "ёлка" } })
			{
				INFO(upper);
				ProjectPathSet set;
				REQUIRE(set.Insert(upper).IsOk());
				CHECK(GetErrorCode(set.Insert(lower)) == ErrorCode::Conflict);
				CHECK(set.FindEquivalent(lower) == std::optional<std::string_view>(upper));
			}
			// Signs and the unassigned U+03A2 fold to nothing, and ß is no "SS"
			for (const auto& [first, second] : std::vector<std::pair<std::string, std::string>>{
					 { "×", "÷" }, { "\xCE\xA2", "ς" }, { "Straße", "STRASSE" }, { "@", "`" }, { "[", "{" } })
			{
				INFO(first);
				ProjectPathSet set;
				REQUIRE(set.Insert(first).IsOk());
				CHECK(set.Insert(second).IsOk());
			}

			// The overload of ValidateProjectPath reports a collision with a different path only
			CHECK(GetErrorCode(ValidateProjectPath("ASSETS/A.LUA", paths)) == ErrorCode::Conflict);
			CHECK(ValidateProjectPath("Assets/A.lua", paths).IsOk());
			CHECK(ValidateProjectPath("Assets/B.lua", paths).IsOk());
			CHECK(GetErrorCode(ValidateProjectPath("/Assets/A.lua", paths)) == ErrorCode::PathOutsideProject);
		}

		TEST_CASE("FileSystem: ProjectPathSet reports directories that differ only in case, nested ones included")
		{
			// Every directory of a path takes part in the folding (Design/Core.md C11): Windows and macOS would merge
			// Textures/ and textures/ into one directory, under one of the two spellings
			struct Collision
			{
				std::string_view Member = {};     // The path in the set
				std::string_view Path = {};       // The path that collides with it
				std::string_view Equivalent = {}; // FindEquivalent(Path): the spelling of the set that collides
				std::string_view Message = {};
			};
			const std::array<Collision, 6> collisions = {
				// A file against a file
				Collision{ "Textures/A.png", "textures/a.PNG", "Textures/A.png",
					"The project path \"textures/a.PNG\" collides with \"Textures/A.png\": they differ only in case" },
				// A directory against a directory
				Collision{ "Textures/A.png", "textures/B.png", "Textures",
					"The project path \"textures/B.png\" collides with \"Textures\": its directory \"textures\" "
					"differs from it only in case" },
				// Nested directories: the inner one differs, or the outer one, where the longest directory that the
				// set holds is reported
				Collision{ "Assets/Textures/A.png", "Assets/textures/B.png", "Assets/Textures",
					"The project path \"Assets/textures/B.png\" collides with \"Assets/Textures\": its directory "
					"\"Assets/textures\" differs from it only in case" },
				Collision{ "Assets/Textures/A.png", "assets/Textures/B/C.png", "Assets/Textures",
					"The project path \"assets/Textures/B/C.png\" collides with \"Assets/Textures\": its directory "
					"\"assets/Textures\" differs from it only in case" },
				// A file against a directory, both ways
				Collision{ "Textures/A.png", "TEXTURES", "Textures",
					"The project path \"TEXTURES\" collides with \"Textures\": they differ only in case" },
				Collision{ "Textures", "textures/B.png", "Textures",
					"The project path \"textures/B.png\" collides with \"Textures\": its directory \"textures\" "
					"differs from it only in case" },
			};
			for (const Collision& collision : collisions)
			{
				CAPTURE(collision.Path);
				ProjectPathSet paths;
				REQUIRE(paths.Insert(collision.Member).IsOk());
				CHECK(paths.FindEquivalent(collision.Path) == std::optional<std::string_view>(collision.Equivalent));
				const Result<void> inserted = paths.Insert(collision.Path);
				REQUIRE_FALSE(inserted.IsOk());
				CHECK(inserted.GetError().Code == ErrorCode::Conflict);
				CHECK(inserted.GetError().Message == collision.Message);
				CHECK_FALSE(paths.Contains(collision.Path));
				// The overload of ValidateProjectPath decides alike
				const Result<void> validated = ValidateProjectPath(collision.Path, paths);
				REQUIRE_FALSE(validated.IsOk());
				CHECK(validated.GetError().Code == ErrorCode::Conflict);
				CHECK(validated.GetError().Message == collision.Message);
			}

			// Identical spellings pass at every depth, and so does a file named like a directory of the set: whether a
			// path may name a file and a directory at once is for the tree to decide (ValidateFileTree, PakWriter)
			ProjectPathSet tree;
			for (const std::string_view path :
				{ "Assets/Textures/A.png", "Assets/Textures/B.png", "Assets/Textures/Sub/C.png",
					"Assets/Models/Ship.glb", "Assets/TexturesOld/A.png", "Assets.txt", "Assets" })
			{
				CAPTURE(path);
				const Result<void> inserted = tree.Insert(path);
				CHECK_MESSAGE(inserted.IsOk(), DescribeError(inserted));
				CHECK(ValidateProjectPath(path, tree).IsOk());
			}
			CHECK(ValidateProjectPath("Assets/Textures/Sub/New.png", tree).IsOk());
			CHECK(GetErrorCode(ValidateProjectPath("Assets/Textures/SUB/New.png", tree)) == ErrorCode::Conflict);

			// FindEquivalent names a path or a directory of the set, or the directory that collides, and nothing for a
			// new path spelled alike or for a string that is no project path
			CHECK(tree.FindEquivalent("assets/textures/a.PNG")
				== std::optional<std::string_view>("Assets/Textures/A.png"));
			CHECK(tree.FindEquivalent("ASSETS/TEXTURES") == std::optional<std::string_view>("Assets/Textures"));
			CHECK(tree.FindEquivalent("Assets/Textures") == std::optional<std::string_view>("Assets/Textures"));
			CHECK(tree.FindEquivalent("Assets/textures/New.png") == std::optional<std::string_view>("Assets/Textures"));
			CHECK(tree.FindEquivalent("Assets/Textures/sub/x/y.png")
				== std::optional<std::string_view>("Assets/Textures/Sub"));
			CHECK_FALSE(tree.FindEquivalent("Assets/Textures/New.png").has_value());
			CHECK_FALSE(tree.FindEquivalent("Other/New.png").has_value());
			CHECK_FALSE(tree.FindEquivalent("Assets/Textures/").has_value());
			CHECK_FALSE(tree.FindEquivalent("assets/../Assets").has_value());
			CHECK_FALSE(tree.FindEquivalent("").has_value());
			// Contains is exact and knows the paths of the set, never only their directories
			CHECK(tree.Contains("Assets/Textures/A.png"));
			CHECK(tree.Contains("Assets"));
			CHECK_FALSE(tree.Contains("Assets/Textures"));
			CHECK_FALSE(tree.Contains("Assets/Textures/"));

			// A refused path adds nothing, not even the directories that are new to the set
			ProjectPathSet refusing;
			REQUIRE(refusing.Insert("Textures/A.png").IsOk());
			CHECK(GetErrorCode(refusing.Insert("textures/Sub/B.png")) == ErrorCode::Conflict);
			CHECK_FALSE(refusing.FindEquivalent("Textures/SUB/C.png").has_value());
			const Result<void> later = refusing.Insert("Textures/SUB/C.png");
			CHECK_MESSAGE(later.IsOk(), DescribeError(later));
		}

		TEST_CASE("FileSystem: an interrupted atomic write leaves the old file intact")
		{
			// In-process failures: the failed step's IOError, the old bytes (the new ones once the rename happened) and
			// no temporary file left behind, for every writer
			for (const Detail::AtomicWriteStep step : AtomicWriteSteps)
			{
				INFO(GetStepName(step));
				const Testing::TempDirectory directory;
				const std::string path = JoinPath(directory.GetPath(), "File.txt");
				const std::string source = JoinPath(directory.GetPath(), "Source.txt");
				WriteText(source, "new contents");

				WriteText(path, "old contents");
				{
					const ScopedStepFailure failure(step);
					const Result<void> written = FileSystem::WriteFileAtomic(path, AsBytes("new contents"));
					REQUIRE_FALSE(written.IsOk());
					CHECK(written.GetError().Code == ErrorCode::IOError);
					CHECK(written.GetError().Message.find(fmt::format("the {} step", GetStepName(step)))
						!= std::string::npos);
				}
				CHECK(ReadText(path) == GetContentsAfterFailure(step));
				CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt", "Source.txt" });

				WriteText(path, "old contents");
				{
					const ScopedStepFailure failure(step);
					Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
					if (step == Detail::AtomicWriteStep::Create)
					{
						CHECK(GetErrorCode(writer) == ErrorCode::IOError);
					}
					else
					{
						REQUIRE(writer.IsOk());
						AtomicFileWriter& streamer = *writer.GetValue();
						CHECK(streamer.GetPath() == path);
						const Result<void> first = streamer.Write(AsBytes("new "));
						const Result<void> second = streamer.Write(AsBytes("contents"));
						const Result<void> committed = streamer.Commit();
						const bool failsWrites = step == Detail::AtomicWriteStep::Write;
						CHECK(first.IsOk() == !failsWrites);
						CHECK(second.IsOk() == !failsWrites);
						REQUIRE_FALSE(committed.IsOk());
						// After a failure every later call returns that first error
						if (failsWrites)
						{
							CHECK(second.GetError().Message == first.GetError().Message);
							CHECK(committed.GetError().Message == first.GetError().Message);
						}
					}
				}
				CHECK(ReadText(path) == GetContentsAfterFailure(step));
				CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt", "Source.txt" });

				WriteText(path, "old contents");
				{
					const ScopedStepFailure failure(step);
					CHECK(GetErrorCode(FileSystem::Copy(source, path)) == ErrorCode::IOError);
				}
				CHECK(ReadText(path) == GetContentsAfterFailure(step));
				CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt", "Source.txt" });
			}

			// A writer destroyed without Commit removes its temporary file
			{
				const Testing::TempDirectory directory;
				const std::string path = JoinPath(directory.GetPath(), "File.txt");
				WriteText(path, "old contents");
				{
					Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
					REQUIRE(writer.IsOk());
					REQUIRE(writer.GetValue()->Write(AsBytes("new contents")).IsOk());
					CHECK(CountTemporaryFiles(directory.GetPath()) == 1u);
				}
				CHECK(ReadText(path) == "old contents");
				CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt" });
			}

			// A child ended with std::_Exit before each step, as a crash would end it: the old bytes until the rename;
			// a temporary file stays from Create to Replace, and the next write passes it by
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
			for (const Detail::AtomicWriteStep step : AtomicWriteSteps)
			{
				INFO(GetStepName(step));
				const Testing::TempDirectory directory;
				const std::string path = JoinPath(directory.GetPath(), "File.txt");
				WriteText(path, "old contents");

				const Result<ProcessResult> run =
					RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
								   .Arguments = { std::string(Testing::HelperOption), "AtomicWrite", path,
									   std::string(GetStepName(step)) } },
						HelperTimeoutMs);
				REQUIRE_MESSAGE(run.IsOk(), DescribeError(run));
				INFO(run.GetValue().Stderr);
				CHECK(run.GetValue().Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.GetValue().Exit.Code == static_cast<uint32_t>(InterruptedExitCode));

				CHECK(ReadText(path) == GetContentsAfterFailure(step));
				const bool leavesTemporaryFile = step == Detail::AtomicWriteStep::Write
					|| step == Detail::AtomicWriteStep::Flush || step == Detail::AtomicWriteStep::Replace;
				CHECK(CountTemporaryFiles(directory.GetPath()) == (leavesTemporaryFile ? 1u : 0u));
				WriteText(path, "later contents");
				CHECK(ReadText(path) == "later contents");
			}
		}

		TEST_CASE("FileSystem: AtomicFileWriter::Close releases the file and Commit still publishes")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "File.txt");
			WriteText(path, "old contents");
			{
				const ScopedStepRecorder recorder;
				Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
				REQUIRE_MESSAGE(writer.IsOk(), DescribeError(writer));
				AtomicFileWriter& streamer = *writer.GetValue();
				REQUIRE(streamer.Write(AsBytes("new ")).IsOk());
				REQUIRE(streamer.Write(AsBytes("contents")).IsOk());
				const Result<void> closed = streamer.Close();
				REQUIRE_MESSAGE(closed.IsOk(), DescribeError(closed));
				// Close runs the Flush step, and the closed temporary file waits beside the unchanged target
				CHECK(recorder.GetSteps() == std::vector<std::string>{ "Create", "Write", "Write", "Flush" });
				const std::vector<std::string> temporaryFiles = FindTemporaryFiles(directory.GetPath());
				REQUIRE(temporaryFiles.size() == 1);
				CHECK(ReadText(temporaryFiles[0]) == "new contents");
				CHECK(ReadText(path) == "old contents");
#if defined(_WIN32)
				// No handle of the writer is left: an exclusive open would fail with a sharing violation otherwise
				{
					FileHolder exclusive(temporaryFiles[0]);
				}
#endif
				// Writing after Close and closing twice are programmer errors, which leave the writer as it was
				CHECK_THROWS_AS(static_cast<void>(streamer.Write(AsBytes("more"))), Testing::AssertionFailure);
				CHECK_THROWS_AS(static_cast<void>(streamer.Close()), Testing::AssertionFailure);

				// Commit after Close runs only the Replace and SyncDirectory steps
				const Result<void> committed = streamer.Commit();
				CHECK_MESSAGE(committed.IsOk(), DescribeError(committed));
				CHECK(recorder.GetSteps()
					== std::vector<std::string>{ "Create", "Write", "Write", "Flush", "Replace", "SyncDirectory" });
				// Close after Commit is a programmer error too
				CHECK_THROWS_AS(static_cast<void>(streamer.Close()), Testing::AssertionFailure);
			}
			CHECK(ReadText(path) == "new contents");
			CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt" });

			// A closed writer holds no open file, so a caller that stages many files before it commits them holds one
			// open at a time: 200 staged files fit below a soft limit of 128 open files. Windows sets no such limit on
			// Win32 handles, so only POSIX lowers it; on Windows the exclusive open above proves the release.
			constexpr uint32_t StagedFileCount = 200;
			constexpr size_t OpenFileLimit = 128;
			static_assert(StagedFileCount > OpenFileLimit);
			const std::string stagedDirectory = JoinPath(directory.GetPath(), "Staged");
			RequireDirectories(stagedDirectory);
			std::vector<Scope<AtomicFileWriter>> writers;
			{
#if !defined(_WIN32)
				const ScopedOpenFileLimit limit(static_cast<rlim_t>(OpenFileLimit));
#endif
				for (uint32_t index = 0; index < StagedFileCount; ++index)
				{
					Result<Scope<AtomicFileWriter>> writer =
						AtomicFileWriter::Create(JoinPath(stagedDirectory, fmt::format("File{}.txt", index)));
					REQUIRE_MESSAGE(writer.IsOk(), DescribeError(writer));
					REQUIRE(writer.GetValue()->Write(AsBytes(fmt::format("contents {}", index))).IsOk());
					const Result<void> closed = writer.GetValue()->Close();
					REQUIRE_MESSAGE(closed.IsOk(), DescribeError(closed));
					writers.push_back(std::move(writer.GetValue()));
				}
				for (const Scope<AtomicFileWriter>& writer : writers)
				{
					const Result<void> committed = writer->Commit();
					REQUIRE_MESSAGE(committed.IsOk(), DescribeError(committed));
				}
			}
			writers.clear();
			const std::vector<std::string> published = ListPaths(stagedDirectory);
			CHECK(published.size() == StagedFileCount);
			for (uint32_t index = 0; index < StagedFileCount; ++index)
			{
				const std::string name = fmt::format("File{}.txt", index);
				CHECK(std::ranges::find(published, name) != published.end());
				CHECK(ReadText(JoinPath(stagedDirectory, name)) == fmt::format("contents {}", index));
			}
		}

		TEST_CASE("FileSystem: a failed step of a closed AtomicFileWriter leaves the old file and no temporary file")
		{
			// Close runs the Flush step and Commit the Replace and SyncDirectory steps: the old bytes stay until the
			// rename, and every failure leaves no temporary file behind, a failure of Close at once
			for (const Detail::AtomicWriteStep step : AtomicWriteSteps)
			{
				INFO(GetStepName(step));
				const Testing::TempDirectory directory;
				const std::string path = JoinPath(directory.GetPath(), "File.txt");
				WriteText(path, "old contents");
				{
					const ScopedStepFailure failure(step);
					Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
					if (step == Detail::AtomicWriteStep::Create)
					{
						CHECK(GetErrorCode(writer) == ErrorCode::IOError);
					}
					else
					{
						REQUIRE(writer.IsOk());
						AtomicFileWriter& streamer = *writer.GetValue();
						const Result<void> written = streamer.Write(AsBytes("new contents"));
						CHECK(written.IsOk() == (step != Detail::AtomicWriteStep::Write));
						const Result<void> closed = streamer.Close();
						const bool failsBeforeCommit =
							step == Detail::AtomicWriteStep::Write || step == Detail::AtomicWriteStep::Flush;
						CHECK(closed.IsOk() == !failsBeforeCommit);
						CHECK(CountTemporaryFiles(directory.GetPath()) == (failsBeforeCommit ? 0u : 1u));
						const Result<void> committed = streamer.Commit();
						REQUIRE_FALSE(committed.IsOk());
						CHECK(committed.GetError().Code == ErrorCode::IOError);
						CHECK(committed.GetError().Message.find(fmt::format("the {} step", GetStepName(step)))
							!= std::string::npos);
						// After a failure every later call returns that first error
						if (failsBeforeCommit)
						{
							REQUIRE_FALSE(closed.IsOk());
							CHECK(closed.GetError().Message == committed.GetError().Message);
						}
					}
				}
				CHECK(ReadText(path) == GetContentsAfterFailure(step));
				CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt" });
			}
		}

		TEST_CASE("FileSystem: a closed AtomicFileWriter destroyed before Commit removes its temporary file")
		{
			// As an open one does (Design/Core.md §3.1): a failed cook discards its closed, staged products this way
			// (OnyxTools/Cook/AssetCooker.h)
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "File.txt");
			WriteText(path, "old contents");
			{
				Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
				REQUIRE_MESSAGE(writer.IsOk(), DescribeError(writer));
				REQUIRE(writer.GetValue()->Write(AsBytes("new contents")).IsOk());
				const Result<void> closed = writer.GetValue()->Close();
				REQUIRE_MESSAGE(closed.IsOk(), DescribeError(closed));
				CHECK(CountTemporaryFiles(directory.GetPath()) == 1u);
			}
			CHECK(ReadText(path) == "old contents");
			CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt" });

			// A new target is not created either, and a writer closed without a byte written leaves nothing
			const std::string newPath = JoinPath(directory.GetPath(), "New.txt");
			{
				Result<Scope<AtomicFileWriter>> written = AtomicFileWriter::Create(newPath);
				REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
				REQUIRE(written.GetValue()->Write(AsBytes("new contents")).IsOk());
				REQUIRE(written.GetValue()->Close().IsOk());
				Result<Scope<AtomicFileWriter>> empty = AtomicFileWriter::Create(newPath);
				REQUIRE_MESSAGE(empty.IsOk(), DescribeError(empty));
				REQUIRE(empty.GetValue()->Close().IsOk());
				CHECK(ListPaths(directory.GetPath()).size() == 3u);
			}
			CHECK_FALSE(FileSystem::Exists(newPath));
			CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "File.txt" });
		}

		TEST_CASE("FileSystem: listings are sorted and symlinks never followed")
		{
			const Testing::TempDirectory directory;
			const std::string outside = JoinPath(directory.GetPath(), "Outside");
			RequireDirectories(outside);
			WriteText(JoinPath(outside, "Secret.txt"), "secret");

			const std::string tree = JoinPath(directory.GetPath(), "Tree");
			RequireDirectories(JoinPath(tree, "c/E"));
			WriteText(JoinPath(tree, "B.txt"), "bb");
			WriteText(JoinPath(tree, "a.txt"), "a");
			WriteText(JoinPath(tree, "Ä.txt"), "umlaut");
			WriteText(JoinPath(tree, "c/d.txt"), "dddd");
			WriteText(JoinPath(tree, "c/E/f.txt"), "fffff");
			REQUIRE(CreateSymlink(outside, JoinPath(tree, "LinkToOutside"), true));
			REQUIRE(CreateSymlink(JoinPath(tree, "a.txt"), JoinPath(tree, "LinkToFile"), false));
			REQUIRE(CreateSymlink("Missing.txt", JoinPath(tree, "Dangling"), false));

			// Byte order: upper case before lower case, ASCII before the UTF-8 of "Ä"
			CHECK(ListPaths(tree)
				== std::vector<std::string>{
					"B.txt", "Dangling", "LinkToFile", "LinkToOutside", "a.txt", "c", "Ä.txt" });
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(tree, true);
			REQUIRE_MESSAGE(entries.IsOk(), DescribeError(entries));
			std::vector<std::string> paths;
			for (const DirectoryEntry& entry : entries.GetValue())
				paths.push_back(entry.Path);
			// Nothing under LinkToOutside: the link is an entry of its own, never a directory to enter
			CHECK(paths
				== std::vector<std::string>{ "B.txt", "Dangling", "LinkToFile", "LinkToOutside", "a.txt", "c", "c/E",
					"c/E/f.txt", "c/d.txt", "Ä.txt" });

			const std::map<std::string, DirectoryEntry> listed = MapEntries(entries.GetValue());
			CHECK(listed.at("LinkToOutside").Type == FileType::Symlink);
			CHECK(listed.at("LinkToFile").Type == FileType::Symlink);
			CHECK(listed.at("Dangling").Type == FileType::Symlink);
			CHECK(listed.at("LinkToFile").Size == 0);
			CHECK(listed.at("c").Type == FileType::Directory);
			CHECK(listed.at("c").Size == 0);
			CHECK(listed.at("c/E/f.txt").Type == FileType::File);
			CHECK(listed.at("c/E/f.txt").Size == 5);
			CHECK(listed.at("B.txt").Size == 2);

			// GetInfo describes the entry itself, as the listing does
			const Result<FileInfo> linkInfo = FileSystem::GetInfo(JoinPath(tree, "LinkToOutside"));
			REQUIRE(linkInfo.IsOk());
			CHECK(linkInfo.GetValue().Type == FileType::Symlink);
			const Result<FileInfo> fileInfo = FileSystem::GetInfo(JoinPath(tree, "c/E/f.txt"));
			REQUIRE(fileInfo.IsOk());
			CHECK(fileInfo.GetValue().Type == FileType::File);
			CHECK(fileInfo.GetValue().Size == 5);
			CHECK(fileInfo.GetValue().ModificationTime == listed.at("c/E/f.txt").ModificationTime);
			CHECK(fileInfo.GetValue().ModificationTime > 0);
			CHECK(FileSystem::Exists(JoinPath(tree, "Dangling")));
			CHECK_FALSE(FileSystem::Exists(JoinPath(tree, "Missing.txt")));
			CHECK(GetErrorCode(FileSystem::GetInfo(JoinPath(tree, "Missing.txt"))) == ErrorCode::NotFound);

			// Copy never follows a link; Move and Remove act on the link itself
			CHECK(
				GetErrorCode(FileSystem::Copy(JoinPath(tree, "LinkToFile"), JoinPath(directory.GetPath(), "Copy.txt")))
				== ErrorCode::IOError);
			REQUIRE(FileSystem::Move(JoinPath(tree, "LinkToFile"), JoinPath(tree, "MovedLink")).IsOk());
			CHECK(FileSystem::GetInfo(JoinPath(tree, "MovedLink")).GetValue().Type == FileType::Symlink);
			CHECK(ReadText(JoinPath(tree, "a.txt")) == "a");
			REQUIRE(FileSystem::Remove(JoinPath(tree, "MovedLink")).IsOk());
			CHECK(ReadText(JoinPath(tree, "a.txt")) == "a");

			// RemoveAll removes the links and never their targets
			REQUIRE(FileSystem::RemoveAll(tree).IsOk());
			CHECK_FALSE(FileSystem::Exists(tree));
			CHECK(ReadText(JoinPath(outside, "Secret.txt")) == "secret");
		}

		TEST_CASE("FileSystem: a trailing '/' after a link names the link, which RemoveAll removes without its target")
		{
			const Testing::TempDirectory directory;
			const std::string target = JoinPath(directory.GetPath(), "Target");
			RequireDirectories(target);
			WriteText(JoinPath(target, "Kept.txt"), "kept");
			const std::string link = JoinPath(directory.GetPath(), "Link");
			REQUIRE(CreateSymlink(target, link, true));

			// POSIX resolves a link before a trailing '/', so "Link/" alone would name the target
			const Result<FileInfo> info = FileSystem::GetInfo(link + "/");
			REQUIRE_MESSAGE(info.IsOk(), DescribeError(info));
			CHECK(info.GetValue().Type == FileType::Symlink);
			// The listed path itself is followed, with or without the '/'
			CHECK(ListPaths(link + "/") == std::vector<std::string>{ "Kept.txt" });

			const Result<void> removed = FileSystem::RemoveAll(link + "//");
			REQUIRE_MESSAGE(removed.IsOk(), DescribeError(removed));
			CHECK_FALSE(FileSystem::Exists(link));
			CHECK(ReadText(JoinPath(target, "Kept.txt")) == "kept");

			REQUIRE(CreateSymlink(target, link, true));
			const Result<void> single = FileSystem::Remove(link + "/");
			REQUIRE_MESSAGE(single.IsOk(), DescribeError(single));
			CHECK_FALSE(FileSystem::Exists(link));
			CHECK(ReadText(JoinPath(target, "Kept.txt")) == "kept");
		}

		TEST_CASE("FileSystem: a path that ends in '.' or '..' is refused, so no link before it is followed")
		{
			// Here/Link points to Outer/Target, which holds A.txt and Sub/B.txt; Outer also holds Sibling.txt. POSIX
			// would resolve "Link/." to Target and "Link/.." to Outer, Windows to the link and to Here.
			const Testing::TempDirectory directory;
			const std::string outer = JoinPath(directory.GetPath(), "Outer");
			const std::string target = JoinPath(outer, "Target");
			RequireDirectories(JoinPath(target, "Sub"));
			WriteText(JoinPath(target, "A.txt"), "a");
			WriteText(JoinPath(target, "Sub/B.txt"), "b");
			WriteText(JoinPath(outer, "Sibling.txt"), "sibling");
			const std::string here = JoinPath(directory.GetPath(), "Here");
			RequireDirectories(here);
			const std::string link = JoinPath(here, "Link");
			REQUIRE(CreateSymlink(target, link, true));
			const std::string movedTo = JoinPath(directory.GetPath(), "Moved");
			const std::string sibling = JoinPath(outer, "Sibling.txt");

			// Every path that a call which changes the tree gets lies in this case's directory, so a broken refusal
			// harms nothing else; the reading calls come first, and the case stops at the first call that succeeds
			for (const std::string& path : { link + "/.", link + "/./", link + "/.//", link + "/..", link + "/Sub/..",
					 link + "/Sub/.", JoinPath(target, ".."), JoinPath(target, "Sub/.") })
			{
				CAPTURE(path);
				RequireInvalidArgument(FileSystem::GetInfo(path));
				REQUIRE_FALSE(FileSystem::Exists(path));
				RequireInvalidArgument(FileSystem::ListDirectory(path, false));
				RequireInvalidArgument(FileSystem::Move(path, movedTo));
				RequireInvalidArgument(FileSystem::Move(sibling, path));
				RequireInvalidArgument(FileSystem::Remove(path));
				RequireInvalidArgument(FileSystem::RemoveAll(path));
			}
			// "." and ".." alone name directories outside this case's directory, so only the reading calls take them
			for (const std::string_view path : { ".", "./", "..", "../" })
			{
				CAPTURE(path);
				RequireInvalidArgument(FileSystem::GetInfo(path));
				REQUIRE_FALSE(FileSystem::Exists(path));
			}
			const Result<FileInfo> refused = FileSystem::GetInfo(link + "/..");
			REQUIRE_FALSE(refused.IsOk());
			CHECK(refused.GetError().Message
				== fmt::format("Cannot read the metadata of \"{}/..\": its last segment \"..\" names no entry of its "
							   "own; name the directory itself",
					link));

			// Nothing changed: the link, its target and the target's parent are intact
			CHECK(FileSystem::GetInfo(link).GetValue().Type == FileType::Symlink);
			CHECK(ListPaths(here) == std::vector<std::string>{ "Link" });
			CHECK(ListPaths(outer, true)
				== std::vector<std::string>{
					"Sibling.txt", "Target", "Target/A.txt", "Target/Sub", "Target/Sub/B.txt" });
			CHECK_FALSE(FileSystem::Exists(movedTo));
			// Only the last segment counts: a "." or ".." before it is resolved by the OS, and a name that starts
			// with a dot is an entry
			CHECK(FileSystem::GetInfo(outer + "/./Sibling.txt").GetValue().Type == FileType::File);
			WriteText(JoinPath(outer, ".Hidden"), "hidden");
			CHECK(FileSystem::GetInfo(JoinPath(outer, ".Hidden")).GetValue().Type == FileType::File);
			REQUIRE(FileSystem::Remove(JoinPath(outer, ".Hidden")).IsOk());
		}

		TEST_CASE("FileSystem: RemoveAll never follows a directory swapped for a link during the removal")
		{
			const Testing::TempDirectory directory;
			const std::string victim = JoinPath(directory.GetPath(), "Victim");
			RequireDirectories(victim);
			for (int index = 0; index < 3; ++index)
				WriteText(JoinPath(victim, fmt::format("Victim{}.txt", index)), "victim");
			const std::string tree = JoinPath(directory.GetPath(), "Tree");
			RequireDirectories(JoinPath(tree, "Sub/Deeper"));
			WriteText(JoinPath(tree, "Sub/Inside.txt"), "inside");
			WriteText(JoinPath(tree, "Sub/Deeper/Deep.txt"), "deep");
			WriteText(JoinPath(tree, "Top.txt"), "top");

			// Once RemoveAll has listed Tree, and before it enters Sub, Sub becomes a link to Victim
			const std::string movedTo = JoinPath(directory.GetPath(), "Moved");
			GetSwapPlan() = SwapPlan{ .ListedDirectory = tree,
				.Swapped = JoinPath(tree, "Sub"),
				.MovedTo = movedTo,
				.Target = victim,
				.HasSwapped = false };
			{
				const ScopedTreeWalkHook hook(&SwapDirectoryForLink);
				const Result<void> removed = FileSystem::RemoveAll(tree);
				REQUIRE_MESSAGE(removed.IsOk(), DescribeError(removed));
			}
			REQUIRE(GetSwapPlan().HasSwapped);
			CHECK_FALSE(FileSystem::Exists(tree));
			// The link was removed, not entered: everything it points to stays
			CHECK(ListPaths(victim) == std::vector<std::string>{ "Victim0.txt", "Victim1.txt", "Victim2.txt" });
			// The moved directory is no longer part of the tree
			CHECK(ReadText(JoinPath(movedTo, "Inside.txt")) == "inside");
			CHECK(ReadText(JoinPath(movedTo, "Deeper/Deep.txt")) == "deep");
		}

#if !defined(_WIN32)
		// POSIX only: Windows opens each subdirectory by its path, so a directory above it that is swapped for a link
		// after the listing entered it is still followed there (KI-2.4-6)
		TEST_CASE("FileSystem: a recursive listing never follows a directory swapped for a link during the listing")
		{
			const Testing::TempDirectory directory;
			const std::string outside = JoinPath(directory.GetPath(), "Outside");
			const std::string tree = JoinPath(directory.GetPath(), "Tree");
			for (const std::string_view name : { "B0", "B1" })
			{
				RequireDirectories(JoinPath(outside, name));
				WriteText(JoinPath(outside, fmt::format("{}/Secret.txt", name)), "secret");
				RequireDirectories(JoinPath(tree, fmt::format("A/{}", name)));
				WriteText(JoinPath(tree, fmt::format("A/{}/Inside.txt", name)), "inside");
			}
			WriteText(JoinPath(tree, "Top.txt"), "top");

			// Once the listing has listed Tree/A, and before it enters B0 and B1, A becomes a link to Outside, which
			// holds a B0 and a B1 of its own
			const std::string movedTo = JoinPath(directory.GetPath(), "Moved");
			GetSwapPlan() = SwapPlan{ .ListedDirectory = JoinPath(tree, "A"),
				.Swapped = JoinPath(tree, "A"),
				.MovedTo = movedTo,
				.Target = outside,
				.HasSwapped = false };
			std::vector<std::string> paths;
			{
				const ScopedTreeWalkHook hook(&SwapDirectoryForLink);
				paths = ListPaths(tree, true);
			}
			REQUIRE(GetSwapPlan().HasSwapped);
			// The directories that the listing entered are listed, wherever they are now, never what the link holds
			CHECK(paths
				== std::vector<std::string>{ "A", "A/B0", "A/B0/Inside.txt", "A/B1", "A/B1/Inside.txt", "Top.txt" });
			CHECK(ListPaths(movedTo) == std::vector<std::string>{ "B0", "B1" });
			CHECK(FileSystem::GetInfo(JoinPath(tree, "A")).GetValue().Type == FileType::Symlink);
		}
#endif

		TEST_CASE("FileSystem: non-ASCII paths round-trip")
		{
			const Testing::TempDirectory directory;
			const std::vector<std::string> names = { "Château", "Ελληνικά", "Кириллица", "日本語", "🎮 Spiel",
				"Ünïcödé.txt" };
			for (const std::string& name : names)
				CHECK(ValidateProjectPath(name).IsOk());

			const std::string nested = JoinPath(directory.GetPath(), "Château/日本語/🎮 Spiel");
			RequireDirectories(nested);
			for (const std::string& name : names)
				WriteText(JoinPath(nested, name), "contents of " + name);

			// Listings return the names byte for byte, sorted by those bytes
			std::vector<std::string> expected = names;
			std::sort(expected.begin(), expected.end());
			CHECK(ListPaths(nested) == expected);
			const std::vector<std::string> recursive = ListPaths(JoinPath(directory.GetPath(), "Château"), true);
			CHECK(recursive.front() == "日本語");
			CHECK(recursive.at(1) == "日本語/🎮 Spiel");
			CHECK(recursive.back() == "日本語/🎮 Spiel/🎮 Spiel");
			for (const std::string& name : names)
			{
				INFO(name);
				CHECK(ReadText(JoinPath(nested, name)) == "contents of " + name);
				const Result<FileInfo> info = FileSystem::GetInfo(JoinPath(nested, name));
				REQUIRE(info.IsOk());
				CHECK(info.GetValue().Size == ("contents of " + name).size());
			}

			// Moves, copies and removals take the same names
			REQUIRE(FileSystem::Move(JoinPath(nested, "Château"), JoinPath(nested, "Schloß")).IsOk());
			REQUIRE(FileSystem::Copy(JoinPath(nested, "Schloß"), JoinPath(nested, "Замок")).IsOk());
			CHECK(ReadText(JoinPath(nested, "Замок")) == "contents of Château");
			CHECK_FALSE(FileSystem::Exists(JoinPath(nested, "Château")));
			const Result<std::string> absolute = FileSystem::MakeAbsolute(JoinPath(nested, "Ελληνικά"));
			REQUIRE(absolute.IsOk());
			CHECK(absolute.GetValue().ends_with("/Château/日本語/🎮 Spiel/Ελληνικά"));
			REQUIRE(FileSystem::Remove(JoinPath(nested, "Замок")).IsOk());
			REQUIRE(FileSystem::RemoveAll(JoinPath(directory.GetPath(), "Château")).IsOk());
			CHECK(ListPaths(directory.GetPath()).empty());
		}

		TEST_CASE("FileSystem: OwnerOnly creates mode 0600")
		{
			const Testing::TempDirectory directory;
#if defined(_WIN32)
			// An owner-only DACL (Design/Core.md §3.1): protected, with one ACE for the owner
			for (const std::string& path : WriteWithEachWriter(directory, FilePermissions::OwnerOnly))
			{
				INFO(path);
				CHECK(HasOwnerOnlyDACL(path));
			}
			const std::array<std::string, 3> defaultPaths = WriteWithEachWriter(directory, FilePermissions::Default);
			CHECK_FALSE(HasOwnerOnlyDACL(defaultPaths[0]));
#else
			const ScopedUmask processMask(022);
			for (const std::string& path : WriteWithEachWriter(directory, FilePermissions::Default))
				CHECK(GetMode(path) == 0644u);
			// Replacing a file gives it the new permissions, never the old file's mode
			for (const std::string& path : WriteWithEachWriter(directory, FilePermissions::OwnerOnly))
			{
				INFO(path);
				CHECK(GetMode(path) == 0600u);
			}
			// The umask only takes bits away, so 0600 never widens
			const ScopedUmask openMask(0);
			WriteText(JoinPath(directory.GetPath(), "Session.json"), "{}", FilePermissions::OwnerOnly);
			CHECK(GetMode(JoinPath(directory.GetPath(), "Session.json")) == 0600u);
#endif
		}

		TEST_CASE("FileSystem: Executable creates mode 0755")
		{
			const Testing::TempDirectory directory;
#if defined(_WIN32)
			// On Windows Executable is Default (FileSystem.h): the files carry the inherited ACL and read back
			for (const std::string& path : WriteWithEachWriter(directory, FilePermissions::Executable))
			{
				INFO(path);
				CHECK(FileSystem::Exists(path));
				CHECK_FALSE(HasOwnerOnlyDACL(path));
			}
#else
			const ScopedUmask processMask(022);
			for (const std::string& path : WriteWithEachWriter(directory, FilePermissions::Executable))
			{
				INFO(path);
				CHECK(GetMode(path) == 0755u);
			}
			// The umask applies as it does to every program's files
			const ScopedUmask groupMask(027);
			WriteText(JoinPath(directory.GetPath(), "Player"), "#!", FilePermissions::Executable);
			CHECK(GetMode(JoinPath(directory.GetPath(), "Player")) == 0750u);
#endif
		}

		TEST_CASE("FileSystem: a 300-character absolute path is created, read, moved and removed")
		{
			// Windows reaches it through the "\\?\" form without LongPathsEnabled (Design/Core.md §6)
			const Testing::TempDirectory directory;
			std::string deep = directory.GetPath();
			int level = 0;
			while (deep.size() < 300)
				deep = JoinPath(deep, fmt::format("Level{:02}_abcdefghijklmnopqrstuvwxyz", ++level));
			REQUIRE(deep.size() >= 300);
			RequireDirectories(deep);
			CHECK(FileSystem::GetInfo(deep).GetValue().Type == FileType::Directory);

			const std::string file = JoinPath(deep, "File.txt");
			WriteText(file, "far below");
			CHECK(ReadText(file) == "far below");
			const std::string moved = JoinPath(deep, "Moved.txt");
			REQUIRE(FileSystem::Move(file, moved).IsOk());
			CHECK(ListPaths(deep) == std::vector<std::string>{ "Moved.txt" });
			REQUIRE(FileSystem::Copy(moved, file).IsOk());
			CHECK(ReadText(file) == "far below");
			const Result<std::string> absolute = FileSystem::MakeAbsolute(file);
			REQUIRE(absolute.IsOk());
			CHECK(absolute.GetValue() == file);
			REQUIRE(FileSystem::Remove(file).IsOk());

			const std::string top = JoinPath(directory.GetPath(), "Level01_abcdefghijklmnopqrstuvwxyz");
			REQUIRE(FileSystem::RemoveAll(top).IsOk());
			CHECK_FALSE(FileSystem::Exists(moved));
			CHECK_FALSE(FileSystem::Exists(top));
		}

		TEST_CASE("FileSystem: a file that another handle holds is replaced, moved and removed")
		{
			// Windows refuses to rename or remove a file while another handle holds it without sharing, and Onyx
			// retries 20 times 50 ms apart (Design/Core.md §3.1), so each operation waits for the release 150 ms later.
			// POSIX renames and removes a held file at once.
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Held.txt");
			WriteText(path, "old contents");
			{
				FileHolder holder(path);
				std::thread releaser = ReleaseSoon(holder);
				const Result<void> written = FileSystem::WriteFileAtomic(path, AsBytes("new contents"));
				releaser.join();
				CHECK_MESSAGE(written.IsOk(), DescribeError(written));
			}
			CHECK(ReadText(path) == "new contents");

			const std::string moved = JoinPath(directory.GetPath(), "Moved.txt");
			{
				FileHolder holder(path);
				std::thread releaser = ReleaseSoon(holder);
				const Result<void> result = FileSystem::Move(path, moved);
				releaser.join();
				CHECK_MESSAGE(result.IsOk(), DescribeError(result));
			}
			CHECK(ReadText(moved) == "new contents");

			const std::string folder = JoinPath(directory.GetPath(), "Folder");
			const std::string inside = JoinPath(folder, "Inside.txt");
			RequireDirectories(folder);
			REQUIRE(FileSystem::Move(moved, inside).IsOk());
			{
				FileHolder holder(inside);
				std::thread releaser = ReleaseSoon(holder);
				const Result<void> removed = FileSystem::RemoveAll(folder);
				releaser.join();
				CHECK_MESSAGE(removed.IsOk(), DescribeError(removed));
			}
			CHECK_FALSE(FileSystem::Exists(folder));
		}

		TEST_CASE("FileSystem: an atomic write replaces a file that a reader holds open")
		{
			// Every Onyx reader shares deletion, so each replace step renames over a file that a reader holds, as POSIX
			// rename does; Windows renames by handle with POSIX semantics (Design/Core.md §3.1). A reader keeps the
			// bytes that it opened, while a new open reads the new ones.
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Held.txt");
			const std::string source = JoinPath(directory.GetPath(), "Source.txt");
			WriteText(path, "old contents");

			// Each reader stays open to the end of the case, beside the bytes that it read at once
			std::vector<Scope<File>> readers;
			std::vector<std::string> openedContents;
			const auto holdReader = [&]() {
				Result<Scope<File>> reader = File::OpenRead(path);
				REQUIRE_MESSAGE(reader.IsOk(), DescribeError(reader));
				openedContents.push_back(ReadOpenedText(*reader.GetValue()));
				readers.push_back(std::move(reader).GetValue());
			};

			holdReader();
			const Result<void> written = FileSystem::WriteFileAtomic(path, AsBytes("written atomically"));
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
			CHECK(ReadText(path) == "written atomically");

			holdReader();
			{
				Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
				REQUIRE_MESSAGE(writer.IsOk(), DescribeError(writer));
				REQUIRE(writer.GetValue()->Write(AsBytes("committed by a writer")).IsOk());
				const Result<void> committed = writer.GetValue()->Commit();
				REQUIRE_MESSAGE(committed.IsOk(), DescribeError(committed));
			}
			CHECK(ReadText(path) == "committed by a writer");

			WriteText(source, "copied over it");
			holdReader();
			const Result<void> copied = FileSystem::Copy(source, path);
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(path) == "copied over it");

			WriteText(source, "moved over it");
			holdReader();
			const Result<void> moved = FileSystem::Move(source, path);
			REQUIRE_MESSAGE(moved.IsOk(), DescribeError(moved));
			CHECK(ReadText(path) == "moved over it");

			// Every reader still reads the file that it opened, each replaced since; only the newest file has a name
			CHECK(openedContents
				== std::vector<std::string>{
					"old contents", "written atomically", "committed by a writer", "copied over it" });
			REQUIRE(readers.size() == openedContents.size());
			for (size_t index = 0; index < readers.size(); ++index)
			{
				CAPTURE(index);
				CHECK(readers[index]->GetSize() == openedContents[index].size());
				CHECK(ReadOpenedText(*readers[index]) == openedContents[index]);
			}
			CHECK(ListPaths(directory.GetPath()) == std::vector<std::string>{ "Held.txt" });
		}

		TEST_CASE("FileSystem: RemoveAll removes a tree while a reader holds one of its files")
		{
			// Every Onyx reader (File, VFSFile, PakFile) shares deletion, so RemoveAll takes the names of the files
			// that readers hold and removes the directories above them too, as POSIX unlink and rmdir do; Windows
			// deletes each entry by handle with POSIX semantics (Design/Core.md §3.1, decision K-a), where its legacy
			// deletion left the held files in their directories, so RemoveAll failed. Each reader keeps reading the
			// bytes that it opened.
			const Testing::TempDirectory directory;
			const std::string tree = JoinPath(directory.GetPath(), "Tree");
			const std::string held = JoinPath(tree, "Sub/Deeper/Held.txt");
			const std::string archive = JoinPath(tree, "Sub/Deeper/Archive.oxpak");
			RequireDirectories(JoinPath(tree, "Sub/Deeper"));
			WriteText(held, "held by a File");
			WriteText(JoinPath(tree, "Sub/Mounted.txt"), "held by a VFSFile");
			WriteText(JoinPath(tree, "Top.txt"), "top");
			PakWriter writer;
			const Result<void> added =
				writer.AddFile("Packed.txt", Buffer::Copy(std::string_view("held by a PakFile")));
			REQUIRE_MESSAGE(added.IsOk(), DescribeError(added));
			const Result<void> packed = writer.Write(archive);
			REQUIRE_MESSAGE(packed.IsOk(), DescribeError(packed));

			const Result<Scope<File>> file = File::OpenRead(held);
			REQUIRE_MESSAGE(file.IsOk(), DescribeError(file));
			VirtualFileSystem vfs;
			const Result<void> mount = vfs.MountDirectory("Assets", JoinPath(tree, "Sub"));
			REQUIRE_MESSAGE(mount.IsOk(), DescribeError(mount));
			const Result<Scope<VFSFile>> mounted = vfs.OpenFile("Assets/Mounted.txt");
			REQUIRE_MESSAGE(mounted.IsOk(), DescribeError(mounted));
			const Result<Ref<PakFile>> pak = PakFile::Open(archive);
			REQUIRE_MESSAGE(pak.IsOk(), DescribeError(pak));
			const PakEntry* entry = pak.GetValue()->Find("Packed.txt");
			REQUIRE(entry != nullptr);

			const Result<void> removed = FileSystem::RemoveAll(tree);
			REQUIRE_MESSAGE(removed.IsOk(), DescribeError(removed));
			CHECK_FALSE(FileSystem::Exists(tree));
			CHECK(ListPaths(directory.GetPath()).empty());

			// The readers still read the bytes that they opened
			CHECK(ReadOpenedText(*file.GetValue()) == "held by a File");
			CHECK(ReadOpenedText(*mounted.GetValue()) == "held by a VFSFile");
			const Result<Buffer> unpacked = pak.GetValue()->Read(*entry);
			REQUIRE_MESSAGE(unpacked.IsOk(), DescribeError(unpacked));
			CHECK(unpacked.GetValue().GetText() == "held by a PakFile");
			const Result<void> verified = pak.GetValue()->VerifyAll();
			CHECK_MESSAGE(verified.IsOk(), DescribeError(verified));
		}

		TEST_CASE("FileSystem: Remove frees the name of a file that a reader holds")
		{
			// As POSIX unlink does, Remove takes the name of a file that a reader holds, sharing deletion as every Onyx
			// reader does, while the reader keeps the file: a new file can take the name, and the emptied directory can
			// go; Windows deletes by handle with POSIX semantics (Design/Core.md §3.1, decision K-a)
			const Testing::TempDirectory directory;
			const std::string folder = JoinPath(directory.GetPath(), "Folder");
			const std::string path = JoinPath(folder, "Held.txt");
			RequireDirectories(folder);
			WriteText(path, "old contents");
			const Result<Scope<File>> reader = File::OpenRead(path);
			REQUIRE_MESSAGE(reader.IsOk(), DescribeError(reader));

			const Result<void> removed = FileSystem::Remove(path);
			REQUIRE_MESSAGE(removed.IsOk(), DescribeError(removed));
			// The name is gone at once: nothing is at the path, and no listing shows it
			CHECK_FALSE(FileSystem::Exists(path));
			CHECK(ListPaths(folder).empty());

			// A new file takes the name while the reader lives, and the reader keeps the old bytes
			WriteText(path, "new contents");
			CHECK(ReadText(path) == "new contents");
			CHECK(ReadOpenedText(*reader.GetValue()) == "old contents");

			// With the new file removed too, the empty directory goes while the reader still holds the old file
			const Result<void> removedAgain = FileSystem::Remove(path);
			REQUIRE_MESSAGE(removedAgain.IsOk(), DescribeError(removedAgain));
			const Result<void> removedFolder = FileSystem::Remove(folder);
			REQUIRE_MESSAGE(removedFolder.IsOk(), DescribeError(removedFolder));
			CHECK_FALSE(FileSystem::Exists(folder));
			CHECK(ReadOpenedText(*reader.GetValue()) == "old contents");
		}

		TEST_CASE("FileSystem: Remove and RemoveAll remove read-only files")
		{
			// POSIX removes a file whatever its mode, Windows a read-only one only once FILE_ATTRIBUTE_READONLY is
			// cleared, which Remove and RemoveAll do through the handle that deletes the file (Design/Core.md §3.1):
			// Remove opens only a read-only entry with FILE_WRITE_ATTRIBUTES, which clearing the attribute needs
			const Testing::TempDirectory directory;
			const std::string single = JoinPath(directory.GetPath(), "ReadOnly.txt");
			WriteText(single, "read-only");
			REQUIRE(MakeReadOnly(single));
			const Result<void> removed = FileSystem::Remove(single);
			REQUIRE_MESSAGE(removed.IsOk(), DescribeError(removed));
			CHECK_FALSE(FileSystem::Exists(single));

			const std::string tree = JoinPath(directory.GetPath(), "Tree");
			RequireDirectories(JoinPath(tree, "Sub"));
			for (const std::string_view name : { "Top.txt", "Sub/Deep.txt" })
			{
				const std::string path = JoinPath(tree, name);
				WriteText(path, "read-only");
				REQUIRE(MakeReadOnly(path));
			}
			const Result<void> removedTree = FileSystem::RemoveAll(tree);
			REQUIRE_MESSAGE(removedTree.IsOk(), DescribeError(removedTree));
			CHECK_FALSE(FileSystem::Exists(tree));
		}

		TEST_CASE("FileSystem: the path helpers split and join '/' paths")
		{
			CHECK(JoinPath("Assets", "Player.lua") == "Assets/Player.lua");
			CHECK(JoinPath("", "Player.lua") == "Player.lua");
			CHECK(JoinPath("Assets", "") == "Assets");
			CHECK(JoinPath("/", "x") == "/x");
			CHECK(JoinPath("Assets/", "x") == "Assets/x");
			CHECK(JoinPath("C:/", "x") == "C:/x");

			CHECK(GetParentPath("Assets/Models/Ship.glb") == "Assets/Models");
			CHECK(GetParentPath("Ship.glb").empty());
			CHECK(GetParentPath("/x") == "/");
			CHECK(GetParentPath("C:/x") == "C:/");
			CHECK(GetParentPath("/") == "/");

			CHECK(GetFileName("Assets/Ship.glb") == "Ship.glb");
			CHECK(GetFileName("Ship.glb") == "Ship.glb");
			CHECK(GetFileName("Assets/").empty());

			CHECK(GetExtension("Ship.glb") == ".glb");
			CHECK(GetExtension("Assets/Scene.oxscene.meta") == ".meta");
			CHECK(GetExtension(".gitignore").empty());
			CHECK(GetExtension("Assets.d/README").empty());
			CHECK(GetExtension("..").empty());

			CHECK(GetStem("Assets/Ship.glb") == "Ship");
			CHECK(GetStem(".gitignore") == ".gitignore");
			CHECK(GetStem("Scene.oxscene.meta") == "Scene.oxscene");

			// The views point into the argument
			const std::string path = "Assets/Ship.glb";
			CHECK(GetFileName(path).data() == path.data() + 7);
		}

		TEST_CASE("FileSystem: ReadFile and File::ReadAt read whole files, ranges and the size limit")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Digits.txt");
			WriteText(path, "0123456789");

			CHECK(ReadText(path) == "0123456789");
			CHECK(FileSystem::ReadFile(path, 10).IsOk());
			const Result<Buffer> tooLarge = FileSystem::ReadFile(path, 9);
			REQUIRE_FALSE(tooLarge.IsOk());
			CHECK(tooLarge.GetError().Code == ErrorCode::ParseError);
			CHECK(tooLarge.GetError().Message.find("10 bytes") != std::string::npos);
			CHECK(tooLarge.GetError().Message.find("limit of 9") != std::string::npos);
			WriteText(JoinPath(directory.GetPath(), "Empty.txt"), "");
			CHECK(FileSystem::ReadFile(JoinPath(directory.GetPath(), "Empty.txt")).GetValue().GetSize() == 0);

			const Result<Scope<File>> opened = File::OpenRead(path);
			REQUIRE(opened.IsOk());
			const File& file = *opened.GetValue();
			CHECK(file.GetSize() == 10);
			CHECK(file.GetPath() == path);
			std::array<std::byte, 4> range = {};
			CHECK(file.ReadAt(3, range).GetValue() == 4);
			CHECK(std::string_view(reinterpret_cast<const char*>(range.data()), 4) == "3456");
			CHECK(file.ReadAt(8, range).GetValue() == 2);
			CHECK(file.ReadAt(10, range).GetValue() == 0);
			CHECK(file.ReadAt(1000, range).GetValue() == 0);

			// Positional reads serve several threads at once
			std::array<bool, 4> isConsistent = {};
			std::vector<std::thread> readers;
			readers.reserve(isConsistent.size());
			for (size_t reader = 0; reader < isConsistent.size(); ++reader)
			{
				readers.emplace_back([&file, &isConsistent, reader]() {
					bool consistent = true;
					for (uint64_t round = 0; round < 1000; ++round)
					{
						const uint64_t offset = (round + reader) % 10;
						std::array<std::byte, 1> digit = {};
						const Result<size_t> read = file.ReadAt(offset, digit);
						consistent = consistent && read.IsOk() && read.GetValue() == 1
							&& static_cast<char>(digit[0]) == static_cast<char>('0' + offset);
					}
					isConsistent[reader] = consistent;
				});
			}
			for (std::thread& reader : readers)
				reader.join();
			for (const bool consistent : isConsistent)
				CHECK(consistent);

			// Nothing there is NotFound; a directory is no file
			CHECK(GetErrorCode(FileSystem::ReadFile(JoinPath(directory.GetPath(), "Missing.txt")))
				== ErrorCode::NotFound);
			const Result<Scope<File>> folder = File::OpenRead(directory.GetPath());
			REQUIRE_FALSE(folder.IsOk());
			CHECK(folder.GetError().Code == ErrorCode::IOError);
		}

		TEST_CASE("FileSystem: CreateDirectories, Remove, RemoveAll, Move and Copy report their errors")
		{
			const Testing::TempDirectory directory;
			const std::string& root = directory.GetPath();
			const std::string file = JoinPath(root, "File.txt");
			WriteText(file, "file");

			// CreateDirectories: an existing directory succeeds, a file in the way fails
			RequireDirectories(JoinPath(root, "a/b/c"));
			RequireDirectories(JoinPath(root, "a/b/c/"));
			CHECK(GetErrorCode(FileSystem::CreateDirectories(file)) == ErrorCode::IOError);
			CHECK(GetErrorCode(FileSystem::CreateDirectories(JoinPath(file, "below"))) == ErrorCode::IOError);

			// Remove: NotFound when nothing is there; a directory must be empty
			CHECK(GetErrorCode(FileSystem::Remove(JoinPath(root, "Missing"))) == ErrorCode::NotFound);
			CHECK(GetErrorCode(FileSystem::Remove(JoinPath(root, "a"))) == ErrorCode::IOError);
			REQUIRE(FileSystem::Remove(JoinPath(root, "a/b/c")).IsOk());
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "a/b/c")));

			// RemoveAll: nothing there succeeds
			CHECK(FileSystem::RemoveAll(JoinPath(root, "Missing")).IsOk());
			WriteText(JoinPath(root, "a/b/Deep.txt"), "deep");
			REQUIRE(FileSystem::RemoveAll(JoinPath(root, "a")).IsOk());
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "a")));

			// Move: a file replaces a file; a directory needs its target absent
			const std::string other = JoinPath(root, "Other.txt");
			WriteText(other, "other");
			REQUIRE(FileSystem::Move(other, file).IsOk());
			CHECK(ReadText(file) == "other");
			CHECK_FALSE(FileSystem::Exists(other));
			CHECK(GetErrorCode(FileSystem::Move(other, file)) == ErrorCode::NotFound);
			RequireDirectories(JoinPath(root, "Folder/Inner"));
			RequireDirectories(JoinPath(root, "Taken"));
			CHECK(GetErrorCode(FileSystem::Move(JoinPath(root, "Folder"), JoinPath(root, "Taken")))
				== ErrorCode::IOError);
			CHECK(GetErrorCode(FileSystem::Move(file, JoinPath(root, "Taken"))) == ErrorCode::IOError);
			REQUIRE(FileSystem::Move(JoinPath(root, "Folder"), JoinPath(root, "Renamed")).IsOk());
			CHECK(FileSystem::GetInfo(JoinPath(root, "Renamed/Inner")).GetValue().Type == FileType::Directory);

			// Copy: one regular file, replacing the target; never a directory or a missing file
			REQUIRE(FileSystem::Copy(file, JoinPath(root, "Copy.txt")).IsOk());
			WriteText(other, "replaced");
			REQUIRE(FileSystem::Copy(other, JoinPath(root, "Copy.txt")).IsOk());
			CHECK(ReadText(JoinPath(root, "Copy.txt")) == "replaced");
			CHECK(GetErrorCode(FileSystem::Copy(JoinPath(root, "Renamed"), JoinPath(root, "Dir.txt")))
				== ErrorCode::IOError);
			CHECK(GetErrorCode(FileSystem::Copy(JoinPath(root, "Missing"), JoinPath(root, "Dir.txt")))
				== ErrorCode::NotFound);
			const std::optional<ErrorCode> noFolder =
				GetErrorCode(FileSystem::Copy(file, JoinPath(root, "NoFolder/Copy.txt")));
			CHECK(noFolder.has_value());
			CHECK(noFolder != ErrorCode::NotFound);

			// Commit runs once (asserted)
			{
				Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(JoinPath(root, "Once.txt"));
				REQUIRE(writer.IsOk());
				REQUIRE(writer.GetValue()->Commit().IsOk());
				CHECK_THROWS_AS(static_cast<void>(writer.GetValue()->Commit()), Testing::AssertionFailure);
			}
			CHECK(ReadText(JoinPath(root, "Once.txt")).empty());

			// U+0000 fits in no path; the path lies in this case's directory, so a broken check would write nothing
			// outside it. The empty path, which names no directory of this case, is the child's below.
			const std::string withNull = JoinPath(root, std::string_view("a\0b", 3));
			CHECK(GetErrorCode(FileSystem::WriteFileAtomic(withNull, AsBytes("x"))) == ErrorCode::InvalidArgument);
			CHECK(GetErrorCode(FileSystem::CreateDirectories(withNull)) == ErrorCode::InvalidArgument);
			CHECK(GetErrorCode(FileSystem::Remove(withNull)) == ErrorCode::InvalidArgument);
			CHECK(GetErrorCode(FileSystem::RemoveAll(withNull)) == ErrorCode::InvalidArgument);
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "a")));
			CHECK_FALSE(FileSystem::Exists(""));
		}

		TEST_CASE("FileSystem: Remove, RemoveAll and Move refuse roots and Windows device paths")
		{
			// GetRootForm applies the text rules of every OS at once, so these Linux runs prove the Windows forms too
			using NativeFileSystem::RootForm;
			struct Case
			{
				std::string_view Path;
				RootForm Form = RootForm::None;
			};
			constexpr std::array Cases = {
				// "/" in every spelling, and the current drive's root on Windows
				Case{ "/", RootForm::FileSystemRoot },
				Case{ "//", RootForm::FileSystemRoot },
				Case{ "///", RootForm::FileSystemRoot },
				Case{ "/.", RootForm::FileSystemRoot },
				Case{ "/..", RootForm::FileSystemRoot },
				Case{ "/x/..", RootForm::FileSystemRoot },
				Case{ "/x/../..", RootForm::FileSystemRoot },
				Case{ "\\", RootForm::FileSystemRoot },
				// Drive roots
				Case{ "C:/", RootForm::FileSystemRoot },
				Case{ "c:\\", RootForm::FileSystemRoot },
				Case{ "C:/x/..", RootForm::FileSystemRoot },
				Case{ "C:\\x\\..\\..", RootForm::FileSystemRoot },
				// A drive's working directory, or a directory above it
				Case{ "C:", RootForm::DriveWorkingDirectory },
				Case{ "C:.", RootForm::DriveWorkingDirectory },
				Case{ "c:..", RootForm::DriveWorkingDirectory },
				Case{ "C:x/..", RootForm::DriveWorkingDirectory },
				Case{ "C:x/.", RootForm::DriveWorkingDirectory },
				// Share roots
				Case{ "//server/share", RootForm::FileSystemRoot },
				Case{ "//server", RootForm::FileSystemRoot },
				Case{ "\\\\server\\share\\", RootForm::FileSystemRoot },
				Case{ "//server/share/x/..", RootForm::FileSystemRoot },
				// Extended-length forms that name a volume or a share first, at its root
				Case{ "\\\\?\\C:\\", RootForm::FileSystemRoot },
				Case{ "\\\\?\\C:", RootForm::FileSystemRoot },
				Case{ "//?/c:/", RootForm::FileSystemRoot },
				Case{ "\\\\?\\C:\\x\\..", RootForm::FileSystemRoot },
				Case{ "\\\\?\\UNC\\server\\share\\", RootForm::FileSystemRoot },
				Case{ "\\\\?\\unc\\server\\share", RootForm::FileSystemRoot },
				Case{ "\\\\?\\UNC\\server", RootForm::FileSystemRoot },
				Case{ "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\", RootForm::FileSystemRoot },
				Case{ "\\\\?\\volume{01234567-89ab-cdef-0123-456789abcdef}", RootForm::FileSystemRoot },
				// The device and NT namespaces, below a root or not: "\\.\" and "\??\" with either separator, and an
				// extended-length path that names no drive, share or volume first. Win32 normalizes "\\.\C:\ " to "C:\"
				// and "\\.\X:\..\UNC\server\share" to a share; "\\?\GLOBALROOT\Device\Mup\server\share\" is a share.
				Case{ "\\\\.\\C:", RootForm::DeviceNamespace },
				Case{ "\\\\.\\C:\\ ", RootForm::DeviceNamespace },
				Case{ "\\\\.\\C:\\x", RootForm::DeviceNamespace },
				Case{ "\\\\.\\X:\\..\\UNC\\server\\share", RootForm::DeviceNamespace },
				Case{ "\\\\.\\pipe\\Name", RootForm::DeviceNamespace },
				Case{ "//./NUL", RootForm::DeviceNamespace },
				Case{ "\\??\\C:\\", RootForm::DeviceNamespace },
				Case{ "\\??\\C:\\x", RootForm::DeviceNamespace },
				// The NT prefix with '/': the second '?' is escaped, so the literal holds no trigraph
				Case{ "/?\?/UNC/server/share/x", RootForm::DeviceNamespace },
				Case{ "\\\\?\\", RootForm::DeviceNamespace },
				Case{ "\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\", RootForm::DeviceNamespace },
				Case{ "\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\x", RootForm::DeviceNamespace },
				Case{ "\\\\?\\GLOBALROOT\\Device\\Mup\\server\\share\\", RootForm::DeviceNamespace },
				Case{ "\\\\?\\GLOBALROOT\\??\\UNC\\server\\share\\", RootForm::DeviceNamespace },
				Case{ "\\\\?\\Global\\C:\\", RootForm::DeviceNamespace },
				Case{ "\\\\?\\HarddiskVolume1\\x", RootForm::DeviceNamespace },
				Case{ "\\\\?\\Volume{}\\x", RootForm::DeviceNamespace },
				// Entries below a root, and relative paths, whose absolute form decides
				Case{ "", RootForm::None },
				Case{ "/x", RootForm::None },
				Case{ "/x/../y", RootForm::None },
				Case{ "C:/x", RootForm::None },
				Case{ "//server/share/x", RootForm::None },
				Case{ "\\\\?\\C:\\x", RootForm::None },
				Case{ "//?/c:/x/", RootForm::None },
				Case{ "\\\\?\\UNC\\server\\share\\x", RootForm::None },
				Case{ "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\x", RootForm::None },
				Case{ "//.x/share/z", RootForm::None },
				Case{ "x", RootForm::None },
				Case{ ".", RootForm::None },
				Case{ "..", RootForm::None },
				Case{ "../..", RootForm::None },
				Case{ "C:x", RootForm::None },
				Case{ "C:x/../y", RootForm::None },
				Case{ "1:/", RootForm::None },
			};
			for (const Case& entry : Cases)
			{
				const int form = static_cast<int>(entry.Form);
				CAPTURE(entry.Path);
				CAPTURE(form);
				CHECK(NativeFileSystem::GetRootForm(entry.Path) == entry.Form);
			}

			// The calls themselves run in a child (rule S3): it gets a write root and a working directory in this
			// case's directory, so even a refusal that failed could change nothing outside it (the child also aborts
			// every tree walk)
			const Testing::TempDirectory directory;
			const std::string root = JoinPath(directory.GetPath(), "Root");
			const std::string work = JoinPath(directory.GetPath(), "Work");
			RequireDirectories(root);
			RequireDirectories(work);
			WriteText(JoinPath(work, "Kept.txt"), "kept");
			const ProcessResult run =
				Testing::RunDoctestChild("FileSystem: child that passes roots and empty paths to the changing calls",
					{ EnvironmentVariable{ .Name = std::string(TestWriteGuard::RootsVariable), .Value = root } }, work);
			CAPTURE(run.Stdout);
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(Testing::Contains(run.Stdout, "1 passed | 0 failed"));
			CHECK(ListPaths(directory.GetPath(), true) == std::vector<std::string>{ "Root", "Work", "Work/Kept.txt" });
			CHECK(ReadText(JoinPath(work, "Kept.txt")) == "kept");
		}

		// The child of the case above. It runs only with the test write guard on at a root below the test output
		// directory and with an aborting tree-walk hook, so that nothing can be removed even if a refusal failed.
		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("FileSystem: child that passes roots and empty paths to the changing calls" * doctest::skip())
		{
			const std::string roots = ReadEnvironmentVariable(TestWriteGuard::RootsVariable).value_or(std::string());
			REQUIRE_FALSE(roots.empty());
			const Result<std::string> writeRoot = TestWriteGuard::ResolveRoot(roots);
			const Result<std::string> output = TestWriteGuard::ResolveRoot(Testing::GetTestOutputDirectory());
			REQUIRE_MESSAGE(writeRoot.IsOk(), DescribeError(writeRoot));
			REQUIRE_MESSAGE(output.IsOk(), DescribeError(output));
			REQUIRE(TestWriteGuard::IsAtOrBelow(writeRoot.GetValue(), output.GetValue()));
			REQUIRE(writeRoot.GetValue() != output.GetValue());
			const Result<std::string> workingDirectory = FileSystem::MakeAbsolute(".");
			REQUIRE_MESSAGE(workingDirectory.IsOk(), DescribeError(workingDirectory));
			const Result<std::string> physicalWorkingDirectory =
				TestWriteGuard::ResolveRoot(workingDirectory.GetValue());
			REQUIRE_MESSAGE(physicalWorkingDirectory.IsOk(), DescribeError(physicalWorkingDirectory));
			REQUIRE(TestWriteGuard::IsAtOrBelow(physicalWorkingDirectory.GetValue(), output.GetValue()));
			const ScopedTreeWalkHook abortingHook([](std::string_view) { std::abort(); });

			constexpr std::string_view RootReason = "it names the root of a file system, never an entry of its own";
			constexpr std::string_view DotReason =
				"its last segment \".\" names no entry of its own; name the directory itself";
			constexpr std::string_view DotDotReason =
				"its last segment \"..\" names no entry of its own; name the directory itself";
			constexpr std::string_view DriveReason = "it names the working directory of the drive \"C:\", or a "
													 "directory above it, never an entry of its own; name the "
													 "directory itself";
			constexpr std::string_view DeviceNamespace =
				"the Windows device or NT namespace, where a path can name a whole volume or share; name the entry by "
				"its drive, share or volume path";
			const std::string deviceReason = fmt::format("it lies in {}", DeviceNamespace);
			struct Refusal
			{
				std::string Path;
				std::string Reason;
			};
			std::vector<Refusal> refusals = {
				{ "/", std::string(RootReason) },
				{ "//", std::string(RootReason) },
				{ "///", std::string(RootReason) },
				{ "/.", std::string(DotReason) },
				{ "/..", std::string(DotDotReason) },
				{ "/x/..", std::string(DotDotReason) },
				{ "\\", std::string(RootReason) },
				{ "C:/", std::string(RootReason) },
				{ "c:\\", std::string(RootReason) },
				{ "C:/x/..", std::string(DotDotReason) },
				{ "C:", std::string(DriveReason) },
				{ "C:.", std::string(DriveReason) },
				{ "C:x/..", std::string(DotDotReason) },
				{ "//server/share", std::string(RootReason) },
				{ "\\\\server\\share\\", std::string(RootReason) },
				{ "\\\\?\\C:\\", std::string(RootReason) },
				{ "\\\\?\\UNC\\server\\share\\", std::string(RootReason) },
				{ "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\", std::string(RootReason) },
				// The device and NT namespaces, roots and entries below them alike
				{ "\\\\.\\C:", deviceReason },
				{ "\\\\.\\C:\\ ", deviceReason },
				{ "\\\\.\\C:\\x", deviceReason },
				{ "\\\\.\\X:\\..\\UNC\\server\\share", deviceReason },
				{ "\\??\\C:\\", deviceReason },
				{ "\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\", deviceReason },
				{ "\\\\?\\GLOBALROOT\\Device\\Mup\\server\\share\\", deviceReason },
				{ "\\\\?\\GLOBALROOT\\??\\UNC\\server\\share\\", deviceReason },
				// Relative paths that climb from the working directory to "/": a last segment ".." on every OS
				{ "../../../../../../../../../../../../../../../../../../../../../../../../../../../../../../..",
					std::string(DotDotReason) },
			};
			std::string climb;
			for (int level = 0; level < 64; ++level)
				climb += "../";
			refusals.push_back({ climb, std::string(DotDotReason) });
			std::string backslashClimb;
			for (int level = 0; level < 64; ++level)
				backslashClimb += "..\\";
#if defined(_WIN32)
			refusals.push_back({ backslashClimb, std::string(DotDotReason) });
			// GetFullPathNameW makes a device name a device path (Microsoft's "File path formats on Windows systems"),
			// which is refused in its absolute form
			refusals.push_back({ "NUL", fmt::format("its absolute form \"//./NUL\" lies in {}", DeviceNamespace) });
#else
			// POSIX reads the whole text as one name, but the rules of every OS apply: on Windows it climbs to a root
			refusals.push_back({ backslashClimb,
				fmt::format("it names the root of a file system, \"{}\", never an entry of its own",
					JoinPath(workingDirectory.GetValue(), backslashClimb)) });
#endif

			const std::string movedTo = JoinPath(workingDirectory.GetValue(), "Moved");
			const std::string source = JoinPath(workingDirectory.GetValue(), "Missing.txt");
			for (const Refusal& refusal : refusals)
			{
				CAPTURE(refusal.Path);
				const auto checkRefusal = [&](const Result<void>& result, std::string_view action) {
					CHECK(GetErrorCode(result) == ErrorCode::InvalidArgument);
					if (!result.IsOk())
					{
						CHECK(result.GetError().Message
							== fmt::format("Cannot {} \"{}\": {}", action, refusal.Path, refusal.Reason));
					}
				};
				checkRefusal(FileSystem::Remove(refusal.Path), "remove");
				checkRefusal(FileSystem::RemoveAll(refusal.Path), "remove");
				checkRefusal(FileSystem::Move(refusal.Path, movedTo), "move");
				checkRefusal(FileSystem::Move(source, refusal.Path), "move a file to");
			}

			// The empty path names nothing: no call resolves it against the working directory
			CHECK(GetErrorCode(FileSystem::Remove("")) == ErrorCode::NotFound);
			CHECK(FileSystem::RemoveAll("").IsOk());
			CHECK(GetErrorCode(FileSystem::Move("", movedTo)) == ErrorCode::NotFound);
			CHECK(GetErrorCode(FileSystem::Move(source, "")) == ErrorCode::IOError);
			CHECK(GetErrorCode(FileSystem::CreateDirectories("")) == ErrorCode::IOError);
			CHECK(GetErrorCode(FileSystem::WriteFileAtomic("", AsBytes("x"))) == ErrorCode::IOError);
			CHECK_FALSE(FileSystem::Exists(movedTo));
		}

		TEST_CASE("FileSystem: MakeAbsolute normalizes paths against the working directory")
		{
			const Testing::TempDirectory directory;
			const std::string& root = directory.GetPath();
			CHECK(FileSystem::MakeAbsolute(JoinPath(root, "a/./b/../c")).GetValue() == JoinPath(root, "a/c"));
			CHECK(FileSystem::MakeAbsolute(JoinPath(root, "a//b/")).GetValue() == JoinPath(root, "a/b"));

			const Result<std::string> workingDirectory = FileSystem::MakeAbsolute(".");
			REQUIRE(workingDirectory.IsOk());
			CHECK(FileSystem::MakeAbsolute("x/y").GetValue() == JoinPath(workingDirectory.GetValue(), "x/y"));
			CHECK(FileSystem::MakeAbsolute("x/../..").GetValue()
				== std::string(GetParentPath(workingDirectory.GetValue())));
			CHECK(GetErrorCode(FileSystem::MakeAbsolute("")) == ErrorCode::InvalidArgument);
#if defined(_WIN32)
			// "C:\x" input becomes "C:/x"
			CHECK(FileSystem::MakeAbsolute("C:\\Onyx\\..\\Games\\.\\Trifall").GetValue() == "C:/Games/Trifall");
#else
			CHECK(FileSystem::MakeAbsolute("/a/../../b").GetValue() == "/b");
			CHECK(FileSystem::MakeAbsolute("//a///b/.").GetValue() == "/a/b");
#endif
		}
	}

}
