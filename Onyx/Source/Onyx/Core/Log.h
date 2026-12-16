#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/UUID.h"

#include <spdlog/details/log_msg.h>
#include <spdlog/formatter.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/sink.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// The only public spdlog and fmt include (Arch §4). Logging is synchronous spdlog (Arch §7): format strings are checked
// at compile time and data goes in as "{}".
namespace Onyx {

	// Core/Result.h includes this header through Core/Assert.h, so Log::SetFile names Result through this declaration;
	// its callers include Core/Result.h
	template<typename T>
	class Result;

	// Severity of a log entry. JSON uses these names; command lines take them in lowercase, plus "off" (Arch §12.2).
	enum class LogLevel : uint8_t
	{
		Trace = 0,
		Info,
		Warning,
		Error,
		Critical
	};

	// The three loggers; the enumerator names are the logger names
	enum class LoggerKind : uint8_t
	{
		Onyx = 0, // Engine code: OX_CORE_*
		App,      // Applications (editor, player, tools): OX_*
		Script    // Lua: Log.* and print
	};

	// Where an entry came from, attached by Log::WriteWithContext (Lua logging); every field may be empty
	struct LogContext
	{
		std::string File = {};     // Project path of the script ("Assets/Scripts/Player.lua"); empty = none
		uint32_t Line = 0;         // 1-based line in File; 0 = unknown
		UUID Entity = {};          // Entity whose callback logged; null = none
		std::string Callback = {}; // Running callback ("OnUpdate"); empty = none
	};

	// One entry of the log ring, reflected for log.read (Automation.md)
	struct LogEntry
	{
		uint64_t Seq = 0;    // 1, 2, 3, ... per process, gap-free in logging order
		uint64_t TimeMs = 0; // Steady-clock milliseconds since logging started (Log::Init); diagnostics only (Arch §14)
		uint64_t Frame = 0;  // The Log::SetFrame value when the entry was logged (Arch D51)
		LogLevel Level = LogLevel::Info;
		LoggerKind Logger = LoggerKind::Onyx;
		std::string Message = {}; // The message, cut to at most LogRing::MaxMessageBytes at a UTF-8 boundary
		LogContext Context = {};  // WriteWithContext's context; empty for plain logger calls
	};

	// One page of LogRing::Read, reflected as the log.read result
	struct LogReadResult
	{
		std::vector<LogEntry> Entries = {}; // In Seq order
		uint64_t NextCursor = 1;            // The since value that continues after this page
		uint64_t Dropped = 0;               // Entries evicted before they could be read from since
	};

	// Parameters of Log::Init
	struct LogSpecification
	{
		// The loggers drop entries below it before any sink, so the ring and the error count never see them
		LogLevel MinimumLevel = LogLevel::Trace;
		// Threshold of stderr and the log file (--log-level); nullopt = off. The ring keeps every entry.
		std::optional<LogLevel> StderrLevel = LogLevel::Info;
	};

	// spdlog sink that keeps the last Capacity entries in memory for log.read, the editor console, State.LogCursor and
	// Tests/Support's LogCapture. log() copies the message, because spdlog's payload is valid only during the call
	// (Auto §8 #7), and stamps the entry with its Seq, TimeMs, the Log::SetFrame frame and the logging thread's
	// WriteWithContext context. Thread-safe (one mutex); log() runs on the logging thread.
	class LogRing final : public spdlog::sinks::sink
	{
	public:
		static constexpr uint32_t Capacity = 10000;       // Retained entries; the oldest are evicted
		static constexpr uint32_t MaxMessageBytes = 4096; // Longer messages are cut at a UTF-8 boundary
		static constexpr uint32_t MaxReadLimit = 500;     // Upper bound of Read's limit

		LogRing();
		~LogRing() override = default;

		// The entries with Seq >= since, Level >= minimumLevel and the given logger (nullopt = every logger), at most
		// limit (clamped to 1-MaxReadLimit), in Seq order. since 0 means 1, and a since beyond GetNextSeq() is clamped
		// to it (a client of a restarted editor). NextCursor is the last returned Seq + 1 when the limit stopped the
		// scan, else GetNextSeq(), so filtered entries are passed and resuming never repeats or skips an entry. Dropped
		// is the oldest retained Seq - since when since points at evicted entries (of any level or logger), else 0.
		LogReadResult Read(
			uint64_t since, LogLevel minimumLevel, std::optional<LoggerKind> logger, uint32_t limit) const;
		// The cursor that skips everything logged so far (State.LogCursor, Arch §12.1)
		uint64_t GetNextSeq() const;
		// Error and Critical entries since the ring was created, evicted ones included
		uint64_t GetErrorCount() const;

		// spdlog::sinks::sink. The ring stores the raw message, so it ignores patterns and formatters.
		void log(const spdlog::details::log_msg& message) override;
		void flush() override;
		void set_pattern(const std::string& pattern) override;
		void set_formatter(std::unique_ptr<spdlog::formatter> sinkFormatter) override;
	private:
		mutable std::mutex m_Mutex;
		std::vector<LogEntry> m_Entries; // Ring storage: Seq s lives at index (s - 1) % Capacity
		uint64_t m_NextSeq = 1;
		uint64_t m_ErrorCount = 0;
	};

