#include "oxpch.h"

#include "Onyx/Platform/Internal/ProcessOutput.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx::Utils {

	namespace {

		// Taken bytes are dropped from the front of the buffer once they are at least this many and at least half of
		// it, so each byte is moved O(1) times on average
		constexpr size_t CompactionThreshold = size_t{ 64 } * 1024;

	}

	ProcessOutput::ProcessOutput(uint64_t maxBytes)
		: m_MaxBytes(maxBytes)
	{}

	void ProcessOutput::Append(std::string_view bytes)
	{
		const uint64_t buffered = m_Buffer.size() - m_Start;
		const uint64_t room = m_MaxBytes > buffered ? m_MaxBytes - buffered : 0;
		const size_t kept = static_cast<size_t>(std::min<uint64_t>(room, bytes.size()));
		if (kept < bytes.size())
			m_IsTruncated = true;
		m_Buffer.append(bytes.substr(0, kept));
	}

	std::optional<std::string> ProcessOutput::TakeLine()
	{
		const size_t newline = m_Buffer.find('\n', m_SearchStart);
		if (newline == std::string::npos)
		{
			m_SearchStart = m_Buffer.size();
			return std::nullopt;
		}
		size_t end = newline;
		if (end > m_Start && m_Buffer[end - 1] == '\r')
			--end;
		std::string line = m_Buffer.substr(m_Start, end - m_Start);
		m_Start = newline + 1;
		m_SearchStart = m_Start;
		Compact();
		return line;
	}

	std::string ProcessOutput::TakeAll()
	{
		std::string bytes = m_Start == 0 ? std::move(m_Buffer) : m_Buffer.substr(m_Start);
		m_Buffer.clear();
		m_Start = 0;
		m_SearchStart = 0;
		return bytes;
	}

	void ProcessOutput::Compact()
	{
		if (m_Start == m_Buffer.size())
		{
			m_Buffer.clear();
			m_Start = 0;
			m_SearchStart = 0;
			return;
		}
		if (m_Start < CompactionThreshold || m_Start * 2 < m_Buffer.size())
			return;
		m_Buffer.erase(0, m_Start);
		m_SearchStart -= m_Start;
		m_Start = 0;
	}

}
