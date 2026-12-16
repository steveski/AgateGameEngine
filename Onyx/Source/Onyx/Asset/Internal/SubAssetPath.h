#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Sub-asset paths (Design/Assets.md §2.3, Arch §9.1): "<file>/<Kind>/<Name>" and "<file>/<Kind>/#<Index>" with a
// singular kind folder, Mesh, Material or Texture ("Assets/Models/Ship.glb/Mesh/Hull", ".../Mesh/#1"), which
// ResolveAssetReference and AssetRegistry::FindByPath accept and documents never hold. Module-private (Arch D28); pure;
// thread-safe.
namespace Onyx::Utils {

	// One reading of a path as a sub-asset path; the views point into the parsed path
	struct SubAssetPath
	{
		std::string_view File = {};         // The parent file's path ("Assets/Models/Ship.glb")
		AssetType Kind = AssetType::None;   // Mesh, Material or Texture
		std::string_view Name = {};         // Everything after the kind folder: a name ("Hull") or "#<Index>"
		std::optional<uint32_t> Index = {}; // ParseSubAssetIndex(Name): set exactly for the index form
	};

	// True for the kinds a sub-asset can have: Mesh, Material and Texture
	bool IsSubAssetKind(AssetType type);
	// True when (leftKind, leftIndex) comes before (rightKind, rightIndex) in .meta order: by kind name ("Material" <
	// "Mesh" < "Texture"), then by index (§2.2)
	bool IsBeforeInMetaOrder(AssetType leftKind, uint32_t leftIndex, AssetType rightKind, uint32_t rightIndex);

	// Every reading of path as "<file>/<Kind>/<rest>", one per kind folder "Mesh", "Material" or "Texture" (exact case)
	// with a non-empty file before it and a non-empty rest after it, in order of position. A name may hold '/', so a
	// path can have several readings; the caller decides which file part names a registered file (AssetRegistry never
	// registers a file whose path is a directory of another one's, so at most one does).
	std::vector<SubAssetPath> ParseSubAssetPaths(std::string_view path);

	// The index of "#<Index>" in canonical decimal: '#' and 1 to 10 digits without a leading zero, at most 4294967295
	// ("#0", "#12", "#4294967295"); nullopt for any other text ("#", "#01", "#+1", "#4294967296", "Hull"), which is a
	// name
	std::optional<uint32_t> ParseSubAssetIndex(std::string_view text);
	// "#<index>" ("#4"): the identity of an unnamed or shared sub-asset (§2.3) and the last segment of its index path
	std::string FormatSubAssetIndex(uint32_t index);
	// "<file>/<Kind>/<last>" ("Assets/Models/Ship.glb/Mesh/Hull"); asserts IsSubAssetKind(kind)
	std::string MakeSubAssetPath(std::string_view file, AssetType kind, std::string_view last);

}
