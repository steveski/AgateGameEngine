#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#ifdef OX_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The committed fixture tree (Core.md §9)
		constexpr std::string_view FixturePath = "Tests/Data/Platform/VFSTree";

		using FileMap = std::map<std::string, Buffer>;

		template<typename T>
		void RequireOk(const Result<T>& result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
		}

		std::string GetFixtureDirectory()
		{
			return JoinPath(Testing::GetRepositoryDirectory(), FixturePath);
		}

		bool HaveSameBytes(std::span<const std::byte> first, std::span<const std::byte> second)
		{
			return std::equal(first.begin(), first.end(), second.begin(), second.end());
		}

		// Every file below directory (path below it → bytes), read through Platform's FileSystem
		FileMap ReadTree(const std::string& directory)
		{
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, true);
			RequireOk(entries);
			FileMap files;
			for (const DirectoryEntry& entry : entries.GetValue())
			{
				if (entry.Type != FileType::File)
					continue;
				Result<Buffer> data = FileSystem::ReadFile(JoinPath(directory, entry.Path));
				RequireOk(data);
				files.emplace(entry.Path, std::move(data).GetValue());
			}
			return files;
		}

		FileMap CopyFiles(const FileMap& files)
		{
			FileMap copies;
			for (const auto& [path, data] : files)
				copies.emplace(path, Buffer::Copy(data.GetBytes()));
			return copies;
		}

		// Writes files into directory, creating the subdirectories
		void WriteTree(const FileMap& files, const std::string& directory)
		{
			for (const auto& [path, data] : files)
			{
				const std::string target = JoinPath(directory, path);
				RequireOk(FileSystem::CreateDirectories(GetParentPath(target)));
				RequireOk(FileSystem::WriteFileAtomic(target, data.GetBytes()));
			}
		}

		// Writes files below prefix ("" for none) and extraFiles as they are into a pak at path, and opens it
		Ref<const PakFile> WritePak(
			const FileMap& files, std::string_view prefix, const std::string& path, const FileMap& extraFiles = {})
		{
			PakWriter writer;
			for (const auto& [filePath, data] : files)
				RequireOk(writer.AddFile(JoinPath(prefix, filePath), Buffer::Copy(data.GetBytes())));
			for (const auto& [filePath, data] : extraFiles)
				RequireOk(writer.AddFile(filePath, Buffer::Copy(data.GetBytes())));
			RequireOk(writer.Write(path));
			Result<Ref<PakFile>> pak = PakFile::Open(path);
			RequireOk(pak);
			return std::move(pak).GetValue();
		}

		// The paths of a listing
		std::vector<std::string> GetPaths(const Result<std::vector<VFSEntry>>& listed)
		{
			RequireOk(listed);
			std::vector<std::string> paths;
			for (const VFSEntry& entry : listed.GetValue())
				paths.push_back(entry.Path);
			return paths;
		}

		// The paths of a listing as one line, for readable comparisons, or the error in angle brackets; it never
		// throws, so a CHECK may compare it (Testing.md §3, S4)
		std::string JoinPaths(const Result<std::vector<VFSEntry>>& listed)
		{
			if (!listed.IsOk())
				return "<" + listed.GetError().ToString() + ">";
			std::string joined;
			for (const VFSEntry& entry : listed.GetValue())
				joined += joined.empty() ? entry.Path : fmt::format(", {}", entry.Path);
			return joined;
		}

		// True when expected appear in paths in this order, other paths possibly between them
		bool ContainsInOrder(const std::vector<std::string>& paths, std::initializer_list<std::string_view> expected)
		{
			auto path = paths.begin();
			for (const std::string_view wanted : expected)
			{
				path = std::find(path, paths.end(), wanted);
				if (path == paths.end())
					return false;
				++path;
			}
			return true;
		}

		// Results as text, so that they compare across mounts
		std::string DescribeError(const Error& error)
		{
			return fmt::format("{} \"{}\" hint \"{}\"", GetErrorCodeName(error.Code), error.Message, error.Hint);
		}

		std::string DescribeBytes(std::span<const std::byte> bytes)
		{
			FNV1a64 hash;
			hash.Update(bytes);
			return fmt::format("{} bytes {}", bytes.size(), ToHex64(hash.GetHash()));
		}

		std::string DescribeRead(const VirtualFileSystem& fileSystem, std::string_view path, uint64_t maxSize)
		{
			const Result<Buffer> read = fileSystem.ReadFile(path, maxSize);
			return read.IsOk() ? DescribeBytes(read.GetValue().GetBytes()) : DescribeError(read.GetError());
		}

		// The size and positional reads at the start, in the middle, at the last byte, at the end and beyond it
		std::string DescribeOpen(const VirtualFileSystem& fileSystem, std::string_view path)
		{
			const Result<Scope<VFSFile>> opened = fileSystem.OpenFile(path);
			if (!opened.IsOk())
				return DescribeError(opened.GetError());
			const VFSFile& file = *opened.GetValue();
			const uint64_t size = file.GetSize();
			std::string description = fmt::format("{} bytes;", size);
			for (const uint64_t offset : { uint64_t{ 0 }, size / 2, size == 0 ? 0 : size - 1, size, size + 7 })
			{
				std::array<std::byte, 40> window = {};
				const Result<size_t> read = file.ReadAt(offset, window);
				description += read.IsOk()
					? fmt::format(" at {}: {};", offset, DescribeBytes(std::span(window).first(read.GetValue())))
					: fmt::format(" at {}: {};", offset, DescribeError(read.GetError()));
			}
			return description;
		}

		std::string DescribeList(const VirtualFileSystem& fileSystem, std::string_view path, bool recursive)
		{
			const Result<std::vector<VFSEntry>> listed = fileSystem.List(path, recursive);
			if (!listed.IsOk())
				return DescribeError(listed.GetError());
			std::string description;
			for (const VFSEntry& entry : listed.GetValue())
				description += fmt::format("{}{} {}; ", entry.Path, entry.IsDirectory ? "/" : "", entry.Size);
			return description;
		}

		std::string DescribePath(const VirtualFileSystem& fileSystem, std::string_view path)
		{
			return fmt::format("Exists {}\nReadFile {}\nReadFile of at most 10 bytes {}\nOpenFile {}\nList {}\nList "
							   "recursive {}",
				fileSystem.Exists(path), DescribeRead(fileSystem, path, UINT64_MAX), DescribeRead(fileSystem, path, 10),
				DescribeOpen(fileSystem, path), DescribeList(fileSystem, path, false),
				DescribeList(fileSystem, path, true));
		}

		// Checks that result failed with code and a message and hint that contain the fragments
		template<typename T>
		void CheckError(const Result<T>& result, ErrorCode code, std::string_view messageFragment,
			std::string_view hintFragment = {})
		{
			REQUIRE_FALSE(result.IsOk());
			CAPTURE(result.GetError().ToString());
			CHECK(result.GetError().Code == code);
			CHECK(result.GetError().Message.find(messageFragment) != std::string::npos);
			CHECK(result.GetError().Hint.find(hintFragment) != std::string::npos);
		}

		// Paths beyond the tree's own: missing, through a file, in another case, malformed and of unknown roots
		constexpr std::array<std::string_view, 24> ExtraProbes = {
			"Assets/Missing.txt",
			"Assets/Models/Missing",
			"Assets/MODELS/Missing.bin",
			"Assets/Deep/A/B/Missing/Leaf.txt",
			"Assets/Models.txt/Inside",
			"Assets/Empty.txt/Inside",
			"Assets/readme.txt",
			"Assets/MODELS/PARTS/MAST.TXT",
			"Assets/models",
			"Assets/Textures/wall.bin",
			"Assets/deep/a/b/c",
			"",
			"Assets/",
			"Assets//Models",
			"Assets/./Readme.txt",
			"Assets/../Readme.txt",
			"/Assets/Readme.txt",
			"Assets\\Readme.txt",
			"Assets/Nul.txt",
			"Assets/Bad:Name.txt",
			"Assets/Trailing.",
			"Other/Readme.txt",
			"assets/Readme.txt",
			"Other",
		};

