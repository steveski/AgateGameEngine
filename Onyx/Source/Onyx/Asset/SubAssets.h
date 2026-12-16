#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/UUID.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Sub-assets of a glTF model and the rules that keep their handles stable across re-imports (Design/Assets.md §2.3,
// Arch §9.1). Kinds are Mesh (glTF mesh index), Material (glTF material index, or DefaultMaterialIndex for the glTF
// default material) and Texture (2 × image index + 0 for SRGB, 1 for Linear).
namespace Onyx {

	// One entry of a .meta "SubAssets" table; canonical keys Handle, Index, Kind, Name
	struct SubAssetRecord
	{
		// Never null or below AssetHandle::FirstGenerated in a table that MatchSubAssets wrote; a table read from a
		// .meta may hold either (DeserializeAssetMeta reads handles as written), and the scan re-keys it (§2.2)
		AssetHandle Handle = {};
		AssetType Kind = AssetType::None; // Mesh, Material or Texture
		uint32_t Index = 0;
		std::string Name = {}; // The glTF name; may be empty
	};

	// One sub-asset that an importer found in a source (IAssetImporter::ListSubAssets), before handles are assigned
	struct SubAssetDescriptor
	{
		AssetType Kind = AssetType::None; // Mesh, Material or Texture
		uint32_t Index = 0;
		std::string Name = {}; // May be empty
	};

	// The outcome of MatchSubAssets
	struct SubAssetMatch
	{
		// The new table: every found entry with its kept or first-import handle, in .meta order (Kind name, then Index)
		std::vector<SubAssetRecord> Records = {};
		// Every entry: the found ones in .meta order, then the vanished ones in .meta order. Path is empty: the
		// caller sets the parent's project path.
		std::vector<SubAssetChange> Changes = {};
	};

	// Reflected: the .meta "SubAssets" entries and the canonical cook-key input (§5)
	template<>
	void DescribeType(TypeBuilder<SubAssetRecord>& type);

	// The first-import handle (§2.3): Core's FNV1a64 over UpdateUInt64(parent), UpdateString(kind's name),
	// UpdateString(identity) and, only when salt is not 0, UpdateUInt32(salt). identity is the entry's name when that
	// is non-empty and unique among the source's entries of its kind, else "#<Index>". Pure; any thread.
	AssetHandle ComputeSubAssetHandle(AssetHandle parent, AssetType kind, std::string_view identity, uint32_t salt);

	// Re-import matching (§2.3), pure and deterministic: (1) (Kind, Name) where the name is non-empty and unique among
	// the entries of that kind in both recorded and found; (2) the rest by (Kind, Index); (3) the remaining found
	// entries get first-import handles, the salt counting up from 0 while the handle is below
	// AssetHandle::FirstGenerated, isTaken(handle) is true, or this match already uses it; (4) the remaining recorded
	// entries vanish. A recorded entry whose handle is null, below AssetHandle::FirstGenerated or equal to an earlier
	// recorded entry's counts as absent, so its found entry gets a first-import handle and is Added: a table read from
	// a .meta may hold such handles, and data never asserts. isTaken reports handles that the registry holds for
	// anything but parent's recorded sub-assets; it must be pure for the duration of the call. Asserts only what
	// readers already exclude: a kind other than Mesh, Material or Texture, and a (Kind, Index) that found holds
	// twice. Any thread.
	SubAssetMatch MatchSubAssets(AssetHandle parent, std::span<const SubAssetRecord> recorded,
		std::span<const SubAssetDescriptor> found, const std::function<bool(AssetHandle handle)>& isTaken);

}
