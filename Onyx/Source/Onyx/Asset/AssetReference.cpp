#include "oxpch.h"

#include "Onyx/Asset/AssetReference.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Log.h"

#include <string_view>

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every reference fails with Unsupported.
namespace Onyx {

	Result<AssetHandle> ResolveAssetReference(
		const AssetRegistry&, std::string_view reference, AssetType, std::string_view pointer, ErrorCode)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message =
				fmt::format("ResolveAssetReference(\"{}\") is unsupported: the Asset module is a stub", reference),
			.Pointer = std::string(pointer),
			.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
	}

}
