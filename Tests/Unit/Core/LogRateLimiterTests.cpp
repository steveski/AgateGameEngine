#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/UUID.h"
#include "Support/LogCapture.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view RepeatedError = "Attempt to index a nil value";

		// What a script runtime does with an error line: logs it through the Script logger unless the limiter
		// suppresses it; returns whether it was logged
		bool LogScriptError(LogRateLimiter& limiter, const LogContext& context, std::string_view message)
		{
			if (!limiter.ShouldLog(context, message))
				return false;
			Log::WriteWithContext(LoggerKind::Script, LogLevel::Error, context, message);
			return true;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("LogRateLimiter: 1,000 identical errors log once plus one summary")
		{
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Error, RepeatedError, 1);
			capture.Expect(LogLevel::Info, "Attempt to index a nil value (repeated 999 more times)", 1);

			LogRateLimiter limiter;
			const LogContext context = { .File = "Assets/Scripts/Enemy.lua",
				.Line = 12,
				.Entity = UUID(0x00000000deadbeef),
				.Callback = "OnUpdate" };
			uint32_t loggedCount = 0;
			for (uint32_t index = 0; index < 1000; ++index)
			{
				if (LogScriptError(limiter, context, RepeatedError))
					++loggedCount;
			}
			CHECK(loggedCount == 1);
			limiter.FlushSummaries(LoggerKind::Script);
			// Counts restart after a summary, so a second flush has nothing to report
			limiter.FlushSummaries(LoggerKind::Script);

			const std::vector<LogEntry> entries = capture.GetEntries();
			REQUIRE(entries.size() == 2);
			const LogEntry& summary = entries[1];
			CHECK(summary.Level == LogLevel::Info);
			CHECK(summary.Logger == LoggerKind::Script);
			// The summary carries the context of the key's first occurrence
			CHECK(summary.Context.File == context.File);
			CHECK(summary.Context.Line == context.Line);
			CHECK(summary.Context.Entity == context.Entity);
			CHECK(summary.Context.Callback == context.Callback);

			// The key stays tracked, so later repeats stay suppressed
			CHECK_FALSE(limiter.ShouldLog(context, RepeatedError));
		}

		TEST_CASE("LogRateLimiter: entity, callback and message form the key")
		{
			LogRateLimiter limiter;
			const LogContext context = {
				.File = "Assets/Scripts/Door.lua", .Line = 3, .Entity = UUID(0x0000000000000101), .Callback = "OnUpdate"
			};
			CHECK(limiter.ShouldLog(context, "Locked"));
			CHECK_FALSE(limiter.ShouldLog(context, "Locked"));

			LogContext otherEntity = context;
			otherEntity.Entity = UUID(0x0000000000000102);
			CHECK(limiter.ShouldLog(otherEntity, "Locked"));
			LogContext otherCallback = context;
			otherCallback.Callback = "OnLateUpdate";
			CHECK(limiter.ShouldLog(otherCallback, "Locked"));
			CHECK(limiter.ShouldLog(context, "Opened"));

			// The file and line are not part of the key
			LogContext otherLine = context;
			otherLine.File = "Assets/Scripts/Other.lua";
			otherLine.Line = 99;
			CHECK_FALSE(limiter.ShouldLog(otherLine, "Locked"));
		}

		TEST_CASE("LogRateLimiter: keys beyond MaxKeys are suppressed and counted")
		{
			LogRateLimiter limiter;
			const LogContext context = { .Callback = "OnUpdate" };
			uint32_t loggedCount = 0;
			for (uint32_t index = 0; index < LogRateLimiter::MaxKeys; ++index)
			{
				if (limiter.ShouldLog(context, fmt::format("Message {}", index)))
					++loggedCount;
			}
			CHECK(loggedCount == LogRateLimiter::MaxKeys);
			CHECK_FALSE(limiter.ShouldLog(context, "One key too many"));
			CHECK_FALSE(limiter.ShouldLog(context, "Two keys too many"));
			CHECK_FALSE(limiter.ShouldLog(context, "Message 0"));

			Testing::LogCapture capture;
			capture.Expect(LogLevel::Info, "Message 0 (repeated 1 more times)");
			capture.Expect(LogLevel::Info,
				"2 more log lines were suppressed: the rate limit tracks at most 1024 distinct messages");
			limiter.FlushSummaries(LoggerKind::App);
			const std::vector<LogEntry> entries = capture.GetEntries();
			REQUIRE(entries.size() == 2);
			CHECK(entries[0].Logger == LoggerKind::App);
			CHECK(entries[0].Context.Callback == "OnUpdate");
			CHECK(entries[1].Context.Callback.empty());
		}
	}

}
