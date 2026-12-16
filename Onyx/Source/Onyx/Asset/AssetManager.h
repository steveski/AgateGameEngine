#pragma once

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

// Loading, caching and reloading of assets (Design/Assets.md §6, Arch §9.3)
namespace Onyx {

	struct AudioClipAsset;
	struct EnvironmentData;
	struct FontAsset;
	struct MaterialAsset;
	struct MeshData;
	struct ModelData;
	struct ScriptAsset;
	struct TextureData;

	// The CPU asset types of §7, which AssetManager::Get loads (Prefab and Scene documents have none: ReadRuntimeData)
	template<typename T>
	concept LoadableAsset = std::same_as<T, TextureData> || std::same_as<T, EnvironmentData>
		|| std::same_as<T, ModelData> || std::same_as<T, MeshData> || std::same_as<T, MaterialAsset>
		|| std::same_as<T, ScriptAsset> || std::same_as<T, AudioClipAsset> || std::same_as<T, FontAsset>;

	// The types with a built-in fallback (AssetManager::GetOrFallback)
	template<typename T>
	concept FallbackAsset = std::same_as<T, TextureData> || std::same_as<T, MaterialAsset> || std::same_as<T, MeshData>
		|| std::same_as<T, FontAsset>;

	// Receives asset changes at frame end (Scene's PrefabLibrary, the Renderer's GPU cache, scripts, the content
	// browser). Main thread.
	class IAssetListener
	{
	public:
		virtual ~IAssetListener() = default;

		// Every change since the previous dispatch, in the order they happened. Called only by
		// AssetManager::DispatchChanges, never inside Get; it may call Get, but neither AddListener nor RemoveListener.
		virtual void OnAssetsChanged(std::span<const AssetChange> changes) = 0;
	};

	// Loads, caches and reloads assets: synchronous loads on first use, no streaming (v1). Loaded assets are immutable:
	// a reload replaces the cached object and holders keep the old one. The cache is strong (A11) until ReleaseUnused.
	// A failed load is remembered per handle until its data changes (an IOError until the next Refresh, a Material's
	// until a Refresh that finds any change), and a failed cook per source until a key input changes (A12). Never
	// throws or asserts on data. Main thread only, asserted outside Dist (§10).
	class AssetManager
	{
	public:
		// Takes source, registers the built-ins (BuiltinAssets::Register), then scans source; the scan's report is
		// GetInitialScanReport() and queues no change for listeners. Logging (§6): the manager logs each diagnostic of
		// each scan report (this one and Refresh's) once, at its severity, naming its path, and skips one equal in
		// Severity, Path, Pointer and Message to an earlier diagnostic of the same report or to one of its previous
		// report, so a recurring finding logs once.
		// Apart from those and GetOrFallback's lines, nothing in the manager, its source or its cooks logs.
		explicit AssetManager(Scope<IAssetDataSource> source);
		~AssetManager();

		AssetManager(const AssetManager&) = delete;
		AssetManager& operator=(const AssetManager&) = delete;

