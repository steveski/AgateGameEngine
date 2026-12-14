#include "oxpch.h"

#include "Onyx/Platform/Windows/UTF16.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/Internal/ExtendedLengthPath.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		// MultiByteToWideChar and WideCharToMultiByte count characters in int
		constexpr size_t MaxConvertedLength = static_cast<size_t>(INT_MAX);

		// The absolute UTF-8 form of a path that names no root (relative, "\x", "C:x"), which GetFullPathNameW resolves
		// against the working directory. GetFullPathNameW returns the result's length without the terminator when the
		// buffer was large enough, else the buffer size that the path needs with the terminator, so the buffer grows
		// until it fits; IOError with the OS message when it fails.
		Result<std::string> ResolveWithWorkingDirectory(std::string_view path, std::wstring widePath)
		{
			std::replace(widePath.begin(), widePath.end(), L'/', L'\\');
			DWORD capacity = MAX_PATH + 1;
			std::wstring absolute;
			for (;;)
			{
				absolute.resize(capacity);
				const DWORD length = ::GetFullPathNameW(widePath.c_str(), capacity, absolute.data(), nullptr);
				if (length == 0)
				{
					return Error{ .Code = ErrorCode::IOError,
						.Message = fmt::format("Cannot make the path {} absolute: {}",
							NativeFileSystem::QuotePath(path), GetWindowsErrorMessage(::GetLastError())) };
				}
				if (length < capacity)
				{
					absolute.resize(length);
					return ToUTF8(absolute);
				}
				capacity = std::max<DWORD>(length, capacity + 1);
			}
		}

	}

	std::optional<std::wstring> ToUTF16(std::string_view text)
	{
		if (text.empty())
			return std::wstring();
		if (text.size() > MaxConvertedLength)
			return std::nullopt;
		const int textLength = static_cast<int>(text.size());
		const int length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), textLength, nullptr, 0);
		if (length <= 0)
			return std::nullopt;
		std::wstring wide(static_cast<size_t>(length), L'\0');
		if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), textLength, wide.data(), length)
			!= length)
			return std::nullopt;
		return wide;
	}

	std::string ToUTF8(std::wstring_view text)
	{
		if (text.empty())
			return {};
		// Win32 strings are at most 32,767 characters, environment blocks a few more
		OX_CORE_ASSERT(text.size() <= MaxConvertedLength, "ToUTF8 of {} UTF-16 code units", text.size());
		const int textLength = static_cast<int>(text.size());
		// Flags 0: an unpaired surrogate becomes U+FFFD, where WC_ERR_INVALID_CHARS would fail the conversion
		const int length = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), textLength, nullptr, 0, nullptr, nullptr);
		if (length <= 0)
			return {};
		std::string narrow(static_cast<size_t>(length), '\0');
		const int written =
			::WideCharToMultiByte(CP_UTF8, 0, text.data(), textLength, narrow.data(), length, nullptr, nullptr);
		narrow.resize(static_cast<size_t>(std::max(written, 0)));
		return narrow;
	}

	Result<std::wstring> ToExtendedPath(std::string_view path)
	{
		if (path.empty())
			return Error{ .Code = ErrorCode::InvalidArgument, .Message = "The path is empty, so it names no file" };
		const std::optional<std::wstring> widePath = ToUTF16(path);
		if (!widePath.has_value() || widePath->find(L'\0') != std::wstring::npos)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("The path {} is not well-formed UTF-8 without U+0000, so no Windows file call "
									   "can use it",
					NativeFileSystem::QuotePath(path)) };
		}

		// A drive or share path is normalized as text (MakeExtendedLengthPath), so its length never meets MAX_PATH;
		// only a path without a root goes through GetFullPathNameW first
		std::optional<std::string> extended = MakeExtendedLengthPath(path);
		if (!extended.has_value())
		{
			Result<std::string> absolute = ResolveWithWorkingDirectory(path, *widePath);
			if (!absolute.IsOk())
				return absolute.GetError();
			extended = MakeExtendedLengthPath(absolute.GetValue());
			if (!extended.has_value())
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("Cannot make the path {} absolute: the working directory gave {}",
						NativeFileSystem::QuotePath(path), NativeFileSystem::QuotePath(absolute.GetValue())) };
			}
		}
		std::optional<std::wstring> wideExtended = ToUTF16(*extended);
		if (!wideExtended.has_value())
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message =
					fmt::format("Cannot convert the path {} to UTF-16", NativeFileSystem::QuotePath(*extended)) };
		}
		return std::move(*wideExtended);
	}

	std::string ToUTF8Path(std::wstring_view path)
	{
		return RemoveExtendedLengthPrefix(ToUTF8(path));
	}

	std::string GetWindowsErrorMessage(uint32_t errorCode)
	{
		wchar_t* buffer = nullptr;
		// FORMAT_MESSAGE_ALLOCATE_BUFFER takes the address of the pointer in the buffer parameter's place
		const DWORD length = ::FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
			errorCode, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
		std::string message;
		if (length > 0 && buffer != nullptr)
		{
			std::wstring_view text(buffer, length);
			while (!text.empty()
				&& (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ' || text.back() == L'.'))
				text.remove_suffix(1);
			message = ToUTF8(text);
		}
		if (buffer != nullptr)
			::LocalFree(buffer);
		if (message.empty())
			return fmt::format("Windows error {}", errorCode);
		return fmt::format("{} (Windows error {})", message, errorCode);
	}

}