	// The process-wide loggers Onyx (OX_CORE_*), App (OX_*) and Script (Lua). They share colored stderr (stdout is
	// reserved for protocols, Arch §12.2), one LogRing and a swappable log-file sink (C3). Usable before Init (stderr
	// and ring at Info) and after Shutdown (the loggers live until exit). Thread-safe: spdlog is synchronous, so every
	// sink runs on the logging thread (Arch §7).
	class Log
	{
	public:
		// SetFile renames a log file of this size or more to "<path>.old" when it opens it (Core.md §2.2)
		static constexpr uint64_t FileRolloverBytes = 16ull * 1024 * 1024;

		// Sets the levels and the steady-clock origin of TimeMs. Main thread, once, before other threads log.
		static void Init(const LogSpecification& specification);
		// Flushes every sink and closes the log file; the loggers stay usable (stderr and ring)
		static void Shutdown();
		// Appends every later entry to path (UTF-8, the PID in each line, flushed after every entry), opened through
		// Detail::OpenFileForAppend(path, FileRolloverBytes); "" closes the file. The owner chooses the path (Arch §7,
		// D38). An error of the hook (Core/PlatformHooks.h) is returned and keeps the previous file. In every build but
		// Dist, while ONYX_TEST_WRITE_ROOTS names a directory, a path that Platform's test write guard does not find
		// inside it ends the process in the hook instead. Thread-safe.
		static Result<void> SetFile(std::string_view path);
		// The frame stamped on later entries (Arch D51: SceneRuntime sets F at step 1 and F + 1 after step 8; 0 outside
		// play). Thread-safe.
		static void SetFrame(uint64_t frame);
		// Logs text through logger at level with context attached to the ring entry (the context rides a thread-local
		// while the sinks run, C3). Thread-safe.
		static void WriteWithContext(
			LoggerKind logger, LogLevel level, const LogContext& context, std::string_view text);
		static spdlog::logger& GetCoreLogger();   // "Onyx", behind OX_CORE_*
		static spdlog::logger& GetAppLogger();    // "App", behind OX_*
		static spdlog::logger& GetScriptLogger(); // "Script", behind Lua's Log.* and print
		static LogRing& GetRing();                // The shared ring sink
		// Flushes every sink of every logger
		static void Flush();
	};

	// Rate limit for repeated script log lines (C3): by count, never by time, so the editor and the player log the same
	// lines and error counts. Main thread (one per owner, no locking).
	class LogRateLimiter
	{
	public:
		// Distinct keys tracked
		static constexpr uint32_t MaxKeys = 1024;
		// The owner calls FlushSummaries every SummaryIntervalFrames frames and at teardown
		static constexpr uint32_t SummaryIntervalFrames = 600;

		// True for the first occurrence of the key (context.Entity, context.Callback, message); later occurrences
		// return false and are counted for FlushSummaries. Once MaxKeys keys are tracked, a new key returns false and
		// is counted as overflow.
		bool ShouldLog(const LogContext& context, std::string_view message);
		// For every key counted since the previous call, in key order, logs "<message> (repeated N more times)" at Info
		// through logger with the context of the key's first occurrence, then one Info line with the overflow count if
		// it is non-zero, and resets the counts. Keys stay tracked, so later repeats stay suppressed.
		void FlushSummaries(LoggerKind logger);
	private:
		struct Counter
		{
			LogContext Context = {}; // Of the key's first occurrence
			uint64_t Repeats = 0;    // Suppressed occurrences since the previous FlushSummaries
		};

		std::map<std::tuple<uint64_t, std::string, std::string>, Counter> m_Counters; // (Entity, Callback, Message)
		uint64_t m_OverflowCount = 0; // Suppressed entries of keys beyond MaxKeys since the previous FlushSummaries
	};

	template<>
	std::span<const std::string_view> GetEnumNames<LogLevel>();
	template<>
	std::span<const std::string_view> GetEnumNames<LoggerKind>();
	template<>
	void DescribeType(TypeBuilder<LogContext>& type);
	template<>
	void DescribeType(TypeBuilder<LogEntry>& type);
	template<>
	void DescribeType(TypeBuilder<LogReadResult>& type);

}

// Engine logging through the Onyx logger: OX_CORE_ERROR("Cannot open {}: {}", path, reason)
#define OX_CORE_TRACE(...) ::Onyx::Log::GetCoreLogger().trace(__VA_ARGS__)
#define OX_CORE_INFO(...) ::Onyx::Log::GetCoreLogger().info(__VA_ARGS__)
#define OX_CORE_WARN(...) ::Onyx::Log::GetCoreLogger().warn(__VA_ARGS__)
#define OX_CORE_ERROR(...) ::Onyx::Log::GetCoreLogger().error(__VA_ARGS__)
#define OX_CORE_CRITICAL(...) ::Onyx::Log::GetCoreLogger().critical(__VA_ARGS__)

// Application logging (editor, player, tools) through the App logger
#define OX_TRACE(...) ::Onyx::Log::GetAppLogger().trace(__VA_ARGS__)
#define OX_INFO(...) ::Onyx::Log::GetAppLogger().info(__VA_ARGS__)
#define OX_WARN(...) ::Onyx::Log::GetAppLogger().warn(__VA_ARGS__)
#define OX_ERROR(...) ::Onyx::Log::GetAppLogger().error(__VA_ARGS__)
#define OX_CRITICAL(...) ::Onyx::Log::GetAppLogger().critical(__VA_ARGS__)
