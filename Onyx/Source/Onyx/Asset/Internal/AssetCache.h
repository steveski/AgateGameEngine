#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <variant>

namespace Onyx {

	struct AudioClipAsset;
	struct EnvironmentData;
	struct FontAsset;
	struct MaterialAsset;
	struct MeshData;
	struct ModelData;
	struct ScriptAsset;
	struct TextureData;

}

// AssetManager's state per handle (Design/Assets.md §6, A11, A12): the strong load cache, the remembered load failures
// and the handles whose fallback GetOrFallback has logged. Ordered by handle, so no result depends on hashing (Arch
// §14). Module-private (Arch D28); main thread, like the manager.
namespace Onyx::Utils {

	// One loaded asset: a non-null Ref to one of the LoadableAsset types of AssetManager.h
	using LoadedAsset =
		std::variant<Ref<const TextureData>, Ref<const EnvironmentData>, Ref<const ModelData>, Ref<const MeshData>,
			Ref<const MaterialAsset>, Ref<const ScriptAsset>, Ref<const AudioClipAsset>, Ref<const FontAsset>>;

	// A handle holds a loaded asset, a remembered failure or neither, never both; its warned mark is independent
	class AssetCache
	{
	public:
		// The loaded asset of handle as T; nullptr when none is loaded or the loaded one is of another type
		template<typename T>
		Ref<const T> FindLoaded(AssetHandle handle) const
		{
			const auto entry = m_Loaded.find(handle);
			if (entry == m_Loaded.end())
				return nullptr;
			const Ref<const T>* asset = std::get_if<Ref<const T>>(&entry->second);
			return asset == nullptr ? nullptr : *asset;
		}

		// The loaded asset of handle; nullptr when none is loaded. Valid until the next change of handle's entry.
		const LoadedAsset* FindLoadedAsset(AssetHandle handle) const;
		// Caches asset, which must not hold nullptr (asserted), for handle: replaces its loaded asset and forgets its
		// failure
		void SetLoaded(AssetHandle handle, LoadedAsset asset);
		// Drops the loaded asset of handle; its failure, if any, stays
		void DropLoaded(AssetHandle handle);
		// The number of loaded assets, failures excluded
		size_t GetLoadedCount() const;
		// Drops every loaded asset that only the cache holds (use count 1) and returns how many it dropped; failures
		// and warned marks stay
		size_t ReleaseUnused();

		// The remembered failure of handle; nullptr when none. Valid until the next change of handle's entry.
		const Error* FindFailure(AssetHandle handle) const;
		// Remembers error as the failure of handle (A12) and drops its loaded asset
		void SetFailure(AssetHandle handle, Error error);
		// Forgets the failure of handle; nothing when there is none
		void DropFailure(AssetHandle handle);
		// Forgets every failure for which drop returns true
		void DropFailures(const std::function<bool(AssetHandle handle, const Error& error)>& drop);

		// Marks handle as warned about: true when it was not marked yet, so the caller logs its one line, false
		// otherwise
		bool MarkWarned(AssetHandle handle);
		// Clears the mark of handle, so its next fallback logs again; nothing when it is not marked
		void ClearWarned(AssetHandle handle);
	private:
		std::map<AssetHandle, LoadedAsset> m_Loaded;
		std::map<AssetHandle, Error> m_Failures;
		std::set<AssetHandle> m_Warned;
	};

}
