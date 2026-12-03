#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <string_view>

// Shared libraries loaded at run time (Core.md §3.3, §6): the Vulkan loader and MoltenVK (RHI.md §2). POSIX uses
// dlopen(RTLD_NOW | RTLD_LOCAL) and dlsym; Windows LoadLibraryExW and GetProcAddress.
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then Open returns Unsupported.
namespace Onyx {

	// How DynamicLibrary::Open finds a library
	enum class LibrarySearch : uint8_t
	{
		// nameOrPath is an absolute path, loaded as given (ONYX_VULKAN_LIBRARY, the bundled MoltenVK)
		ExactPath = 0,
		// A bare file name ("libvulkan.so.1"): from System32 only on Windows (LOAD_LIBRARY_SEARCH_SYSTEM32, RHI §7),
		// through the dynamic linker's default search on Linux and macOS
		System
	};

	// One loaded shared library, unloaded by the destructor. One owning thread.
	class DynamicLibrary
	{
	public:
		// Loads nameOrPath (UTF-8) with every symbol resolved at once. A library that cannot be loaded, a missing one
		// included, fails with IOError carrying the OS message (dlerror, FormatMessageW).
		static Result<Scope<DynamicLibrary>> Open(std::string_view nameOrPath, LibrarySearch search);
		// Unloads the library; addresses from GetSymbol become invalid
		~DynamicLibrary();

		DynamicLibrary(const DynamicLibrary&) = delete;
		DynamicLibrary& operator=(const DynamicLibrary&) = delete;

		// The address of the exported symbol name, nullptr when the library does not export it. Callers cast it to the
		// symbol's type (reinterpret_cast for a function).
		void* GetSymbol(std::string_view name) const;
	private:
		struct Implementation; // The dlopen handle or HMODULE, defined by the implementation

		DynamicLibrary();
	private:
		Scope<Implementation> m_Implementation;
	};

}
