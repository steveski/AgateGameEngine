#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"

#include "Onyx/Core/Reflection.h"

#include <span>
#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The enumerator name lists are empty, the type descriptions describe nothing and HasErrors returns false.
namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<DiagnosticSeverity>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<SubAssetStatus>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<AssetChangeKind>()
	{
		return {};
	}

	template<>
	void DescribeType(TypeBuilder<AssetDiagnostic>&)
	{}

	template<>
	void DescribeType(TypeBuilder<SubAssetChange>&)
	{}

	bool HasErrors(std::span<const AssetDiagnostic>)
	{
		return false;
	}

}
