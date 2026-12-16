#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/TestWriteGuard.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace Onyx::Testing {

	namespace {

		// The committed fixtures of these cases (Tests/Data/Platform/Support/)
		constexpr std::string_view TreeFixture = "Tests/Data/Platform/Support/Tree";
		constexpr std::string_view BytesFixture = "Tests/Data/Platform/Support/AllBytes.bin";

		// The contents of Marker.txt, which WriteMarkerFile writes
		constexpr std::string_view MarkerText = "TempDirectory probe\n";

		bool IsDirectory(std::string_view path)
		{
			const Result<FileInfo> info = FileSystem::GetInfo(path);
			return info.IsOk() && info.GetValue().Type == FileType::Directory;
		}

		// Writes Marker.txt into directory, so a kept or removed directory is not empty
		void WriteMarkerFile(std::string_view directory)
		{
			const Result<void> written =
				FileSystem::WriteFileAtomic(JoinPath(directory, "Marker.txt"), std::as_bytes(std::span(MarkerText)));
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
		}

		// The whole file at path as text, "" when it cannot be read
		std::string ReadText(std::string_view path)
		{
			const Result<Buffer> buffer = FileSystem::ReadFile(path);
			return buffer.IsOk() ? std::string(buffer.GetValue().GetText()) : std::string();
		}

		// Narrows the test write guard (Platform/TestWriteGuard.h) to directory for a scope and restores the earlier
		// root
		class ScopedWriteRoot
		{
		public:
			explicit ScopedWriteRoot(std::string_view directory)
				: m_Previous(ReadEnvironmentVariable(TestWriteGuard::RootsVariable))
			{
				const Result<void> written = WriteEnvironmentVariable(TestWriteGuard::RootsVariable, directory);
				REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
			}
			~ScopedWriteRoot()
			{
				const std::optional<std::string_view> previous =
					m_Previous.has_value() ? std::optional<std::string_view>(*m_Previous) : std::nullopt;
				CHECK(WriteEnvironmentVariable(TestWriteGuard::RootsVariable, previous).IsOk());
			}

			ScopedWriteRoot(const ScopedWriteRoot&) = delete;
			ScopedWriteRoot& operator=(const ScopedWriteRoot&) = delete;
		private:
			std::optional<std::string> m_Previous;
		};

		// True when path is "<TestOutput>/Temp/<name>-<pid>-<number>" with a pid other than this process's
		bool IsChildDirectory(std::string_view path, std::string_view name, uint32_t number)
		{
			const std::string prefix = fmt::format("{}/Temp/{}-", GetTestOutputDirectory(), name);
			const std::string suffix = fmt::format("-{}", number);
			if (!path.starts_with(prefix) || !path.ends_with(suffix) || path.size() <= prefix.size() + suffix.size())
				return false;
			const std::string_view pid = path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
			const bool isNumber =
				std::all_of(pid.begin(), pid.end(), [](char digit) { return digit >= '0' && digit <= '9'; });
			return isNumber && pid != std::to_string(GetCurrentProcessID());
		}

		// Creates a TempDirectory with a file in it, prints its path, then ends its test as its argument names: passing
		// (the directory is removed) or failing (it is kept)
		OX_TEST_HELPER(TempDirectoryHelper)
		{
			const std::string_view mode = GetHelperMode(arguments);
			const TempDirectory directory;
			WriteMarkerFile(directory.GetPath());
			const std::string line = directory.GetPath() + "\n";
			std::fputs(line.c_str(), stdout);
			std::fflush(stdout);
			if (mode == "ReportFailure")
				Detail::ReportFailure("TempDirectory probe: a reported failure");
			else if (mode == "Check")
				CHECK(mode == "a failed check");
			else if (mode == "Exception")
				throw std::runtime_error("TempDirectory probe: an exception that leaves the scope");
			return 0;
		}

	}

	TEST_SUITE("Support")
	{
		// A doctest child (Unit/Support/ChildProcess.h): its parent runs it with --no-skip
		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("TempDirectory: child that fails a check" * doctest::skip())
		{
			const TempDirectory directory;
			WriteMarkerFile(directory.GetPath());
			const std::string line = "TempDirectory=" + directory.GetPath() + "\n";
			std::fputs(line.c_str(), stdout);
			std::fflush(stdout);
			FAIL_CHECK("TempDirectory probe: this child case fails on purpose");
		}

		TEST_CASE("TempDirectory: unique per case, removed after a pass, kept after a failure")
		{
			// TestOutput/Temp/<case>-<pid>-<n>: the case's name reduced to letters, digits and '_' (48 at most), this
			// process's ID and a per-process number
			const std::string prefix = fmt::format("{}/Temp/TempDirectory_unique_per_case_removed_after_a_pa-{}-",
				GetTestOutputDirectory(), GetCurrentProcessID());
			std::string firstPath;
			std::string secondPath;
			{
				const TempDirectory first;
				const TempDirectory second;
				firstPath = first.GetPath();
				secondPath = second.GetPath();
				CAPTURE(firstPath);
				CAPTURE(secondPath);
				REQUIRE(firstPath.starts_with(prefix));
				REQUIRE(secondPath.starts_with(prefix));
				const uint64_t firstNumber = std::stoull(firstPath.substr(prefix.size()));
				CHECK(secondPath == prefix + std::to_string(firstNumber + 1));
				CHECK(IsDirectory(firstPath));
				CHECK(IsDirectory(secondPath));
				WriteMarkerFile(firstPath);
				const std::string nested = JoinPath(secondPath, "Nested/Deeper");
				REQUIRE(FileSystem::CreateDirectories(nested).IsOk());
				WriteMarkerFile(nested);
			}
			// The case has not failed, so both are gone with their contents
			CHECK_FALSE(FileSystem::Exists(firstPath));
			CHECK_FALSE(FileSystem::Exists(secondPath));

			// A helper child's directory carries the helper's name and the child's ID. Passing removes it; a failed
			// check, ReportFailure or an exception leaving the scope keeps it, named on stderr.
			for (const std::string_view mode : { "Pass", "ReportFailure", "Check", "Exception" })
			{
				CAPTURE(mode);
				const ProcessResult run = RunHelperChild("TempDirectoryHelper", { std::string(mode) });
				CAPTURE(run.Stderr);
				const std::vector<std::string> lines = SplitLines(run.Stdout);
				REQUIRE(lines.size() == 1);
				const std::string& path = lines[0];
				// Rule S1: only a child's TempDirectory reaches RemoveAll below
				REQUIRE(IsChildDirectory(path, "TempDirectoryHelper", 1));
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				if (mode == "Pass")
				{
					CHECK(run.Exit.Code == 0);
					CHECK_FALSE(FileSystem::Exists(path));
					continue;
				}
				CHECK(run.Exit.Code == 1);
				CHECK(Contains(run.Stderr, "Kept the temporary directory of the failing test: " + path));
				CHECK(ReadText(JoinPath(path, "Marker.txt")) == MarkerText);
				CHECK(FileSystem::RemoveAll(path).IsOk());
			}

			// A doctest case that fails keeps its directory as well
			const ProcessResult child = RunDoctestChild("TempDirectory: child that fails a check");
			CAPTURE(child.Stdout);
			CAPTURE(child.Stderr);
			CHECK(child.Exit.Code == 1);
			constexpr std::string_view Marker = "TempDirectory=";
			const std::vector<std::string> lines = SplitLines(child.Stdout);
			const auto line = std::find_if(
				lines.begin(), lines.end(), [&](const std::string& text) { return text.starts_with(Marker); });
			REQUIRE(line != lines.end());
			const std::string path = line->substr(Marker.size());
			REQUIRE(IsChildDirectory(path, "TempDirectory_child_that_fails_a_check", 1));
			CHECK(Contains(child.Stderr, "Kept the temporary directory of the failing test: " + path));
			CHECK(ReadText(JoinPath(path, "Marker.txt")) == MarkerText);
			CHECK(FileSystem::RemoveAll(path).IsOk());
		}

		TEST_CASE("TempDirectory: CopyFrom copies a fixture file and tree, while links and invalid paths fail")
		{
			TempDirectory directory;
			const std::string tree = JoinPath(GetRepositoryDirectory(), TreeFixture);
			const std::string bytes = JoinPath(GetRepositoryDirectory(), BytesFixture);
			const std::string readme = ReadText(JoinPath(tree, "Readme.txt"));
			const std::string notes = ReadText(JoinPath(tree, "Nested/Notes.txt"));
			REQUIRE_FALSE(readme.empty());
			REQUIRE_FALSE(notes.empty());

			// A tree's contents go into the destination, which is created as needed
			Result<void> copied = directory.CopyFrom(TreeFixture);
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(JoinPath(directory.GetPath(), "Readme.txt")) == readme);
			CHECK(ReadText(JoinPath(directory.GetPath(), "Nested/Notes.txt")) == notes);
			copied = directory.CopyFrom(TreeFixture, "Copies/Tree");
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(JoinPath(directory.GetPath(), "Copies/Tree/Readme.txt")) == readme);
			CHECK(ReadText(JoinPath(directory.GetPath(), "Copies/Tree/Nested/Notes.txt")) == notes);

			// A file goes to its own name, or to the destination; every byte value is copied unchanged
			copied = directory.CopyFrom(BytesFixture);
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(JoinPath(directory.GetPath(), "AllBytes.bin")) == ReadText(bytes));
			copied = directory.CopyFrom(BytesFixture, "Renamed/Bytes.bin");
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(JoinPath(directory.GetPath(), "Renamed/Bytes.bin")) == ReadText(bytes));

			// An existing file is replaced
			const std::string changed = JoinPath(directory.GetPath(), "Readme.txt");
			REQUIRE(FileSystem::WriteFileAtomic(changed, std::as_bytes(std::span(MarkerText))).IsOk());
			copied = directory.CopyFrom(TreeFixture);
			REQUIRE_MESSAGE(copied.IsOk(), DescribeError(copied));
			CHECK(ReadText(changed) == readme);

			// A missing source is NotFound; paths that fail ValidateProjectPath fail with its code. A destination
			// such as "../Outside" names a path outside this case's TempDirectory, so the test write guard is narrowed
			// to the directory first, which the case REQUIREs: a refusal that regressed would end the process before
			// it changed anything outside the directory (Design/Testing.md §3, S1). A refused source keeps its ".."
			// inside the repository ("Tests/../Outside"), so a regressed refusal would look up <repository>/Outside,
			// which does not exist, and read nothing outside the repository. The case inspects only its own directory
			// (rule S3), where a regressed "Copies/../Tree" would copy the tree to Tree, as the narrowed guard allows.
			{
				const ScopedWriteRoot narrowed(directory.GetPath());
				const bool isNarrowed = ReadEnvironmentVariable(TestWriteGuard::RootsVariable) == directory.GetPath();
				REQUIRE(isNarrowed);
				const Result<std::string> root = TestWriteGuard::ResolveRoot(directory.GetPath());
				REQUIRE_MESSAGE(root.IsOk(), DescribeError(root));
				const std::string treeTarget = JoinPath(directory.GetPath(), "Tree");
				REQUIRE_FALSE(FileSystem::Exists(treeTarget));
				// Never throws, so a CHECK may compare it (rule S4)
				const auto getErrorCode = [](const Result<void>& result) {
					return result.IsOk() ? std::optional<ErrorCode>()
										 : std::optional<ErrorCode>(result.GetError().Code);
				};
				CHECK(getErrorCode(directory.CopyFrom("Tests/Data/Platform/Support/Missing")) == ErrorCode::NotFound);
				CHECK(getErrorCode(directory.CopyFrom("Tests/../Outside")) == ErrorCode::PathOutsideProject);
				CHECK(getErrorCode(directory.CopyFrom("/Outside")) == ErrorCode::PathOutsideProject);
				CHECK(getErrorCode(directory.CopyFrom(TreeFixture, "../Outside")) == ErrorCode::PathOutsideProject);
				CHECK(getErrorCode(directory.CopyFrom(TreeFixture, "Copies/../Tree")) == ErrorCode::PathOutsideProject);
				CHECK_FALSE(FileSystem::Exists(treeTarget));
				CHECK(getErrorCode(directory.CopyFrom("Tests\\Data")) == ErrorCode::InvalidArgument);
				CHECK(getErrorCode(directory.CopyFrom(TreeFixture, "Copies//Tree")) == ErrorCode::InvalidArgument);
			}

