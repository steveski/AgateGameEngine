#include "oxpch.h"

#include "Onyx/Asset/MaterialAsset.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"

#include <span>
#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Reading reports Unsupported, the other functions return neutral values, and the migration table is the v1 table
// (Type "Material", no steps).
namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<ShadingModel>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<AlphaMode>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureWrap>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureFilter>()
	{
		return {};
	}

	template<>
	void DescribeType(TypeBuilder<TextureSlot>&)
	{}

	template<>
	void DescribeType(TypeBuilder<MaterialAsset>&)
	{}

	const DocumentMigrations& GetMaterialMigrations()
	{
		static const DocumentMigrations MaterialMigrations = {
			.Type = "Material", .CurrentVersion = MaterialFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return MaterialMigrations;
	}

	JSON SerializeMaterial(const MaterialAsset&)
	{
		return {};
	}

	Result<MaterialAsset> DeserializeMaterial(const JSON&, std::string_view sourceName, const AssetRegistry*)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message =
				fmt::format("DeserializeMaterial(\"{}\") is unsupported: the Asset module is a stub", sourceName),
			.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
	}

	std::vector<AssetDiagnostic> ValidateMaterialTextures(const MaterialAsset&, const AssetRegistry&, std::string_view)
	{
		return {};
	}

}
