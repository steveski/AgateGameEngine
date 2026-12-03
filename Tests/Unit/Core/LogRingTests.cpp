#include "oxpch.h"

#include "Onyx/Core/Internal/UTF8.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"

#include <doctest/doctest.h>
#include <spdlog/logger.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		// A ring of its own behind three loggers named like Log's, so a case controls every entry it reads and logs
		// nothing to stderr
		class TestRing
		{
		public:
			TestRing()
			{
				for (const char* name : { "Onyx", "App", "Script" })
				{
					auto logger = std::make_shared<spdlog::logger>(name, m_Ring);
					logger->set_level(spdlog::level::trace);
					m_Loggers.push_back(std::move(logger));
				}
			}

			LogRing& GetRing() { return *m_Ring; }
			spdlog::logger& GetLogger(LoggerKind logger) { return *m_Loggers[static_cast<size_t>(logger)]; }
		private:
			std::shared_ptr<LogRing> m_Ring = std::make_shared<LogRing>();
			std::vector<std::shared_ptr<spdlog::logger>> m_Loggers;
		};

		std::vector<uint64_t> GetSeqs(const LogReadResult& page)
		{
			std::vector<uint64_t> seqs;
			seqs.reserve(page.Entries.size());
			for (const LogEntry& entry : page.Entries)
				seqs.push_back(entry.Seq);
			return seqs;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("LogRing: NextCursor resumes without duplicates or gaps")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::App);
			for (int index = 1; index <= 25; ++index)
				logger.info("Entry {}", index);

			std::vector<LogEntry> received;
			uint64_t cursor = 0; // 0 means "from the first entry"
			const auto readPage = [&] {
				const LogReadResult page = ring.Read(cursor, LogLevel::Trace, std::nullopt, 10);
				CHECK(page.Dropped == 0);
				received.insert(received.end(), page.Entries.begin(), page.Entries.end());
				cursor = page.NextCursor;
				return page;
			};
			CHECK(GetSeqs(readPage()) == std::vector<uint64_t>{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 });
			CHECK(cursor == 11);
			readPage();
			CHECK(cursor == 21);

			// Entries logged between two reads continue the sequence
			for (int index = 26; index <= 32; ++index)
				logger.warn("Entry {}", index);
			readPage();
			CHECK(cursor == 31);
			CHECK(GetSeqs(readPage()) == std::vector<uint64_t>{ 31, 32 });
			CHECK(cursor == ring.GetNextSeq());
			CHECK(readPage().Entries.empty());
			CHECK(cursor == 33);

			REQUIRE(received.size() == 32);
			for (size_t index = 0; index < received.size(); ++index)
			{
				CHECK(received[index].Seq == index + 1);
				CHECK(received[index].Message == fmt::format("Entry {}", index + 1));
				CHECK(received[index].Logger == LoggerKind::App);
				CHECK(received[index].Level == (index < 25 ? LogLevel::Info : LogLevel::Warning));
			}
		}

		TEST_CASE("LogRing: Dropped counts the 50 entries evicted after cursor 1 when 10,050 are logged")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::Onyx);
			for (int index = 1; index <= 10050; ++index)
				logger.trace("Entry {}", index);
			REQUIRE(ring.GetNextSeq() == 10051);

			const LogReadResult first = ring.Read(1, LogLevel::Trace, std::nullopt, LogRing::MaxReadLimit);
			CHECK(first.Dropped == 50);
			REQUIRE(first.Entries.size() == LogRing::MaxReadLimit);
			CHECK(first.Entries.front().Seq == 51);
			CHECK(first.Entries.front().Message == "Entry 51");
			CHECK(first.Entries.back().Seq == 550);
			CHECK(first.NextCursor == 551);

			// Since 0 means 1, and eviction counts entries of every level and logger whatever the filter
			CHECK(ring.Read(0, LogLevel::Trace, std::nullopt, 1).Dropped == 50);
			const LogReadResult errors = ring.Read(1, LogLevel::Error, std::nullopt, LogRing::MaxReadLimit);
			CHECK(errors.Dropped == 50);
			CHECK(errors.Entries.empty());
			CHECK(errors.NextCursor == 10051);
			CHECK(ring.Read(1, LogLevel::Trace, LoggerKind::Script, 1).Dropped == 50);
			CHECK(ring.Read(50, LogLevel::Trace, std::nullopt, 1).Dropped == 1);
			CHECK(ring.Read(51, LogLevel::Trace, std::nullopt, 1).Dropped == 0);

			// Paging on from cursor 1 receives the 10,000 retained entries once each, after the 50 dropped ones
			uint64_t cursor = 1;
			uint64_t dropped = 0;
			uint64_t expectedSeq = 51;
			bool isGapFree = true;
			while (cursor < ring.GetNextSeq())
			{
				const LogReadResult page = ring.Read(cursor, LogLevel::Trace, std::nullopt, LogRing::MaxReadLimit);
				dropped += page.Dropped;
				for (const LogEntry& entry : page.Entries)
					isGapFree = isGapFree && entry.Seq == expectedSeq++;
				cursor = page.NextCursor;
			}
			CHECK(dropped == 50);
			CHECK(isGapFree);
			CHECK(expectedSeq == 10051);
		}

		TEST_CASE("LogRing: MinLevel filters while NextCursor passes filtered entries")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& app = testRing.GetLogger(LoggerKind::App);
			spdlog::logger& script = testRing.GetLogger(LoggerKind::Script);
			app.info("A");    // 1
			app.error("B");   // 2
			script.info("C"); // 3
			script.warn("D"); // 4
			app.info("E");    // 5
			app.trace("F");   // 6

			const LogReadResult warnings = ring.Read(1, LogLevel::Warning, std::nullopt, LogRing::MaxReadLimit);
			CHECK(GetSeqs(warnings) == std::vector<uint64_t>{ 2, 4 });
			REQUIRE(warnings.Entries.size() == 2);
			CHECK(warnings.Entries[0].Level == LogLevel::Error);
			CHECK(warnings.Entries[0].Message == "B");
			CHECK(warnings.Entries[1].Level == LogLevel::Warning);
			CHECK(warnings.Entries[1].Logger == LoggerKind::Script);
			// The filtered entries 5 and 6 are passed: a later read starts after them
			CHECK(warnings.NextCursor == 7);

			// When the limit stops the scan, the cursor resumes right after the last returned entry
			LogReadResult page = ring.Read(1, LogLevel::Warning, std::nullopt, 1);
			CHECK(GetSeqs(page) == std::vector<uint64_t>{ 2 });
			CHECK(page.NextCursor == 3);
			page = ring.Read(page.NextCursor, LogLevel::Warning, std::nullopt, 1);
			CHECK(GetSeqs(page) == std::vector<uint64_t>{ 4 });
			CHECK(page.NextCursor == 5);
			page = ring.Read(page.NextCursor, LogLevel::Warning, std::nullopt, 1);
			CHECK(page.Entries.empty());
			CHECK(page.NextCursor == 7);

			// The logger filter combines with the level filter
			const LogReadResult scriptEntries = ring.Read(1, LogLevel::Trace, LoggerKind::Script, 10);
			CHECK(GetSeqs(scriptEntries) == std::vector<uint64_t>{ 3, 4 });
			CHECK(scriptEntries.NextCursor == 7);
			CHECK(GetSeqs(ring.Read(1, LogLevel::Warning, LoggerKind::App, 10)) == std::vector<uint64_t>{ 2 });
			CHECK(GetSeqs(ring.Read(1, LogLevel::Trace, LoggerKind::App, 10)) == std::vector<uint64_t>{ 1, 2, 5, 6 });
			CHECK(ring.Read(1, LogLevel::Trace, LoggerKind::Onyx, 10).Entries.empty());
			CHECK(ring.Read(1, LogLevel::Critical, std::nullopt, 10).Entries.empty());
		}

		TEST_CASE("LogRing: a cursor beyond the head is clamped")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::Onyx);
			for (int index = 1; index <= 3; ++index)
				logger.info("Entry {}", index);

			// A client of a restarted editor still holds a cursor of the old process
			const LogReadResult beyond = ring.Read(100, LogLevel::Trace, std::nullopt, 10);
			CHECK(beyond.Entries.empty());
			CHECK(beyond.Dropped == 0);
			CHECK(beyond.NextCursor == 4);
			logger.info("Entry 4");
			CHECK(
				GetSeqs(ring.Read(beyond.NextCursor, LogLevel::Trace, std::nullopt, 10)) == std::vector<uint64_t>{ 4 });

			// The limit is clamped to 1-MaxReadLimit
			for (int index = 5; index <= 600; ++index)
				logger.info("Entry {}", index);
			const LogReadResult one = ring.Read(1, LogLevel::Trace, std::nullopt, 0);
			CHECK(GetSeqs(one) == std::vector<uint64_t>{ 1 });
			CHECK(one.NextCursor == 2);
			const LogReadResult most = ring.Read(1, LogLevel::Trace, std::nullopt, 100000);
			CHECK(most.Entries.size() == LogRing::MaxReadLimit);
			CHECK(most.NextCursor == LogRing::MaxReadLimit + 1);
		}

		TEST_CASE("LogRing: a message longer than MaxMessageBytes is cut at a UTF-8 boundary")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::Script);
			const std::string prefix(LogRing::MaxMessageBytes - 1, 'a');
			const std::string emoji = "\xF0\x9F\x98\x80"; // U+1F600, 4 bytes
			const std::array<std::string, 6> messages = {
				std::string(LogRing::MaxMessageBytes, 'a'),     // Exactly the limit: kept
				std::string(LogRing::MaxMessageBytes + 1, 'a'), // ASCII: cut at the limit
				prefix + "\xC3\xA9" + "tail",                   // A 2-byte character across the limit
				prefix.substr(1) + "\xE2\x82\xAC" + "tail",     // A 3-byte character across the limit
				prefix.substr(2) + emoji + "tail",              // A 4-byte character across the limit
				prefix.substr(3) + emoji + emoji,               // A 4-byte character that ends at the limit
			};
			for (const std::string& message : messages)
				logger.info("{}", message);

			const LogReadResult page = ring.Read(1, LogLevel::Trace, std::nullopt, 10);
			REQUIRE(page.Entries.size() == messages.size());
			CHECK(page.Entries[0].Message == messages[0]);
			CHECK(page.Entries[1].Message == std::string(LogRing::MaxMessageBytes, 'a'));
			CHECK(page.Entries[2].Message == prefix);
			CHECK(page.Entries[3].Message == prefix.substr(1));
			CHECK(page.Entries[4].Message == prefix.substr(2));
			CHECK(page.Entries[5].Message == prefix.substr(3) + emoji);
		}

		TEST_CASE("LogRing: a byte of ill-formed UTF-8 becomes U+FFFD, so every page validates and writes")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::App);
			logger.info("Path {}", "/tmp/\xFF\xFE.txt");               // An OS path in another encoding
			logger.info("{}", std::string_view("ok\xED\xA0\x80!", 6)); // An encoded surrogate: 3 bytes
			logger.info("{}", std::string_view("\xC3", 1));            // A truncated sequence
			logger.info("{}", std::string(LogRing::MaxMessageBytes - 2, 'a') + "\xFF"); // Its replacement would cross
			logger.info("{}", std::string(LogRing::MaxMessageBytes - 3, 'a') + "\xFF"); // the limit, or end at it

			// U+FFFD is EF BF BD
			const LogReadResult page = ring.Read(1, LogLevel::Trace, std::nullopt, 10);
			REQUIRE(page.Entries.size() == 5);
			CHECK(page.Entries[0].Message == "Path /tmp/\xEF\xBF\xBD\xEF\xBF\xBD.txt");
			CHECK(page.Entries[1].Message
				== "ok\xEF\xBF\xBD"
				   "\xEF\xBF\xBD"
				   "\xEF\xBF\xBD!");
			CHECK(page.Entries[2].Message == "\xEF\xBF\xBD");
			CHECK(page.Entries[3].Message == std::string(LogRing::MaxMessageBytes - 2, 'a'));
			std::string endsAtLimit(LogRing::MaxMessageBytes - 3, 'a');
			endsAtLimit += "\xEF\xBF\xBD";
			CHECK(page.Entries[4].Message == endsAtLimit);
			for (const LogEntry& entry : page.Entries)
			{
				CHECK(Utils::FindInvalidUTF8(entry.Message) == std::string_view::npos);
				CHECK(entry.Message.size() <= LogRing::MaxMessageBytes);
			}

			// The page is a log.read result: it passes ValidateJSON and the canonical writer takes it (Core.md §4)
			const TypeInfo& type = GetTypeInfo<LogReadResult>();
			const JSON json = ToJSON(type, &page);
			CHECK(ValidateJSON(type, json).empty());
			const Result<std::string> written = WriteJSON(json);
			CHECK_MESSAGE(written.IsOk(), written.GetError().ToString());
		}

		TEST_CASE("LogRing: GetErrorCount counts Error and Critical entries, evicted ones included")
		{
			TestRing testRing;
			const LogRing& ring = testRing.GetRing();
			spdlog::logger& logger = testRing.GetLogger(LoggerKind::App);
			logger.error("First error");
			logger.warn("A warning");
			logger.critical("A critical entry");
			logger.info("Some information");
			logger.error("Second error");
			CHECK(ring.GetErrorCount() == 3);

			for (uint32_t index = 0; index < LogRing::Capacity; ++index)
				logger.trace("Filler {}", index);
			CHECK(ring.Read(1, LogLevel::Error, std::nullopt, 10).Entries.empty());
			CHECK(ring.GetErrorCount() == 3);
		}
	}

}
