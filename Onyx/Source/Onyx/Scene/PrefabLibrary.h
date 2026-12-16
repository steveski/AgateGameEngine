#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/SceneSerializer.h"

#include <span>
#include <unordered_map>

namespace Onyx {

	// Validated prefabs by asset handle (Design/Scene.md §7). Get reads the document with AssetManager::ReadRuntimeData
	// (prefabs have no CPU asset type), validates it with Prefab::Load and caches the outcome per handle, failures
	// included, so a broken prefab is read and logged once until it changes; as an IAssetListener the library drops the
	// entries that a change notification names and, for a non-empty batch, every cached failure. Prefabs and failures
	// live in two lookup-only maps, so dropping every failure clears one map whole and never iterates a hash map
	// (Arch §14). SceneRuntime (session-scoped) and EditorContext each own one. Main thread only. The AssetManager must
	// outlive the library, which adds itself as a listener in the constructor and removes itself in the destructor.
	class PrefabLibrary : public IAssetListener
	{
	public:
		// readContext is the template of every read: its Assets, PhysicsLayers, ResolveScriptFieldType and Migrations
		// apply, its SourceName becomes the prefab's registry path, its Diagnostics start empty and its Code is
		// replaced by ParseError, since a prefab is a document (Scene.md §4)
		explicit PrefabLibrary(AssetManager& assets, SceneReadContext readContext);
		~PrefabLibrary() override;

		PrefabLibrary(const PrefabLibrary&) = delete;
		PrefabLibrary& operator=(const PrefabLibrary&) = delete;
		PrefabLibrary(PrefabLibrary&&) = delete;
		PrefabLibrary& operator=(PrefabLibrary&&) = delete;

		// The prefab of handle: NotFound for an unregistered handle, InvalidArgument for an asset that is not a
		// Prefab, otherwise ReadRuntimeData's error or Prefab::Load's (ParseError, NotFound at the JSON Pointer of an
		// asset path that names no registered asset, VersionTooNew). A failure is cached like a prefab and logged
		// once, as an error naming the asset's path (the handle when it is unregistered).
		Result<Ref<const Prefab>> Get(AssetHandle handle);
		// Drops the cached outcome of every handle in changes and, when changes is not empty, every cached failure,
		// because a failure can depend on other files (from Phase 9, a script's declared fields) (IAssetListener;
		// AssetManager::DispatchChanges)
		void OnAssetsChanged(std::span<const AssetChange> changes) override;
	private:
		AssetManager& m_Assets;
		SceneReadContext m_ReadContext;
		// Lookups only, never iterated (Arch §14): the validated prefabs, and the cached failures, which
		// OnAssetsChanged clears wholesale for a non-empty batch. A handle is in at most one of them.
		std::unordered_map<AssetHandle, Ref<const Prefab>> m_Prefabs;
		std::unordered_map<AssetHandle, Error> m_Failures;
	};

}
