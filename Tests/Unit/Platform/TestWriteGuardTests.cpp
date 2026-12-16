#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/Termination.h"
#include "Onyx/Platform/TestWriteGuard.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#if defined(_WIN32)
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
#else
#include <unistd.h>

#include <csignal>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The test write guard (Platform/TestWriteGuard.h; Design/Testing.md §2.3). Every child that the guard stops runs with
// ONYX_TEST_WRITE_ROOTS naming a directory inside this case's TempDirectory, which also holds everything outside that
// root that the child is asked to change (rule S3), so a guard that failed would change nothing outside the
// TempDirectory either.
namespace Onyx::Testing {

	namespace {

		using NativeFileSystem::TreeChange;

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span(text.data(), text.size()));
		}

		void WriteText(std::string_view path, std::string_view text)
		{
			const Result<void> written = FileSystem::WriteFileAtomic(path, AsBytes(text));
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
		}

		void RequireDirectories(std::string_view path)
		{
			const Result<void> created = FileSystem::CreateDirectories(path);
			REQUIRE_MESSAGE(created.IsOk(), DescribeError(created));
		}

		// The whole file as text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string ReadText(std::string_view path)
		{
			const Result<Buffer> contents = FileSystem::ReadFile(path);
			if (!contents.IsOk())
				return "<" + contents.GetError().ToString() + ">";
			return std::string(contents.GetValue().GetText());
		}

		// Every entry below directory in listing order, a directory with a '/' and a file with its text, or the error
		// in angle brackets; it never throws, so a CHECK may compare it. With ignoreTemporaryFiles, the temporary files
		// of atomic writes (".<name>.<pid>-<n>.tmp") are left out.
		std::string DescribeTree(std::string_view directory, bool ignoreTemporaryFiles = false)
		{
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, true);
			if (!entries.IsOk())
				return "<" + entries.GetError().ToString() + ">";
			std::string description;
			for (const DirectoryEntry& entry : entries.GetValue())
			{
				const std::string_view name = GetFileName(entry.Path);
				if (ignoreTemporaryFiles && name.starts_with('.') && name.ends_with(".tmp"))
					continue;
				if (entry.Type == FileType::Directory)
					description += entry.Path + "/\n";
				else if (entry.Type == FileType::Symlink)
					description += entry.Path + " (link)\n";
				else
					description += entry.Path + "=" + ReadText(JoinPath(directory, entry.Path)) + "\n";
			}
			return description;
		}

		// Creates link, a symbolic link to target (a directory when isDirectory), which only tests create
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

		// Calls one guarded function with path, as the probe helper's <Function> names it, and returns its result;
		// other is the source of Copy and MoveTo, the target of MoveFrom, the narrower write root that
		// AtomicFileWriter::Commit runs under and the unresolvable one that UnresolvableRoot sets before its write.
		// UnsetRoot and EmptyRoot unset or empty the variable before their write; UnsetRootCheck and EmptyRootCheck
		// do the same before the guard's check alone, NativeFileSystem::CheckTreeChange, which changes nothing.
		Result<void> CallGuardedFunction(std::string_view function, const std::string& path, const std::string& other)
		{
			if (function == "WriteFileAtomic")
				return FileSystem::WriteFileAtomic(path, AsBytes("probe"));
			if (function == "Copy")
				return FileSystem::Copy(other, path);
			if (function == "CreateDirectories")
				return FileSystem::CreateDirectories(path);
			if (function == "Remove")
				return FileSystem::Remove(path);
			if (function == "RemoveAll")
				return FileSystem::RemoveAll(path);
			if (function == "MoveFrom")
				return FileSystem::Move(path, other);
			if (function == "MoveTo")
				return FileSystem::Move(other, path);
			if (function == "AtomicFileWriter::Create" || function == "AtomicFileWriter::Commit")
			{
				Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(path);
				if (!writer.IsOk())
					return writer.GetError();
				OX_TRY(writer.GetValue()->Write(AsBytes("probe")));
				// The variable is read on every guarded call, so Commit checks the target against the narrower root
				if (function == "AtomicFileWriter::Commit")
					OX_TRY(WriteEnvironmentVariable(TestWriteGuard::RootsVariable, other));
				return writer.GetValue()->Commit();
			}
			if (function == "OpenFileForAppend")
			{
				const Result<Onyx::Detail::FileHandle> file = Onyx::Detail::OpenFileForAppend(path, 0);
				if (!file.IsOk())
					return file.GetError();
				if (std::fputs("probe\n", file.GetValue().get()) < 0)
					return Error{ .Code = ErrorCode::IOError, .Message = "Cannot append to the probe's log file" };
				return {};
			}
			if (function == "Termination::Install")
				return Termination::Install({ path }, 0);
			// A write inside the root after the variable changed to other, a root that cannot be resolved
			if (function == "UnresolvableRoot")
			{
				OX_TRY(WriteEnvironmentVariable(TestWriteGuard::RootsVariable, other));
				return FileSystem::WriteFileAtomic(path, AsBytes("probe"));
			}
			// A write after the variable was unset or emptied, which confines nothing
			if (function == "UnsetRoot" || function == "EmptyRoot")
			{
				const std::optional<std::string_view> value =
					function == "EmptyRoot" ? std::optional<std::string_view>("") : std::nullopt;
				OX_TRY(WriteEnvironmentVariable(TestWriteGuard::RootsVariable, value));
				return FileSystem::WriteFileAtomic(path, AsBytes("probe"));
			}
			// The guard's check of every kind of change at path, and no change, after the variable was unset or
			// emptied: the check only reads the environment and, at most, resolves path
			if (function == "UnsetRootCheck" || function == "EmptyRootCheck")
			{
				const std::optional<std::string_view> value =
					function == "EmptyRootCheck" ? std::optional<std::string_view>("") : std::nullopt;
				OX_TRY(WriteEnvironmentVariable(TestWriteGuard::RootsVariable, value));
				for (const TreeChange change : { TreeChange::Entry, TreeChange::Directory, TreeChange::FollowedEntry })
					NativeFileSystem::CheckTreeChange(function, path, change);
				return {};
			}
			return Error{ .Code = ErrorCode::InvalidArgument, .Message = fmt::format("Unknown function {}", function) };
		}

		// "--onyx-helper TestWriteGuardProbe <Function> <Path> [<Other>]": calls one guarded function
		// (CallGuardedFunction) under the ONYX_TEST_WRITE_ROOTS that the parent gave it, which must be set (rule S3).
		// Prints "done" and returns 0 when the call succeeded, prints the error and returns 1 when it failed; the guard
		// ends it with std::abort() before a change outside the write root.
		OX_TEST_HELPER(TestWriteGuardProbe)
		{
			const std::optional<std::string> roots = ReadEnvironmentVariable(TestWriteGuard::RootsVariable);
			REQUIRE((roots.has_value() && !roots->empty()));
			REQUIRE(arguments.size() >= 2);
			const std::string path(arguments[1]);
			const std::string other = arguments.size() >= 3 ? std::string(arguments[2]) : std::string();
			const Result<void> result = CallGuardedFunction(arguments[0], path, other);
			const std::string line = result.IsOk() ? std::string("done\n") : result.GetError().ToString() + "\n";
			std::fputs(line.c_str(), stdout);
			return result.IsOk() ? 0 : 1;
		}

		// A guarded function as the probe helper calls it, the name that the guard's Critical line gives it, and the
		// entry below Outside that it would change there
		struct Probe
		{
			std::string_view Function;
			std::string_view GuardedName;
			std::string_view OutsideEntry;
		};

		constexpr std::array FileSystemProbes = {
			Probe{ "WriteFileAtomic", "FileSystem::WriteFileAtomic", "File.txt" },
			Probe{ "Copy", "FileSystem::Copy", "File.txt" },
			Probe{ "CreateDirectories", "FileSystem::CreateDirectories", "New/Deeper" },
			Probe{ "Remove", "FileSystem::Remove", "File.txt" },
			Probe{ "RemoveAll", "FileSystem::RemoveAll", "Dir" },
			Probe{ "MoveFrom", "FileSystem::Move", "File.txt" },
			Probe{ "MoveTo", "FileSystem::Move", "File.txt" },
		};

		constexpr std::array OtherProbes = {
			Probe{ "AtomicFileWriter::Create", "AtomicFileWriter::Create", "File.txt" },
			Probe{ "AtomicFileWriter::Commit", "AtomicFileWriter::Commit", "File.txt" },
			Probe{ "OpenFileForAppend", "Detail::OpenFileForAppend", "File.txt" },
			Probe{ "Termination::Install", "Termination::Install", "File.txt" },
		};

		// One TempDirectory that holds the write root, Root, and the directory outside it, Outside (rule S3): Root
		// holds Inside.txt, the directory Sub and Link, a link to Outside; Outside holds File.txt and Dir/Deep.txt
		class GuardFixture
		{
		public:
			GuardFixture()
				: m_Root(JoinPath(m_Directory.GetPath(), "Root")), m_Outside(JoinPath(m_Directory.GetPath(), "Outside"))
			{
				RequireDirectories(JoinPath(m_Root, "Sub"));
				WriteText(JoinPath(m_Root, "Inside.txt"), "inside");
				RequireDirectories(JoinPath(m_Outside, "Dir"));
				WriteText(JoinPath(m_Outside, "File.txt"), "outside");
				WriteText(JoinPath(m_Outside, "Dir/Deep.txt"), "deep");
				REQUIRE(CreateSymlink(m_Outside, JoinPath(m_Root, "Link"), true));
			}

			const std::string& GetDirectory() const { return m_Directory.GetPath(); }
			const std::string& GetRoot() const { return m_Root; }
			const std::string& GetOutside() const { return m_Outside; }

			// The spellings of Outside/<entry> that the guard must see through: direct, through Root/Link, and through
			// ".." from Root
			std::array<std::string, 3> GetOutsideSpellings(std::string_view entry) const
			{
				return { JoinPath(m_Outside, entry), JoinPath(JoinPath(m_Root, "Link"), entry),
					JoinPath(JoinPath(m_Root, "../Outside"), entry) };
			}
		private:
			TempDirectory m_Directory;
			std::string m_Root;
			std::string m_Outside;
		};

		// The probe helper under the write root root; working directory and other arguments as given
		ProcessResult RunProbe(
			std::string_view root, std::string_view function, std::string_view path, std::string_view other = {})
		{
			std::vector<std::string> arguments = { std::string(function), std::string(path) };
			if (!other.empty())
				arguments.emplace_back(other);
			return RunHelperChild("TestWriteGuardProbe", std::move(arguments),
				{ EnvironmentVariable{
					.Name = std::string(TestWriteGuard::RootsVariable), .Value = std::string(root) } });
		}

		// The guard ended the child as std::abort() does: SIGABRT (POSIX), exit code 3 (Windows, where TestMain makes
		// abort() skip its message box and fault report), with one Critical line that names guardedName and path
		void CheckStoppedByGuard(const ProcessResult& run, std::string_view guardedName, std::string_view path)
		{
			CAPTURE(run.Stdout);
			CAPTURE(run.Stderr);
#if defined(_WIN32)
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 3);
#else
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGABRT));
#endif
			const std::string expected =
				fmt::format("[critical] The test write guard stops {} before it changes \"{}\": ", guardedName, path);
			CHECK(Contains(run.Stderr, expected));
			size_t lineCount = 0;
			for (const std::string& line : SplitLines(run.Stderr))
			{
				if (Contains(line, "The test write guard stops"))
					++lineCount;
			}
			CHECK(lineCount == 1);
			CHECK_FALSE(Contains(run.Stdout, "done"));
		}

		// Each probe changes Outside three ways and is stopped every time, leaving Outside as it was; every spelling
		// resolves to the one physical entry, which the guard's line names with the resolved root and the variable
		void CheckProbesStopped(std::span<const Probe> probes)
		{
			for (const Probe& probe : probes)
			{
				const GuardFixture fixture;
				const Result<std::string> physical = NativeFileSystem::ResolveExistingPath(fixture.GetDirectory());
				REQUIRE_MESSAGE(physical.IsOk(), DescribeError(physical));
				const std::string reason =
					fmt::format("it resolves to \"{}\", outside the write root \"{}\" ({} is \"{}\")",
						JoinPath(JoinPath(physical.GetValue(), "Outside"), probe.OutsideEntry),
						JoinPath(physical.GetValue(), "Root"), TestWriteGuard::RootsVariable, fixture.GetRoot());
				const std::string before = DescribeTree(fixture.GetOutside());
				for (const std::string& path : fixture.GetOutsideSpellings(probe.OutsideEntry))
				{
					CAPTURE(probe.Function);
					CAPTURE(path);
					// Commit runs under the narrower Root only after Create made the temporary file beside the target
					const bool isCommit = probe.Function == "AtomicFileWriter::Commit";
					const std::string root = isCommit ? fixture.GetDirectory() : fixture.GetRoot();
					std::string other;
					if (probe.Function == "Copy" || probe.Function == "MoveTo")
						other = JoinPath(fixture.GetRoot(), "Inside.txt");
					else if (probe.Function == "MoveFrom")
						other = JoinPath(fixture.GetRoot(), "Moved.txt");
					else if (isCommit)
						other = fixture.GetRoot();
					const ProcessResult run = RunProbe(root, probe.Function, path, other);
					CheckStoppedByGuard(run, probe.GuardedName, path);
					// Commit too runs under Root, which the variable names by then
					CHECK(Contains(run.Stderr, fmt::format("\": {}", reason)));
					CHECK(DescribeTree(fixture.GetOutside(), isCommit) == before);
					CHECK(ReadText(JoinPath(fixture.GetRoot(), "Inside.txt")) == "inside");
					CHECK_FALSE(FileSystem::Exists(JoinPath(fixture.GetRoot(), "Moved.txt")));
				}
			}
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("TestWriteGuard: IsAtOrBelow compares whole segments")
		{
			struct Case
			{
				std::string_view Path;
				std::string_view Directory;
				bool IsAtOrBelow = false;
			};
			constexpr std::array Cases = {
				Case{ "/T/Inside", "/T/Inside", true },
				Case{ "/T/Inside/x", "/T/Inside", true },
				Case{ "/T/Inside/x/y", "/T/Inside", true },
				Case{ "/T/InsideX", "/T/Inside", false },
				Case{ "/T", "/T/Inside", false },
				Case{ "/T/Other/x", "/T/Inside", false },
				Case{ "/x", "/", true },
				Case{ "/", "/", true },
				Case{ "C:/x", "C:/", true },
				Case{ "D:/x", "C:/", false },
				Case{ "C:/T/Inside/x", "C:/T/Inside", true },
				Case{ "C:/T/InsideX", "C:/T/Inside", false },
				Case{ "//server/share/x", "//server/share", true },
				Case{ "//server/shareX/x", "//server/share", false },
				Case{ "", "/T/Inside", false },
			};
			for (const Case& entry : Cases)
			{
				CAPTURE(entry.Path);
				CAPTURE(entry.Directory);
				CHECK(TestWriteGuard::IsAtOrBelow(entry.Path, entry.Directory) == entry.IsAtOrBelow);
			}
		}

		TEST_CASE("TestWriteGuard: ResolveRoot resolves an absolute directory through its links")
		{
			// A/B is a directory, Link points to it, Dangling to nothing
			const TempDirectory directory;
			const std::string& path = directory.GetPath();
			RequireDirectories(JoinPath(path, "A/B"));
			REQUIRE(CreateSymlink(JoinPath(path, "A/B"), JoinPath(path, "Link"), true));
			REQUIRE(CreateSymlink(JoinPath(path, "Nothing"), JoinPath(path, "Dangling"), false));
			const Result<std::string> physical = NativeFileSystem::ResolveExistingPath(path);
			REQUIRE_MESSAGE(physical.IsOk(), DescribeError(physical));
			const std::string& resolved = physical.GetValue();

			CHECK(TestWriteGuard::ResolveRoot(path).GetValue() == resolved);
			// A link at the directory itself is followed, and a part that does not exist yet stays text
			CHECK(TestWriteGuard::ResolveRoot(JoinPath(path, "Link")).GetValue() == JoinPath(resolved, "A/B"));
			CHECK(TestWriteGuard::ResolveRoot(JoinPath(path, "Link/C/D")).GetValue() == JoinPath(resolved, "A/B/C/D"));
			CHECK(TestWriteGuard::ResolveRoot(JoinPath(path, "Missing/Deeper")).GetValue()
				== JoinPath(resolved, "Missing/Deeper"));

			// Only an absolute directory names a root, and a link to nothing names none
			for (const std::string& root : { std::string("Relative/Root"), std::string(), JoinPath(path, "Dangling") })
			{
				CAPTURE(root);
				const Result<std::string> refused = TestWriteGuard::ResolveRoot(root);
				REQUIRE_FALSE(refused.IsOk());
				CHECK(refused.GetError().Code == ErrorCode::InvalidArgument);
			}

#if defined(_WIN32)
			// Windows also refuses a root that no Windows call can take, and one whose absolute form starts with no
			// root: a "\\?\" path whose rest starts neither with "UNC" in upper case and a separator, nor with a drive
			// letter, ':' and a separator, nor with a separator. Both fail before any file-system call.
			struct WindowsRefusal
			{
				std::string Root;
				std::string_view MessagePart;
			};
			const std::vector<WindowsRefusal> windowsRefusals = {
				{ JoinPath(path, "\xFF"), "is not well-formed UTF-8" },
				{ "\\\\?\\C:", "starts with no root" },
				{ "\\\\?\\unc\\server\\share", "starts with no root" },
				{ "\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\", "starts with no root" },
				{ "\\\\?\\GLOBALROOT\\Device\\Mup\\server\\share", "starts with no root" },
			};
			for (const WindowsRefusal& refusal : windowsRefusals)
			{
				CAPTURE(refusal.Root);
				const Result<std::string> refused = TestWriteGuard::ResolveRoot(refusal.Root);
				REQUIRE_FALSE(refused.IsOk());
				CHECK(refused.GetError().Code == ErrorCode::InvalidArgument);
				CHECK_MESSAGE(Contains(refused.GetError().Message, refusal.MessagePart), refused.GetError().Message);
			}
#endif
		}

		TEST_CASE("TestWriteGuard: a path resolves as the OS call will resolve it")
		{
			// A/B is a directory, File.txt a file; Link points to A/B, FileLink to File.txt, Dangling to nothing
			const TempDirectory directory;
			const std::string& path = directory.GetPath();
			RequireDirectories(JoinPath(path, "A/B"));
			WriteText(JoinPath(path, "File.txt"), "file");
			REQUIRE(CreateSymlink(JoinPath(path, "A/B"), JoinPath(path, "Link"), true));
			REQUIRE(CreateSymlink(JoinPath(path, "File.txt"), JoinPath(path, "FileLink"), false));
			REQUIRE(CreateSymlink(JoinPath(path, "Nothing"), JoinPath(path, "Dangling"), false));
			const Result<std::string> physical = NativeFileSystem::ResolveExistingPath(path);
			REQUIRE_MESSAGE(physical.IsOk(), DescribeError(physical));
			const std::string& resolved = physical.GetValue();

			struct Case
			{
				std::string Path;
				TreeChange Change = TreeChange::Entry;
				std::string Resolved;
			};
			const std::vector<Case> cases = {
				// An entry, existing or not, is itself
				{ JoinPath(path, "File.txt"), TreeChange::Entry, JoinPath(resolved, "File.txt") },
				{ JoinPath(path, "Missing"), TreeChange::Entry, JoinPath(resolved, "Missing") },
				{ JoinPath(path, "Missing/Deeper/x"), TreeChange::Directory, JoinPath(resolved, "Missing/Deeper/x") },
				// A link at the last segment is the link itself, which unlink, rename and mkdir never follow
				{ JoinPath(path, "Link"), TreeChange::Entry, JoinPath(resolved, "Link") },
				{ JoinPath(path, "Link"), TreeChange::Directory, JoinPath(resolved, "Link") },
				{ JoinPath(path, "FileLink"), TreeChange::Entry, JoinPath(resolved, "FileLink") },
				{ JoinPath(path, "Dangling"), TreeChange::Entry, JoinPath(resolved, "Dangling") },
				// A link among the parents is resolved
				{ JoinPath(path, "Link/x"), TreeChange::Entry, JoinPath(resolved, "A/B/x") },
				{ JoinPath(path, "Link/New/x"), TreeChange::Entry, JoinPath(resolved, "A/B/New/x") },
				{ JoinPath(path, "New/"), TreeChange::Directory, JoinPath(resolved, "New") },
				// An open through a link to a file with a trailing '/' resolves to the link's target on every OS:
				// Windows drops the separator and follows the link, and POSIX resolves a link before a trailing '/'
				{ JoinPath(path, "FileLink/"), TreeChange::FollowedEntry, JoinPath(resolved, "File.txt") },
#if defined(_WIN32)
				// Windows drops a trailing separator as text before any call (Utils::ToExtendedPath), so the call acts
				// on a link there itself; an input already in the "\\?\" form keeps its separator, as Windows receives
				// it, and resolves through a link there
				{ JoinPath(path, "Link/"), TreeChange::Entry, JoinPath(resolved, "Link") },
				{ JoinPath(path, "FileLink/"), TreeChange::Entry, JoinPath(resolved, "FileLink") },
				{ Utils::ToUTF8(Utils::ToExtendedPath(JoinPath(path, "Link")).GetValue()) + "\\", TreeChange::Entry,
					JoinPath(resolved, "A/B") },
#else
				// POSIX resolves the last segment through a link before a trailing '/', so the path names the link's
				// target; where that is a file, the OS call itself fails, since a trailing '/' needs a directory
				{ JoinPath(path, "Link/"), TreeChange::Entry, JoinPath(resolved, "A/B") },
				{ JoinPath(path, "FileLink/"), TreeChange::Entry, JoinPath(resolved, "File.txt") },
#endif
				// A FollowedEntry link resolves to its target, which O_CREAT without O_EXCL opens
				{ JoinPath(path, "FileLink"), TreeChange::FollowedEntry, JoinPath(resolved, "File.txt") },
				{ JoinPath(path, "File.txt"), TreeChange::FollowedEntry, JoinPath(resolved, "File.txt") },
				{ JoinPath(path, "Missing"), TreeChange::FollowedEntry, JoinPath(resolved, "Missing") },
				// "." before existing parts
				{ JoinPath(path, "A/./B/x"), TreeChange::Entry, JoinPath(resolved, "A/B/x") },
#if defined(_WIN32)
				// Windows removes ".." as text before any call resolves a link
				{ JoinPath(path, "Link/../y"), TreeChange::Entry, JoinPath(resolved, "y") },
#else
				// POSIX resolves ".." physically, after the link: Link/.. is A
				{ JoinPath(path, "Link/../y"), TreeChange::Entry, JoinPath(resolved, "A/y") },
#endif
			};
			for (const Case& entry : cases)
			{
				const int change = static_cast<int>(entry.Change);
				CAPTURE(entry.Path);
				CAPTURE(change);
				const Result<std::string> result = NativeFileSystem::ResolveTreeChange(entry.Path, entry.Change);
				CHECK_MESSAGE(result.IsOk(), DescribeError(result));
				if (result.IsOk())
					CHECK(result.GetValue() == entry.Resolved);
			}

			// A relative path resolves against the working directory
			const Result<std::string> workingDirectory = FileSystem::MakeAbsolute(".");
			REQUIRE_MESSAGE(workingDirectory.IsOk(), DescribeError(workingDirectory));
			const Result<std::string> physicalWorkingDirectory =
				NativeFileSystem::ResolveExistingPath(workingDirectory.GetValue());
			REQUIRE_MESSAGE(physicalWorkingDirectory.IsOk(), DescribeError(physicalWorkingDirectory));
			CHECK(NativeFileSystem::ResolveTreeChange("RelativeName", TreeChange::Entry).GetValue()
				== JoinPath(physicalWorkingDirectory.GetValue(), "RelativeName"));

			// Errors, which the guard counts as outside the write root
			struct Refusal
			{
				std::string Path;
				TreeChange Change = TreeChange::Entry;
				std::string_view MessagePart;
			};
			const std::vector<Refusal> refusals = {
				{ std::string(), TreeChange::Entry, "Cannot resolve the empty path: it names no file" },
				{ JoinPath(path, std::string_view("a\0b", 3)), TreeChange::Entry, "holds U+0000" },
				{ JoinPath(path, "Dangling"), TreeChange::FollowedEntry, "is a symbolic link to nothing" },
#if !defined(_WIN32)
				// POSIX resolves "." and ".." only once the part before them exists, through whatever it is then
				{ JoinPath(path, "Missing/../x"), TreeChange::Entry,
					"its segment \"..\" follows a part that does not" },
				{ JoinPath(path, "Missing/./x"), TreeChange::Entry, "its segment \".\" follows a part that does not" },
				{ JoinPath(path, "Missing/.."), TreeChange::Directory,
					"its segment \"..\" follows a part that does not" },
#endif
			};
			for (const Refusal& refusal : refusals)
			{
				CAPTURE(refusal.Path);
				const Result<std::string> result = NativeFileSystem::ResolveTreeChange(refusal.Path, refusal.Change);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == ErrorCode::InvalidArgument);
				CHECK_MESSAGE(Contains(result.GetError().Message, refusal.MessagePart), result.GetError().Message);
			}
		}

		TEST_CASE("TestWriteGuard: an unset or empty ONYX_TEST_WRITE_ROOTS confines nothing")
		{
			// Each child starts confined to Root, which would stop a write to Outside (the case below proves that),
			// then unsets or empties the variable and writes to Outside; both lie in this case's TempDirectory (rule
			// S3), and this process stays confined throughout
			for (const std::string_view function : { std::string_view("UnsetRoot"), std::string_view("EmptyRoot") })
			{
				CAPTURE(function);
				const GuardFixture fixture;
				const std::string target = JoinPath(fixture.GetOutside(), "Written.txt");
				const ProcessResult run = RunProbe(fixture.GetRoot(), function, target);
				CAPTURE(run.Stderr);
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 0);
				CHECK(SplitLines(run.Stdout) == std::vector<std::string>{ "done" });
				CHECK(ReadText(target) == "probe");
				CHECK(ReadText(JoinPath(fixture.GetOutside(), "File.txt")) == "outside");
			}

			// Outside lies in the test output directory, which TestMain makes the write root of an unset or empty
			// variable, so the writes above would also pass a guard that fell back to that directory or to one that
			// holds it, such as the preset's build tree. The guard's check alone shows that no directory of that tree
			// stands in for the variable: each child starts confined to this case's TempDirectory, unsets or empties
			// the variable and checks every kind of change at a path in the repository root, outside the build tree.
			// The check changes nothing, and nothing creates or inspects that path, so no call that changes the tree
			// gets it (rules S1 and S3).
			const TempDirectory directory;
			const std::string unconfined = JoinPath(GetRepositoryDirectory(), "TestWriteGuardNeverCreated.txt");
			REQUIRE_FALSE(TestWriteGuard::IsAtOrBelow(unconfined, GetParentPath(GetTestOutputDirectory())));
			for (const std::string_view function :
				{ std::string_view("UnsetRootCheck"), std::string_view("EmptyRootCheck") })
			{
				CAPTURE(function);
				const ProcessResult run = RunProbe(directory.GetPath(), function, unconfined);
				CAPTURE(run.Stderr);
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 0);
				CHECK(SplitLines(run.Stdout) == std::vector<std::string>{ "done" });
			}
		}

		TEST_CASE("TestWriteGuard: a tree change outside the write root ends the process before it happens")
		{
			CheckProbesStopped(FileSystemProbes);
			CheckProbesStopped(OtherProbes);

			// The write root itself is no entry to replace or remove: only CreateDirectories may create it
			const GuardFixture fixture;
			const Result<std::string> physical = NativeFileSystem::ResolveExistingPath(fixture.GetDirectory());
			REQUIRE_MESSAGE(physical.IsOk(), DescribeError(physical));
			const ProcessResult run = RunProbe(fixture.GetRoot(), "RemoveAll", fixture.GetRoot());
			CheckStoppedByGuard(run, "FileSystem::RemoveAll", fixture.GetRoot());
			CHECK(Contains(run.Stderr,
				fmt::format("\": it resolves to the write root \"{}\" itself, which only CreateDirectories may change",
					JoinPath(physical.GetValue(), "Root"))));
			CHECK(ReadText(JoinPath(fixture.GetRoot(), "Inside.txt")) == "inside");

			// CreateDirectories may create the root, but no missing parent above it
			const std::string missingParent = JoinPath(fixture.GetDirectory(), "MissingParent");
			const std::string deepRoot = JoinPath(missingParent, "Root");
			const ProcessResult above = RunProbe(deepRoot, "CreateDirectories", JoinPath(deepRoot, "a"));
			CheckStoppedByGuard(above, "FileSystem::CreateDirectories", missingParent);
			CHECK_FALSE(FileSystem::Exists(missingParent));

			// The log file's open follows a link at its path, so a link inside the root to a file outside is outside
			const GuardFixture linkFixture;
			const std::string link = JoinPath(linkFixture.GetRoot(), "Log.txt");
			REQUIRE(CreateSymlink(JoinPath(linkFixture.GetOutside(), "File.txt"), link, false));
			const ProcessResult linkRun = RunProbe(linkFixture.GetRoot(), "OpenFileForAppend", link);
			CheckStoppedByGuard(linkRun, "Detail::OpenFileForAppend", link);
			CHECK(ReadText(JoinPath(linkFixture.GetOutside(), "File.txt")) == "outside");

			// A write root that cannot be resolved, here a link to nothing, makes every change count as outside it
			const std::string danglingRoot = JoinPath(linkFixture.GetDirectory(), "DanglingRoot");
			REQUIRE(CreateSymlink(JoinPath(linkFixture.GetDirectory(), "Nothing"), danglingRoot, true));
			const std::string inside = JoinPath(linkFixture.GetRoot(), "Written.txt");
			const ProcessResult unresolvable =
				RunProbe(linkFixture.GetRoot(), "UnresolvableRoot", inside, danglingRoot);
			CheckStoppedByGuard(unresolvable, "FileSystem::WriteFileAtomic", inside);
			CHECK(Contains(unresolvable.Stderr, "but the write root cannot be resolved"));
			CHECK_FALSE(FileSystem::Exists(inside));
		}

		TEST_CASE("TestWriteGuard: the guarded functions change the tree inside the write root")
		{
			const GuardFixture fixture;
			const std::string& root = fixture.GetRoot();
			const std::string outsideBefore = DescribeTree(fixture.GetOutside());
			WriteText(JoinPath(root, "Removed.txt"), "removed");
			RequireDirectories(JoinPath(root, "Tree/Deeper"));
			WriteText(JoinPath(root, "Tree/Deeper/Deep.txt"), "deep");
			WriteText(JoinPath(root, "MoveSource.txt"), "moved");

			struct Call
			{
				std::string_view Function;
				std::string Path;
				std::string Other = {};
			};
			const std::vector<Call> calls = {
				{ "WriteFileAtomic", JoinPath(root, "Written.txt") },
				{ "WriteFileAtomic", JoinPath(root, "Sub/../Dotted.txt") },
				{ "Copy", JoinPath(root, "Copied.txt"), JoinPath(root, "Inside.txt") },
				{ "CreateDirectories", JoinPath(root, "New/Deeper") },
				{ "Remove", JoinPath(root, "Removed.txt") },
				{ "RemoveAll", JoinPath(root, "Tree") },
				{ "MoveFrom", JoinPath(root, "MoveSource.txt"), JoinPath(root, "Sub/MoveTarget.txt") },
				{ "AtomicFileWriter::Create", JoinPath(root, "Created.txt") },
				{ "AtomicFileWriter::Commit", JoinPath(root, "Committed.txt"), root },
				{ "OpenFileForAppend", JoinPath(root, "Logs/Log.txt") },
				{ "Termination::Install", JoinPath(root, "Session.txt") },
				// A link at the last segment is the entry itself, which Remove takes without its target
				{ "Remove", JoinPath(root, "Link") },
			};
			for (const Call& call : calls)
			{
				CAPTURE(call.Function);
				CAPTURE(call.Path);
				const ProcessResult run = RunProbe(root, call.Function, call.Path, call.Other);
				CAPTURE(run.Stderr);
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 0);
				CHECK(SplitLines(run.Stdout) == std::vector<std::string>{ "done" });
			}
			CHECK(ReadText(JoinPath(root, "Written.txt")) == "probe");
			CHECK(ReadText(JoinPath(root, "Dotted.txt")) == "probe");
			CHECK(ReadText(JoinPath(root, "Copied.txt")) == "inside");
			CHECK(FileSystem::GetInfo(JoinPath(root, "New/Deeper")).GetValue().Type == FileType::Directory);
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "Removed.txt")));
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "Tree")));
			CHECK(ReadText(JoinPath(root, "Sub/MoveTarget.txt")) == "moved");
			CHECK(ReadText(JoinPath(root, "Created.txt")) == "probe");
			CHECK(ReadText(JoinPath(root, "Committed.txt")) == "probe");
			CHECK(ReadText(JoinPath(root, "Logs/Log.txt")) == "probe\n");
			CHECK_FALSE(FileSystem::Exists(JoinPath(root, "Link")));
			CHECK(DescribeTree(fixture.GetOutside()) == outsideBefore);

			// CreateDirectories may create the write root itself and below it
			const std::string newRoot = JoinPath(fixture.GetDirectory(), "NewRoot");
			for (const std::string& path : { newRoot, JoinPath(newRoot, "a/b") })
			{
				CAPTURE(path);
				const ProcessResult run = RunProbe(newRoot, "CreateDirectories", path);
				CAPTURE(run.Stderr);
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 0);
			}
			CHECK(FileSystem::GetInfo(JoinPath(newRoot, "a/b")).GetValue().Type == FileType::Directory);
		}

		TEST_CASE("TestWriteGuard: OpenFileForAppend, and Install on Windows, refuse an empty path before the guard")
		{
			// The guard cannot resolve an empty path, so it would count it as outside the write root. The log-file hook
			// refuses it with IOError first, and so does Termination::Install on Windows, with InvalidArgument, when it
			// converts the file to a Windows path; on POSIX, Install leaves it to the guard (Core/PlatformHooks.h,
			// Platform/Termination.h). Each child is confined to this case's TempDirectory and changes nothing.
			const TempDirectory directory;
			const ProcessResult append = RunProbe(directory.GetPath(), "OpenFileForAppend", "");
			CAPTURE(append.Stderr);
			CHECK(append.Exit.Kind == ProcessExitKind::Exited);
			CHECK(append.Exit.Code == 1);
			CHECK(Contains(append.Stdout, "IOError: Cannot open the log file \"\" for appending: the path is empty"));

			const ProcessResult install = RunProbe(directory.GetPath(), "Termination::Install", "");
#if defined(_WIN32)
			CAPTURE(install.Stderr);
			CHECK(install.Exit.Kind == ProcessExitKind::Exited);
			CHECK(install.Exit.Code == 1);
			CHECK(Contains(install.Stdout, "InvalidArgument: The path is empty, so it names no file"));
#else
			CheckStoppedByGuard(install, "Termination::Install", "");
			CHECK(Contains(install.Stderr, "it cannot be resolved (Cannot resolve the empty path: it names no file)"));
#endif
		}
	}

}