#if !defined(_WIN32)
			// A symbolic link fails with PathOutsideProject, as the source and inside a source tree. The links lie in a
			// TempDirectory below TestOutput/, which is inside the repository, so CopyFrom reaches them by a repository
			// path. Windows needs a privilege to create a link, which CI runners may lack; FileSystem's own cases cover
			// its links there.
			const TempDirectory links;
			const std::string repository = GetRepositoryDirectory() + "/";
			REQUIRE(links.GetPath().starts_with(repository));
			const std::string linksPath = links.GetPath().substr(repository.size());
			WriteMarkerFile(links.GetPath());
			REQUIRE(::symlink("Marker.txt", JoinPath(links.GetPath(), "Link.txt").c_str()) == 0);
			const Result<void> fromTree = directory.CopyFrom(linksPath, "FromLinks");
			REQUIRE_FALSE(fromTree.IsOk());
			CHECK(fromTree.GetError().Code == ErrorCode::PathOutsideProject);
			CHECK(Contains(fromTree.GetError().Message, "Link.txt"));
			const Result<void> fromLink = directory.CopyFrom(linksPath + "/Link.txt");
			REQUIRE_FALSE(fromLink.IsOk());
			CHECK(fromLink.GetError().Code == ErrorCode::PathOutsideProject);
			CHECK_FALSE(FileSystem::Exists(JoinPath(directory.GetPath(), "Link.txt")));
#endif
		}
	}

}
