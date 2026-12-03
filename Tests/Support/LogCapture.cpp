#include "oxpch.h"

#include "Support/LogCapture.h"

#include "Support/Testing.h"

#include <algorithm>
#include <exception>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Testing {

	namespace {

		// Unexpected entries reported one by one per check; the rest are summarized in one more failure
		constexpr size_t MaxReportedEntries = 10;
		// Entries quoted in the failure of an unmet expectation
		constexpr size_t MaxQuotedEntries = 5;

		// The entries of a Seq window that the ring still held when it was read
		struct RingWindow
		{
			std::vector<LogEntry> Entries = {}; // In Seq order
			uint64_t Evicted = 0;               // Entries of the window that the ring evicted before they were read
		};

		// A live capture and the first Seq of its window
		struct LiveCapture
		{
			const LogCapture* Capture = nullptr;
			uint64_t StartSeq = 0;
		};

		// The bookkeeping of the unexpected-error rule (T6). Main thread.
		struct LogCheckState
		{
			std::vector<LiveCapture> LiveCaptures = {};
			std::set<uint64_t> ExpectedErrors = {}; // Seq of Error and Critical entries a capture expected, unchecked
			uint64_t NextUncheckedSeq = 1;          // Every entry below it has been checked
			uint64_t AccountedErrorCount = 0;       // Error and Critical entries expected or reported so far
		};

		LogCheckState& GetLogCheckState()
		{
			static LogCheckState s_State;
			return s_State;
		}

		bool IsErrorLevel(LogLevel level)
		{
			return level >= LogLevel::Error;
		}

		std::string_view GetLevelName(LogLevel level)
		{
			return GetEnumNames<LogLevel>()[static_cast<size_t>(level)];
		}

		// The entries with from <= Seq < to at minimumLevel or above, read page by page
		RingWindow ReadRingWindow(uint64_t from, uint64_t to, LogLevel minimumLevel)
		{
			const LogRing& ring = Log::GetRing();
			RingWindow window;
			uint64_t cursor = from;
			while (cursor < to)
			{
				LogReadResult page = ring.Read(cursor, minimumLevel, std::nullopt, LogRing::MaxReadLimit);
				window.Evicted += std::min(page.Dropped, to - cursor);
				for (LogEntry& entry : page.Entries)
				{
					if (entry.Seq >= to)
						return window;
					window.Entries.push_back(std::move(entry));
				}
				if (page.NextCursor <= cursor)
					break;
				cursor = page.NextCursor;
			}
			return window;
		}

		// "Error entry 42 from the Onyx logger (Assets/Scripts/Player.lua:7): "<message>""
		std::string DescribeEntry(const LogEntry& entry)
		{
			std::string location;
			if (!entry.Context.File.empty())
				location = fmt::format(" ({}:{})", entry.Context.File, entry.Context.Line);
			return fmt::format("{} entry {} from the {} logger{}: \"{}\"", GetLevelName(entry.Level), entry.Seq,
				GetEnumNames<LoggerKind>()[static_cast<size_t>(entry.Logger)], location, entry.Message);
		}

		// Checks the entries below endSeq that are outside every live capture's window: each Error or Critical entry
		// that no capture expected fails the test
		void CheckEntriesBefore(uint64_t endSeq)
		{
			LogCheckState& state = GetLogCheckState();
			uint64_t limit = endSeq;
			for (const LiveCapture& liveCapture : state.LiveCaptures)
				limit = std::min(limit, liveCapture.StartSeq);
			if (limit <= state.NextUncheckedSeq)
				return;

			const RingWindow window = ReadRingWindow(state.NextUncheckedSeq, limit, LogLevel::Error);
			size_t unexpectedCount = 0;
			for (const LogEntry& entry : window.Entries)
			{
				if (state.ExpectedErrors.erase(entry.Seq) > 0)
					continue;
				++state.AccountedErrorCount;
				++unexpectedCount;
				if (unexpectedCount <= MaxReportedEntries)
				{
					Detail::ReportFailure(fmt::format("Unexpected {}; declare expected errors with "
													  "Onyx::Testing::LogCapture (Testing.md T6)",
						DescribeEntry(entry)));
				}
			}
			if (unexpectedCount > MaxReportedEntries)
			{
				Detail::ReportFailure(fmt::format(
					"{} more unexpected Error or Critical log entries", unexpectedCount - MaxReportedEntries));
			}
			// Expected entries below limit that the read no longer returned were evicted; they are accounted already
			state.ExpectedErrors.erase(state.ExpectedErrors.begin(), state.ExpectedErrors.lower_bound(limit));
			state.NextUncheckedSeq = limit;
		}

	}

	LogCapture::LogCapture()
		: m_StartSeq(Log::GetRing().GetNextSeq()), m_UncaughtExceptions(std::uncaught_exceptions())
	{
		GetLogCheckState().LiveCaptures.push_back(LiveCapture{ .Capture = this, .StartSeq = m_StartSeq });
	}

	LogCapture::~LogCapture()
	{
		LogCheckState& state = GetLogCheckState();
		std::erase_if(
			state.LiveCaptures, [this](const LiveCapture& liveCapture) { return liveCapture.Capture == this; });
		try
		{
			const uint64_t endSeq = Log::GetRing().GetNextSeq();
			// An exception leaving the scope fails the test anyway; unmet expectations would only repeat that
			const bool isUnwinding = std::uncaught_exceptions() > m_UncaughtExceptions;

			LogLevel readLevel = LogLevel::Error;
			for (const Expectation& expectation : m_Expectations)
				readLevel = std::min(readLevel, expectation.Level);
			const RingWindow window = ReadRingWindow(m_StartSeq, endSeq, readLevel);
			if (window.Evicted > 0)
			{
				Detail::ReportFailure(
					fmt::format("LogCapture: the log ring evicted {} entries of this capture before "
								"it could check them (the ring keeps {}); log less inside one capture",
						window.Evicted, LogRing::Capacity));
			}

			for (const Expectation& expectation : m_Expectations)
			{
				uint32_t matchCount = 0;
				for (const LogEntry& entry : window.Entries)
				{
					if (entry.Level != expectation.Level
						|| entry.Message.find(expectation.Substring) == std::string::npos)
						continue;
					++matchCount;
					if (IsErrorLevel(entry.Level) && state.ExpectedErrors.insert(entry.Seq).second)
						++state.AccountedErrorCount;
				}
				if (matchCount == expectation.Count || isUnwinding)
					continue;

				std::string quoted;
				size_t quotedCount = 0;
				for (const LogEntry& entry : window.Entries)
				{
					if (entry.Level != expectation.Level || quotedCount == MaxQuotedEntries)
						continue;
					quoted +=
						fmt::format("{}\"{}\"", quotedCount == 0 ? "; logged at that level: " : ", ", entry.Message);
					++quotedCount;
				}
				Detail::ReportFailure(fmt::format("LogCapture expected {} {} {} containing \"{}\", found {}{}",
					expectation.Count, GetLevelName(expectation.Level), expectation.Count == 1 ? "entry" : "entries",
					expectation.Substring, matchCount, quoted));
			}

			CheckEntriesBefore(endSeq);
		}
		catch (const std::exception& exception)
		{
			Detail::ReportFailure(exception.what());
		}
		catch (...)
		{
			Detail::ReportFailure("LogCapture could not check its expectations");
		}
	}

	void LogCapture::Expect(LogLevel level, std::string_view substring, uint32_t count)
	{
		m_Expectations.push_back(Expectation{ .Level = level, .Substring = std::string(substring), .Count = count });
	}

	std::vector<LogEntry> LogCapture::GetEntries(LogLevel minimumLevel) const
	{
		RingWindow window = ReadRingWindow(m_StartSeq, Log::GetRing().GetNextSeq(), minimumLevel);
		if (window.Evicted > 0)
		{
			Detail::ReportFailure(fmt::format("LogCapture::GetEntries: the log ring evicted {} entries of this "
											  "capture (the ring keeps {}); log less inside one capture",
				window.Evicted, LogRing::Capacity));
		}
		return std::move(window.Entries);
	}

	namespace Detail {

		void CheckUnexpectedLogErrors()
		{
			CheckEntriesBefore(Log::GetRing().GetNextSeq());
		}

		void FinishLogChecks()
		{
			LogCheckState& state = GetLogCheckState();
			const LogRing& ring = Log::GetRing();
			// The count first: every entry it includes lies below the Seq read next
			const uint64_t errorCount = ring.GetErrorCount();
			const uint64_t endSeq = ring.GetNextSeq();
			if (!state.LiveCaptures.empty())
			{
				ReportFailure(fmt::format("{} LogCapture objects are still alive at exit; a capture belongs to one "
										  "scope of one test",
					state.LiveCaptures.size()));
				state.LiveCaptures.clear();
			}
			CheckEntriesBefore(endSeq);
			if (errorCount > state.AccountedErrorCount)
			{
				ReportFailure(
					fmt::format("{} Error or Critical log entries were evicted from the log ring (it keeps {}) "
								"before a check could read them",
						errorCount - state.AccountedErrorCount, LogRing::Capacity));
			}
		}

	}

}
