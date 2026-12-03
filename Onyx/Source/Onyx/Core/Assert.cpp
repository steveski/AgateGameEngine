#include "oxpch.h"

#include "Onyx/Core/Assert.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/PlatformHooks.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Onyx {

	namespace {

		// Core.md §2.1: logs the failure at Critical through the logger of its macro family, flushes the log, then
		// breaks into an attached debugger (resuming continues after the assertion) or aborts
		void HandleAssertionByDefault(const AssertInfo& info)
		{
			spdlog::logger& logger = info.Source == AssertSource::App ? Log::GetAppLogger() : Log::GetCoreLogger();
			if (info.Message.empty())
				logger.critical("Assertion '{}' failed at {}:{}", info.Condition, info.File, info.Line);
			else
				logger.critical(
					"Assertion '{}' failed at {}:{}: {}", info.Condition, info.File, info.Line, info.Message);
			Log::Flush();

			if (Detail::IsDebuggerAttached())
			{
				Detail::BreakIntoDebugger();
				return;
			}
			std::abort();
		}

		// The installed handler. SetAssertHandler runs before other threads start (Assert.h); the atomic keeps a
		// misplaced call from being a data race. Constant-initialized, so assertions in static initializers see it.
		std::atomic<AssertHandler> s_AssertHandler = &HandleAssertionByDefault;

		// True while this thread runs the handler: an assertion that fails inside the handler or the logger it calls
		// would otherwise recurse without end
		thread_local bool s_IsReportingAssertion = false;

		// Marks this thread as reporting an assertion for one scope, also when the handler throws
		class AssertionReportScope
		{
		public:
			AssertionReportScope() { s_IsReportingAssertion = true; }

			~AssertionReportScope() { s_IsReportingAssertion = false; }

			AssertionReportScope(const AssertionReportScope&) = delete;
			AssertionReportScope& operator=(const AssertionReportScope&) = delete;
		};

	}

	AssertHandler SetAssertHandler(AssertHandler handler)
	{
		return s_AssertHandler.exchange(handler != nullptr ? handler : &HandleAssertionByDefault);
	}

	namespace Detail {

		void ReportAssertFailure(const AssertInfo& info)
		{
			if (s_IsReportingAssertion)
			{
				// Nothing that logs can be trusted here, so the line goes to stderr directly
				const std::string line =
					fmt::format("[Onyx] Assertion '{}' failed at {}:{} while another assertion was being reported\n",
						info.Condition, info.File, info.Line);
				std::fputs(line.c_str(), stderr);
				std::abort();
			}

			const AssertionReportScope reportScope;
			s_AssertHandler.load()(info);
		}

	}

}
