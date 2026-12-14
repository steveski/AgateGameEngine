#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Platform/Process.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Onyx::Testing {

	namespace {

		// Logs one Error entry on this thread and one Critical entry on another, both of which a capture expects
		void LogExpectedEntries(LogCapture& capture)
		{
			capture.Expect(LogLevel::Error, "LogCapture probe: disk full");
			capture.Expect(LogLevel::Critical, "LogCapture probe: device lost");
			OX_CORE_ERROR("LogCapture probe: disk full on {}", "drive 1");
			std::thread([]() { OX_CRITICAL("LogCapture probe: device lost"); }).join();
		}

		// Meets or breaks a LogCapture expectation in the way its argument names, then returns 0: met, exit code 0;
		// broken, TestMain turns the capture's failure into exit code 1
		OX_TEST_HELPER(LogCaptureExpectation)
		{
			const std::string_view mode = GetHelperMode(arguments);
			LogCapture capture;
			if (mode == "Met")
				LogExpectedEntries(capture);
			else if (mode == "Unmet")
				capture.Expect(LogLevel::Error, "LogCapture probe: never logged");
			else if (mode == "Doubled")
			{
				capture.Expect(LogLevel::Error, "LogCapture probe: doubled");
				OX_CORE_ERROR("LogCapture probe: doubled");
				OX_CORE_ERROR("LogCapture probe: doubled");
			}
			else if (mode == "WrongLevel")
			{
				capture.Expect(LogLevel::Error, "LogCapture probe: wrong level");
				OX_CORE_WARN("LogCapture probe: wrong level");
			}
			return 0;
		}

		// Logs more entries than the log ring keeps (below the stderr threshold, so only the ring sees them), inside a
		// capture or after an Error entry, then returns 0
		OX_TEST_HELPER(LogCaptureEvicted)
		{
			const std::string_view mode = GetHelperMode(arguments);
			if (mode == "Window")
			{
				const LogCapture capture;
				for (uint32_t index = 0; index < LogRing::Capacity + 50; ++index)
					OX_CORE_TRACE("LogCapture probe: entry {}", index);
			}
			else if (mode == "Error")
			{
				OX_CORE_ERROR("LogCapture probe: an error that the ring evicts");
				for (uint32_t index = 0; index < LogRing::Capacity; ++index)
					OX_CORE_TRACE("LogCapture probe: entry {}", index);
			}
			return 0;
		}

	}

	TEST_SUITE("Support")
	{
		// A doctest child (Unit/Support/ChildProcess.h): its parent runs it with --no-skip
		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("LogCapture: child with an unmet expectation" * doctest::skip())
		{
			LogCapture capture;
			capture.Expect(LogLevel::Error, "LogCapture probe: never logged");
		}

		TEST_CASE("LogCapture: an expected error passes, while an unmet expectation fails")
		{
			// Expected Error and Critical entries from any logger and thread pass: had the capture not accepted them,
			// the check after this case would fail the process
			{
				LogCapture capture;
				LogExpectedEntries(capture);
				OX_CORE_INFO("LogCapture probe: an info entry");
				const std::vector<LogEntry> errors = capture.GetEntries(LogLevel::Error);
				REQUIRE(errors.size() == 2);
				CHECK(errors[0].Level == LogLevel::Error);
				CHECK(errors[0].Logger == LoggerKind::Onyx);
				CHECK(errors[0].Message == "LogCapture probe: disk full on drive 1");
				CHECK(errors[1].Level == LogLevel::Critical);
				CHECK(errors[1].Logger == LoggerKind::App);
				CHECK(errors[0].Seq < errors[1].Seq);
				const std::vector<LogEntry> entries = capture.GetEntries();
				REQUIRE(entries.size() == 3);
				CHECK(entries[2].Message == "LogCapture probe: an info entry");
			}
			const ProcessResult met = RunHelperChild("LogCaptureExpectation", { "Met" });
			CAPTURE(met.Stderr);
			CHECK(met.Exit.Kind == ProcessExitKind::Exited);
			CHECK(met.Exit.Code == 0);
			CHECK_FALSE(Contains(met.Stderr, "FAILED"));

			// An unmet expectation, a doubled line and the wrong level each fail the helper, naming the expectation
			const ProcessResult unmet = RunHelperChild("LogCaptureExpectation", { "Unmet" });
			CAPTURE(unmet.Stderr);
			CHECK(unmet.Exit.Code == 1);
			CHECK(Contains(unmet.Stderr,
				"FAILED: LogCaptureExpectation: LogCapture expected 1 Error entry containing \"LogCapture probe: never "
				"logged\", found 0"));

			const ProcessResult doubled = RunHelperChild("LogCaptureExpectation", { "Doubled" });
			CAPTURE(doubled.Stderr);
			CHECK(doubled.Exit.Code == 1);
			CHECK(Contains(doubled.Stderr,
				"LogCapture expected 1 Error entry containing \"LogCapture probe: doubled\", found 2; logged at that "
				"level: \"LogCapture probe: doubled\", \"LogCapture probe: doubled\""));

			const ProcessResult wrongLevel = RunHelperChild("LogCaptureExpectation", { "WrongLevel" });
			CAPTURE(wrongLevel.Stderr);
			CHECK(wrongLevel.Exit.Code == 1);
			CHECK(Contains(wrongLevel.Stderr,
				"LogCapture expected 1 Error entry containing \"LogCapture probe: wrong level\", found 0"));

			// In a doctest process the unmet expectation fails the case at the capture's end
			const ProcessResult child = RunDoctestChild("LogCapture: child with an unmet expectation");
			CAPTURE(child.Stdout);
			CAPTURE(child.Stderr);
			CHECK(child.Exit.Kind == ProcessExitKind::Exited);
			CHECK(child.Exit.Code == 1);
			CHECK(Contains(child.Stdout, "Status: FAILURE!"));
			CHECK(Contains(child.Stdout,
				"LogCapture expected 1 Error entry containing \"LogCapture probe: never logged\", found 0"));
		}

		TEST_CASE("LogCapture: nested captures each judge their own window")
		{
			LogCapture outer;
			outer.Expect(LogLevel::Error, "LogCapture probe: for the outer capture", 2);
			OX_CORE_ERROR("LogCapture probe: for the outer capture, before the inner one");
			{
				LogCapture inner;
				inner.Expect(LogLevel::Error, "LogCapture probe: for the inner capture");
				OX_CORE_ERROR("LogCapture probe: for the inner capture");
				// Only the outer capture expects this entry, so the inner one leaves it to the outer one's end
				OX_CORE_ERROR("LogCapture probe: for the outer capture, inside the inner one");
				CHECK(inner.GetEntries(LogLevel::Error).size() == 2);
			}
			CHECK(outer.GetEntries(LogLevel::Error).size() == 3);
		}

		TEST_CASE("LogCapture: entries evicted before a check read them fail the test")
		{
			// A capture whose window lost entries cannot judge it
			const ProcessResult window = RunHelperChild("LogCaptureEvicted", { "Window" });
			CAPTURE(window.Stderr);
			CHECK(window.Exit.Kind == ProcessExitKind::Exited);
			CHECK(window.Exit.Code == 1);
			CHECK(Contains(window.Stderr,
				"FAILED: LogCaptureEvicted: LogCapture: the log ring evicted 50 entries of this capture"));

			// An Error entry that left the ring before any check read it still fails the process at exit
			const ProcessResult error = RunHelperChild("LogCaptureEvicted", { "Error" });
			CAPTURE(error.Stderr);
			CHECK(error.Exit.Code == 1);
			CHECK(Contains(error.Stderr,
				"FAILED: LogCaptureEvicted: 1 Error or Critical log entries were evicted from the log ring"));
		}
	}

}
