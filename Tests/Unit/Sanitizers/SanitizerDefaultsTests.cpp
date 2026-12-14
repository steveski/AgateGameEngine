#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"
#include "Tools/SanitizerProbe/SeededLeak.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/lsan_interface.h>
#include <unistd.h>
#endif
#endif

// The self-test of the compiled-in sanitizer defaults (Design/Testing.md §8.4, §18; Arch D98) that
// Vendor/Integration/SanitizerDefaults.cpp gives every executable of a sanitizer preset, compiled only where
// AddressSanitizer and its LeakSanitizer instrument the build (the linux-clang-asan and linux-clang-fuzz presets), so
// no other preset registers the case. __has_feature is nested in its own #if because a compiler without it (GCC 13,
// MSVC) cannot parse its use.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)

namespace Onyx {

	namespace {

		// Leaks the allocation of SeededLeak.h, as OnyxSanitizerProbe does, then returns 0
		OX_TEST_HELPER(SanitizerDefaultsLeak)
		{
			Testing::LeakSeededAllocation();
			return 0;
		}

		// Changes that remove every variable of this process's environment, so a child starts with an empty one, where
		// only its compiled-in sanitizer defaults apply. The sanitizer presets are Linux presets, so environ lists it.
		std::vector<EnvironmentVariable> RemoveEveryVariable()
		{
			std::vector<EnvironmentVariable> changes;
			for (char** entry = ::environ; *entry != nullptr; ++entry)
			{
				const std::string_view variable = *entry;
				const std::string_view name = variable.substr(0, variable.find('='));
				if (!name.empty())
					changes.push_back(EnvironmentVariable{ .Name = std::string(name), .Value = std::nullopt });
			}
			return changes;
		}

	}

	TEST_SUITE("Sanitizers")
	{
		TEST_CASE("Sanitizers: compiled-in defaults apply without the environment")
		{
			const std::vector<EnvironmentVariable> emptyEnvironment = RemoveEveryVariable();
			const std::string leakLine = fmt::format("Leaked {} bytes at ", Testing::SeededLeakBytes);

			// A test executable's defaults turn LeakSanitizer on (detect_leaks=1): a helper child's seeded leak is
			// reported and fails it
			const ProcessResult leak = Testing::RunHelperChild("SanitizerDefaultsLeak", {}, emptyEnvironment);
			CAPTURE(leak.Stdout);
			CAPTURE(leak.Stderr);
			CHECK(leak.Exit.Kind == ProcessExitKind::Exited);
			CHECK(leak.Exit.Code != 0);
			CHECK(Testing::Contains(leak.Stdout, leakLine));
			CHECK(Testing::Contains(leak.Stderr, "ERROR: LeakSanitizer: detected memory leaks"));
			CHECK(Testing::Contains(
				leak.Stderr, fmt::format("Direct leak of {} byte(s) in 1 object(s)", Testing::SeededLeakBytes)));

			// A host tool's defaults turn it off (detect_leaks=0): OnyxSanitizerProbe leaks the same allocation and
			// exits 0
			const ProcessResult probe = Testing::RunChildProcess(
				JoinPath(Testing::GetBinaryDirectory(), "OnyxSanitizerProbe"), {}, emptyEnvironment);
			CAPTURE(probe.Stdout);
			CAPTURE(probe.Stderr);
			CHECK(probe.Exit.Kind == ProcessExitKind::Exited);
			CHECK(probe.Exit.Code == 0);
			CHECK(Testing::Contains(probe.Stdout, leakLine));
			CHECK_FALSE(Testing::Contains(probe.Stderr, "LeakSanitizer"));

#if __has_feature(undefined_behavior_sanitizer)
			// UndefinedBehaviorSanitizer's defaults print a report's stack (print_stacktrace=1, while the runtime's own
			// default is 0)
			const ProcessResult overflow =
				Testing::RunHelperChild("UndefinedBehaviorSanitizerSignedOverflow", {}, emptyEnvironment);
			CAPTURE(overflow.Stderr);
			CHECK(overflow.Exit.Kind == ProcessExitKind::Exited);
			CHECK(overflow.Exit.Code == 1);
			CHECK(Testing::Contains(overflow.Stderr, "runtime error: signed integer overflow"));
			CHECK(Testing::Contains(overflow.Stderr, "    #0 0x"));
#endif

			// This process's compiled-in LeakSanitizer settings: its options, and exactly the bytes of Lsan.supp
			CHECK(std::string_view(__lsan_default_options()) == "detect_leaks=1");
			const Result<Buffer> suppressions =
				FileSystem::ReadFile(JoinPath(Testing::GetRepositoryDirectory(), "Tests/Sanitizers/Lsan.supp"));
			REQUIRE_MESSAGE(suppressions.IsOk(), Testing::DescribeError(suppressions));
			CHECK(std::string_view(__lsan_default_suppressions()) == suppressions.GetValue().GetText());
		}
	}

}

#endif
#endif
