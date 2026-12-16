#include "oxpch.h"

#include "Onyx/Asset/SubAssets.h"

#include "Onyx/Core/Reflection.h"

#include <functional>
#include <span>
#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The handle is null, the match is empty and the type description describes nothing.
namespace Onyx {

	template<>
	void DescribeType(TypeBuilder<SubAssetRecord>&)
	{}

	AssetHandle ComputeSubAssetHandle(AssetHandle, AssetType, std::string_view, uint32_t)
	{
		return AssetHandle();
	}

	SubAssetMatch MatchSubAssets(AssetHandle, std::span<const SubAssetRecord>, std::span<const SubAssetDescriptor>,
		const std::function<bool(AssetHandle handle)>&)
	{
		return {};
	}

}
