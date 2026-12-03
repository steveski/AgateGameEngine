#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

namespace Onyx {

	// Operator new[] provides the alignment Buffer promises on every supported platform (64-bit only, Arch §1)
	static_assert(__STDCPP_DEFAULT_NEW_ALIGNMENT__ >= 16, "Buffer data must be aligned to 16 bytes");

	// An owning, move-only byte buffer (file contents, cooked data, readbacks). Unlike Hazel's non-owning POD Buffer it
	// owns its bytes, because raw pointers never own (CodeStyle §4). The data is aligned to at least 16 bytes; a
	// moved-from buffer is empty. One owner thread at a time.
	class Buffer
	{
	public:
		// An empty buffer. Not explicit, so a Buffer member of an aggregate takes "= {}" (CodeStyle §4) and
		// "return {};" works.
		Buffer() noexcept = default;
		// size uninitialized bytes; 0 is an empty buffer
		explicit Buffer(size_t size);
		// A copy of bytes
		static Buffer Copy(std::span<const std::byte> bytes);
		// A copy of the bytes of text
		static Buffer Copy(std::string_view text);

		Buffer(Buffer&& other) noexcept;
		Buffer& operator=(Buffer&& other) noexcept;
		Buffer(const Buffer&) = delete;
		Buffer& operator=(const Buffer&) = delete;
		~Buffer() = default;

		std::span<std::byte> GetBytes() { return { m_Data.get(), m_Size }; }
		std::span<const std::byte> GetBytes() const { return { m_Data.get(), m_Size }; }
		size_t GetSize() const { return m_Size; }
		// The bytes as text, unvalidated (UTF-8 for Onyx text files)
		std::string_view GetText() const { return { reinterpret_cast<const char*>(m_Data.get()), m_Size }; }
	private:
		std::unique_ptr<std::byte[]> m_Data;
		size_t m_Size = 0;
	};

}
