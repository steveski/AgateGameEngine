#include "oxpch.h"

#include "Onyx/Platform/TestWriteGuard.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Process.h"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The rules of the test write guard (TestWriteGuard.h, Design/Testing.md §2.3), the same on every OS: how a tree change
// and the write root resolve, and the check that NativeFileSystem::CheckTreeChange runs before each change. The OS
// calls are NativeFileSystem's (MakeAbsoluteForResolution, ResolveExistingPath, GetInfo), so the Linux tests prove
// these rules for Windows and macOS too.
namespace Onyx {

#ifndef OX_DIST
	using NativeFileSystem::MakePathError;
	using NativeFileSystem::QuotePath;

	namespace {

		bool IsASCIILetter(char character)
		{
			return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
		}

		// The length of the root that starts an absolute path as MakeAbsoluteForResolution gives it: "/" (POSIX), "C:/"
		// or "//server/share/" (Windows); 0 for a path without one
		size_t GetRootLength(std::string_view path)
		{
			if (path.size() >= 3 && IsASCIILetter(path[0]) && path[1] == ':' && path[2] == '/')
				return 3;
			if (path.starts_with("//"))
			{
				const size_t serverEnd = path.find('/', 2);
				if (serverEnd == std::string_view::npos)
					return path.size();
				const size_t shareEnd = path.find('/', serverEnd + 1);
				return shareEnd == std::string_view::npos ? path.size() : shareEnd + 1;
			}
			return path.starts_with('/') ? 1 : 0;
		}

		// The segments of a '/'-separated path, without empty ones
		std::vector<std::string_view> SplitSegments(std::string_view path)
		{
			std::vector<std::string_view> segments;
			size_t start = 0;
			while (start < path.size())
			{
				const size_t end = std::min(path.find('/', start), path.size());
				if (end > start)
					segments.push_back(path.substr(start, end - start));
				start = end + 1;
			}
			return segments;
		}

		std::string JoinSegments(std::string_view root, std::span<const std::string_view> segments)
		{
			std::string path(root);
			for (const std::string_view segment : segments)
				path = JoinPath(path, segment);
			return path;
		}

		// The physical form of root followed by segments: the longest prefix that names an existing entry, resolved
		// through every link on it and at its end (NativeFileSystem::ResolveExistingPath), and the other segments
		// appended as text. Only a missing entry steps back to a shorter prefix (NotFound); every other failure is
		// returned, since the OS call might get past what stopped the resolution. A "." or ".." among the appended
		// segments would be resolved by the OS only once the segments before it exist, through whatever they are then,
		// so it is an error.
		Result<std::string> ResolveLongestExistingPrefix(
			std::string_view root, std::span<const std::string_view> segments)
		{
			for (size_t count = segments.size();; --count)
			{
				const std::string prefix = JoinSegments(root, segments.first(count));
				Result<std::string> resolved = NativeFileSystem::ResolveExistingPath(prefix);
				if (resolved.IsOk())
				{
					std::string path = std::move(resolved).GetValue();
					for (const std::string_view segment : segments.subspan(count))
					{
						if (segment == "." || segment == "..")
						{
							return MakePathError(ErrorCode::InvalidArgument, "resolve", JoinSegments(root, segments),
								fmt::format("its segment \"{}\" follows a part that does not exist yet", segment));
						}
						path = JoinPath(path, segment);
					}
					return path;
				}
				if (resolved.GetError().Code != ErrorCode::NotFound || count == 0)
					return resolved.GetError();
			}
		}

	}

	Result<std::string> NativeFileSystem::ResolveTreeChange(std::string_view path, TreeChange change)
	{
		if (path.empty())
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = "Cannot resolve the empty path: it names no file" };
		if (path.find('\0') != std::string_view::npos)
		{
			return MakePathError(
				ErrorCode::InvalidArgument, "resolve", path, "the path holds U+0000, which no file name can");
		}
		Result<std::string> made = MakeAbsoluteForResolution(path);
		if (!made.IsOk())
			return made.GetError();
		const std::string_view absolute = made.GetValue();
		const size_t rootLength = GetRootLength(absolute);
		if (rootLength == 0)
		{
			return MakePathError(ErrorCode::InvalidArgument, "resolve", path,
				fmt::format("its absolute form {} starts with no root", QuotePath(absolute)));
		}
		const std::string_view root = absolute.substr(0, rootLength);
		const std::vector<std::string_view> segments = SplitSegments(absolute.substr(rootLength));

