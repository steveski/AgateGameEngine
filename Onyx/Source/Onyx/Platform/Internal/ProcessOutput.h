#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The output buffers of Platform's Process (Design/Core.md §3.3, C12), shared by Platform/Posix/ProcessPosix.cpp and
// Platform/Windows/ProcessWindows.cpp, so that both buffer, split lines and truncate alike and the Linux tests cover
// the rules for every OS.
namespace Onyx::Utils {

	// The bytes that one standard stream of a child process wrote and its owner has not taken yet. At most maxBytes are
	// buffered at a time (ProcessSpecification::MaxOutputBytes): bytes that arrive while the buffer is full are
	// discarded and mark the stream truncated, so a child that floods its pipe neither exhausts memory nor blocks,
	// because the owner keeps draining the pipe. Taking bytes makes room again, so a long-running NDJSON child is never
	// truncated while its client keeps up. One owning thread.
	class ProcessOutput
	{
	public:
		explicit ProcessOutput(uint64_t maxBytes);

		// Appends bytes up to the limit and discards the rest
		void Append(std::string_view bytes);
		// The next complete line without its "\n" or "\r\n", nullopt when no complete line is buffered
		std::optional<std::string> TakeLine();
		// Every buffered byte, a partial last line included
		std::string TakeAll();

		// True once bytes were discarded
		bool IsTruncated() const { return m_IsTruncated; }
	private:
		// Drops the bytes that TakeLine returned when they make up enough of the buffer, so taking line after line
		// stays linear in the bytes buffered
		void Compact();
	private:
		std::string m_Buffer;
		size_t m_Start = 0;       // The bytes before m_Start were returned by TakeLine
		size_t m_SearchStart = 0; // No '\n' lies in [m_Start, m_SearchStart), so a long partial line is scanned once
		uint64_t m_MaxBytes = 0;
		bool m_IsTruncated = false;
	};

}
