#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Cooking (Design/Assets.md §3.1, §5, §8; Arch D6, §9.2): reading a source with its dependencies, running its importer
// with the matched sub-asset table, staging every product and publishing the staged products as cache entries named
// by their cook keys. A cook is all-or-nothing as to import errors: an import that raised an Error publishes nothing.
// Publishing several files cannot be atomic, so it stops at its first Error and keeps the entries already committed
// (CookSource). CookSource is the one pipeline: AssetCooker::Cook runs it for the editor's project cache, OnyxCooker
// for its command line and asset.import for the sources it stages.
namespace Onyx {

	class AssetRegistry;

	// One published product of a cook: an entry of OnyxCooker's report "Products" (§8)
	struct CookedProduct
	{
		AssetType Type = AssetType::None; // The source's type for its own product, else the sub-asset's Kind
		uint32_t Index = 0;               // 0 for the source's own product, else the sub-asset's Index
		std::string Name = {};            // The sub-asset's name (may be empty); empty for the source's own product
		AssetHandle Handle = {};          // The source's handle for its own product, else the sub-asset's
		CookKey Key = {};                 // The product's cook key (§5)
		std::string File = {};            // The entry: <outputDirectory>/<ToHex(Key)><GetCookedExtension(Type)>
	};

	// The outcome of CookSource
	struct CookOutput
	{
		// False exactly when Diagnostics holds an Error; true means that every product is published
		bool Succeeded = false;
		// Every diagnostic of reading, matching, importing and publishing, in the order they arose
		std::vector<AssetDiagnostic> Diagnostics = {};
		// MatchSubAssets' entries whose Status is not Kept, in .meta order, with Path set to the source's; empty unless
		// Succeeded
		std::vector<SubAssetChange> SubAssetChanges = {};
		// The source's sub-asset table for its .meta: the matched one when Succeeded, else the recorded one
		std::vector<SubAssetRecord> SubAssets = {};
		// The published products in (Type, Index) order; empty unless Succeeded
		std::vector<CookedProduct> Products = {};
	};

	// Reads one source for a cook: the file at file (absolute, or relative to the working directory for command-line
	// arguments) whole and, for type Model, its dependency list FindGltfDependencies(bytes, path), each dependency read
	// from file's folder at its place relative to path's folder, nullopt when it is missing. A source and its
	// dependencies keep their relative layout wherever they lie: AssetCooker reads them in the project, asset.import
	// where they are before it copies them in, OnyxCooker beside its input. path is the project path that the source
	// has or will have (ImportSource::Path; it must pass ValidateProjectPath, whose error is returned); handle and
	// settings become the source's Handle and Settings. Errors, which a cook reports as one Error diagnostic: the
	// source read's NotFound or IOError, naming the file; ParseError for a source or dependency above
	// MaxSourceFileSize; FindGltfDependencies' PathOutsideProject and ParseError with their JSON Pointers; IOError for
	// a dependency that exists but cannot be read. Reads nothing else and logs nothing. Any thread.
	Result<ImportSource> ReadImportSource(
		std::string_view file, std::string_view path, AssetType type, AssetHandle handle, ImportSettings settings);

