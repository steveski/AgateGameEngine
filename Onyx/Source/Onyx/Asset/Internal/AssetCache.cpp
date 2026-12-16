#include "oxpch.h"

#include "Onyx/Asset/Internal/AssetCache.h"

#include "Onyx/Core/Assert.h"

#include <utility>

namespace Onyx::Utils {

	const LoadedAsset* AssetCache::FindLoadedAsset(AssetHandle handle) const
	{
		const auto entry = m_Loaded.find(handle);
		return entry == m_Loaded.end() ? nullptr : &entry->second;
	}

	void AssetCache::SetLoaded(AssetHandle handle, LoadedAsset asset)
	{
		const bool isLoaded = std::visit([](const auto& loaded) { return loaded != nullptr; }, asset);
		OX_CORE_ASSERT(isLoaded, "The asset cache holds loaded assets, never nullptr ({})", handle.ToString());
		m_Failures.erase(handle);
		m_Loaded.insert_or_assign(handle, std::move(asset));
	}

	void AssetCache::DropLoaded(AssetHandle handle)
	{
		m_Loaded.erase(handle);
	}

	size_t AssetCache::GetLoadedCount() const
	{
		return m_Loaded.size();
	}

	size_t AssetCache::ReleaseUnused()
	{
		return std::erase_if(m_Loaded, [](const auto& entry) {
			return std::visit([](const auto& loaded) { return loaded.use_count() == 1; }, entry.second);
		});
	}

	const Error* AssetCache::FindFailure(AssetHandle handle) const
	{
		const auto failure = m_Failures.find(handle);
		return failure == m_Failures.end() ? nullptr : &failure->second;
	}

	void AssetCache::SetFailure(AssetHandle handle, Error error)
	{
		m_Loaded.erase(handle);
		m_Failures.insert_or_assign(handle, std::move(error));
	}

	void AssetCache::DropFailure(AssetHandle handle)
	{
		m_Failures.erase(handle);
	}

	void AssetCache::DropFailures(const std::function<bool(AssetHandle handle, const Error& error)>& drop)
	{
		std::erase_if(m_Failures, [&drop](const auto& failure) { return drop(failure.first, failure.second); });
	}

	bool AssetCache::MarkWarned(AssetHandle handle)
	{
		return m_Warned.insert(handle).second;
	}

	void AssetCache::ClearWarned(AssetHandle handle)
	{
		m_Warned.erase(handle);
	}

}
