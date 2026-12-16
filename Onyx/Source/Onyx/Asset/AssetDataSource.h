#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

// Where AssetManager's registry entries and runtime bytes come from (Design/Assets.md §6, Arch §9.3):
// ProjectDirectorySource for project directories (editor and player), PakSource for exported games.
namespace Onyx {

	class AssetRegistry;
	class PakFile;
	class VirtualFileSystem;

	// Cooks every product of one source file (Texture, Environment, Model or AudioClip) into the project's cook cache
	// and rewrites its .meta when its sub-asset table changes, or validates a Font or Script source (§3.3, A13) and
	// publishes nothing for it: AssetCooker::Cook, installed by OnyxEditorLib. Either way the result's SourceDigest is
	// the SHA-256 of the source bytes that it read. registry is the manager's, for the first-import handle rule
	// ("already registered", §2.3); the source updates it from the result. Never throws and logs nothing: its
	// diagnostics reach the log through the next scan report (§6). Main thread.
	using CookFunction = std::function<CookResult(const AssetMetadata& source, const AssetRegistry& registry)>;

	// Registry entries and runtime bytes of one game's assets. AssetManager owns its source and is its only caller.
	// Data problems become diagnostics or errors, never asserts or log lines (§6). Main thread only.
	class IAssetDataSource
	{
	public:
		virtual ~IAssetDataSource() = default;

