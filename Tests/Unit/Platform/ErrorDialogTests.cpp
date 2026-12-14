#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Onyx/Platform/ErrorDialog.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>

// Platform's ErrorDialog.h (Design/Core.md §3.3; Runtime.md §13). Only Linux is tested: it shows nothing, while the
// modal dialogs of Windows and macOS wait for a click that no test runner gives, so review checks them (Runtime.md
// §16).
namespace Onyx {

#if defined(__linux__)
	namespace {

		// "ErrorDialog": shows a dialog and returns, which on Linux happens at once without output
		OX_TEST_HELPER(ErrorDialog)
		{
			ShowErrorDialog("Onyx", "No GPU supports Vulkan 1.3");
			return 0;
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("ErrorDialog: ShowErrorDialog returns at once without output on Linux")
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE(executable.IsOk());
			const Result<ProcessResult> result =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), "ErrorDialog" } },
					30000);
			REQUIRE(result.IsOk());
			const ProcessResult& run = result.GetValue();
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout.empty());
			CHECK(run.Stderr.empty());
		}
	}
#endif

}
