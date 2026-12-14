#include "oxpch.h"

#include "Onyx/Platform/DynamicLibrary.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <dlfcn.h>

#include <string>
#include <string_view>

// DynamicLibrary.h on Linux and macOS (Design/Core.md §3.3, §6): dlopen with every symbol bound at once (RTLD_NOW) and
// kept out of the global namespace (RTLD_LOCAL), dlsym and dlclose. dlerror's message is per thread.
namespace Onyx {

	struct DynamicLibrary::Implementation
	{
		void* Handle = nullptr; // From dlopen
	};

	Result<Scope<DynamicLibrary>> DynamicLibrary::Open(std::string_view nameOrPath, LibrarySearch search)
	{
		OX_CORE_ASSERT(search != LibrarySearch::ExactPath || NativeFileSystem::IsAbsolutePath(nameOrPath),
			"DynamicLibrary::Open with ExactPath needs an absolute path, not \"{}\"", nameOrPath);
		OX_CORE_ASSERT(
			search != LibrarySearch::System || (!nameOrPath.empty() && nameOrPath.find('/') == std::string_view::npos),
			"DynamicLibrary::Open with System needs a bare file name, not \"{}\"", nameOrPath);
		if (nameOrPath.find('\0') != std::string_view::npos)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot load the library \"{}\": the name holds a NUL byte", nameOrPath) };
		}

		const std::string path(nameOrPath);
		void* handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (handle == nullptr)
		{
			const char* message = ::dlerror();
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot load the library \"{}\": {}", nameOrPath,
					message != nullptr ? message : "dlopen gave no reason") };
		}
		Scope<DynamicLibrary> library(new DynamicLibrary());
		library->m_Implementation = CreateScope<Implementation>(Implementation{ .Handle = handle });
		return library;
	}

	DynamicLibrary::~DynamicLibrary()
	{
		if (m_Implementation != nullptr && m_Implementation->Handle != nullptr)
			::dlclose(m_Implementation->Handle);
	}

	void* DynamicLibrary::GetSymbol(std::string_view name) const
	{
		if (name.find('\0') != std::string_view::npos)
			return nullptr;
		const std::string symbol(name);
		return ::dlsym(m_Implementation->Handle, symbol.c_str());
	}

	DynamicLibrary::DynamicLibrary() = default;

}
