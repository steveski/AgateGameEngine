#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// UTF-8 and UTF-16 for the wide-character Win32 APIs (Design/Core.md §6): Onyx strings are UTF-8, Windows' are UTF-16,
// and Platform calls only the explicit ...W functions (Arch D62), converting here and nowhere else. Windows only
// (Platform/Windows/, Arch D88); it includes no Windows header. Every function is thread-safe.
namespace Onyx::Utils {

	// The UTF-16 form of text, or nullopt when text is not well-formed UTF-8 (MultiByteToWideChar with
	// MB_ERR_INVALID_CHARS), so a name or path is never changed silently. An embedded U+0000 is kept.
	std::optional<std::wstring> ToUTF16(std::string_view text);
	// The UTF-8 form of text that a Win32 API returned; an unpaired surrogate, which NTFS names and the environment may
	// hold, becomes U+FFFD
	std::string ToUTF8(std::wstring_view text);

	// The form of a UTF-8 path that every Win32 file call takes (Design/Core.md §6): the "\\?\" extended-length form
	// of Utils::MakeExtendedLengthPath (Platform/Internal/ExtendedLengthPath.h), so paths beyond MAX_PATH work without
	// the machine-wide LongPathsEnabled value: "C:/x/../y" becomes "\\?\C:\y" and "//server/share/x"
	// "\\?\UNC\server\share\x". A drive or share path is normalized as text, its segments taken literally (a trailing
	// '.' or space stays, where Win32 would drop it); a path without a root (relative, "\x", "C:x") is first made
	// absolute against the working directory by GetFullPathNameW, which no thread may change meanwhile. A path that
	// already has the "\\?\" form, or names the device namespace ("\\.\pipe\x"), only gets '\' separators.
	// InvalidArgument when path is empty or not well-formed UTF-8 or holds U+0000; IOError (with the OS message) when
	// GetFullPathNameW fails.
	Result<std::wstring> ToExtendedPath(std::string_view path);
	// The Onyx form of a path that a Win32 API returned: UTF-8 (ToUTF8), '/' separators and no extended-length prefix
	// ("\\?\C:\x" becomes "C:/x", "\\?\UNC\server\share" becomes "//server/share")
	std::string ToUTF8Path(std::wstring_view path);

	// The system's message for the Win32 error code errorCode (a GetLastError() value) in UTF-8, without its trailing
	// period and line break, followed by " (Windows error <code>)"; only the latter when the system has no message
	std::string GetWindowsErrorMessage(uint32_t errorCode);

}
