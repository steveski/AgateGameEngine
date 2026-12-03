#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Log.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Testing {

	// Scoped log expectations over every logger and every thread (Design/Testing.md §3, T6). From construction to
	// destruction a capture observes the entries of the log ring (Log::GetRing); Expect declares what the code under
	// test must log there. At destruction every expectation must have matched exactly its count, else the test fails
	// (the running case, or the helper process). Error and Critical entries that a live capture expects are allowed;
	// any other Error or Critical entry fails the test (TestMain checks after each case and at exit). A capture must
	// see every entry it judges, so it fails the test when the ring (10,000 entries) evicted entries of its window
	// before it read them. Construct and destroy on the doctest (main) thread; nested captures end in reverse order.
	class LogCapture
	{
	public:
		LogCapture();
		~LogCapture();

		LogCapture(const LogCapture&) = delete;
		LogCapture& operator=(const LogCapture&) = delete;

		// Expects exactly count entries of level (that level, not "at least"), from any logger, whose message contains
		// substring
		void Expect(LogLevel level, std::string_view substring, uint32_t count = 1);
		// The entries logged since construction at minimumLevel or above, in Seq order
		std::vector<LogEntry> GetEntries(LogLevel minimumLevel = LogLevel::Trace) const;
	private:
		struct Expectation
		{
			LogLevel Level = LogLevel::Info;
			std::string Substring = {};
			uint32_t Count = 1;
		};

		std::vector<Expectation> m_Expectations;
		uint64_t m_StartSeq = 0;      // The ring's next Seq at construction: the capture judges Seq >= m_StartSeq
		int m_UncaughtExceptions = 0; // At construction: a higher count at destruction means the scope is unwinding
	};

	namespace Detail {

		// The unexpected-error rule (T6) for TestMain: reports, through ReportFailure, every Error or Critical entry
		// logged since the previous check that no LogCapture expected. Entries inside the window of a live capture wait
		// for it. Main thread.
		void CheckUnexpectedLogErrors();
		// The final check at exit: CheckUnexpectedLogErrors, a failure for each capture still alive, and a failure when
		// the ring's error count shows Error or Critical entries that were evicted before any check read them. Main
		// thread.
		void FinishLogChecks();

	}

}
