#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/UUID.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The results of importing, cooking and scanning assets (Design/Assets.md §3.1, §6). They live in Onyx because both
// OnyxTools (importers, AssetCooker) and AssetManager use them, and an Onyx header never names an OnyxTools type
// (layering rule L3). Plain values; thread-compatible.
namespace Onyx {

	// How serious an AssetDiagnostic is
	enum class DiagnosticSeverity : uint8_t
	{
		Info = 0, // A fact worth reporting (decoded size, clamped texels)
		Warning,  // The asset works, but not as authored (a dropped primitive, a clamped light)
		Error     // The import, cook or load failed (CookResult states what a failed cook leaves on disk)
	};

	// One problem or fact about one file, reported by importers, scans and loads; never an exception or an assertion
	struct AssetDiagnostic
	{
		DiagnosticSeverity Severity = DiagnosticSeverity::Info;
		std::string Path = {};    // Project path of the file concerned: the source, its .meta or a dependency
		std::string Pointer = {}; // RFC 6901 pointer into the glTF JSON, .meta or .oxmat; empty when none applies
		std::string Message = {}; // One sentence naming the offending item
	};

	// What re-importing did to one recorded or found sub-asset (§2.3)
	enum class SubAssetStatus : uint8_t
	{
		Kept = 0,  // Matched by (Kind, Name) and (Kind, Index): unchanged
		Renamed,   // Matched by (Kind, Index); its name changed
		Reindexed, // Matched by (Kind, Name); its index changed
		Added,     // Found without a recorded match: a first-import handle
		Vanished   // Recorded without a found match: references to it fail with NotFound and render fallbacks
	};

	// One sub-asset of a re-imported source and what happened to it. CookResult and AssetRefreshReport list only
	// entries whose Status is not Kept.
	struct SubAssetChange
	{
		std::string Path = {};            // Project path of the parent file ("Assets/Models/Ship.glb")
		AssetHandle Handle = {};          // Kept through Renamed and Reindexed; the lost handle for Vanished
		AssetType Kind = AssetType::None; // Mesh, Material or Texture
		uint32_t Index = 0;               // After the import; the recorded one for Vanished
		std::string Name = {};            // After the import; the recorded one for Vanished
		uint32_t PreviousIndex = 0;       // The recorded index; equal to Index unless Reindexed (Index for Added)
		std::string PreviousName = {};    // The recorded name; equal to Name unless Renamed (Name for Added)
		SubAssetStatus Status = SubAssetStatus::Kept;
	};

	// What happened to a registered asset
	enum class AssetChangeKind : uint8_t
	{
		Added = 0, // Registered (a new file, a new sub-asset)
		Modified,  // Its bytes, settings or cooked products changed; a loaded copy was reloaded
		Removed    // Unregistered (a deleted file, a vanished sub-asset)
	};

	// One change of the registry or of an asset's content, queued for IAssetListener at frame end (AssetManager.h).
	// Path is kept so that a Removed asset, which the registry no longer knows, still sorts and reports by path.
	struct AssetChange
	{
		AssetHandle Handle = {};
		AssetType Type = AssetType::None;
		AssetChangeKind Kind = AssetChangeKind::Added;
		std::string Path = {}; // The registry path of the asset (a sub-asset's is its parent's)
	};

	// The result of IAssetImporter::Import (OnyxTools): Succeeded is false exactly when Diagnostics holds an Error
	struct ImportResult
	{
		bool Succeeded = false;
		std::vector<AssetDiagnostic> Diagnostics = {};
	};

	// The result of cooking every product of one source (AssetCooker::Cook, a CookFunction). Succeeded is false exactly
	// when Diagnostics holds an Error, and SubAssetChanges is then empty; when it is true, every product is in the cook
	// cache and the .meta records the matched sub-asset table. A cook is all-or-nothing as to import errors: an Error
	// before publishing (reading, matching, importing) leaves every cache entry and the .meta as they were, the cache
	// directory's creation aside. Publishing several files cannot be atomic, so it stops at its first Error, discards
	// the products not yet published and keeps the entries already committed, each complete and named by its key.
	// After an Error while publishing or writing the .meta, the .meta keeps its old table unless only making its
	// rewrite durable failed (AssetCooker::Cook has the details). SourceDigest is the SHA-256 of the source bytes that
	// the cook read, whatever the outcome, so a caller can tell which bytes a validation judged (the font gate of
	// AssetDataSource::ReadRuntimeData, Design/Assets.md §6); all zero when the cook read none.
	struct CookResult
	{
		bool Succeeded = false;
		std::vector<AssetDiagnostic> Diagnostics = {};
		std::vector<SubAssetChange> SubAssetChanges = {};            // Entries whose Status is not Kept, in .meta order
		std::array<std::byte, SHA256::DigestSize> SourceDigest = {}; // SHA-256 of the source bytes read; zero if none
	};

	// The result of a scan or AssetManager::Refresh (§6), so equal projects give equal reports: Changes sorted by Path
	// bytes, then by handle; Diagnostics and SubAssetChanges sorted stably by Path bytes, so a source's diagnostics
	// keep the order they arose in and its sub-asset changes keep .meta order
	struct AssetRefreshReport
	{
		std::vector<AssetChange> Changes = {};
		std::vector<AssetDiagnostic> Diagnostics = {};
		std::vector<SubAssetChange> SubAssetChanges = {};
	};

	// The enumerator names, index = value (the JSON and command names)
	template<>
	std::span<const std::string_view> GetEnumNames<DiagnosticSeverity>();
	template<>
	std::span<const std::string_view> GetEnumNames<SubAssetStatus>();
	template<>
	std::span<const std::string_view> GetEnumNames<AssetChangeKind>();

	// Reflected for command results (asset.refresh, asset.import, asset.get: Diagnostics[], SubAssetChanges[])
	template<>
	void DescribeType(TypeBuilder<AssetDiagnostic>& type);
	template<>
	void DescribeType(TypeBuilder<SubAssetChange>& type);

	// True when diagnostics holds an entry of Severity Error. Pure; any thread.
	bool HasErrors(std::span<const AssetDiagnostic> diagnostics);

}
