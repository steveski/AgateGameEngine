#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#if defined(_WIN32)
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
#else
#include <unistd.h>
#endif

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		// A child that cannot end in time fails its case with its output instead of CTest killing the parent at the
		// unit label's 60 s
		constexpr uint32_t HelperTimeoutMs = 30000;

		// The error of a failed result for a check's message, "" for a success
		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// The code that result failed with, nullopt for a success; it never throws, so a CHECK may compare it
		template<typename T>
		std::optional<ErrorCode> GetErrorCode(const Result<T>& result)
		{
			if (result.IsOk())
				return std::nullopt;
			return result.GetError().Code;
		}

		bool IsAbsolute(std::string_view path)
		{
#if defined(_WIN32)
			const bool hasDrive = path.size() >= 3 && path[1] == ':' && path[2] == '/';
			return hasDrive || path.starts_with("//");
#else
			return path.starts_with('/');
#endif
		}

		// Sets an environment variable (nullopt unsets it) for a scope and restores its earlier value
		class ScopedEnvironmentVariable
		{
		public:
			ScopedEnvironmentVariable(std::string_view name, std::optional<std::string_view> value)
				: m_Name(name), m_Previous(ReadEnvironmentVariable(name))
			{
				const Result<void> written = WriteEnvironmentVariable(m_Name, value);
				REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
			}
			~ScopedEnvironmentVariable()
			{
				const std::optional<std::string_view> previous =
					m_Previous.has_value() ? std::optional<std::string_view>(*m_Previous) : std::nullopt;
				CHECK(WriteEnvironmentVariable(m_Name, previous).IsOk());
			}

			ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
			ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&) = delete;
		private:
			std::string m_Name;
			std::optional<std::string> m_Previous;
		};

		// "--onyx-helper PrintExecutablePath": writes Paths::GetExecutablePath() to stdout
		OX_TEST_HELPER(PrintExecutablePath)
		{
			const Result<std::string> path = Paths::GetExecutablePath();
			if (!path.IsOk())
			{
				Testing::Detail::ReportFailure(path.GetError().ToString());
				return 1;
			}
			std::fputs(path.GetValue().c_str(), stdout);
			return 0;
		}

		// Creates link, a symbolic link to the file target, which only tests create
		bool CreateFileSymlink(const std::string& target, const std::string& link)
		{
#if defined(_WIN32)
			const Result<std::wstring> wideTarget = Utils::ToExtendedPath(target);
			const Result<std::wstring> wideLink = Utils::ToExtendedPath(link);
			return wideTarget.IsOk() && wideLink.IsOk()
				&& ::CreateSymbolicLinkW(wideLink.GetValue().c_str(), wideTarget.GetValue().c_str(),
					   SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)
				!= 0;
#else
			return ::symlink(target.c_str(), link.c_str()) == 0;
#endif
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("Paths: the executable path is absolute and exists")
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
			const std::string& path = executable.GetValue();
			INFO(path);
			CHECK(IsAbsolute(path));
			CHECK(GetStem(path) == "OnyxUnitTests");
			// Symbolic links are resolved, so the path names the file itself
			const Result<FileInfo> info = FileSystem::GetInfo(path);
			REQUIRE_MESSAGE(info.IsOk(), DescribeError(info));
			CHECK(info.GetValue().Type == FileType::File);
#if defined(_WIN32)
			CHECK(path.find('\\') == std::string::npos);
#endif

			const Result<std::string> directory = Paths::GetExecutableDirectory();
			REQUIRE_MESSAGE(directory.IsOk(), DescribeError(directory));
			CHECK(directory.GetValue() == GetParentPath(path));
			CHECK(GetFileName(directory.GetValue()) == "bin");
			CHECK(FileSystem::Exists(JoinPath(Testing::GetBinaryDirectory(), GetFileName(path))));

			// A child started through a symbolic link, in another working directory, still finds the file itself:
			// the path never comes from the working directory or the name it was started by
			const Testing::TempDirectory workingDirectory;
			const std::string link = JoinPath(workingDirectory.GetPath(), "Link" + std::string(GetFileName(path)));
			REQUIRE(CreateFileSymlink(path, link));
			const Result<ProcessResult> run =
				RunProcess(ProcessSpecification{ .Executable = link,
							   .Arguments = { std::string(Testing::HelperOption), "PrintExecutablePath" },
							   .WorkingDirectory = workingDirectory.GetPath() },
					HelperTimeoutMs);
			REQUIRE_MESSAGE(run.IsOk(), DescribeError(run));
			INFO(run.GetValue().Stderr);
			CHECK(run.GetValue().Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.GetValue().Exit.Code == 0);
			CHECK(run.GetValue().Stdout == path);
		}

		TEST_CASE("Paths: ONYX_SETTINGS_DIR wins, and disabled user config is Unsupported")
		{
			// TestMain gave this process its own TestOutput/Settings/<pid> (Testing.md §2.3)
			const std::string isolated = ReadEnvironmentVariable(Paths::SettingsDirectoryVariable).value_or("");
			REQUIRE_FALSE(isolated.empty());
			CHECK(IsAbsolute(isolated));
			const Result<std::string> onyx = Paths::GetUserConfigDirectory("Onyx");
			REQUIRE_MESSAGE(onyx.IsOk(), DescribeError(onyx));
			CHECK(onyx.GetValue() == JoinPath(isolated, "Onyx"));
			CHECK(Paths::GetUserConfigDirectory("Trifall Deluxe").GetValue() == JoinPath(isolated, "Trifall Deluxe"));
			// Nothing is created
			CHECK_FALSE(FileSystem::Exists(JoinPath(isolated, "Trifall Deluxe")));

			{
				const ScopedEnvironmentVariable relative(Paths::SettingsDirectoryVariable, "Relative/Settings");
				const Result<std::string> result = Paths::GetUserConfigDirectory("Onyx");
				REQUIRE(GetErrorCode(result) == ErrorCode::InvalidArgument);
				CHECK(result.GetError().Message.find("ONYX_SETTINGS_DIR") != std::string::npos);
			}

			// Without the variable, the OS configuration directory (Design/Core.md §6). The directories below are only
			// named, never created.
			{
				const ScopedEnvironmentVariable unset(Paths::SettingsDirectoryVariable, std::nullopt);
#if defined(_WIN32)
				// FOLDERID_RoamingAppData
				const Result<std::string> roaming = Paths::GetUserConfigDirectory("Onyx");
				REQUIRE_MESSAGE(roaming.IsOk(), DescribeError(roaming));
				CHECK(IsAbsolute(roaming.GetValue()));
				CHECK(roaming.GetValue().ends_with("/Onyx"));
				CHECK(roaming.GetValue().find('\\') == std::string::npos);
#elif defined(__APPLE__)
				const std::string home = JoinPath(Testing::GetTestOutputDirectory(), "Tmp/PathsHome");
				{
					const ScopedEnvironmentVariable homeVariable("HOME", home);
					CHECK(Paths::GetUserConfigDirectory("Onyx").GetValue()
						== JoinPath(home, "Library/Application Support/Onyx"));
				}
				{
					const ScopedEnvironmentVariable noHome("HOME", std::nullopt);
					CHECK(GetErrorCode(Paths::GetUserConfigDirectory("Onyx")) == ErrorCode::NotFound);
				}
#else
				const std::string home = JoinPath(Testing::GetTestOutputDirectory(), "Tmp/PathsHome");
				const std::string configHome = JoinPath(Testing::GetTestOutputDirectory(), "Tmp/PathsConfigHome");
				const ScopedEnvironmentVariable homeVariable("HOME", home);
				{
					const ScopedEnvironmentVariable xdg("XDG_CONFIG_HOME", configHome);
					CHECK(Paths::GetUserConfigDirectory("Onyx").GetValue() == JoinPath(configHome, "Onyx"));
				}
				{
					// The XDG Base Directory specification ignores a relative value
					const ScopedEnvironmentVariable xdg("XDG_CONFIG_HOME", "Relative");
					CHECK(Paths::GetUserConfigDirectory("Onyx").GetValue() == JoinPath(home, ".config/Onyx"));
				}
				{
					const ScopedEnvironmentVariable xdg("XDG_CONFIG_HOME", std::nullopt);
					CHECK(Paths::GetUserConfigDirectory("Onyx").GetValue() == JoinPath(home, ".config/Onyx"));
					const ScopedEnvironmentVariable noHome("HOME", std::nullopt);
					CHECK(GetErrorCode(Paths::GetUserConfigDirectory("Onyx")) == ErrorCode::NotFound);
				}
#endif
			}

			// The application name is one valid path segment (asserted)
			CHECK_THROWS_AS(
				static_cast<void>(Paths::GetUserConfigDirectory("Games/Trifall")), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(Paths::GetUserConfigDirectory("..")), Testing::AssertionFailure);

			// Headless modes disable it for the rest of the process, ONYX_SETTINGS_DIR or not
			Paths::DisableUserConfig();
			const Result<std::string> disabled = Paths::GetUserConfigDirectory("Onyx");
			CHECK(GetErrorCode(disabled) == ErrorCode::Unsupported);
			Paths::DisableUserConfig();
			CHECK(GetErrorCode(Paths::GetUserConfigDirectory("Trifall")) == ErrorCode::Unsupported);
		}
	}

}
