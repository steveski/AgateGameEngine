#include "oxpch.h"

#include "Onyx/Asset/AssetManager.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AudioClipAsset.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/FontAsset.h"
#include "Onyx/Asset/Internal/AssetCache.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

// AssetManager (Design/Assets.md §6, §10; Arch §9.3): the registry, the load cache with its remembered failures
// (Internal/AssetCache), the fallbacks, the change queue and the logging of scan reports. The data source and the
// readers do the I/O and the checks; this file decides what is read, cached, reloaded, logged and queued.
namespace Onyx {

	namespace {

		// The identity of a scan diagnostic for logging (§6): one equal in Severity, Path, Pointer and Message to one
		// of the same or the previous report is a recurring finding, logged once
		using DiagnosticKey = std::tuple<DiagnosticSeverity, std::string, std::string, std::string>;

		DiagnosticKey MakeDiagnosticKey(const AssetDiagnostic& diagnostic)
		{
			return { diagnostic.Severity, diagnostic.Path, diagnostic.Pointer, diagnostic.Message };
		}

		// "<Path> at <Pointer>: <Message>" at the diagnostic's severity
		void LogDiagnostic(const AssetDiagnostic& diagnostic)
		{
			const std::string location = diagnostic.Pointer.empty()
				? diagnostic.Path
				: fmt::format("{} at {}", diagnostic.Path, diagnostic.Pointer);
			switch (diagnostic.Severity)
			{
				case DiagnosticSeverity::Info:
					OX_CORE_INFO("{}: {}", location, diagnostic.Message);
					return;
				case DiagnosticSeverity::Warning:
					OX_CORE_WARN("{}: {}", location, diagnostic.Message);
					return;
				case DiagnosticSeverity::Error:
					OX_CORE_ERROR("{}: {}", location, diagnostic.Message);
					return;
			}
			OX_CORE_ASSERT(false, "The diagnostic of {} has the undeclared severity {}", diagnostic.Path,
				static_cast<uint32_t>(diagnostic.Severity));
		}

		// "Assets/Textures/Wall.png (7eae51859a74ba89)", or for an unregistered handle "The asset 0123456789abcdef"
		std::string DescribeAsset(const AssetRegistry& registry, AssetHandle handle)
		{
			const std::string path = registry.GetReferencePath(handle);
			if (path.empty())
				return fmt::format("The asset {}", handle.ToString());
			return fmt::format("{} ({})", path, handle.ToString());
		}

		Error MakeUnknownHandleError(AssetHandle handle)
		{
			if (!handle.IsValid())
			{
				return Error{ .Code = ErrorCode::NotFound,
					.Message = "The null handle names no asset",
					.Hint = "Assign an asset to the reference first" };
			}
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("No asset has the handle {}", handle.ToString()),
				.Hint = "The asset may be deleted or not imported yet; asset.refresh registers new files" };
		}

		// A built-in mesh, material or texture: BuiltinAssets makes it, and no data source holds bytes for it (§8)
		bool IsMadeByCode(const AssetMetadata& record)
		{
			return record.Handle.IsBuiltin() && BuiltinAssets::GetEngineResourcePath(record.Handle).empty();
		}

		// A binary reader's result, whose error names the product type and the failed rule only, with name, the
		// asset's path, in front of that error's message, so callers can report it as it is
		template<typename T>
		Result<T> NameAsset(Result<T> result, std::string_view name)
		{
			if (result.IsOk())
				return result;
			Error error = result.GetError();
			error.Message = fmt::format("{}: {}", name, error.Message);
			return error;
		}

