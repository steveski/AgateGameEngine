#include "oxpch.h"

#include "Onyx/Platform/DynamicLibrary.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the library loader. Open reports Unsupported, so no DynamicLibrary exists and GetSymbol finds nothing.
namespace Onyx {

	struct DynamicLibrary::Implementation
	{};

	Result<Scope<DynamicLibrary>> DynamicLibrary::Open(std::string_view nameOrPath, LibrarySearch)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = fmt::format(
				"DynamicLibrary::Open(\"{}\") is unsupported: the Platform library loader is a stub", nameOrPath),
			.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
	}

	DynamicLibrary::~DynamicLibrary() = default;

	void* DynamicLibrary::GetSymbol(std::string_view) const
	{
		return nullptr;
	}

	DynamicLibrary::DynamicLibrary() = default;

}
