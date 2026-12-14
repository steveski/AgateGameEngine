#include "oxpch.h"

#include "Onyx/Platform/Internal/NativePaths.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
// After <windows.h>, whose types they use
#include <knownfolders.h>
#include <shlobj.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// SHGetKnownFolderPath (shell32), CoTaskMemFree (ole32) and the FOLDERID GUIDs (uuid), which CMake's default MSVC
// libraries also name
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

// The executable and the configuration directory on Windows (Design/Core.md §6)
namespace Onyx {

	namespace {

		// GetModuleFileNameW's buffer stops growing here: a path holds at most 32,767 UTF-16 code units
		constexpr size_t MaxPathCharacters = 32768;

		// The path of the file that path names, with every symbolic link and junction resolved
		// (GetFinalPathNameByHandleW), or nullopt when the file system cannot say
		std::optional<std::wstring> GetFinalPath(const std::wstring& path)
		{
			const Result<std::wstring> extendedPath = Utils::ToExtendedPath(Utils::ToUTF8Path(path));
			if (!extendedPath.IsOk())
				return std::nullopt;
			// FILE_FLAG_BACKUP_SEMANTICS opens any entry for its attributes, which is all that this needs
			const HANDLE file = ::CreateFileW(extendedPath.GetValue().c_str(), FILE_READ_ATTRIBUTES,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return std::nullopt;
			// The length without the terminator on success, else the buffer size that the path needs with it
			std::wstring finalPath(MAX_PATH, L'\0');
			std::optional<std::wstring> result;
			for (;;)
			{
				const DWORD length = ::GetFinalPathNameByHandleW(file, finalPath.data(),
					static_cast<DWORD>(finalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
				if (length == 0)
					break;
				if (length < finalPath.size())
				{
					finalPath.resize(length);
					result = std::move(finalPath);
					break;
				}
				finalPath.resize(length);
			}
			::CloseHandle(file);
			return result;
		}

	}

	Result<std::string> Paths::GetExecutablePath()
	{
		// GetModuleFileNameW cuts the path to the buffer, returns the buffer's size and sets ERROR_INSUFFICIENT_BUFFER
		// when it does, so the buffer grows until the path fits
		std::wstring modulePath(MAX_PATH, L'\0');
		for (;;)
		{
			const DWORD length =
				::GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
			if (length == 0)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format(
						"Cannot read the executable's path: {}", Utils::GetWindowsErrorMessage(::GetLastError())) };
			}
			if (length < modulePath.size())
			{
				modulePath.resize(length);
				break;
			}
			if (modulePath.size() >= MaxPathCharacters)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = "Cannot read the executable's path: it exceeds 32,767 characters" };
			}
			modulePath.resize(modulePath.size() * 2);
		}
		// The module path keeps the symbolic links it was started through; the final path resolves them
		const std::optional<std::wstring> finalPath = GetFinalPath(modulePath);
		return Utils::ToUTF8Path(finalPath.has_value() ? *finalPath : modulePath);
	}

	Result<std::string> NativePaths::GetOSConfigDirectory()
	{
		// The caller frees the returned path with CoTaskMemFree whether the call succeeded or not
		PWSTR path = nullptr;
		const HRESULT result = ::SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &path);
		std::string directory;
		if (SUCCEEDED(result) && path != nullptr)
			directory = Utils::ToUTF8Path(path);
		::CoTaskMemFree(path);
		if (directory.empty())
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("This user has no roaming application data folder (SHGetKnownFolderPath: "
									   "HRESULT 0x{:08X})",
					static_cast<uint32_t>(result)),
				.Hint = fmt::format("Set {} to an absolute directory", Paths::SettingsDirectoryVariable) };
		}
		return directory;
	}

}