		// A mesh's DefaultMaterials (§4, §6): per submesh the parent's Material sub-asset with the submesh's
		// MaterialIndex, null when the parent has none; for a mesh without a parent (a built-in),
		// Builtin/Materials/Default for DefaultMaterialIndex and null for any other index
		void ResolveDefaultMaterials(MeshData& mesh, AssetHandle parent, const AssetRegistry& registry)
		{
			mesh.DefaultMaterials.clear();
			mesh.DefaultMaterials.reserve(mesh.Submeshes.size());
			for (const Submesh& submesh : mesh.Submeshes)
			{
				if (parent.IsValid())
					mesh.DefaultMaterials.push_back(
						registry.FindSubAsset(parent, AssetType::Material, submesh.MaterialIndex));
				else if (submesh.MaterialIndex == DefaultMaterialIndex)
					mesh.DefaultMaterials.push_back(BuiltinAssets::DefaultMaterial);
				else
					mesh.DefaultMaterials.emplace_back();
			}
		}

		// Sets a flag for its lifetime, so that a listener that throws (a test's failed assertion) clears it too
		class FlagScope
		{
		public:
			explicit FlagScope(bool& flag)
				: m_Flag(flag)
			{
				m_Flag = true;
			}

			~FlagScope() { m_Flag = false; }

