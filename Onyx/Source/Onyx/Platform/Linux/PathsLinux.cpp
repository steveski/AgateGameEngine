#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/NativePaths.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"

#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

// The executable and the configuration directory on Linux (Design/Core.md §6)
namespace Onyx {

	namespace {

		// readlink's buffer stops growing here; Linux paths are at most PATH_MAX (4,096) bytes
		constexpr size_t MaxExecutablePathBytes = size_t{ 1 } << 16u;

		// The value of the environment variable name when it is an absolute path: the XDG Base Directory specification
		// treats a relative value as unset
		std::optional<std::string> ReadAbsoluteDirectoryVariable(std::string_view name)
		{
			std::optional<std::string> value = ReadEnvironmentVariable(name);
			if (!value.has_value() || !NativeFileSystem::IsAbsolutePath(*value))
				return std::nullopt;
			return value;
		}

	}

	Result<std::string> Paths::GetExecutablePath()
	{
		// /proc/self/exe names the executable with every symbolic link resolved. readlink never says whether it cut the
		// result, so the buffer grows until the result leaves room to spare.
		std::string path(256, '\0');
		while (path.size() <= MaxExecutablePathBytes)
		{
			const ssize_t length = ::readlink("/proc/self/exe", path.data(), path.size());
			if (length < 0)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("Cannot read the executable's path from /proc/self/exe: {}",
						std::generic_category().message(errno)) };
			}
			if (static_cast<size_t>(length) < path.size())
			{
				path.resize(static_cast<size_t>(length));
				return path;
			}
			path.resize(path.size() * 2);
		}
		return Error{ .Code = ErrorCode::IOError,
			.Message = fmt::format(
				"Cannot read the executable's path from /proc/self/exe: it exceeds {} bytes", MaxExecutablePathBytes) };
	}

	Result<std::string> NativePaths::GetOSConfigDirectory()
	{
		if (std::optional<std::string> configHome = ReadAbsoluteDirectoryVariable("XDG_CONFIG_HOME"))
			return std::move(*configHome);
		if (const std::optional<std::string> home = ReadAbsoluteDirectoryVariable("HOME"))
			return JoinPath(*home, ".config");
		return Error{ .Code = ErrorCode::NotFound,
			.Message =
				"This user has no configuration directory: neither XDG_CONFIG_HOME nor HOME holds an absolute path",
			.Hint = fmt::format("Set HOME, or {} to an absolute directory", Paths::SettingsDirectoryVariable) };
	}

}
