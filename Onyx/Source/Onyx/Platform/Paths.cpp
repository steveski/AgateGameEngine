#include "oxpch.h"

#include "Onyx/Platform/Paths.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/NativePaths.h"
#include "Onyx/Platform/Process.h"

#include <atomic>
#include <optional>
#include <string>
#include <string_view>

// The part of Paths that is the same on every OS (Design/Core.md §3.3; Arch §8.1, D38): the executable's directory and
// the user configuration directory with its ONYX_SETTINGS_DIR override. Platform/<OS>/Paths<OS>.cpp define
// GetExecutablePath and the OS configuration directory (Internal/NativePaths.h).
namespace Onyx::Paths {

	namespace {

		// Set by DisableUserConfig and never cleared
		std::atomic<bool> s_IsUserConfigDisabled = false;

		// One valid project-path segment, such as "Onyx" or a sanitized game name (Arch D38). Only assertions call it,
		// and Dist compiles them out.
		[[maybe_unused]] bool IsPathSegment(std::string_view name)
		{
			return name.find('/') == std::string_view::npos && ValidateProjectPath(name).IsOk();
		}

	}

	Result<std::string> GetExecutableDirectory()
	{
		Result<std::string> executable = GetExecutablePath();
		if (!executable.IsOk())
			return executable.GetError();
		return std::string(GetParentPath(executable.GetValue()));
	}

	Result<std::string> GetUserConfigDirectory(std::string_view applicationName)
	{
		OX_CORE_ASSERT(IsPathSegment(applicationName), "The application name \"{}\" is not one valid path segment",
			applicationName);
		if (s_IsUserConfigDisabled.load())
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message =
					fmt::format("The user configuration directory of {} is disabled: this process runs headless, "
								"and headless modes read and write no user configuration",
						applicationName) };
		}

		const std::optional<std::string> settingsDirectory = ReadEnvironmentVariable(SettingsDirectoryVariable);
		if (settingsDirectory.has_value())
		{
			const std::string base = NativeFileSystem::ToGenericPath(*settingsDirectory);
			if (!NativeFileSystem::IsAbsolutePath(base))
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The environment variable {} is {}, which is not an absolute path",
						SettingsDirectoryVariable, NativeFileSystem::QuotePath(base)),
					.Hint = fmt::format("Set {} to an absolute directory, or unset it", SettingsDirectoryVariable) };
			}
			return JoinPath(base, applicationName);
		}

		Result<std::string> base = NativePaths::GetOSConfigDirectory();
		if (!base.IsOk())
			return base.GetError();
		return JoinPath(base.GetValue(), applicationName);
	}

	void DisableUserConfig()
	{
		s_IsUserConfigDisabled.store(true);
	}

}