			FlagScope(const FlagScope&) = delete;
			FlagScope& operator=(const FlagScope&) = delete;
		private:
			bool& m_Flag;
		};

	}

	struct AssetManager::Implementation
	{
		std::thread::id OwnerThread = std::this_thread::get_id();
		Scope<IAssetDataSource> Source;
		AssetRegistry Registry;
		AssetRefreshReport InitialScanReport;
		Utils::AssetCache Cache;
		std::set<DiagnosticKey> PreviousDiagnostics; // Of the last scan report: they recur without a log line
		std::vector<AssetChange> QueuedChanges;      // For the next DispatchChanges, in report order
		std::vector<IAssetListener*> Listeners;      // Non-owning, in registration order
		bool IsDispatching = false;
		bool HasDetectedChanges = false;
		Ref<const MeshData> EmptyMesh;  // GetOrFallback's mesh, made on first use; no cache entry
		Ref<const FontAsset> EmptyFont; // GetOrFallback's font when the Default font cannot load (Q-d)

		void AssertOwnerThread() const
		{
			OX_CORE_ASSERT(std::this_thread::get_id() == OwnerThread,
				"The AssetManager is used on a thread other than the one that created it (main thread only)");
		}

		// The record of handle when it is of type: NotFound for an unknown handle, InvalidArgument for another type
		Result<const AssetMetadata*> FindRecord(AssetHandle handle, AssetType type) const
		{
			const AssetMetadata* record = Registry.Find(handle);
			if (record == nullptr)
				return MakeUnknownHandleError(handle);
			if (record->Type != type)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("{} is a {}; {} expected", Registry.GetReferencePath(handle),
						GetAssetTypeName(record->Type), GetAssetTypeName(type)),
					.Hint = fmt::format("Pass the handle of a {} asset", GetAssetTypeName(type)) };
			}
			return record;
		}

		template<LoadableAsset T>
		Result<Ref<const T>> Get(AssetHandle handle);
		template<LoadableAsset T>
		Result<Ref<const T>> Load(const AssetMetadata& record);
		template<LoadableAsset T>
		Result<T> ReadAsset(const AssetMetadata& record);
		template<LoadableAsset T>
		Result<T> DecodeAsset(Buffer bytes, const AssetMetadata& record) const;
		template<LoadableAsset T>
		T CreateBuiltin(AssetHandle handle) const;
		template<LoadableAsset T>
		Ref<const T> GetBuiltin(AssetHandle handle);

		template<FallbackAsset T>
		Ref<const T> GetOrFallback(AssetHandle handle);
		template<FallbackAsset T>
		Ref<const T> GetFallback();
		template<FallbackAsset T>
		std::string GetFallbackName() const;
		Ref<const FontAsset> GetDefaultFont();
		void ReportFallback(AssetHandle handle, const Error& error, std::string_view fallbackName);

		void LogReport(const AssetRefreshReport& report);
		void ApplyChanges(std::span<const AssetChange> changes);
		void ReloadLoaded(AssetHandle handle);
	};

	template<LoadableAsset T>
	Result<Ref<const T>> AssetManager::Implementation::Get(AssetHandle handle)
	{
		const Result<const AssetMetadata*> record = FindRecord(handle, T::StaticType);
		if (!record.IsOk())
			return record.GetError();
		if (Ref<const T> loaded = Cache.FindLoaded<T>(handle))
			return loaded;
		if (const Error* failure = Cache.FindFailure(handle))
			return *failure;
		return Load<T>(*record.GetValue());
	}

	template<LoadableAsset T>
	Result<Ref<const T>> AssetManager::Implementation::Load(const AssetMetadata& record)
	{
		// A failure is remembered until the handle changes (A12); a success replaces the cached object, and holders
		// keep the one they have
		Result<T> asset = ReadAsset<T>(record);
		if (!asset.IsOk())
		{
			Cache.SetFailure(record.Handle, asset.GetError());
			return asset.GetError();
		}
		Ref<const T> loaded = CreateRef<T>(std::move(asset).GetValue());
		Cache.SetLoaded(record.Handle, loaded);
		return loaded;
	}

	template<LoadableAsset T>
	Result<T> AssetManager::Implementation::ReadAsset(const AssetMetadata& record)
	{
		if constexpr (std::same_as<T, MeshData> || std::same_as<T, MaterialAsset> || std::same_as<T, TextureData>)
		{
			if (IsMadeByCode(record))
				return CreateBuiltin<T>(record.Handle);
		}
		Result<Buffer> bytes = Source->ReadRuntimeData(record, Registry);
		if (!bytes.IsOk())
			return bytes.GetError();
		return DecodeAsset<T>(std::move(bytes).GetValue(), record);
	}

	template<LoadableAsset T>
	Result<T> AssetManager::Implementation::DecodeAsset(Buffer bytes, const AssetMetadata& record) const
	{
		// A sub-asset is named by its "<file>/<Kind>/<Name>" path, a file by its own
		const std::string name = Registry.GetReferencePath(record.Handle);
		if constexpr (std::same_as<T, TextureData>)
			return NameAsset(ReadCookedTexture(bytes), name);
		else if constexpr (std::same_as<T, EnvironmentData>)
			return NameAsset(ReadCookedEnvironment(bytes), name);
		else if constexpr (std::same_as<T, ModelData>)
			return NameAsset(ReadCookedModel(bytes), name);
		else if constexpr (std::same_as<T, MeshData>)
		{
			Result<MeshData> mesh = NameAsset(ReadCookedMesh(bytes), name);
			if (mesh.IsOk())
				ResolveDefaultMaterials(mesh.GetValue(), record.Parent, Registry);
			return mesh;
		}
		else if constexpr (std::same_as<T, MaterialAsset>)
		{
			// Authored .oxmat files and cooked glTF materials alike; references resolve against this registry and
			// load nothing
			const Result<JSON> document = ParseJSON(bytes.GetText(), { .SourceName = name });
			if (!document.IsOk())
				return document.GetError();
			return DeserializeMaterial(document.GetValue(), name, &Registry);
		}
		else if constexpr (std::same_as<T, ScriptAsset>)
		{
			return ReadScriptAsset(bytes, record.Path);
		}
		else if constexpr (std::same_as<T, AudioClipAsset>)
		{
			const Result<CookedClipInfo> info = NameAsset(ReadCookedClipInfo(bytes), name);
			if (!info.IsOk())
				return info.GetError();
			// Audio opens the encoded file itself, which directories and paks keep at the asset's path (§7, §9)
			const auto* settings = std::get_if<AudioClipImportSettings>(&record.Settings);
			return AudioClipAsset{ .DataPath = record.Path,
				.Stream = settings != nullptr && settings->Stream,
				.LengthFrames = info.GetValue().LengthFrames };
		}
		else
		{
			// Only an empty FontAsset draws nothing, and that is GetOrFallback's alone (FontAsset.h)
			if (bytes.GetSize() == 0)
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("{}: the font file is empty", name),
					.Hint = "Replace it with a TrueType or OpenType font" };
			}
			if (bytes.GetSize() > MaxFontFileSize)
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("{}: the font holds {} bytes, more than the limit of {}", name,
						bytes.GetSize(), MaxFontFileSize),
					.Hint = "Use a font of at most 64 MiB" };
			}
			return FontAsset{ .Data = std::move(bytes) };
		}
	}

	template<LoadableAsset T>
	T AssetManager::Implementation::CreateBuiltin(AssetHandle handle) const
	{
		if constexpr (std::same_as<T, MeshData>)
		{
			MeshData mesh = BuiltinAssets::CreateMesh(handle);
			ResolveDefaultMaterials(mesh, AssetHandle(), Registry);
			return mesh;
		}
		else if constexpr (std::same_as<T, MaterialAsset>)
			return BuiltinAssets::CreateMaterial(handle);
		else
		{
			static_assert(std::same_as<T, TextureData>, "Code makes the built-in meshes, materials and textures only");
			return BuiltinAssets::CreateTexture(handle);
		}
	}

	template<LoadableAsset T>
	Ref<const T> AssetManager::Implementation::GetBuiltin(AssetHandle handle)
	{
		// Cached like the rest, so Get and the fallbacks share one object; making one never fails
		if (Ref<const T> loaded = Cache.FindLoaded<T>(handle))
			return loaded;
		Ref<const T> created = CreateRef<T>(CreateBuiltin<T>(handle));
		Cache.SetLoaded(handle, created);
		return created;
	}

	template<FallbackAsset T>
	Ref<const T> AssetManager::Implementation::GetOrFallback(AssetHandle handle)
	{
		if constexpr (std::same_as<T, FontAsset>)
		{
			// The Default font's own failure is the install's, which GetDefaultFont logs naming the engine file (Q-d)
			if (handle == BuiltinAssets::DefaultFont)
				return GetDefaultFont();
		}
		if (!handle.IsValid())
			return GetFallback<T>();
		Result<Ref<const T>> asset = Get<T>(handle);
		if (asset.IsOk())
			return std::move(asset).GetValue();
		ReportFallback(handle, asset.GetError(), GetFallbackName<T>());
		return GetFallback<T>();
	}

	template<FallbackAsset T>
	Ref<const T> AssetManager::Implementation::GetFallback()
	{
		if constexpr (std::same_as<T, TextureData>)
			return GetBuiltin<TextureData>(BuiltinAssets::CheckerTexture);
		else if constexpr (std::same_as<T, MaterialAsset>)
			return GetBuiltin<MaterialAsset>(BuiltinAssets::DefaultMaterial);
		else if constexpr (std::same_as<T, MeshData>)
		{
			if (EmptyMesh == nullptr)
				EmptyMesh = CreateRef<MeshData>();
			return EmptyMesh;
		}
		else
			return GetDefaultFont();
	}

	template<FallbackAsset T>
	std::string AssetManager::Implementation::GetFallbackName() const
	{
		if constexpr (std::same_as<T, TextureData>)
			return Registry.GetReferencePath(BuiltinAssets::CheckerTexture);
		else if constexpr (std::same_as<T, MaterialAsset>)
			return Registry.GetReferencePath(BuiltinAssets::DefaultMaterial);
		else if constexpr (std::same_as<T, MeshData>)
			return "an empty mesh";
		else
			return Registry.GetReferencePath(BuiltinAssets::DefaultFont);
	}

	Ref<const FontAsset> AssetManager::Implementation::GetDefaultFont()
	{
		Result<Ref<const FontAsset>> font = Get<FontAsset>(BuiltinAssets::DefaultFont);
		if (font.IsOk())
			return std::move(font).GetValue();
		// An error even for NotFound: a missing engine file means a broken install, not a broken project. The mark
		// of the Default font's handle stays, since built-ins never change.
		if (Cache.MarkWarned(BuiltinAssets::DefaultFont))
		{
			OX_CORE_ERROR("The engine font {} cannot be loaded, so text draws nothing: {}",
				BuiltinAssets::GetEngineResourcePath(BuiltinAssets::DefaultFont), font.GetError().ToString());
		}
		if (EmptyFont == nullptr)
			EmptyFont = CreateRef<FontAsset>();
		return EmptyFont;
	}

	void AssetManager::Implementation::ReportFallback(
		AssetHandle handle, const Error& error, std::string_view fallbackName)
	{
		// One line per handle until the handle appears in a change (§6): a warning for a missing or not imported
		// asset, an error for any other failure
		if (!Cache.MarkWarned(handle))
			return;
		const std::string asset = DescribeAsset(Registry, handle);
		if (error.Code == ErrorCode::NotFound)
			OX_CORE_WARN("{} is not available, so {} stands in for it: {}", asset, fallbackName, error.ToString());
		else
			OX_CORE_ERROR("{} cannot be loaded, so {} stands in for it: {}", asset, fallbackName, error.ToString());
	}

	void AssetManager::Implementation::LogReport(const AssetRefreshReport& report)
	{
		// Each diagnostic once (§6, L-f): not again within this report, and not when the previous report held it
		std::set<DiagnosticKey> current;
		for (const AssetDiagnostic& diagnostic : report.Diagnostics)
		{
			DiagnosticKey key = MakeDiagnosticKey(diagnostic);
			if (!PreviousDiagnostics.contains(key) && !current.contains(key))
				LogDiagnostic(diagnostic);
			current.insert(std::move(key));
		}
		PreviousDiagnostics = std::move(current);
	}

	void AssetManager::Implementation::ApplyChanges(std::span<const AssetChange> changes)
	{
		// What a scan can have fixed is tried again: the failures and log-once marks of changed handles, every I/O
		// failure (a sharing violation or permissions, retried at the next refresh, §10), and the failures of
		// materials once anything changed, since a material's references can fail on other files (as PrefabLibrary
		// drops its failures, L-u)
		for (const AssetChange& change : changes)
		{
			Cache.DropFailure(change.Handle);
			Cache.ClearWarned(change.Handle);
		}
		Cache.DropFailures([this, &changes](AssetHandle handle, const Error& error) {
			if (error.Code == ErrorCode::IOError)
				return true;
			const AssetMetadata* record = Registry.Find(handle);
			return !changes.empty() && record != nullptr && record->Type == AssetType::Material;
		});

		// Loaded copies of changed handles reload at once; a removed handle drops its copy
		for (const AssetChange& change : changes)
		{
			if (change.Kind == AssetChangeKind::Removed)
				Cache.DropLoaded(change.Handle);
			else
				ReloadLoaded(change.Handle);
		}
	}

	// Refresh's reload of one changed handle; nothing when handle has no loaded copy, which its first Get then loads
	void AssetManager::Implementation::ReloadLoaded(AssetHandle handle)
	{
		const Utils::LoadedAsset* loaded = Cache.FindLoadedAsset(handle);
		if (loaded == nullptr)
			return;
		const AssetMetadata* record = Registry.Find(handle);
		// The copy keeps the old object alive while its replacement loads
		const Utils::LoadedAsset previous = *loaded;
		std::visit(
			[this, handle, record]<typename T>(const Ref<const T>&) {
				// A type change drops the cached copy, as does a record that is gone
				if (record == nullptr || record->Type != T::StaticType)
				{
					Cache.DropLoaded(handle);
					return;
				}
				// A failed reload is remembered, and holders keep the old object
				static_cast<void>(Load<T>(*record));
			},
			previous);
	}

	AssetManager::AssetManager(Scope<IAssetDataSource> source)
		: m_Implementation(CreateScope<Implementation>())
	{
		OX_CORE_ASSERT(source != nullptr, "An AssetManager needs a data source");
		Implementation& manager = *m_Implementation;
		manager.Source = std::move(source);
		BuiltinAssets::Register(manager.Registry);
		manager.InitialScanReport = manager.Source->Scan(manager.Registry);
		manager.LogReport(manager.InitialScanReport);
	}

	AssetManager::~AssetManager()
	{
		m_Implementation->AssertOwnerThread();
	}

	template<LoadableAsset T>
	Result<Ref<const T>> AssetManager::Get(AssetHandle handle)
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Get<T>(handle);
	}

	template<FallbackAsset T>
	Ref<const T> AssetManager::GetOrFallback(AssetHandle handle)
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->GetOrFallback<T>(handle);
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
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		const AssetMetadata* record = manager.Registry.Find(handle);
		if (record == nullptr)
			return MakeUnknownHandleError(handle);
		if (IsMadeByCode(*record))
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message =
					fmt::format("{} is made by code and has no runtime bytes", DescribeAsset(manager.Registry, handle)),
				.Hint = "Load built-in meshes, materials and textures with AssetManager::Get" };
		}
		return manager.Source->ReadRuntimeData(*record, manager.Registry);
	}

	Result<AssetHandle> AssetManager::Resolve(
		std::string_view reference, AssetType expected, std::string_view pointer) const
	{
		m_Implementation->AssertOwnerThread();
		return ResolveAssetReference(
			m_Implementation->Registry, reference, expected, pointer, ErrorCode::InvalidArgument);
	}

	const AssetRegistry& AssetManager::GetRegistry() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Registry;
	}

	const AssetRefreshReport& AssetManager::GetInitialScanReport() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->InitialScanReport;
	}

	bool AssetManager::IsReadOnly() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Source->IsReadOnly();
	}

	AssetRefreshReport AssetManager::Refresh()
	{
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		AssetRefreshReport report = manager.Source->Scan(manager.Registry);
		manager.LogReport(report);
		manager.ApplyChanges(report.Changes);
		manager.QueuedChanges.insert(manager.QueuedChanges.end(), report.Changes.begin(), report.Changes.end());
		manager.HasDetectedChanges = false;
		return report;
	}

	void AssetManager::PollForChanges(float budgetMilliseconds)
	{
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		// The latch holds until Refresh; polling meanwhile would only find the same change again
		if (manager.HasDetectedChanges)
			return;
		if (manager.Source->PollForChanges(budgetMilliseconds))
			manager.HasDetectedChanges = true;
	}

	bool AssetManager::HasDetectedChanges() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->HasDetectedChanges;
	}

	void AssetManager::DispatchChanges()
	{
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		OX_CORE_ASSERT(!manager.IsDispatching, "DispatchChanges is called by a listener during a dispatch");
		if (manager.QueuedChanges.empty())
			return;
		// Changes queued while listeners run wait for the next dispatch
		const std::vector<AssetChange> changes = std::exchange(manager.QueuedChanges, {});
		const FlagScope dispatching(manager.IsDispatching);
		for (IAssetListener* listener : manager.Listeners)
			listener->OnAssetsChanged(changes);
	}

	void AssetManager::ReleaseUnused()
	{
		m_Implementation->AssertOwnerThread();
		m_Implementation->Cache.ReleaseUnused();
	}

	size_t AssetManager::GetLoadedCount() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Cache.GetLoadedCount();
	}

	std::vector<AssetDiagnostic> AssetManager::GetCookDiagnostics(AssetHandle source) const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Source->GetCookDiagnostics(source);
	}

	void AssetManager::AddListener(IAssetListener* listener)
	{
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		OX_CORE_ASSERT(listener != nullptr, "AddListener takes a listener, not nullptr");
		OX_CORE_ASSERT(!manager.IsDispatching, "A listener calls AddListener during a dispatch");
		OX_CORE_ASSERT(std::ranges::find(manager.Listeners, listener) == manager.Listeners.end(),
			"The listener is registered already");
		manager.Listeners.push_back(listener);
	}

	void AssetManager::RemoveListener(IAssetListener* listener)
	{
		Implementation& manager = *m_Implementation;
		manager.AssertOwnerThread();
		OX_CORE_ASSERT(listener != nullptr, "RemoveListener takes a listener, not nullptr");
		OX_CORE_ASSERT(!manager.IsDispatching, "A listener calls RemoveListener during a dispatch");
		const auto registered = std::ranges::find(manager.Listeners, listener);
		OX_CORE_ASSERT(registered != manager.Listeners.end(), "The listener is not registered");
		if (registered != manager.Listeners.end())
			manager.Listeners.erase(registered);
	}

}
