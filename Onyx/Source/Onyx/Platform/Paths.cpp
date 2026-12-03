#include "oxpch.h"

#include "Onyx/Platform/Paths.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the directory lookups. Every function that returns a Result reports Unsupported.
namespace Onyx::Paths {

	namespace {

		// The result of every stubbed operation
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform directory lookups are a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	Result<std::string> GetExecutablePath()
	{
		return MakeStubError("Paths::GetExecutablePath()");
	}

	Result<std::string> GetExecutableDirectory()
	{
		return MakeStubError("Paths::GetExecutableDirectory()");
	}

	Result<std::string> GetUserConfigDirectory(std::string_view applicationName)
	{
		return MakeStubError(fmt::format("Paths::GetUserConfigDirectory(\"{}\")", applicationName));
	}

	void DisableUserConfig()
	{}

}
