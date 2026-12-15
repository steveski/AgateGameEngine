#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/LogCapture.h"

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Reads the decimal number at the start of text and removes it from text; nullopt without a digit
		std::optional<uint32_t> TakeNumber(std::string_view& text)
		{
			uint32_t number = 0;
			size_t length = 0;
			while (length < text.size() && text[length] >= '0' && text[length] <= '9')
			{
				number = number * 10 + static_cast<uint32_t>(text[length] - '0');
				++length;
			}
			if (length == 0)
				return std::nullopt;
			text.remove_prefix(length);
			return number;
		}

		// The thread and message numbers of a "Thread <t> message <m>" entry
		struct ThreadMessage
		{
			uint32_t Thread = 0;
			uint32_t Message = 0;
		};

		std::optional<ThreadMessage> ParseThreadMessage(std::string_view text)
		{
			constexpr std::string_view ThreadPrefix = "Thread ";
			constexpr std::string_view MessageInfix = " message ";
			if (!text.starts_with(ThreadPrefix))
				return std::nullopt;
			text.remove_prefix(ThreadPrefix.size());
			const std::optional<uint32_t> thread = TakeNumber(text);
			if (!thread.has_value() || !text.starts_with(MessageInfix))
				return std::nullopt;
			text.remove_prefix(MessageInfix.size());
			const std::optional<uint32_t> message = TakeNumber(text);
			if (!message.has_value() || !text.empty())
				return std::nullopt;
			return ThreadMessage{ .Thread = thread.value(), .Message = message.value() };
		}

		// The logger each writer thread uses: all three take part
		LoggerKind GetWriterLogger(uint32_t thread)
		{
			constexpr std::array<LoggerKind, 3> Loggers = { LoggerKind::Onyx, LoggerKind::App, LoggerKind::Script };
			return Loggers[thread % Loggers.size()];
		}

		spdlog::logger& GetLogger(LoggerKind logger)
		{
			switch (logger)
			{
				case LoggerKind::Onyx:
					return Log::GetCoreLogger();
				case LoggerKind::App:
					return Log::GetAppLogger();
				case LoggerKind::Script:
					return Log::GetScriptLogger();
			}
			return Log::GetCoreLogger();
		}

		// The names and kinds of a reflected type's fields, in declaration order
		std::vector<std::pair<std::string, FieldKind>> GetFieldShapes(const TypeInfo& type)
		{
			std::vector<std::pair<std::string, FieldKind>> shapes;
			shapes.reserve(type.GetFields().size());
			for (const FieldInfo& field : type.GetFields())
				shapes.emplace_back(field.Name, field.Kind);
			return shapes;
		}

		// Restores TestMain's levels (Log::Init(LogSpecification{})) when a case that changes them ends
		class LogLevelRestorer
		{
		public:
			LogLevelRestorer() = default;
			~LogLevelRestorer() { Log::Init(LogSpecification{}); }

			LogLevelRestorer(const LogLevelRestorer&) = delete;
			LogLevelRestorer& operator=(const LogLevelRestorer&) = delete;
		};

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Log: WriteWithContext fills Context")
		{
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Error, "Enemy.lua failed");
			const LogContext context = { .File = "Assets/Scripts/Player.lua",
				.Line = 7,
				.Entity = UUID(0x5a1d7c3e9b2f4d60),
				.Callback = "OnUpdate" };
			const uint64_t errorCount = Log::GetRing().GetErrorCount();

			Log::SetFrame(42);
			Log::WriteWithContext(LoggerKind::Script, LogLevel::Warning, context, "Health is {} low");
			OX_CORE_INFO("A plain entry");
			Log::WriteWithContext(
				LoggerKind::App, LogLevel::Error, LogContext{ .File = "Assets/Scripts/Enemy.lua" }, "Enemy.lua failed");
			Log::SetFrame(0);

			const std::vector<LogEntry> entries = capture.GetEntries();
			REQUIRE(entries.size() == 3);
			// The text is logged verbatim, never as a format string
			CHECK(entries[0].Message == "Health is {} low");
			CHECK(entries[0].Logger == LoggerKind::Script);
			CHECK(entries[0].Level == LogLevel::Warning);
			CHECK(entries[0].Frame == 42);
			CHECK(entries[0].Context.File == "Assets/Scripts/Player.lua");
			CHECK(entries[0].Context.Line == 7);
			CHECK(entries[0].Context.Entity == UUID(0x5a1d7c3e9b2f4d60));
			CHECK(entries[0].Context.Callback == "OnUpdate");

			// The context belongs to its call only: a plain logger call carries none
			CHECK(entries[1].Message == "A plain entry");
			CHECK(entries[1].Logger == LoggerKind::Onyx);
			CHECK(entries[1].Frame == 42);
			CHECK(entries[1].Context.File.empty());
			CHECK(entries[1].Context.Line == 0);
			CHECK(entries[1].Context.Entity.IsNull());
			CHECK(entries[1].Context.Callback.empty());

			CHECK(entries[2].Logger == LoggerKind::App);
			CHECK(entries[2].Level == LogLevel::Error);
			CHECK(entries[2].Context.File == "Assets/Scripts/Enemy.lua");
			CHECK(Log::GetRing().GetErrorCount() == errorCount + 1);

			// Seq is gap-free and TimeMs never decreases in Seq order
			CHECK(entries[1].Seq == entries[0].Seq + 1);
			CHECK(entries[2].Seq == entries[1].Seq + 1);
			CHECK(entries[0].TimeMs <= entries[1].TimeMs);
			CHECK(entries[1].TimeMs <= entries[2].TimeMs);
		}

		TEST_CASE("Log: 8 threads x 10,000 messages give gap-free Seq")
		{
			constexpr uint32_t ThreadCount = 8;
			constexpr uint32_t MessagesPerThread = 10000;
			// TestMain's Log::Init keeps Trace entries for the ring while stderr stays at Info
			REQUIRE(Log::GetCoreLogger().should_log(spdlog::level::trace));
			const LogRing& ring = Log::GetRing();
			const uint64_t firstSeq = ring.GetNextSeq();

			std::atomic<uint32_t> finishedThreads = 0;
			std::vector<std::thread> writers;
			writers.reserve(ThreadCount);
			for (uint32_t thread = 0; thread < ThreadCount; ++thread)
			{
				writers.emplace_back([thread, &finishedThreads] {
					spdlog::logger& logger = GetLogger(GetWriterLogger(thread));
					for (uint32_t message = 0; message < MessagesPerThread; ++message)
						logger.trace("Thread {} message {}", thread, message);
					finishedThreads.fetch_add(1);
				});
			}

			// The main thread pages through the ring while the writers log, as a log.read client does: every page
			// continues where the cursor points, and every Seq it skips is reported as Dropped (the ring keeps 10,000
			// entries)
			uint64_t cursor = firstSeq;
			uint64_t receivedCount = 0;
			uint64_t droppedCount = 0;
			std::array<std::optional<uint32_t>, ThreadCount> lastMessages = {};
			std::string firstProblem;
			const auto reportProblem = [&firstProblem](std::string problem) {
				if (firstProblem.empty())
					firstProblem = std::move(problem);
			};
			while (true)
			{
				// Read before the page: a page that starts after every writer finished sees every entry
				const bool wereWritersDone = finishedThreads.load() == ThreadCount;
				const LogReadResult page = ring.Read(cursor, LogLevel::Trace, std::nullopt, LogRing::MaxReadLimit);
				droppedCount += page.Dropped;
				uint64_t expectedSeq = cursor + page.Dropped;
				for (const LogEntry& entry : page.Entries)
				{
					if (entry.Seq != expectedSeq)
						reportProblem(fmt::format("Seq {} follows {}", entry.Seq, expectedSeq - 1));
					expectedSeq = entry.Seq + 1;
					++receivedCount;
					const std::optional<ThreadMessage> parsed = ParseThreadMessage(entry.Message);
					if (!parsed.has_value() || parsed->Thread >= ThreadCount)
					{
						reportProblem(fmt::format("Entry {} is \"{}\"", entry.Seq, entry.Message));
						continue;
					}
					if (entry.Logger != GetWriterLogger(parsed->Thread))
						reportProblem(fmt::format("Entry {} has the wrong logger", entry.Seq));
					// A thread's own messages keep their order
					std::optional<uint32_t>& lastMessage = lastMessages[parsed->Thread];
					if (lastMessage.has_value() && parsed->Message <= lastMessage.value())
						reportProblem(fmt::format(
							"Thread {} logged {} after {}", parsed->Thread, parsed->Message, lastMessage.value()));
					lastMessage = parsed->Message;
				}
				if (page.NextCursor != expectedSeq)
					reportProblem(fmt::format("NextCursor {} after Seq {}", page.NextCursor, expectedSeq - 1));
				cursor = page.NextCursor;
				if (wereWritersDone && page.Entries.size() < LogRing::MaxReadLimit)
					break;
			}
			for (std::thread& writer : writers)
				writer.join();

			CHECK(firstProblem == "");
			CHECK(ring.GetNextSeq() - firstSeq == ThreadCount * MessagesPerThread);
			CHECK(receivedCount + droppedCount == ThreadCount * MessagesPerThread);
			CHECK(cursor == ring.GetNextSeq());
		}

		TEST_CASE("Log: MinimumLevel drops entries before the ring")
		{
			const LogLevelRestorer restorer;
			const LogRing& ring = Log::GetRing();
			Log::Init(LogSpecification{ .MinimumLevel = LogLevel::Warning, .StderrLevel = std::nullopt });
			CHECK_FALSE(Log::GetAppLogger().should_log(spdlog::level::info));
			const uint64_t firstSeq = ring.GetNextSeq();
			OX_INFO("Dropped before any sink");
			OX_CORE_TRACE("Dropped as well");
			CHECK(ring.GetNextSeq() == firstSeq);
			OX_WARN("Kept by the ring, not printed");
			CHECK(ring.GetNextSeq() == firstSeq + 1);

			// StderrLevel only filters stderr and the file: the ring keeps every entry the loggers pass
			Log::Init(LogSpecification{ .MinimumLevel = LogLevel::Trace, .StderrLevel = std::nullopt });
			OX_CORE_TRACE("A trace entry for the ring only");
			const LogReadResult page = ring.Read(firstSeq + 1, LogLevel::Trace, std::nullopt, 10);
			REQUIRE(page.Entries.size() == 1);
			CHECK(page.Entries[0].Level == LogLevel::Trace);
			CHECK(page.Entries[0].Message == "A trace entry for the ring only");
		}

		TEST_CASE("Log: Shutdown keeps the loggers usable")
		{
			const LogRing& ring = Log::GetRing();
			Log::Shutdown();
			const uint64_t firstSeq = ring.GetNextSeq();
			OX_INFO("Logged after Shutdown");
			CHECK(ring.GetNextSeq() == firstSeq + 1);
			// An empty path closes the log file, which needs no platform hook
			CHECK(Log::SetFile("").IsOk());
			Log::Flush();
		}

		TEST_CASE("Log: the log types are reflected for log.read")
		{
			using Shapes = std::vector<std::pair<std::string, FieldKind>>;
			CHECK(GetTypeInfo<LogContext>().GetName() == "LogContext");
			CHECK(GetFieldShapes(GetTypeInfo<LogContext>())
				== Shapes{ { "File", FieldKind::String }, { "Line", FieldKind::UInt },
					{ "Entity", FieldKind::EntityRef }, { "Callback", FieldKind::String } });
			CHECK(GetFieldShapes(GetTypeInfo<LogEntry>())
				== Shapes{ { "Seq", FieldKind::UInt }, { "TimeMs", FieldKind::UInt }, { "Frame", FieldKind::UInt },
					{ "Level", FieldKind::Enum }, { "Logger", FieldKind::Enum }, { "Message", FieldKind::String },
					{ "Context", FieldKind::Struct } });
			CHECK(GetFieldShapes(GetTypeInfo<LogReadResult>())
				== Shapes{ { "Entries", FieldKind::StructList }, { "NextCursor", FieldKind::UInt },
					{ "Dropped", FieldKind::UInt } });

			// An entry writes its enums by name and its entity as 16 hex digits, and reads back unchanged
			const LogReadResult page = { .Entries = { LogEntry{ .Seq = 41,
											 .TimeMs = 1500,
											 .Frame = 7,
											 .Level = LogLevel::Warning,
											 .Logger = LoggerKind::Script,
											 .Message = "Health is low",
											 .Context = { .File = "Assets/Scripts/Player.lua",
												 .Line = 12,
												 .Entity = UUID(0x5a1d7c3e9b2f4d60),
												 .Callback = "OnUpdate" } } },
				.NextCursor = 42,
				.Dropped = 3 };
			const JSON json = ToJSON(GetTypeInfo<LogReadResult>(), &page);
			REQUIRE(json["Entries"].size() == 1);
			const JSON& entry = json["Entries"][0];
			CHECK(entry["Level"] == "Warning");
			CHECK(entry["Logger"] == "Script");
			CHECK(entry["Context"]["Entity"] == "5a1d7c3e9b2f4d60");
			CHECK(json["NextCursor"] == 42);

			LogReadResult copy;
			REQUIRE(FromJSON(GetTypeInfo<LogReadResult>(), json, &copy).IsOk());
			REQUIRE(copy.Entries.size() == 1);
			CHECK(copy.Entries[0].Seq == 41);
			CHECK(copy.Entries[0].Level == LogLevel::Warning);
			CHECK(copy.Entries[0].Logger == LoggerKind::Script);
			CHECK(copy.Entries[0].Message == "Health is low");
			CHECK(copy.Entries[0].Context.Entity == UUID(0x5a1d7c3e9b2f4d60));
			CHECK(copy.Entries[0].Context.Callback == "OnUpdate");
			CHECK(copy.Dropped == 3);
		}

		TEST_CASE("Log: the level and logger names are the JSON names")
		{
			CHECK(std::vector<std::string_view>(GetEnumNames<LogLevel>().begin(), GetEnumNames<LogLevel>().end())
				== std::vector<std::string_view>{ "Trace", "Info", "Warning", "Error", "Critical" });
			CHECK(std::vector<std::string_view>(GetEnumNames<LoggerKind>().begin(), GetEnumNames<LoggerKind>().end())
				== std::vector<std::string_view>{ "Onyx", "App", "Script" });
			CHECK(Log::GetCoreLogger().name() == "Onyx");
			CHECK(Log::GetAppLogger().name() == "App");
			CHECK(Log::GetScriptLogger().name() == "Script");
		}
	}

}
