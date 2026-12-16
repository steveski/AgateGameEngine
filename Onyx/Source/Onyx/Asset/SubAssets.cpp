#include "oxpch.h"

#include "Onyx/Asset/SubAssets.h"

#include "Onyx/Asset/Internal/SubAssetPath.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Reflection.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr size_t Unmatched = std::numeric_limits<size_t>::max();

		// How often a name occurs among entries of one kind, and the last entry that holds it
		struct NameUse
		{
			size_t Count = 0;
			size_t Entry = 0;
		};

		using NameUses = std::map<std::pair<AssetType, std::string_view>, NameUse>;

		// The positions 0 to count - 1 ordered by the (Kind, Index) that getKey reads, in .meta order; stable, so equal
		// keys keep their order
		template<typename GetKey>
		std::vector<size_t> SortInMetaOrder(size_t count, const GetKey& getKey)
		{
			std::vector<size_t> order(count);
			std::iota(order.begin(), order.end(), size_t{ 0 });
			std::stable_sort(order.begin(), order.end(), [&getKey](size_t left, size_t right) {
				const auto [leftKind, leftIndex] = getKey(left);
				const auto [rightKind, rightIndex] = getKey(right);
				return Utils::IsBeforeInMetaOrder(leftKind, leftIndex, rightKind, rightIndex);
			});
			return order;
		}

	}

	template<>
	void DescribeType(TypeBuilder<SubAssetRecord>& type)
	{
		type.Name("SubAssetRecord")
			.Documentation("One sub-asset of a source file and the handle that stays with it across re-imports.");
		type.Field("Handle", &SubAssetRecord::Handle,
				"The sub-asset's handle; a scan re-keys a null or reserved one (below 0x10000).")
			.Required();
		type.Field("Kind", &SubAssetRecord::Kind, "Mesh, Material or Texture.").Required();
		type.Field("Index", &SubAssetRecord::Index,
				"The glTF mesh or material index (4294967295 for the default material), or 2 × image index + 0 for "
				"SRGB and 1 for Linear for a texture.")
			.Required();
		type.Field("Name", &SubAssetRecord::Name, "The glTF name; may be empty.").Required();
		type.Constraint("Kind must be Mesh, Material or Texture.", { "Kind" },
			[](const SubAssetRecord& record) { return Utils::IsSubAssetKind(record.Kind); });
	}

	AssetHandle ComputeSubAssetHandle(AssetHandle parent, AssetType kind, std::string_view identity, uint32_t salt)
	{
		FNV1a64 hash;
		hash.UpdateUInt64(parent.GetValue());
		hash.UpdateString(GetAssetTypeName(kind));
		hash.UpdateString(identity);
		if (salt != 0)
			hash.UpdateUInt32(salt);
		return AssetHandle(hash.GetHash());
	}

	SubAssetMatch MatchSubAssets(AssetHandle parent, std::span<const SubAssetRecord> recorded,
		std::span<const SubAssetDescriptor> found, const std::function<bool(AssetHandle handle)>& isTaken)
	{
		// What readers exclude already: importers list each (Kind, Index) once, and tables hold sub-asset kinds only
		std::set<std::pair<AssetType, uint32_t>> foundKeys;
		for (const SubAssetDescriptor& entry : found)
		{
			OX_CORE_ASSERT(Utils::IsSubAssetKind(entry.Kind),
				"A found sub-asset has the kind {}, not Mesh, Material or Texture", GetAssetTypeName(entry.Kind));
			const bool isNewKey = foundKeys.emplace(entry.Kind, entry.Index).second;
			OX_CORE_ASSERT(isNewKey, "The found sub-asset {} #{} repeats", GetAssetTypeName(entry.Kind), entry.Index);
		}
		for (const SubAssetRecord& entry : recorded)
		{
			OX_CORE_ASSERT(Utils::IsSubAssetKind(entry.Kind),
				"A recorded sub-asset has the kind {}, not Mesh, Material or Texture", GetAssetTypeName(entry.Kind));
		}

		// A recorded entry whose handle is null, reserved or an earlier entry's counts as absent (§2.3)
		std::vector<size_t> present;
		std::set<AssetHandle> recordedHandles;
		for (size_t entry = 0; entry < recorded.size(); ++entry)
		{
			const AssetHandle handle = recorded[entry].Handle;
			if (handle.GetValue() >= AssetHandle::FirstGenerated && recordedHandles.insert(handle).second)
				present.push_back(entry);
		}

		NameUses recordedNames;
		for (const size_t entry : present)
		{
			if (recorded[entry].Name.empty())
				continue;
			NameUse& use = recordedNames[{ recorded[entry].Kind, recorded[entry].Name }];
			++use.Count;
			use.Entry = entry;
		}
		NameUses foundNames;
		for (size_t entry = 0; entry < found.size(); ++entry)
		{
			if (found[entry].Name.empty())
				continue;
			NameUse& use = foundNames[{ found[entry].Kind, found[entry].Name }];
			++use.Count;
			use.Entry = entry;
		}

		// foundMatches[f] is the recorded entry that found entry f keeps the handle of, or Unmatched
		std::vector<size_t> foundMatches(found.size(), Unmatched);
		std::vector<SubAssetStatus> statuses(found.size(), SubAssetStatus::Added);
		std::vector<bool> isRecordedMatched(recorded.size(), false);

		// (1) By (Kind, Name), where the name is non-empty and unique among the entries of its kind in both sets
		for (const auto& [key, foundUse] : foundNames)
		{
			const auto recordedUse = recordedNames.find(key);
			if (foundUse.Count != 1 || recordedUse == recordedNames.end() || recordedUse->second.Count != 1)
				continue;
			const size_t recordedEntry = recordedUse->second.Entry;
			foundMatches[foundUse.Entry] = recordedEntry;
			isRecordedMatched[recordedEntry] = true;
			const bool isSameIndex = recorded[recordedEntry].Index == found[foundUse.Entry].Index;
			statuses[foundUse.Entry] = isSameIndex ? SubAssetStatus::Kept : SubAssetStatus::Reindexed;
		}

		// (2) The rest by (Kind, Index); a (Kind, Index) that the recorded entries repeat goes to the first of them
		std::multimap<std::pair<AssetType, uint32_t>, size_t> recordedByIndex;
		for (const size_t entry : present)
		{
			if (!isRecordedMatched[entry])
				recordedByIndex.emplace(std::pair(recorded[entry].Kind, recorded[entry].Index), entry);
		}
		for (size_t entry = 0; entry < found.size(); ++entry)
		{
			if (foundMatches[entry] != Unmatched)
				continue;
			// Equal keys keep their insertion order, so the lower bound is the first recorded entry of the key
			const std::pair key(found[entry].Kind, found[entry].Index);
			const auto candidate = recordedByIndex.lower_bound(key);
			if (candidate == recordedByIndex.end() || candidate->first != key)
				continue;
			const size_t recordedEntry = candidate->second;
			recordedByIndex.erase(candidate);
			foundMatches[entry] = recordedEntry;
			isRecordedMatched[recordedEntry] = true;
			const bool isSameName = recorded[recordedEntry].Name == found[entry].Name;
			statuses[entry] = isSameName ? SubAssetStatus::Kept : SubAssetStatus::Renamed;
		}

		// (3) First-import handles for the remaining found entries, in .meta order. The handles of present recorded
		// entries, kept or vanishing, count as used, so a new entry never takes over a vanished one's references.
		std::set<AssetHandle> used;
		for (const size_t entry : present)
			used.insert(recorded[entry].Handle);
		const std::vector<size_t> foundOrder = SortInMetaOrder(
			found.size(), [&found](size_t entry) { return std::pair(found[entry].Kind, found[entry].Index); });
		std::vector<AssetHandle> handles(found.size());
		for (const size_t entry : foundOrder)
		{
			const SubAssetDescriptor& descriptor = found[entry];
			if (foundMatches[entry] != Unmatched)
			{
				handles[entry] = recorded[foundMatches[entry]].Handle;
				continue;
			}
			const auto nameUse = foundNames.find({ descriptor.Kind, descriptor.Name });
			const bool isNameIdentity = nameUse != foundNames.end() && nameUse->second.Count == 1;
			const std::string identity =
				isNameIdentity ? descriptor.Name : Utils::FormatSubAssetIndex(descriptor.Index);
			// Ends: the registry and this match hold finitely many handles, and each salt gives a new FNV-1a value
			uint32_t salt = 0;
			AssetHandle handle = ComputeSubAssetHandle(parent, descriptor.Kind, identity, salt);
			while (handle.GetValue() < AssetHandle::FirstGenerated || isTaken(handle) || used.contains(handle))
				handle = ComputeSubAssetHandle(parent, descriptor.Kind, identity, ++salt);
			used.insert(handle);
			handles[entry] = handle;
		}

		SubAssetMatch match;
		match.Records.reserve(found.size());
		match.Changes.reserve(found.size() + present.size());
		for (const size_t entry : foundOrder)
		{
			const SubAssetDescriptor& descriptor = found[entry];
			match.Records.push_back(SubAssetRecord{ .Handle = handles[entry],
				.Kind = descriptor.Kind,
				.Index = descriptor.Index,
				.Name = descriptor.Name });
			const size_t recordedEntry = foundMatches[entry];
			const bool isMatched = recordedEntry != Unmatched;
			match.Changes.push_back(SubAssetChange{ .Path = {},
				.Handle = handles[entry],
				.Kind = descriptor.Kind,
				.Index = descriptor.Index,
				.Name = descriptor.Name,
				.PreviousIndex = isMatched ? recorded[recordedEntry].Index : descriptor.Index,
				.PreviousName = isMatched ? recorded[recordedEntry].Name : descriptor.Name,
				.Status = statuses[entry] });
		}

		// (4) The remaining present recorded entries vanish, reported in .meta order after the found entries
		std::vector<size_t> vanished;
		for (const size_t entry : present)
		{
			if (!isRecordedMatched[entry])
				vanished.push_back(entry);
		}
		std::stable_sort(vanished.begin(), vanished.end(), [&recorded](size_t left, size_t right) {
			return Utils::IsBeforeInMetaOrder(
				recorded[left].Kind, recorded[left].Index, recorded[right].Kind, recorded[right].Index);
		});
		for (const size_t entry : vanished)
		{
			const SubAssetRecord& record = recorded[entry];
			match.Changes.push_back(SubAssetChange{ .Path = {},
				.Handle = record.Handle,
				.Kind = record.Kind,
				.Index = record.Index,
				.Name = record.Name,
				.PreviousIndex = record.Index,
				.PreviousName = record.Name,
				.Status = SubAssetStatus::Vanished });
		}
		return match;
	}

}
