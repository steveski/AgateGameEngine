#include "oxpch.h"

#include "Onyx/Core/Log.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace Onyx {

	bool LogRateLimiter::ShouldLog(const LogContext& context, std::string_view message)
	{
		std::tuple<uint64_t, std::string, std::string> key(context.Entity.GetValue(), context.Callback, message);
		const auto counter = m_Counters.find(key);
		if (counter != m_Counters.end())
		{
			++counter->second.Repeats;
			return false;
		}
		if (m_Counters.size() >= MaxKeys)
		{
			++m_OverflowCount;
			return false;
		}
		m_Counters.emplace(std::move(key), Counter{ .Context = context, .Repeats = 0 });
		return true;
	}

	void LogRateLimiter::FlushSummaries(LoggerKind logger)
	{
		for (auto& [key, counter] : m_Counters)
		{
			if (counter.Repeats == 0)
				continue;
			// The text of the Log.h contract, also for one repeat, so readers match one form
			Log::WriteWithContext(logger, LogLevel::Info, counter.Context,
				fmt::format("{} (repeated {} more times)", std::get<2>(key), counter.Repeats));
			counter.Repeats = 0;
		}
		if (m_OverflowCount > 0)
		{
			Log::WriteWithContext(logger, LogLevel::Info, LogContext{},
				fmt::format("{} more log {} suppressed: the rate limit tracks at most {} distinct messages",
					m_OverflowCount, m_OverflowCount == 1 ? "line was" : "lines were", MaxKeys));
			m_OverflowCount = 0;
		}
	}

}
