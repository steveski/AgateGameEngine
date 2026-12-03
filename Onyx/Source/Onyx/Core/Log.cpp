#include "oxpch.h"

#include "Onyx/Core/Log.h"

#include "Onyx/Core/Internal/LogStamp.h"
#include "Onyx/Core/PlatformHooks.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"

#include <spdlog/details/log_msg.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/dist_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		using SteadyClock = std::chrono::steady_clock;

		// stderr: time of day, logger, level and message, colored by level on a terminal
		constexpr std::string_view StderrPattern = "%^[%T.%e] [%n] [%l] %v%$";
		// The log file adds the date and the process ID, so the lines of several processes stay apart (Core.md §2.2)
		constexpr std::string_view FilePattern = "[%Y-%m-%d %T.%e] [%P] [%n] [%l] %v";
		// The level of the loggers, stderr and the file before Log::Init (Log.h)
		constexpr spdlog::level::level_enum LevelBeforeInit = spdlog::level::info;

		// The context of the WriteWithContext call running on this thread (C3), read by LogRing::log
		thread_local const LogContext* s_ThreadContext = nullptr;

		// Attaches a context to the entries this thread logs for one scope, also when a sink throws
		class ThreadContextScope
		{
		public:
			explicit ThreadContextScope(const LogContext& context)
				: m_Previous(s_ThreadContext)
			{
				s_ThreadContext = &context;
			}

			~ThreadContextScope() { s_ThreadContext = m_Previous; }

			ThreadContextScope(const ThreadContextScope&) = delete;
			ThreadContextScope& operator=(const ThreadContextScope&) = delete;
		private:
			const LogContext* m_Previous = nullptr;
		};

		// The log file: every entry is formatted with LF line ends on every OS, written and flushed at once, so a
		// crash loses nothing that was logged. Opened by Log::SetFile through the platform hook (Core makes no OS
		// call of its own, D29); the file slot (a dist_sink_mt) serializes the calls.
		class LogFileSink final : public spdlog::sinks::base_sink<std::mutex>
		{
		public:
			explicit LogFileSink(Detail::FileHandle file)
				: spdlog::sinks::base_sink<std::mutex>(std::make_unique<spdlog::pattern_formatter>(
					  std::string(FilePattern), spdlog::pattern_time_type::local, std::string("\n"))),
				  m_File(std::move(file))
			{}
		protected:
			void sink_it_(const spdlog::details::log_msg& message) override
			{
				spdlog::memory_buf_t formatted;
				formatter_->format(message, formatted);
				const size_t written = std::fwrite(formatted.data(), 1, formatted.size(), m_File.get());
				if ((written != formatted.size() || std::fflush(m_File.get()) != 0) && !m_HasReportedFailure)
				{
					// A sink cannot log through the loggers that call it, so the one report goes to stderr directly;
					// stderr and the ring keep every later entry
					std::fputs("[Onyx] The log file cannot be written; later entries reach only stderr and the "
							   "log ring\n",
						stderr);
					m_HasReportedFailure = true;
				}
			}

			void flush_() override { std::fflush(m_File.get()); }
		private:
			Detail::FileHandle m_File;
			bool m_HasReportedFailure = false;
		};

		// The process-wide logging state (C3): the loggers Onyx, App and Script share colored stderr, one LogRing and
		// one swappable file slot
		struct LogState
		{
			LogState();

			std::shared_ptr<spdlog::logger> CreateLogger(std::string name) const;

			std::shared_ptr<LogRing> Ring = std::make_shared<LogRing>();
			std::shared_ptr<spdlog::sinks::stderr_color_sink_mt> Stderr =
				std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
			std::shared_ptr<spdlog::sinks::dist_sink_mt> FileSlot = std::make_shared<spdlog::sinks::dist_sink_mt>();
			std::shared_ptr<spdlog::logger> CoreLogger = CreateLogger("Onyx");
			std::shared_ptr<spdlog::logger> AppLogger = CreateLogger("App");
			std::shared_ptr<spdlog::logger> ScriptLogger = CreateLogger("Script");
			std::atomic<uint64_t> Frame = 0;                                                           // Log::SetFrame
			std::atomic<SteadyClock::rep> OriginTicks = SteadyClock::now().time_since_epoch().count(); // TimeMs 0
			std::mutex FileMutex = {}; // Serializes SetFile and Shutdown, so a failed open never closes a newer file
		};

		LogState::LogState()
		{
			Stderr->set_pattern(std::string(StderrPattern));
			Stderr->set_level(LevelBeforeInit);
			FileSlot->set_level(LevelBeforeInit);
		}

		std::shared_ptr<spdlog::logger> LogState::CreateLogger(std::string name) const
		{
			auto logger =
				std::make_shared<spdlog::logger>(std::move(name), spdlog::sinks_init_list{ Stderr, Ring, FileSlot });
			logger->set_level(LevelBeforeInit);
			return logger;
		}

		LogState& GetState()
		{
			// Constructed on first use, so logging works in static initializers and before Init; never destroyed, so
			// the loggers live until exit and static destructors can still log (Log.h). Placement new into static
			// storage keeps the state out of the destruction order, and its allocations stay reachable until exit.
			alignas(LogState) static std::array<std::byte, sizeof(LogState)> s_Storage;
			static LogState* const State = new (s_Storage.data()) LogState();
			return *State;
		}

		spdlog::level::level_enum ToSpdlogLevel(LogLevel level)
		{
			switch (level)
			{
				case LogLevel::Trace:
					return spdlog::level::trace;
				case LogLevel::Info:
					return spdlog::level::info;
				case LogLevel::Warning:
					return spdlog::level::warn;
				case LogLevel::Error:
					return spdlog::level::err;
				case LogLevel::Critical:
					return spdlog::level::critical;
			}
			OX_CORE_ASSERT(false, "LogLevel {} does not exist", static_cast<uint32_t>(level));
			return spdlog::level::critical;
		}

		spdlog::logger& GetLogger(LoggerKind logger)
		{
			LogState& state = GetState();
			switch (logger)
			{
				case LoggerKind::Onyx:
					return *state.CoreLogger;
				case LoggerKind::App:
					return *state.AppLogger;
				case LoggerKind::Script:
					return *state.ScriptLogger;
			}
			OX_CORE_ASSERT(false, "LoggerKind {} does not exist", static_cast<uint32_t>(logger));
			return *state.CoreLogger;
		}

	}

	void Log::Init(const LogSpecification& specification)
	{
		LogState& state = GetState();
		state.OriginTicks.store(SteadyClock::now().time_since_epoch().count(), std::memory_order_relaxed);

		const spdlog::level::level_enum minimumLevel = ToSpdlogLevel(specification.MinimumLevel);
		state.CoreLogger->set_level(minimumLevel);
		state.AppLogger->set_level(minimumLevel);
		state.ScriptLogger->set_level(minimumLevel);

		// The ring keeps every entry the loggers pass; stderr and the file share the --log-level threshold
		const spdlog::level::level_enum outputLevel = specification.StderrLevel.has_value()
			? ToSpdlogLevel(specification.StderrLevel.value())
			: spdlog::level::off;
		state.Stderr->set_level(outputLevel);
		state.FileSlot->set_level(outputLevel);
	}

	void Log::Shutdown()
	{
		Flush();
		LogState& state = GetState();
		const std::scoped_lock lock(state.FileMutex);
		state.FileSlot->set_sinks({});
	}

	Result<void> Log::SetFile(std::string_view path)
	{
		LogState& state = GetState();
		const std::scoped_lock lock(state.FileMutex);
		if (path.empty())
		{
			state.FileSlot->set_sinks({});
			return {};
		}

		Result<Detail::FileHandle> file = Detail::OpenFileForAppend(path, FileRolloverBytes);
		if (!file.IsOk())
			return file.GetError();
		state.FileSlot->set_sinks({ std::make_shared<LogFileSink>(std::move(file).GetValue()) });
		return {};
	}

	void Log::SetFrame(uint64_t frame)
	{
		GetState().Frame.store(frame, std::memory_order_relaxed);
	}

	void Log::WriteWithContext(LoggerKind logger, LogLevel level, const LogContext& context, std::string_view text)
	{
		const ThreadContextScope contextScope(context);
		GetLogger(logger).log(
			spdlog::source_loc{}, ToSpdlogLevel(level), spdlog::string_view_t(text.data(), text.size()));
	}

	spdlog::logger& Log::GetCoreLogger()
	{
		return *GetState().CoreLogger;
	}

	spdlog::logger& Log::GetAppLogger()
	{
		return *GetState().AppLogger;
	}

	spdlog::logger& Log::GetScriptLogger()
	{
		return *GetState().ScriptLogger;
	}

	LogRing& Log::GetRing()
	{
		return *GetState().Ring;
	}

	void Log::Flush()
	{
		LogState& state = GetState();
		state.Stderr->flush();
		state.Ring->flush();
		state.FileSlot->flush();
	}

	namespace Detail {

		uint64_t GetLogTimeMs()
		{
			const SteadyClock::time_point origin(
				SteadyClock::duration(GetState().OriginTicks.load(std::memory_order_relaxed)));
			const SteadyClock::duration elapsed = SteadyClock::now() - origin;
			if (elapsed.count() < 0)
				return 0;
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
		}

		uint64_t GetLogFrame()
		{
			return GetState().Frame.load(std::memory_order_relaxed);
		}

		const LogContext* GetThreadLogContext()
		{
			return s_ThreadContext;
		}

	}

	template<>
	std::span<const std::string_view> GetEnumNames<LogLevel>()
	{
		static constexpr std::array<std::string_view, 5> Names = { "Trace", "Info", "Warning", "Error", "Critical" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<LoggerKind>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Onyx", "App", "Script" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<LogContext>& type)
	{
		type.Name("LogContext").Documentation("Where a script log entry came from.");
		type.Field("File", &LogContext::File, "Project path of the script that logged; empty for none.");
		type.Field("Line", &LogContext::Line, "1-based line in File; 0 when unknown.");
		type.Field("Entity", &LogContext::Entity, "The entity whose callback logged; null for none.");
		type.Field("Callback", &LogContext::Callback, "The running callback, such as OnUpdate; empty for none.");
	}

	template<>
	void DescribeType(TypeBuilder<LogEntry>& type)
	{
		type.Name("LogEntry").Documentation("One entry of the log ring.");
		type.Field("Seq", &LogEntry::Seq, "Sequence number: 1, 2, 3 and so on per process, gap-free in logging order.");
		type.Field("TimeMs", &LogEntry::TimeMs, "Milliseconds since logging started, for diagnostics only.");
		type.Field("Frame", &LogEntry::Frame, "The running frame when the entry was logged; 0 outside play.");
		type.Field("Level", &LogEntry::Level, "Severity of the entry.");
		type.Field("Logger", &LogEntry::Logger, "Onyx for the engine, App for applications, Script for Lua.");
		type.Field("Message", &LogEntry::Message, "The message, cut to at most 4096 bytes at a UTF-8 boundary.");
		type.Field("Context", &LogEntry::Context, "Where a script entry came from; empty for other entries.");
	}

	template<>
	void DescribeType(TypeBuilder<LogReadResult>& type)
	{
		type.Name("LogReadResult").Documentation("One page of the log ring.");
		type.Field("Entries", &LogReadResult::Entries, "The entries of the page in Seq order.");
		type.Field("NextCursor", &LogReadResult::NextCursor, "The Since value that continues after this page.");
		type.Field("Dropped", &LogReadResult::Dropped, "Entries evicted from the ring before they could be read.");
	}

}