		// The root itself, a last segment "." or "..", and a trailing '/', which makes the OS resolve the last segment
		// through a link there, name a directory by an alias, so the whole path resolves through every link
		const bool isAlias = segments.empty() || segments.back() == "." || segments.back() == ".."
			|| (absolute.size() > rootLength && absolute.ends_with('/'));
		if (isAlias)
			return ResolveLongestExistingPrefix(root, segments);

		// Otherwise the OS call acts on the last segment itself, inside its parent
		const std::span<const std::string_view> parentSegments = std::span(segments).first(segments.size() - 1);
		Result<std::string> parent = ResolveLongestExistingPrefix(root, parentSegments);
		if (!parent.IsOk())
			return parent;
		std::string entry = JoinPath(parent.GetValue(), segments.back());
		if (change != TreeChange::FollowedEntry)
			return entry;

		// Opening with O_CREAT and without O_EXCL follows a link at the entry, a dangling one too, whose target it
		// creates: only an existing target says where that is
		const Result<FileInfo> info = NativeFileSystem::GetInfo(entry);
		if (!info.IsOk() && info.GetError().Code != ErrorCode::NotFound)
			return info.GetError();
		if (!info.IsOk() || info.GetValue().Type != FileType::Symlink)
			return entry;
		Result<std::string> target = ResolveExistingPath(entry);
		if (target.IsOk() || target.GetError().Code != ErrorCode::NotFound)
			return target;
		return MakePathError(ErrorCode::InvalidArgument, "resolve", path,
			fmt::format("{} is a symbolic link to nothing, so opening it would create its target, wherever that is",
				QuotePath(entry)));
	}

	Result<std::string> TestWriteGuard::ResolveRoot(std::string_view directory)
	{
		if (!NativeFileSystem::IsAbsolutePath(directory))
		{
			return MakePathError(
				ErrorCode::InvalidArgument, "resolve the write root", directory, "it is not an absolute path");
		}
		return NativeFileSystem::ResolveTreeChange(directory, NativeFileSystem::TreeChange::FollowedEntry);
	}

	bool TestWriteGuard::IsAtOrBelow(std::string_view path, std::string_view directory)
	{
		if (!path.starts_with(directory))
			return false;
		return path.size() == directory.size() || directory.ends_with('/') || path[directory.size()] == '/';
	}
#endif

	void NativeFileSystem::CheckTreeChange([[maybe_unused]] std::string_view function,
		[[maybe_unused]] std::string_view path, [[maybe_unused]] TreeChange change)
	{
#ifndef OX_DIST
		const std::optional<std::string> roots = ReadEnvironmentVariable(TestWriteGuard::RootsVariable);
		if (!roots.has_value() || roots->empty())
			return;
		const Result<std::string> root = TestWriteGuard::ResolveRoot(*roots);
		const Result<std::string> resolved = ResolveTreeChange(path, change);

		std::string reason;
		if (!resolved.IsOk())
		{
			reason = fmt::format(
				"it cannot be resolved ({}), so it counts as outside the write root", resolved.GetError().Message);
		}
		else if (!root.IsOk())
		{
			reason = fmt::format(
				"it resolves to {}, but the write root cannot be resolved ({}), so every change counts as outside it",
				QuotePath(resolved.GetValue()), root.GetError().Message);
		}
		else if (!TestWriteGuard::IsAtOrBelow(resolved.GetValue(), root.GetValue()))
		{
			reason = fmt::format("it resolves to {}, outside the write root {}", QuotePath(resolved.GetValue()),
				QuotePath(root.GetValue()));
		}
		else if (resolved.GetValue() == root.GetValue() && change != TreeChange::Directory)
		{
			reason = fmt::format("it resolves to the write root {} itself, which only CreateDirectories may change",
				QuotePath(root.GetValue()));
		}
		else
		{
			return;
		}

		// One line, flushed, then the end: no cleanup may run, since it could change the tree too
		OX_CORE_CRITICAL("The test write guard stops {} before it changes {}: {} ({} is {})", function, QuotePath(path),
			reason, TestWriteGuard::RootsVariable, QuotePath(*roots));
		Log::Flush();
		std::abort();
#endif
	}

}
