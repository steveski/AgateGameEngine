#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/NativePaths.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"

#include <mach-o/dyld.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

// The executable and the configuration directory on macOS (Design/Core.md §6)
namespace Onyx {

	namespace {

		// Frees what realpath allocated
		struct MallocFree
		{
			void operator()(char* text) const { std::free(text); }
		};

	}

	Result<std::string> Paths::GetExecutablePath()
	{
		// The first call reports the size that the path needs, its terminator included
		uint32_t size = 0;
		::_NSGetExecutablePath(nullptr, &size);
		std::string path(size, '\0');
		if (::_NSGetExecutablePath(path.data(), &size) != 0)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message =
					"Cannot read the executable's path: _NSGetExecutablePath needs a larger buffer than it said" };
		}
		path.resize(std::char_traits<char>::length(path.c_str()));

		// The path may name a symbolic link or hold ".." segments; realpath resolves both
		const std::unique_ptr<char, MallocFree> resolved(::realpath(path.c_str(), nullptr));
		if (resolved == nullptr)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot resolve the executable's path {}: {}", NativeFileSystem::QuotePath(path),
					std::generic_category().message(errno)) };
		}
		return std::string(resolved.get());
	}

	Result<std::string> NativePaths::GetOSConfigDirectory()
	{
		const std::optional<std::string> home = ReadEnvironmentVariable("HOME");
		if (!home.has_value() || !NativeFileSystem::IsAbsolutePath(*home))
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = "This user has no configuration directory: HOME holds no absolute path",
				.Hint = fmt::format("Set HOME, or {} to an absolute directory", Paths::SettingsDirectoryVariable) };
		}
		return JoinPath(*home, "Library/Application Support");
	}

}
