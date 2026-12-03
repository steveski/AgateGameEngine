#include "oxpch.h"

#include "Onyx/Core/Buffer.h"

#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <utility>

namespace Onyx {

	Buffer::Buffer(size_t size)
		: m_Data(size > 0 ? std::make_unique_for_overwrite<std::byte[]>(size) : nullptr), m_Size(size)
	{}

	Buffer Buffer::Copy(std::span<const std::byte> bytes)
	{
		Buffer buffer(bytes.size());
		if (!bytes.empty())
			std::memcpy(buffer.m_Data.get(), bytes.data(), bytes.size());
		return buffer;
	}

	Buffer Buffer::Copy(std::string_view text)
	{
		return Copy(std::as_bytes(std::span<const char>(text.data(), text.size())));
	}

	Buffer::Buffer(Buffer&& other) noexcept
		: m_Data(std::move(other.m_Data)), m_Size(std::exchange(other.m_Size, 0))
	{}

	Buffer& Buffer::operator=(Buffer&& other) noexcept
	{
		if (this != &other)
		{
			m_Data = std::move(other.m_Data);
			m_Size = std::exchange(other.m_Size, 0);
		}
		return *this;
	}

}