	// Cooks every product of source, whose type is type, into outputDirectory, an existing directory (a missing one is
	// an Error diagnostic). type has an importer (Texture, Environment, Model, AudioClip, Font or Script) and
	// source.Settings is its alternative, both asserted. The steps (§3.1, §5): ListSubAssets; MatchSubAssets(
	// source.Handle, recorded, found, isTaken) for the final table, where recorded is the table of the source's .meta
	// and isTaken reports the handles that anything but those recorded entries holds (an empty function takes none);
	// then Import, whose sink stages each product as an AtomicFileWriter temporary file beside its entry
	// <outputDirectory>/<ToHex(key)><GetCookedExtension(product type)>, the key coming from MakeCookKeyInputs over the
	// matched table and the SHA-256 digests of source.Bytes and of every Files entry (nullopt for a missing one), and
	// closes it with AtomicFileWriter::Close once the product is written, so a cook holds one product file open at a
	// time however many products it stages (Core.md §3.1); then publishing, only when the import raised no Error: an
	// import that raised one, a staging failure (a failed Close included) too, publishes nothing and discards every
	// staged product (all-or-nothing). Publishing commits the closed staged products through AtomicFileWriter::Commit
	// in (Type, Index) order. An existing entry that passes its reader's check (§5: ReadCookedPayload's magic, type,
	// version, size and CRC-32, or the strict DeserializeMaterial for .oxmat) is kept and the staged product discarded,
	// never compared byte by byte (equal keys give equal bytes only within one environment, Arch D94, and on Windows a
	// reader may hold the file); an entry that fails its check is corrupt and is replaced, with one Warning; an entry
	// that cannot be read is an Error and stays. Publishing several files cannot be atomic, so it stops at its first
	// Error (an unreadable entry, a failed commit): the products not yet published are discarded, while the entries
	// already committed stay, each complete and named by its key (a commit that failed only to make its rename durable
	// has published its entry too). Font and Script sources are validated (§3.3, A13) and publish nothing.
	// ListSubAssets' error becomes an Error diagnostic, and so does std::bad_alloc ("out of memory"). Writes no .meta:
	// callers write SubAssets. Never throws and logs nothing (its diagnostics are the report). One thread per call;
	// cooks of other sources may run at the same time, even in other processes on one directory, because publishing
	// only commits complete files and keeps valid entries.
	CookOutput CookSource(AssetType type, const ImportSource& source, std::span<const SubAssetRecord> recorded,
		std::string_view outputDirectory, const std::function<bool(AssetHandle handle)>& isTaken);

	// The editor's cook (§3.1, §6): AssetCooker::Cook is the CookFunction that OnyxEditorLib installs in its
	// ProjectDirectorySource. A value of two paths that keeps no state between cooks, so the function may hold a copy.
	// Main thread (the registry's rule).
	class AssetCooker
	{
	public:
		// projectDirectory is the absolute directory holding Project.oxproj; the cache directory is
		// <projectDirectory>/.onyx/Cache/Cooked (§5). Touches no file.
		explicit AssetCooker(std::string_view projectDirectory);

		// Cooks every product of source into GetCacheDirectory(), creating it when missing. source is a file that
		// registry holds, not a sub-asset or built-in, whose type has an importer (asserted): ReadImportSource from the
		// project with source's Path, Handle and Settings; then CookSource with the recorded table
		// registry.GetSubAssets(source.Handle), as the scan registered it from the .meta, and isTaken true for every
		// handle that registry holds except those recorded sub-assets (§2.3's "already registered"). When the cook
		// succeeded and the matched table differs from the recorded one (Handle, Kind, Index and Name of each entry, in
		// .meta order), writes <projectDirectory>/<source.Path>.meta with source's settings and the matched table
		// (SerializeAssetMeta, canonical text, FileSystem::WriteFileAtomic). An unchanged table leaves the .meta
		// untouched however its text is laid out (a CRLF checkout, say), and so does a failed cook, a publish that
		// stopped at an Error included. A failed write is an Error diagnostic naming the .meta, which then holds its
		// old bytes, or the new ones when only making the rename durable failed. A read error becomes one Error
		// diagnostic naming the file. Returns Succeeded, false exactly when Diagnostics holds an Error; CookSource's
		// Diagnostics followed by a failed write's; CookSource's SubAssetChanges when Succeeded, else none; and
		// SourceDigest, the SHA-256 of the source bytes that ReadImportSource read, whatever the outcome (all zero
		// when that read failed). For a Font or Script source the cook is the validation that the CookFunction runs
		// for the scan and for ReadRuntimeData's font gate (AssetDataSource.h, §6): CookSource publishes nothing, and
		// the table stays empty, so the .meta is not rewritten. Leaves registry unchanged (ProjectDirectorySource
		// updates it from the result). Never throws; std::bad_alloc becomes an Error diagnostic. Logs nothing:
		// AssetManager logs the refresh report that carries the diagnostics.
		CookResult Cook(const AssetMetadata& source, const AssetRegistry& registry) const;

		// The absolute project directory
		const std::string& GetProjectDirectory() const { return m_ProjectDirectory; }
		// The absolute cook-cache directory, <projectDirectory>/.onyx/Cache/Cooked
		const std::string& GetCacheDirectory() const { return m_CacheDirectory; }
	private:
		std::string m_ProjectDirectory;
		std::string m_CacheDirectory;
	};

}