		// The asset of handle as T: the registry record, a T::StaticType check, the cache or a remembered failure,
		// else a built-in (code or Engine/) or ReadRuntimeData and its reader; a mesh's DefaultMaterials are resolved
		// through FindSubAsset(parent, Material, MaterialIndex). Never loads what the asset references. NotFound
		// (unknown handle; "not imported"), InvalidArgument (another type: "Assets/A.png is a Texture; Mesh
		// expected"), ParseError, VersionTooNew, IOError. Logs nothing: callers report the error. A cook that the
		// read starts (an editor cache miss or a corrupt entry, §6) is remembered with its diagnostics (A12) and logs
		// nothing either: when it failed, Get returns NotFound "<path>: not imported: run asset.refresh", and the
		// next scan report carries that cook's diagnostics and sub-asset changes once.
		template<LoadableAsset T>
		Result<Ref<const T>> Get(AssetHandle handle);
		// Get, else the type's fallback: Checker texture, Default material, the empty mesh or Default font. Logs once
		// per handle until the asset changes: a warning for NotFound (missing, not imported) and an error for any
		// other failure (a corrupt or unreadable product, a too-new format, another type). A null handle gives the
		// fallback without a log line of its own. The Default font is an engine file: when it cannot be loaded itself
		// (Engine/Fonts/Roboto-Medium.ttf missing or unreadable, as with an empty file system or a broken install), a
		// font falls back to one shared empty FontAsset, which draws nothing, after one error naming that path (Q-d),
		// also for NotFound, since the install rather than the project is broken, and whichever handle asks first, a
		// null one included. Never null.
		template<FallbackAsset T>
		Ref<const T> GetOrFallback(AssetHandle handle);
		// The uncached runtime bytes of handle (prefab and scene documents, the exporter): the source's
		// ReadRuntimeData. NotFound for an unknown handle, InvalidArgument for a built-in made by code.
		Result<Buffer> ReadRuntimeData(AssetHandle handle);
		// ResolveAssetReference on this registry with ErrorCode::InvalidArgument (Arch D33)
		Result<AssetHandle> Resolve(
			std::string_view reference, AssetType expected = AssetType::None, std::string_view pointer = {}) const;
		const AssetRegistry& GetRegistry() const;
		// The constructor's scan: the diagnostics and first-import sub-asset changes of opening the project
		const AssetRefreshReport& GetInitialScanReport() const;
		// The data source's IsReadOnly (the player)
		bool IsReadOnly() const;

		// Editor (asset.refresh): rescans the source (§2.2, re-hashing the files whose size or modification time
		// changed and those modified within 2 s of the previous scan, cooking every source with a missing product),
		// reloads the loaded assets whose data changed, queues the changes for listeners, clears the HasDetectedChanges
		// latch and returns the report. It forgets the remembered failures of the changed assets, every remembered
		// IOError (a file that another program held, §10), even when nothing changed, and, when anything changed, the
		// failures of Material assets, since other files can fix a material's texture references. The report lists
		// each handle at most once: a move or type change under one handle is one Modified with the new Path and Type
		// (a type change also drops the cached copy), and Removed covers only handles that are no longer registered.
		// Changes are sorted by Path bytes, then by handle, and diagnostics and sub-asset changes stably by Path bytes
		// (AssetRefreshReport). Every command that writes, moves or deletes files under Assets/ ends with Refresh
		// (Automation.md §8); nothing reloads a single handle.
		AssetRefreshReport Refresh();
		// GUI editor only, once per frame with about 1 ms: the source's PollForChanges, which only detects (§6). The
		// first change it detects sets the HasDetectedChanges latch, and the manager does not poll while the latch is
		// set. Headless editors and the player never poll; agents call asset.refresh.
		void PollForChanges(float budgetMilliseconds);
		// The latch: set by the first change that PollForChanges detects, cleared only by Refresh. While it holds, no
		// interaction is open and none is queued, the GUI queues one asset.refresh (origin GUI) through its command
		// queue (Arch D11, Editor.md §2.2).
		bool HasDetectedChanges() const;
		// Frame end (Application after OnRender; the headless editor after each command): hands the queued changes to
		// every listener in registration order and clears the queue; changes queued while listeners run wait for the
		// next dispatch. Asserts when a listener calls it.
		void DispatchChanges();
		// Drops the cached assets that nobody else holds (after a scene switch, optionally after uploads)
		void ReleaseUnused();
		// The number of entries in the load cache (editor.get_stats LoadedAssets), remembered failures excluded
		size_t GetLoadedCount() const;
		// The source's GetCookDiagnostics (asset.get, Export V9): the diagnostics of the last cook of the registered
		// source file source in this process, a failed cook's until a key input changes and a successful cook's until
		// the next cook. Empty after a cache hit on key inputs that no cook of this process used, in a pak, and for
		// sub-assets, built-ins and unknown handles.
		std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const;
		// Registers a non-owning listener; asserts that it is not registered. Remove it before it is destroyed.
		void AddListener(IAssetListener* listener);
		// Unregisters listener; asserts that it is registered
		void RemoveListener(IAssetListener* listener);
	private:
		struct Implementation; // Source, registry, cache, failures, queued changes; defined by the implementation

		Scope<Implementation> m_Implementation;
	};

}
