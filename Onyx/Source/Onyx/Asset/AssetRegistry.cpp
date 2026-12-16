#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The registry holds nothing: lookups find nothing, Add and Replace report Unsupported, and the document functions
// report Unsupported or return null JSON. The migration table is the v1 table (Type "AssetRegistry", no steps).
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

	struct AssetRegistry::Implementation
	{};

	AssetRegistry::AssetRegistry()
		: m_Implementation(CreateScope<Implementation>())
	{}

	AssetRegistry::~AssetRegistry() = default;

	AssetRegistry::AssetRegistry(AssetRegistry&& other) noexcept = default;

	AssetRegistry& AssetRegistry::operator=(AssetRegistry&& other) noexcept = default;

	const AssetMetadata* AssetRegistry::Find(AssetHandle) const
	{
		return nullptr;
	}

	AssetHandle AssetRegistry::FindByPath(std::string_view) const
	{
		return AssetHandle();
	}

	AssetHandle AssetRegistry::FindSubAsset(AssetHandle, AssetType, uint32_t) const
	{
		return AssetHandle();
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetSubAssets(AssetHandle) const
	{
		return {};
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetAll() const
	{
		return {};
	}

	size_t AssetRegistry::GetCount() const
	{
		return 0;
	}

	std::optional<std::string> AssetRegistry::FindEquivalentPath(std::string_view) const
	{
		return std::nullopt;
	}

	std::string AssetRegistry::GetReferencePath(AssetHandle) const
	{
		return {};
	}

	Result<void> AssetRegistry::Add(AssetMetadata metadata)
	{
		return MakeStubError(fmt::format("AssetRegistry::Add(\"{}\")", metadata.Path));
	}

	Result<void> AssetRegistry::Replace(AssetMetadata metadata)
	{
		return MakeStubError(fmt::format("AssetRegistry::Replace(\"{}\")", metadata.Path));
	}

	void AssetRegistry::Remove(AssetHandle)
	{}

	const DocumentMigrations& GetAssetRegistryMigrations()
	{
		static const DocumentMigrations AssetRegistryMigrations = {
			.Type = "AssetRegistry", .CurrentVersion = AssetRegistryFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return AssetRegistryMigrations;
	}

	JSON SerializeAssetRegistryDocument(std::span<const AssetRegistryEntry>)
	{
		return {};
	}

	Result<std::vector<AssetRegistryEntry>> DeserializeAssetRegistryDocument(const JSON&, std::string_view sourceName)
	{
		return MakeStubError(fmt::format("DeserializeAssetRegistryDocument(\"{}\")", sourceName));
	}

}
