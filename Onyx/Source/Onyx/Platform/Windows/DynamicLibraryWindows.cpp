#include "oxpch.h"

#include "Onyx/Platform/DynamicLibrary.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

// DynamicLibrary.h on Windows (Design/Core.md §3.3, §6; RHI.md §7): LoadLibraryExW with an explicit search, never the
// working directory or PATH: an absolute path loads as given with its dependencies from its own directory and the
// default directories, a bare name only from System32. Failures carry FormatMessageW's text.
namespace Onyx {

	namespace {

		Error MakeLoadError(std::string_view nameOrPath, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot load the library \"{}\": {}", nameOrPath, reason) };
		}

	}

	struct DynamicLibrary::Implementation
	{
		HMODULE Module = nullptr; // From LoadLibraryExW
	};

	Result<Scope<DynamicLibrary>> DynamicLibrary::Open(std::string_view nameOrPath, LibrarySearch search)
	{
		OX_CORE_ASSERT(search != LibrarySearch::ExactPath || NativeFileSystem::IsAbsolutePath(nameOrPath),
			"DynamicLibrary::Open with ExactPath needs an absolute path, not \"{}\"", nameOrPath);
		OX_CORE_ASSERT(search != LibrarySearch::System
				|| (!nameOrPath.empty() && nameOrPath.find_first_of("/\\:") == std::string_view::npos),
			"DynamicLibrary::Open with System needs a bare file name, not \"{}\"", nameOrPath);

		std::optional<std::wstring> path = Utils::ToUTF16(nameOrPath);
		if (!path.has_value() || path->find(L'\0') != std::wstring::npos)
			return MakeLoadError(nameOrPath, "the name is not well-formed UTF-8 without U+0000");
		std::replace(path->begin(), path->end(), L'/', L'\\');
		// LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR takes the dependencies of an absolute path from its directory
		const DWORD flags = search == LibrarySearch::System
			? LOAD_LIBRARY_SEARCH_SYSTEM32
			: LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;

		// A library on a removable or network drive must fail with an error, never wait in a system dialog
		DWORD previousErrorMode = 0;
		const bool hasSetErrorMode = ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, &previousErrorMode) != FALSE;
		HMODULE module = ::LoadLibraryExW(path->c_str(), nullptr, flags);
		const DWORD loadError = ::GetLastError();
		if (hasSetErrorMode)
			::SetThreadErrorMode(previousErrorMode, nullptr);
		if (module == nullptr)
			return MakeLoadError(nameOrPath, Utils::GetWindowsErrorMessage(loadError));

		Scope<DynamicLibrary> library(new DynamicLibrary());
		library->m_Implementation = CreateScope<Implementation>(Implementation{ .Module = module });
		return library;
	}

	DynamicLibrary::~DynamicLibrary()
	{
		if (m_Implementation != nullptr && m_Implementation->Module != nullptr)
			::FreeLibrary(m_Implementation->Module);
	}

	void* DynamicLibrary::GetSymbol(std::string_view name) const
	{
		if (name.find('\0') != std::string_view::npos)
			return nullptr;
		const std::string symbol(name);
		// GetProcAddress returns a function pointer type; callers cast the address back to the symbol's type
		return reinterpret_cast<void*>(::GetProcAddress(m_Implementation->Module, symbol.c_str()));
	}

	DynamicLibrary::DynamicLibrary() = default;

}
