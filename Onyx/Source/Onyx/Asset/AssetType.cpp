#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"

#include <optional>
#include <span>
#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every query returns a neutral value.
namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<AssetType>()
	{
		return {};
	}

	std::string_view GetAssetTypeName(AssetType)
	{
		return {};
	}

	std::optional<AssetType> ParseAssetType(std::string_view)
	{
		return std::nullopt;
	}

	AssetType GetAssetTypeForPath(std::string_view)
	{
		return AssetType::None;
	}

	bool IsAssetFileName(std::string_view)
	{
		return false;
	}

}
