#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"

#include <span>
#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every operation that returns a Result reports Unsupported, the queries return neutral values, and the migration
// table is the v1 table (Type "AssetMeta", no steps).
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its input
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Asset module is a stub", operation),
				.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
		}

	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureColorSpace>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TangentGeneration>()
	{
		return {};
	}

	template<>
	void DescribeType(TypeBuilder<TextureImportSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<ModelImportSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<AudioClipImportSettings>&)
	{}

	ImportSettings GetDefaultImportSettings(AssetType)
	{
		return {};
	}

	bool IsImportSettingsOf(AssetType, const ImportSettings&)
	{
		return false;
	}

	const TypeInfo* GetImportSettingsTypeInfo(AssetType)
	{
		return nullptr;
	}

	JSON SerializeImportSettings(const ImportSettings&)
	{
		return {};
	}

	Result<ImportSettings> DeserializeImportSettings(AssetType type, const JSON&, const JSONReadOptions&)
	{
		return MakeStubError(fmt::format("DeserializeImportSettings({})", static_cast<uint32_t>(type)));
	}

	const DocumentMigrations& GetAssetMetaMigrations()
	{
		static const DocumentMigrations AssetMetaMigrations = {
			.Type = "AssetMeta", .CurrentVersion = AssetMetaFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return AssetMetaMigrations;
	}

	JSON SerializeAssetMeta(const AssetMeta&)
	{
		return {};
	}

	Result<AssetMeta> DeserializeAssetMeta(const JSON&, std::string_view sourceName)
	{
		return MakeStubError(fmt::format("DeserializeAssetMeta(\"{}\")", sourceName));
	}

	JSON GenerateAssetMetaSchema()
	{
		return {};
	}

}