#ifdef OX_PLATFORM_WINDOWS
		// path for a wide-character Win32 call, with '\\' separators (the temporary directories are short ASCII paths)
		std::wstring ToWidePath(const std::string& path)
		{
			const int pathLength = static_cast<int>(path.size());
			const int length =
				::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), pathLength, nullptr, 0);
			std::wstring widePath(static_cast<size_t>(std::max(length, 0)), L'\0');
			::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), pathLength, widePath.data(), length);
			std::replace(widePath.begin(), widePath.end(), L'/', L'\\');
			return widePath;
		}
#endif

		// Sets the modification time of the directory at path, in nanoseconds since 1970 (FileInfo::ModificationTime)
		bool SetModificationTime(const std::string& path, int64_t modificationTime)
		{
#ifdef OX_PLATFORM_WINDOWS
			const HANDLE directory = ::CreateFileW(ToWidePath(path).c_str(), FILE_WRITE_ATTRIBUTES,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (directory == INVALID_HANDLE_VALUE)
				return false;
			// A FILETIME counts 100 ns intervals since 1601-01-01
			const uint64_t ticks = static_cast<uint64_t>(modificationTime / 100) + 116'444'736'000'000'000ull;
			const FILETIME fileTime = { .dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFu),
				.dwHighDateTime = static_cast<DWORD>(ticks >> 32u) };
			const BOOL isSet = ::SetFileTime(directory, nullptr, nullptr, &fileTime);
			::CloseHandle(directory);
			return isSet != FALSE;
#else
			std::array<timespec, 2> times = {};
			times[0].tv_nsec = UTIME_OMIT;
			times[1].tv_sec = static_cast<time_t>(modificationTime / 1'000'000'000);
			times[1].tv_nsec = static_cast<long>(modificationTime % 1'000'000'000);
			return ::utimensat(AT_FDCWD, path.c_str(), times.data(), 0) == 0;
#endif
		}

		// Creates a symbolic link at link to the absolute target; false when the OS refuses
		bool CreateLink(const std::string& target, const std::string& link, [[maybe_unused]] bool isDirectory)
		{
#ifdef OX_PLATFORM_WINDOWS
			const DWORD flags =
				SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | (isDirectory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0u);
			return ::CreateSymbolicLinkW(ToWidePath(link).c_str(), ToWidePath(target).c_str(), flags) != FALSE;
#else
			return ::symlink(target.c_str(), link.c_str()) == 0;
#endif
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("VirtualFileSystem: directory, pak and memory mounts of Tests/Data/Platform/VFSTree give identical "
				  "Exists, ReadFile, List and errors")
		{
			const std::string fixture = GetFixtureDirectory();
			const FileMap files = ReadTree(fixture);
			REQUIRE(files.size() >= 11);
			const Testing::TempDirectory directory;

			// The same tree four ways: the committed directory, a pak of it, a pak that holds it below Assets/ beside
			// other entries, and memory
			VirtualFileSystem directoryMount;
			RequireOk(directoryMount.MountDirectory("Assets", fixture));
			VirtualFileSystem pakMount;
			RequireOk(
				pakMount.MountPak("Assets", WritePak(files, "", JoinPath(directory.GetPath(), "Tree.oxpak")), ""));
			FileMap others;
			others.emplace("AssetsBeside.txt", Buffer::Copy(std::string_view("Not below Assets/\n")));
			others.emplace("Engine/Shaders/Lit.spv", Buffer::Copy(std::string_view("Engine\n")));
			VirtualFileSystem prefixedPakMount;
			RequireOk(prefixedPakMount.MountPak("Assets",
				WritePak(files, "Assets", JoinPath(directory.GetPath(), "Prefixed.oxpak"), others), "Assets"));
			VirtualFileSystem memoryMount;
			RequireOk(memoryMount.MountMemory("Assets", CopyFiles(files)));

			std::vector<std::string> probes = { "Assets" };
			for (const std::string& path : GetPaths(directoryMount.List("Assets", true)))
				probes.push_back(fmt::format("Assets/{}", path));
			probes.insert(probes.end(), ExtraProbes.begin(), ExtraProbes.end());
			for (const std::string& probe : probes)
			{
				CAPTURE(probe);
				const std::string expected = DescribePath(directoryMount, probe);
				CHECK(DescribePath(pakMount, probe) == expected);
				CHECK(DescribePath(prefixedPakMount, probe) == expected);
				CHECK(DescribePath(memoryMount, probe) == expected);
			}

			// What they all show of the tree
			const std::array<const VirtualFileSystem*, 4> mounts = { &directoryMount, &pakMount, &prefixedPakMount,
				&memoryMount };
			for (const VirtualFileSystem* fileSystem : mounts)
			{
				CAPTURE(DescribeList(*fileSystem, "Assets", true));
				const std::vector<std::string> top = GetPaths(fileSystem->List("Assets", false));
				CHECK(ContainsInOrder(top,
					{ ".Hidden.txt", "Deep", "Empty.txt", "Models", "Models.txt", "Readme.txt", "Scripts",
						"Textures" }));
				CHECK(std::none_of(top.begin(), top.end(),
					[](const std::string& path) { return path.find('/') != std::string::npos; }));
				// Path byte order: Models.txt sorts between Models and Models/Parts, Level10 before Level2
				const std::vector<std::string> all = GetPaths(fileSystem->List("Assets", true));
				CHECK(std::is_sorted(all.begin(), all.end()));
				CHECK(ContainsInOrder(all,
					{ "Deep", "Deep/A", "Deep/A/B", "Deep/A/B/C", "Deep/A/B/C/Leaf.txt", "Models", "Models.txt",
						"Models/Parts", "Models/Parts/Hull.bin", "Models/Parts/Mast.txt", "Models/Ship.bin",
						"Scripts/Level10.txt", "Scripts/Level2.txt", "Textures/Wall.bin" }));
				CHECK(JoinPaths(fileSystem->List("Assets/Models", false)) == "Parts, Ship.bin");

				const Result<Buffer> ship = fileSystem->ReadFile("Assets/Models/Ship.bin");
				RequireOk(ship);
				REQUIRE(ship.GetValue().GetSize() == 512);
				for (size_t index = 0; index < 512; ++index)
				{
					const size_t expected = index < 256 ? index : 511 - index;
					REQUIRE(ship.GetValue().GetBytes()[index] == static_cast<std::byte>(expected));
				}
				const Result<Buffer> empty = fileSystem->ReadFile("Assets/Empty.txt");
				RequireOk(empty);
				CHECK(empty.GetValue().GetSize() == 0);
				CHECK(fileSystem->Exists("Assets"));
				CHECK(fileSystem->Exists("Assets/Deep/A/B/C"));

				CheckError(fileSystem->ReadFile("Assets/Models"), ErrorCode::NotFound, "is a directory, not a file");
				CheckError(fileSystem->ReadFile("Assets"), ErrorCode::NotFound, "is a directory, not a file");
				CheckError(
					fileSystem->List("Assets/Readme.txt", false), ErrorCode::NotFound, "is a file, not a directory");
				CheckError(fileSystem->ReadFile("Assets/Readme.txt", 10), ErrorCode::ParseError,
					"more than the limit of 10 bytes");
				CheckError(fileSystem->ReadFile("Assets/Missing.txt"), ErrorCode::NotFound,
					"The virtual path \"Assets/Missing.txt\" does not exist");
				CHECK(fileSystem->ReadFile("Assets/Missing.txt").GetError().Hint.empty());
				CheckError(fileSystem->ReadFile("Assets/../Readme.txt"), ErrorCode::PathOutsideProject, "");
				CheckError(fileSystem->ReadFile("Assets//Models"), ErrorCode::InvalidArgument, "");
				CheckError(fileSystem->ReadFile("Other/Readme.txt"), ErrorCode::NotFound,
					"no mount has the root \"Other\"", "the mounted roots are \"Assets\"");
			}

			// The prefixed pak mounts nothing that lies outside its prefix
			CHECK_FALSE(prefixedPakMount.Exists("Assets/Engine"));
			CHECK_FALSE(prefixedPakMount.Exists("Assets/Beside.txt"));
		}

		TEST_CASE("VirtualFileSystem: lookups are exact-case")
		{
			// On Windows and macOS the directory mount sits on a case-insensitive file system, where the OS alone would
			// open these paths
			const std::string fixture = GetFixtureDirectory();
			const FileMap files = ReadTree(fixture);
			const Testing::TempDirectory directory;
			VirtualFileSystem directoryMount;
			RequireOk(directoryMount.MountDirectory("Assets", fixture));
			VirtualFileSystem pakMount;
			RequireOk(
				pakMount.MountPak("Assets", WritePak(files, "", JoinPath(directory.GetPath(), "Tree.oxpak")), ""));
			VirtualFileSystem memoryMount;
			RequireOk(memoryMount.MountMemory("Assets", CopyFiles(files)));

			struct CaseProbe
			{
				std::string_view Path = {};
				std::string_view Existing = {};
			};
			const std::array<CaseProbe, 7> casings = {
				CaseProbe{ "Assets/readme.txt", "Assets/Readme.txt" },
				CaseProbe{ "Assets/README.TXT", "Assets/Readme.txt" },
				CaseProbe{ "Assets/Models/ship.bin", "Assets/Models/Ship.bin" },
				CaseProbe{ "Assets/MODELS/PARTS/MAST.TXT", "Assets/Models/Parts/Mast.txt" },
				CaseProbe{ "Assets/deep/a/b/c/LEAF.txt", "Assets/Deep/A/B/C/Leaf.txt" },
				CaseProbe{ "Assets/models", "Assets/Models" },
				CaseProbe{ "Assets/.hidden.TXT", "Assets/.Hidden.txt" },
			};
			const std::array<std::pair<std::string_view, const VirtualFileSystem*>, 3> mounts = {
				std::pair{ std::string_view("directory"), &directoryMount },
				std::pair{ std::string_view("pak"), &pakMount },
				std::pair{ std::string_view("memory"), &memoryMount },
			};
			for (const auto& mount : mounts)
			{
				const std::string_view kind = mount.first;
				const VirtualFileSystem* fileSystem = mount.second;
				for (const CaseProbe& casing : casings)
				{
					CAPTURE(kind);
					CAPTURE(casing.Path);
					CHECK(fileSystem->Exists(casing.Existing));
					CHECK_FALSE(fileSystem->Exists(casing.Path));
					const std::string message = fmt::format("The virtual path \"{}\" does not exist", casing.Path);
					const std::string hint = fmt::format("did you mean \"{}\"?", casing.Existing);
					CheckError(fileSystem->ReadFile(casing.Path), ErrorCode::NotFound, message, hint);
					CheckError(fileSystem->OpenFile(casing.Path), ErrorCode::NotFound, message, hint);
					CheckError(fileSystem->List(casing.Path, true), ErrorCode::NotFound, message, hint);
				}

				// Without an existing path in another case, no hint, also below a directory in another case: a hint
				// names a whole path, never only its directory
				CAPTURE(kind);
				const Result<Buffer> missing = fileSystem->ReadFile("Assets/Models/Missing.bin");
				CheckError(missing, ErrorCode::NotFound, "does not exist");
				CHECK(missing.GetError().Hint.empty());
				const Result<Buffer> belowOtherCase = fileSystem->ReadFile("Assets/models/Missing.bin");
				CheckError(belowOtherCase, ErrorCode::NotFound, "does not exist");
				CHECK(belowOtherCase.GetError().Hint.empty());
				// Roots are exact too
				CHECK_FALSE(fileSystem->Exists("ASSETS"));
				CheckError(
					fileSystem->ReadFile("assets/Readme.txt"), ErrorCode::NotFound, "no mount has the root \"assets\"");
			}
		}

		TEST_CASE("VirtualFileSystem: 4 threads read concurrently")
		{
			const std::string fixture = GetFixtureDirectory();
			const FileMap files = ReadTree(fixture);
			const Testing::TempDirectory directory;
			// A copy written just now: its listings are not settled yet (DirectoryMount::SettleTime), so the threads
			// list its directories again on every lookup, under the mount's cache lock
			const std::string fresh = JoinPath(directory.GetPath(), "Fresh");
			WriteTree(files, fresh);

			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Directory", fixture));
			RequireOk(fileSystem.MountDirectory("Fresh", fresh));
			RequireOk(fileSystem.MountPak("Pak", WritePak(files, "", JoinPath(directory.GetPath(), "Tree.oxpak")), ""));
			RequireOk(fileSystem.MountMemory("Memory", CopyFiles(files)));
			const std::array<std::string_view, 4> roots = { "Directory", "Fresh", "Pak", "Memory" };
			const size_t entryCount = GetPaths(fileSystem.List("Memory", true)).size();

			// One open file per mount, which every thread reads at its own offsets
			const Buffer& ship = files.at("Models/Ship.bin");
			std::vector<Scope<VFSFile>> sharedFiles;
			for (const std::string_view root : roots)
			{
				Result<Scope<VFSFile>> opened = fileSystem.OpenFile(fmt::format("{}/Models/Ship.bin", root));
				RequireOk(opened);
				sharedFiles.push_back(std::move(opened).GetValue());
			}

			constexpr uint32_t ThreadCount = 4;
			constexpr uint32_t RoundCount = 20;
			std::array<uint32_t, ThreadCount> failures = {};
			std::vector<std::thread> threads;
			threads.reserve(ThreadCount);
			for (uint32_t threadIndex = 0; threadIndex < ThreadCount; ++threadIndex)
			{
				threads.emplace_back([&, threadIndex]() {
					uint32_t& failed = failures[threadIndex];
					for (uint32_t round = 0; round < RoundCount; ++round)
					{
						for (const std::string_view root : roots)
						{
							for (const auto& [path, data] : files)
							{
								const std::string virtualPath = fmt::format("{}/{}", root, path);
								const Result<Buffer> read = fileSystem.ReadFile(virtualPath);
								if (!read.IsOk() || !HaveSameBytes(read.GetValue().GetBytes(), data.GetBytes()))
									++failed;
								if (!fileSystem.Exists(virtualPath))
									++failed;
							}
							const Result<std::vector<VFSEntry>> listed = fileSystem.List(root, true);
							if (!listed.IsOk() || listed.GetValue().size() != entryCount)
								++failed;
						}
						for (const Scope<VFSFile>& file : sharedFiles)
						{
							const size_t offset = (threadIndex * 97 + round * 31) % ship.GetSize();
							std::array<std::byte, 64> window = {};
							const Result<size_t> read = file->ReadAt(offset, window);
							const size_t expected = std::min(window.size(), ship.GetSize() - offset);
							if (!read.IsOk() || read.GetValue() != expected
								|| !HaveSameBytes(
									std::span(window).first(expected), ship.GetBytes().subspan(offset, expected)))
							{
								++failed;
							}
						}
					}
				});
			}
			for (std::thread& thread : threads)
				thread.join();
			for (uint32_t threadIndex = 0; threadIndex < ThreadCount; ++threadIndex)
			{
				CAPTURE(threadIndex);
				CHECK(failures[threadIndex] == 0);
			}
		}

		TEST_CASE("VirtualFileSystem: a mounted root is Conflict, while Unmount frees it")
		{
			const std::string fixture = GetFixtureDirectory();
			const Testing::TempDirectory directory;
			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountMemory("Builtin", {}));
			CHECK(fileSystem.Exists("Builtin"));
			CHECK(JoinPaths(fileSystem.List("Builtin", true)).empty());

			const Ref<const PakFile> pak = WritePak({}, "", JoinPath(directory.GetPath(), "Empty.oxpak"));
			CheckError(
				fileSystem.MountMemory("Builtin", {}), ErrorCode::Conflict, "already has a mount at \"Builtin\"");
			CheckError(fileSystem.MountDirectory("Builtin", fixture), ErrorCode::Conflict, "already has a mount");
			CheckError(fileSystem.MountPak("Builtin", pak, ""), ErrorCode::Conflict, "already has a mount");
			CheckError(fileSystem.MountDirectory("Missing", JoinPath(directory.GetPath(), "Nothing")),
				ErrorCode::NotFound, "the directory does not exist");
			CheckError(fileSystem.MountDirectory("File", JoinPath(fixture, "Readme.txt")), ErrorCode::NotFound,
				"it is no directory");
			CHECK_FALSE(fileSystem.Exists("Missing"));
			CHECK_FALSE(fileSystem.Exists("File"));
			CheckError(fileSystem.Unmount("Other"), ErrorCode::NotFound, "has no mount there");

			RequireOk(fileSystem.Unmount("Builtin"));
			CHECK_FALSE(fileSystem.Exists("Builtin"));
			CheckError(
				fileSystem.List("Builtin", true), ErrorCode::NotFound, "no mount has the root", "Nothing is mounted");
			RequireOk(fileSystem.MountDirectory("Builtin", fixture));
			CHECK(fileSystem.Exists("Builtin/Readme.txt"));
			RequireOk(fileSystem.MountPak("Engine", pak, ""));
			CHECK(fileSystem.Exists("Engine"));
		}

		TEST_CASE("VirtualFileSystem: a root of more than one segment and a relative directory assert")
		{
			// Roots and mount directories come from code, never from data (Core.md §3.2)
			VirtualFileSystem fileSystem;
			CHECK_THROWS_AS(static_cast<void>(fileSystem.MountMemory("Assets/Sub", {})), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(fileSystem.MountMemory("", {})), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(fileSystem.MountMemory("..", {})), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(fileSystem.MountDirectory("Assets", "Tests/Data/Platform/VFSTree")),
				Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(fileSystem.MountPak("Assets", nullptr, "")), Testing::AssertionFailure);
			CHECK_FALSE(fileSystem.Exists("Assets"));
		}

		TEST_CASE(
			"VirtualFileSystem: MountMemory refuses invalid paths, case collisions and files that are also directories")
		{
			const auto makeFiles = [](std::initializer_list<std::string_view> paths) {
				FileMap files;
				for (const std::string_view path : paths)
					files.emplace(path, Buffer::Copy(path));
				return files;
			};
			VirtualFileSystem fileSystem;
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ "Shaders/Lit.glsl", "a//b" })),
				ErrorCode::InvalidArgument, "a//b");
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ "../Outside.txt" })),
				ErrorCode::PathOutsideProject, "Outside.txt");
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ "Shaders/Lit.glsl", "shaders/lit.GLSL" })),
				ErrorCode::Conflict, "collides with");
			// Directories that differ only in case collide too, nested ones included (Design/Core.md C11)
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ "Shaders/Lit.glsl", "shaders/Common.glsl" })),
				ErrorCode::Conflict,
				"\"shaders/Common.glsl\" collides with \"Shaders\": its directory \"shaders\" differs from it only in "
				"case");
			CheckError(
				fileSystem.MountMemory("Builtin", makeFiles({ "Shaders/Common/A.glsl", "Shaders/common/B.glsl" })),
				ErrorCode::Conflict, "its directory \"Shaders/common\" differs from it only in case");
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ "Fonts", "Fonts/Cousine.ttf" })),
				ErrorCode::Conflict, "\"Fonts\" is a file and also the directory of \"Fonts/Cousine.ttf\"");

			// A project path of 1,020 bytes is valid, but "Builtin/" and it exceed the 1,024 bytes of a virtual path
			const std::string segment(250, 'A');
			const std::string longPath = fmt::format("{0}/{0}/{0}/{0}/LongFileName.txt", segment);
			REQUIRE(longPath.size() == 1020);
			RequireOk(ValidateProjectPath(longPath));
			CheckError(fileSystem.MountMemory("Builtin", makeFiles({ longPath })), ErrorCode::InvalidArgument, "1024");

			// Nothing stayed mounted, and a valid mount takes the root; a short root keeps the long path reachable
			CHECK_FALSE(fileSystem.Exists("Builtin"));
			RequireOk(fileSystem.MountMemory("Builtin", makeFiles({ "Fonts/Cousine.ttf" })));
			RequireOk(fileSystem.MountMemory("B", makeFiles({ longPath })));
			const Result<Buffer> read = fileSystem.ReadFile(fmt::format("B/{}", longPath));
			RequireOk(read);
			CHECK(read.GetValue().GetText() == longPath);
		}

		TEST_CASE("VirtualFileSystem: MountPak mounts the entries below a prefix")
		{
			const Testing::TempDirectory directory;
			FileMap files;
			for (const std::string_view path : { "Assets/Readme.txt", "Assets/Sub/Inner.txt", "AssetsBeside.txt",
					 "Engine/Shaders/Lit.spv", "Other.txt" })
			{
				files.emplace(path, Buffer::Copy(path));
			}
			const std::string pakPath = JoinPath(directory.GetPath(), "Game.oxpak");
			const Ref<const PakFile> pak = WritePak(files, "", pakPath);

			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountPak("Game", pak, "Assets"));
			RequireOk(fileSystem.MountPak("Engine", pak, "Engine"));
			RequireOk(fileSystem.MountPak("Everything", pak, ""));
			RequireOk(fileSystem.MountPak("Nothing", pak, "Missing"));
			CHECK(JoinPaths(fileSystem.List("Game", true)) == "Readme.txt, Sub, Sub/Inner.txt");
			CHECK(JoinPaths(fileSystem.List("Engine", true)) == "Shaders, Shaders/Lit.spv");
			CHECK(JoinPaths(fileSystem.List("Everything", false)) == "Assets, AssetsBeside.txt, Engine, Other.txt");
			CHECK(fileSystem.Exists("Nothing"));
			CHECK(JoinPaths(fileSystem.List("Nothing", true)).empty());
			const Result<Buffer> inner = fileSystem.ReadFile("Game/Sub/Inner.txt");
			RequireOk(inner);
			CHECK(inner.GetValue().GetText() == "Assets/Sub/Inner.txt");
			CHECK_FALSE(fileSystem.Exists("Game/Beside.txt"));
			CheckError(fileSystem.GetModificationTime("Game/Readme.txt"), ErrorCode::Unsupported,
				"lies in a pak mount, which has no modification times");

			// A damaged entry fails its CRC-32 through the VFS as well: on every ReadFile, and once in OpenFile
			Result<Buffer> bytes = FileSystem::ReadFile(pakPath);
			RequireOk(bytes);
			const PakEntry* readme = pak->Find("Assets/Readme.txt");
			REQUIRE(readme != nullptr);
			Buffer damaged = std::move(bytes).GetValue();
			damaged.GetBytes()[static_cast<size_t>(readme->Offset)] ^= std::byte{ 0x20 };
			const std::string damagedPath = JoinPath(directory.GetPath(), "Damaged.oxpak");
			RequireOk(FileSystem::WriteFileAtomic(damagedPath, damaged.GetBytes()));
			Result<Ref<PakFile>> damagedPak = PakFile::Open(damagedPath);
			RequireOk(damagedPak);
			RequireOk(fileSystem.MountPak("Damaged", std::move(damagedPak).GetValue(), "Assets"));
			CheckError(fileSystem.ReadFile("Damaged/Readme.txt"), ErrorCode::ParseError, "gives the CRC-32");
			CheckError(fileSystem.OpenFile("Damaged/Readme.txt"), ErrorCode::ParseError, "gives the CRC-32");
			RequireOk(fileSystem.ReadFile("Damaged/Sub/Inner.txt"));
		}

		TEST_CASE("VirtualFileSystem: GetModificationTime reads directory mounts, while pak and memory mounts are "
				  "Unsupported")
		{
			const std::string fixture = GetFixtureDirectory();
			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Assets", fixture));
			RequireOk(fileSystem.MountMemory("Builtin", CopyFiles(ReadTree(fixture))));
			for (const std::string_view path : { "", "Readme.txt", "Models", "Deep/A/B/C/Leaf.txt" })
			{
				CAPTURE(path);
				const Result<FileInfo> info = FileSystem::GetInfo(JoinPath(fixture, path));
				RequireOk(info);
				const Result<int64_t> time = fileSystem.GetModificationTime(JoinPath("Assets", path));
				RequireOk(time);
				CHECK(time.GetValue() == info.GetValue().ModificationTime);
				CheckError(fileSystem.GetModificationTime(JoinPath("Builtin", path)), ErrorCode::Unsupported,
					"lies in a memory mount");
			}
			CheckError(fileSystem.GetModificationTime("Assets/Missing.txt"), ErrorCode::NotFound, "does not exist");
			CheckError(fileSystem.GetModificationTime("Assets/readme.txt"), ErrorCode::NotFound, "does not exist",
				"did you mean \"Assets/Readme.txt\"?");
		}

		TEST_CASE("VirtualFileSystem: a directory mount sees files added, removed and renamed after a lookup")
		{
			const Testing::TempDirectory directory;
			const std::string root = JoinPath(directory.GetPath(), "Project");
			RequireOk(FileSystem::CreateDirectories(root));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "First.txt"), std::as_bytes(std::span("1", 1))));
			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Assets", root));
			CHECK(fileSystem.Exists("Assets/First.txt"));
			CHECK_FALSE(fileSystem.Exists("Assets/Second.txt"));
			CHECK(JoinPaths(fileSystem.List("Assets", true)) == "First.txt");

			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Second.txt"), std::as_bytes(std::span("22", 2))));
			CHECK(fileSystem.Exists("Assets/Second.txt"));
			const Result<Buffer> second = fileSystem.ReadFile("Assets/Second.txt");
			RequireOk(second);
			CHECK(second.GetValue().GetText() == "22");

			RequireOk(FileSystem::Remove(JoinPath(root, "First.txt")));
			CHECK_FALSE(fileSystem.Exists("Assets/First.txt"));
			CheckError(fileSystem.ReadFile("Assets/First.txt"), ErrorCode::NotFound, "does not exist");

			RequireOk(FileSystem::CreateDirectories(JoinPath(root, "Sub")));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Sub/Third.txt"), std::as_bytes(std::span("333", 3))));
			CHECK(fileSystem.Exists("Assets/Sub/Third.txt"));
			CHECK(JoinPaths(fileSystem.List("Assets", true)) == "Second.txt, Sub, Sub/Third.txt");

			// A rename that changes only the case, in two steps, so that it works on case-insensitive file systems too
			RequireOk(FileSystem::Move(JoinPath(root, "Second.txt"), JoinPath(root, "Renaming.txt")));
			RequireOk(FileSystem::Move(JoinPath(root, "Renaming.txt"), JoinPath(root, "second.txt")));
			CHECK_FALSE(fileSystem.Exists("Assets/Second.txt"));
			CHECK(fileSystem.Exists("Assets/second.txt"));
			CheckError(fileSystem.ReadFile("Assets/Second.txt"), ErrorCode::NotFound, "does not exist",
				"did you mean \"Assets/second.txt\"?");
		}

		TEST_CASE("VirtualFileSystem: a directory mount reuses a listing only while the directory's settled "
				  "modification time is unchanged")
		{
			// File systems stamp times from a coarse clock, so two changes within one tick leave a directory's time
			// unchanged; setting the time back after a change makes that happen on purpose. The times set here are an
			// hour before and after the directory's own, so no case reads a clock (rule F9).
			const Testing::TempDirectory directory;
			const std::string root = JoinPath(directory.GetPath(), "Project");
			RequireOk(FileSystem::CreateDirectories(root));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Early.txt"), std::as_bytes(std::span("e", 1))));
			const Result<FileInfo> created = FileSystem::GetInfo(root);
			RequireOk(created);
			constexpr int64_t Hour = 3'600'000'000'000;
			const int64_t past = created.GetValue().ModificationTime - Hour;
			const int64_t future = created.GetValue().ModificationTime + Hour;
			const auto setTime = [&root](int64_t modificationTime) {
				REQUIRE(SetModificationTime(root, modificationTime));
				const Result<FileInfo> info = FileSystem::GetInfo(root);
				RequireOk(info);
				REQUIRE(info.GetValue().ModificationTime == modificationTime);
			};

			// A listing taken long after the directory's time is settled, so it is reused while that time stays: a
			// change that keeps it is not seen (the limit of revalidating by modification time, Core.md §3.2)
			setTime(past);
			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Assets", root));
			CHECK(fileSystem.Exists("Assets/Early.txt"));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Hidden.txt"), std::as_bytes(std::span("h", 1))));
			setTime(past);
			CHECK_FALSE(fileSystem.Exists("Assets/Hidden.txt"));
			// Any other time makes it list the directory again
			setTime(past + 1'000'000'000);
			CHECK(fileSystem.Exists("Assets/Hidden.txt"));

			// A listing taken less than DirectoryMount::SettleTime after the directory's time is never trusted, so a
			// change within the same tick is seen
			setTime(future);
			CHECK_FALSE(fileSystem.Exists("Assets/Late.txt"));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Late.txt"), std::as_bytes(std::span("l", 1))));
			setTime(future);
			CHECK(fileSystem.Exists("Assets/Late.txt"));
			CHECK(JoinPaths(fileSystem.List("Assets", false)) == "Early.txt, Hidden.txt, Late.txt");
		}

		TEST_CASE("VirtualFileSystem: a directory mount refuses symbolic links")
		{
			const Testing::TempDirectory directory;
			const std::string root = JoinPath(directory.GetPath(), "Project");
			const std::string outside = JoinPath(directory.GetPath(), "Outside");
			RequireOk(FileSystem::CreateDirectories(root));
			RequireOk(FileSystem::CreateDirectories(outside));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(root, "Inside.txt"), std::as_bytes(std::span("in", 2))));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(outside, "Secret.txt"), std::as_bytes(std::span("out", 3))));
			if (!CreateLink(JoinPath(outside, "Secret.txt"), JoinPath(root, "FileLink.txt"), false)
				|| !CreateLink(outside, JoinPath(root, "DirectoryLink"), true)
				|| !CreateLink(root, JoinPath(directory.GetPath(), "ProjectLink"), true))
			{
				Testing::SkipProcess("This user may not create symbolic links (Windows needs Developer Mode or "
									 "SeCreateSymbolicLinkPrivilege)");
			}

			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Assets", root));
			CHECK(fileSystem.Exists("Assets/Inside.txt"));
			CHECK_FALSE(fileSystem.Exists("Assets/FileLink.txt"));
			CHECK_FALSE(fileSystem.Exists("Assets/DirectoryLink"));
			CHECK_FALSE(fileSystem.Exists("Assets/DirectoryLink/Secret.txt"));
			CheckError(fileSystem.ReadFile("Assets/FileLink.txt"), ErrorCode::PathOutsideProject,
				"The virtual path \"Assets/FileLink.txt\" is a symbolic link");
			CheckError(fileSystem.OpenFile("Assets/FileLink.txt"), ErrorCode::PathOutsideProject, "is a symbolic link");
			CheckError(fileSystem.ReadFile("Assets/DirectoryLink/Secret.txt"), ErrorCode::PathOutsideProject,
				"passes through the symbolic link \"Assets/DirectoryLink\"");
			CheckError(
				fileSystem.List("Assets/DirectoryLink", true), ErrorCode::PathOutsideProject, "is a symbolic link");
			CheckError(fileSystem.GetModificationTime("Assets/DirectoryLink"), ErrorCode::PathOutsideProject,
				"is a symbolic link");
			// Listings leave links out
			CHECK(JoinPaths(fileSystem.List("Assets", true)) == "Inside.txt");

			CheckError(fileSystem.MountDirectory("Linked", JoinPath(directory.GetPath(), "ProjectLink")),
				ErrorCode::PathOutsideProject, "it is a symbolic link");
		}

		TEST_CASE("VirtualFileSystem: a directory mount refuses a file replaced by a link after its lookup")
		{
			// The listing that the lookup uses stays trusted while the directory keeps its settled time, which is set
			// back after the swap, so the lookup still finds a file where a link now is
			const Testing::TempDirectory directory;
			const std::string root = JoinPath(directory.GetPath(), "Project");
			const std::string outside = JoinPath(directory.GetPath(), "Outside");
			RequireOk(FileSystem::CreateDirectories(root));
			RequireOk(FileSystem::CreateDirectories(outside));
			const std::string swapped = JoinPath(root, "Swapped.txt");
			RequireOk(FileSystem::WriteFileAtomic(swapped, std::as_bytes(std::span("in", 2))));
			RequireOk(FileSystem::WriteFileAtomic(JoinPath(outside, "Secret.txt"), std::as_bytes(std::span("out", 3))));
			const Result<FileInfo> created = FileSystem::GetInfo(root);
			RequireOk(created);
			constexpr int64_t Hour = 3'600'000'000'000;
			const int64_t past = created.GetValue().ModificationTime - Hour;
			REQUIRE(SetModificationTime(root, past));

			VirtualFileSystem fileSystem;
			RequireOk(fileSystem.MountDirectory("Assets", root));
			const Result<Buffer> before = fileSystem.ReadFile("Assets/Swapped.txt");
			RequireOk(before);
			CHECK(before.GetValue().GetSize() == 2);

			RequireOk(FileSystem::Remove(swapped));
			if (!CreateLink(JoinPath(outside, "Secret.txt"), swapped, false))
			{
				Testing::SkipProcess("This user may not create symbolic links (Windows needs Developer Mode or "
									 "SeCreateSymbolicLinkPrivilege)");
			}
			REQUIRE(SetModificationTime(root, past));
			CheckError(fileSystem.ReadFile("Assets/Swapped.txt"), ErrorCode::PathOutsideProject,
				"The virtual path \"Assets/Swapped.txt\" is a symbolic link");
			CheckError(fileSystem.OpenFile("Assets/Swapped.txt"), ErrorCode::PathOutsideProject, "is a symbolic link");
		}
	}

}