		// Brings registry up to date with the data (§2.2 scan rules, §6 Refresh): registers, replaces and removes file
		// and sub-asset records (built-ins are the manager's and stay untouched), and where a cook function exists
		// cooks what is missing and validates every new or changed Font and Script file through it. A product that
		// the last successful cook in this process with the same key inputs did not publish (a glTF image that is
		// missing or undecodable cooks no texture, §3.2) is not missing: only a change of a key input cooks it again
		// (A12). Without a cook function (the player) it computes no cook keys and checks no glTF bytes, so a broken
		// model surfaces only when it is read. Reports every change, diagnostic and sub-asset change sorted by path,
		// the diagnostics and sub-asset changes of the cooks and validations that reads started since the previous
		// Scan included, once each. Logs nothing: AssetManager logs the report.
		virtual AssetRefreshReport Scan(AssetRegistry& registry) = 0;
		// The runtime bytes of a registered asset: the cooked product of a cooked type and of a glTF Material sub-asset
		// (its .oxmat cache entry), the file itself for an authored Material (.oxmat file), Prefab, Scene, Script and
		// Font, the .oxclip clip info for an AudioClip, and the engine file
		// (BuiltinAssets::GetEngineResourcePath) for a built-in environment or font. A cache entry is corrupt when it
		// fails its reader's check (§5): ReadCookedPayload's magic, type, version, size and CRC-32 for .oxmesh, .oxtex,
		// .oxenv, .oxmodel and .oxclip, the strict DeserializeMaterial for .oxmat. Where a cook function exists (the
		// editor), a missing or corrupt entry is a miss: one cook per source and key inputs (A12), then a second
		// read; that cook logs nothing, and its diagnostics and sub-asset changes go into the next Scan's report. A
		// product that the last successful cook in this process with the same key inputs did not publish is not cooked
		// again. A cook that rewrites the sub-asset table rewrites the .meta, but registry, const here, learns the
		// table only at the next Scan, so until then the product's key names the old table and the second read misses.
		// NotFound "<path>: not imported: run asset.refresh" when a product is missing and cannot be cooked, its cook
		// failed, the last successful cook with its key inputs did not publish it or the second read missed,
		// InvalidArgument for a type without runtime bytes (Other, built-ins made by code), ParseError for a corrupt
		// entry without a cook function (the player), IOError when reading fails. A project font passes a gate where a
		// cook function exists: its bytes are served only when their SHA-256 equals the SourceDigest of a successful
		// validation in this process; otherwise one validation runs (A12) and the file is read again, and bytes that
		// still match no validated digest give that NotFound, so stb_truetype never sees bytes that skipped or failed
		// the checks, even when the file changes between the check and the read. Without a cook function (the player
		// running a project directory) a font is served as read, unvalidated (the accepted risk of §14). Logs nothing.
		virtual Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry& registry) = 0;
		// GUI editor hot reload (§6, Arch §9.3): stats the registered files, .meta files and directories under Assets/
		// round-robin for about budgetMilliseconds (a monotonic clock; never simulation state) and returns true when
		// it finds a change since the last Scan. It applies the racy-clean rule as Scan does: a file modified no
		// earlier than 2 s before the scan that recorded it is re-hashed, resumably across calls within the budget; a
		// directory is re-listed and its children compared, since directory modification times are not trusted; an
		// entry returns to stat-only checks once a hash taken at least 2 s after its modification time matches. Detects
		// only and never changes the registry: AssetManager latches the result and the GUI submits asset.refresh. False
		// for data that never changes.
		virtual bool PollForChanges(float budgetMilliseconds) = 0;
		// The diagnostics of the last cook of the registered source file source in this process, a Font or Script
		// validation included (§6, A12): a failed cook's until one of its key inputs changes, a successful cook's until
		// the next cook. Empty after a cache hit on key inputs that no cook of this process used, in a pak, and for
		// sub-assets, built-ins and unknown handles. Logs nothing.
		virtual std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const = 0;
		// True when the source never writes (player); a writable source writes .meta files and the cook cache
		virtual bool IsReadOnly() const = 0;
	};

	// How a ProjectDirectorySource treats the project (§2.2)
	enum class ProjectAccess : uint8_t
	{
		// The player: writes nothing and has no cook function; a file without .meta is skipped with a warning
		ReadOnly = 0,
		// The editor: writes missing .meta files, re-keys duplicates and cooks through the cook function
		ReadWrite
	};

	// A project directory: Assets/ with its .meta files, and the cook cache <project>/.onyx/Cache/Cooked/<key><ext>
	// (§5). Built-in environments and fonts are read from fileSystem's Engine/ mount. Main thread only.
	class ProjectDirectorySource final : public IAssetDataSource
	{
	public:
		// projectDirectory is the absolute directory holding Project.oxproj; fileSystem must outlive the source.
		// Reads nothing until the first Scan.
		ProjectDirectorySource(
			std::string_view projectDirectory, const VirtualFileSystem& fileSystem, ProjectAccess access);
		~ProjectDirectorySource() override;

		ProjectDirectorySource(const ProjectDirectorySource&) = delete;
		ProjectDirectorySource& operator=(const ProjectDirectorySource&) = delete;

		AssetRefreshReport Scan(AssetRegistry& registry) override;
		Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry& registry) override;
		bool PollForChanges(float budgetMilliseconds) override;
		std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const override;
		bool IsReadOnly() const override;

		// Installs the editor's cook function (ProjectAccess::ReadWrite only, asserted); an empty function removes it.
		// A failed cook is remembered per source until one of its key inputs changes (A12).
		void SetCookFunction(CookFunction cook);
	private:
		struct Implementation; // Scan state, digest memo, remembered failures; defined by the implementation

		Scope<Implementation> m_Implementation;
	};

	// An exported game's pak (§9, Export.md §4): the registry from AssetRegistry.json, runtime bytes from each entry's
	// Data and built-in environments and fonts from the pak's Engine/ entries; the pak reader and the cooked readers
	// each verify their CRC. Read-only; never changes. Main thread only.
	class PakSource final : public IAssetDataSource
	{
	public:
		// Reads AssetRegistry.json strictly: ParseError with its JSON Pointer for a malformed or missing document,
		// VersionTooNew for a newer FormatVersion (a player startup error, exit 3), ParseError for an entry whose
		// Data is not in the pak. The pak stays shared with the caller's VFS mounts.
		static Result<Scope<PakSource>> Create(Ref<const PakFile> pak);
		~PakSource() override;

		PakSource(const PakSource&) = delete;
		PakSource& operator=(const PakSource&) = delete;

		AssetRefreshReport Scan(AssetRegistry& registry) override;
		Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry& registry) override;
		bool PollForChanges(float budgetMilliseconds) override;
		// Always empty: a pak holds cooked products and no cook runs
		std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const override;
		bool IsReadOnly() const override;
	private:
		PakSource();
	private:
		struct Implementation; // The pak and the AssetRegistry.json entries; defined by the implementation

		Scope<Implementation> m_Implementation;
	};

}
