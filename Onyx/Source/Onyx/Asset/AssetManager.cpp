#include "oxpch.h"

#include "Onyx/Asset/AssetManager.h"

#include "Onyx/Asset/AudioClipAsset.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/FontAsset.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The manager keeps its source and an empty registry: loads, reads and resolutions report Unsupported, GetOrFallback
// returns nullptr, nothing is polled, queued or cached, and no cook leaves diagnostics.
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

	struct AssetManager::Implementation
	{
		Scope<IAssetDataSource> Source;
		AssetRegistry Registry;
		AssetRefreshReport InitialScanReport;
	};

	AssetManager::AssetManager(Scope<IAssetDataSource> source)
		: m_Implementation(CreateScope<Implementation>())
	{
		m_Implementation->Source = std::move(source);
	}

	AssetManager::~AssetManager() = default;

	template<LoadableAsset T>
	Result<Ref<const T>> AssetManager::Get(AssetHandle handle)
	{
		return MakeStubError(fmt::format("AssetManager::Get({})", handle.ToString()));
	}

	template<FallbackAsset T>
	Ref<const T> AssetManager::GetOrFallback(AssetHandle)
	{
		return nullptr;
	}

	template Result<Ref<const TextureData>> AssetManager::Get<TextureData>(AssetHandle handle);
	template Result<Ref<const EnvironmentData>> AssetManager::Get<EnvironmentData>(AssetHandle handle);
	template Result<Ref<const ModelData>> AssetManager::Get<ModelData>(AssetHandle handle);
	template Result<Ref<const MeshData>> AssetManager::Get<MeshData>(AssetHandle handle);
	template Result<Ref<const MaterialAsset>> AssetManager::Get<MaterialAsset>(AssetHandle handle);
	template Result<Ref<const ScriptAsset>> AssetManager::Get<ScriptAsset>(AssetHandle handle);
	template Result<Ref<const AudioClipAsset>> AssetManager::Get<AudioClipAsset>(AssetHandle handle);
	template Result<Ref<const FontAsset>> AssetManager::Get<FontAsset>(AssetHandle handle);

	template Ref<const TextureData> AssetManager::GetOrFallback<TextureData>(AssetHandle handle);
	template Ref<const MaterialAsset> AssetManager::GetOrFallback<MaterialAsset>(AssetHandle handle);
	template Ref<const MeshData> AssetManager::GetOrFallback<MeshData>(AssetHandle handle);
	template Ref<const FontAsset> AssetManager::GetOrFallback<FontAsset>(AssetHandle handle);

	Result<Buffer> AssetManager::ReadRuntimeData(AssetHandle handle)
	{
		return MakeStubError(fmt::format("AssetManager::ReadRuntimeData({})", handle.ToString()));
	}

	Result<AssetHandle> AssetManager::Resolve(std::string_view reference, AssetType, std::string_view) const
	{
		return MakeStubError(fmt::format("AssetManager::Resolve(\"{}\")", reference));
	}

	const AssetRegistry& AssetManager::GetRegistry() const
	{
		return m_Implementation->Registry;
	}

	const AssetRefreshReport& AssetManager::GetInitialScanReport() const
	{
		return m_Implementation->InitialScanReport;
	}

	bool AssetManager::IsReadOnly() const
	{
		return false;
	}

	AssetRefreshReport AssetManager::Refresh()
	{
		return {};
	}

	void AssetManager::PollForChanges(float)
	{}

	bool AssetManager::HasDetectedChanges() const
	{
		return false;
	}

	void AssetManager::DispatchChanges()
	{}

	void AssetManager::ReleaseUnused()
	{}

	size_t AssetManager::GetLoadedCount() const
	{
		return 0;
	}

	std::vector<AssetDiagnostic> AssetManager::GetCookDiagnostics(AssetHandle) const
	{
		return {};
	}

	void AssetManager::AddListener(IAssetListener*)
	{}

	void AssetManager::RemoveListener(IAssetListener*)
	{}

}
