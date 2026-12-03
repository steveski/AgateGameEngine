#include "oxpch.h"

#include "Onyx/Core/Internal/LogStamp.h"
#include "Onyx/Core/Internal/UTF8.h"
#include "Onyx/Core/Log.h"

#include <spdlog/details/log_msg.h>
#include <spdlog/formatter.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		// U+FFFD REPLACEMENT CHARACTER, which stands in for each byte of a message that starts no well-formed sequence
		constexpr std::string_view ReplacementCharacter = "\xEF\xBF\xBD";

		LogLevel ToLogLevel(spdlog::level::level_enum level)
		{
			switch (level)
			{
				case spdlog::level::trace:
				case spdlog::level::debug:
					return LogLevel::Trace;
				case spdlog::level::info:
					return LogLevel::Info;
				case spdlog::level::warn:
					return LogLevel::Warning;
				case spdlog::level::err:
					return LogLevel::Error;
				case spdlog::level::critical:
				case spdlog::level::off:
				case spdlog::level::n_levels:
					break;
			}
			return LogLevel::Critical;
		}

		// The ring serves Log's three loggers, named like the enumerators; any other logger counts as engine output
		LoggerKind ToLoggerKind(std::string_view loggerName)
		{
			if (loggerName == "App")
				return LoggerKind::App;
			if (loggerName == "Script")
				return LoggerKind::Script;
			return LoggerKind::Onyx;
		}

		// The ring's copy of a message, always well-formed UTF-8 because LogEntry.Message is a reflected string that
		// log.read writes as JSON (Core.md §2.5, §4): every well-formed sequence is copied, and every byte that starts
		// none (an OS path or a Lua print of binary data) becomes U+FFFD. The copy stops before the sequence that would
		// take it past MaxMessageBytes, so it is cut at a UTF-8 boundary.
		std::string CopyMessage(std::string_view text)
		{
			std::string copy;
			copy.reserve(std::min<size_t>(text.size(), LogRing::MaxMessageBytes));
			size_t offset = 0;
			while (offset < text.size())
			{
				size_t length = 1;
				std::string_view sequence = text.substr(offset, 1);
				if (static_cast<unsigned char>(text[offset]) >= 0x80u)
				{
					const std::optional<Utils::UTF8CodePoint> codePoint = Utils::DecodeUTF8(text, offset);
					if (codePoint.has_value())
					{
						length = codePoint->Length;
						sequence = text.substr(offset, length);
					}
					else
						sequence = ReplacementCharacter;
				}
				if (copy.size() + sequence.size() > LogRing::MaxMessageBytes)
					break;
				copy += sequence;
				offset += length;
			}
			return copy;
		}

	}

	LogRing::LogRing() = default;

	LogReadResult LogRing::Read(
		uint64_t since, LogLevel minimumLevel, std::optional<LoggerKind> logger, uint32_t limit) const
	{
		const size_t pageLimit = std::clamp<uint32_t>(limit, 1, MaxReadLimit);
		LogReadResult result;

		const std::scoped_lock lock(m_Mutex);
		// since 0 means 1, and a cursor beyond the head (a client of a restarted editor) is clamped to it
		uint64_t seq = std::clamp<uint64_t>(since, 1, m_NextSeq);
		const uint64_t oldestRetainedSeq = m_NextSeq > Capacity ? m_NextSeq - Capacity : 1;
		if (seq < oldestRetainedSeq)
		{
			result.Dropped = oldestRetainedSeq - seq;
			seq = oldestRetainedSeq;
		}

		for (; seq < m_NextSeq; ++seq)
		{
			const LogEntry& entry = m_Entries[(seq - 1) % Capacity];
			if (entry.Level < minimumLevel || (logger.has_value() && entry.Logger != logger.value()))
				continue;
			result.Entries.push_back(entry);
			if (result.Entries.size() == pageLimit)
			{
				result.NextCursor = seq + 1;
				return result;
			}
		}
		result.NextCursor = m_NextSeq;
		return result;
	}

	uint64_t LogRing::GetNextSeq() const
	{
		const std::scoped_lock lock(m_Mutex);
		return m_NextSeq;
	}

	uint64_t LogRing::GetErrorCount() const
	{
		const std::scoped_lock lock(m_Mutex);
		return m_ErrorCount;
	}

	void LogRing::log(const spdlog::details::log_msg& message)
	{
		// The payload is valid only during this call (Auto §8 #7), so the entry copies it; the copies happen before
		// the lock to keep the critical section short
		LogEntry entry;
		entry.Frame = Detail::GetLogFrame();
		entry.Level = ToLogLevel(message.level);
		entry.Logger = ToLoggerKind(std::string_view(message.logger_name.data(), message.logger_name.size()));
		entry.Message = CopyMessage(std::string_view(message.payload.data(), message.payload.size()));
		if (const LogContext* context = Detail::GetThreadLogContext())
			entry.Context = *context;

		const std::scoped_lock lock(m_Mutex);
		// Stamped under the lock, so TimeMs never decreases in Seq order
		entry.TimeMs = Detail::GetLogTimeMs();
		entry.Seq = m_NextSeq++;
		if (entry.Level >= LogLevel::Error)
			++m_ErrorCount;
		// Seq s lives at index (s - 1) % Capacity: the storage grows to Capacity, then the oldest entry is replaced
		const size_t index = (entry.Seq - 1) % Capacity;
		if (index == m_Entries.size())
			m_Entries.push_back(std::move(entry));
		else
			m_Entries[index] = std::move(entry);
	}

	void LogRing::flush()
	{}

	void LogRing::set_pattern(const std::string&)
	{}

	void LogRing::set_formatter(std::unique_ptr<spdlog::formatter>)
	{}

}
