#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace Onyx {

	namespace {

		// Design/Assets.md §2.2's Model example: parent 8f3a6c1e2b4d5f70 and its sub-assets in .meta order
		constexpr AssetHandle ShipHandle = AssetHandle(0x8f3a6c1e2b4d5f70);

		std::vector<SubAssetRecord> GetShipRecords()
		{
			return {
				{ .Handle = AssetHandle(0xbe8d73ba35f9fef5), .Kind = AssetType::Material, .Index = 0, .Name = "Wood" },
				{ .Handle = AssetHandle(0xae7b8d32da1f0fff), .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
				{ .Handle = AssetHandle(0x22cef15cb85f3a7d), .Kind = AssetType::Mesh, .Index = 1, .Name = "Mast" },
				{ .Handle = AssetHandle(0x7eae51859a74ba89),
					.Kind = AssetType::Texture,
					.Index = 0,
					.Name = "Wood_BaseColor" },
				{ .Handle = AssetHandle(0x5b3a7cfab576912f),
					.Kind = AssetType::Texture,
					.Index = 3,
					.Name = "Wood_Normal" },
			};
		}

		std::vector<SubAssetDescriptor> ToDescriptors(const std::vector<SubAssetRecord>& records)
		{
			std::vector<SubAssetDescriptor> descriptors;
			descriptors.reserve(records.size());
			for (const SubAssetRecord& record : records)
				descriptors.push_back({ .Kind = record.Kind, .Index = record.Index, .Name = record.Name });
			return descriptors;
		}

		bool IsNeverTaken(AssetHandle)
		{
			return false;
		}

		// The record of (kind, index) in match; a failed check when there is none
		SubAssetRecord FindRecord(const SubAssetMatch& match, AssetType kind, uint32_t index)
		{
			for (const SubAssetRecord& record : match.Records)
			{
				if (record.Kind == kind && record.Index == index)
					return record;
			}
			FAIL_CHECK("No record of kind ", GetAssetTypeName(kind), " and index ", index);
			return {};
		}

		// The change of handle in match; a failed check when there is none
		SubAssetChange FindChange(const SubAssetMatch& match, AssetHandle handle)
		{
			for (const SubAssetChange& change : match.Changes)
			{
				if (change.Handle == handle)
					return change;
			}
			FAIL_CHECK("No change of handle ", handle.ToString());
			return {};
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("SubAssets: reordered nodes keep every handle" * OX_TEST_PENDING("3.1"))
		{
			// Reordering a glTF's nodes leaves its mesh, material and image tables alone, so the importer finds the
			// recorded entries again, and every one is kept
			const std::vector<SubAssetRecord> recorded = GetShipRecords();
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, ToDescriptors(recorded), IsNeverTaken);
			REQUIRE(match.Records.size() == recorded.size());
			REQUIRE(match.Changes.size() == recorded.size());
			for (size_t entry = 0; entry < recorded.size(); ++entry)
			{
				CAPTURE(entry);
				CHECK(match.Records[entry].Handle == recorded[entry].Handle);
				CHECK(match.Records[entry].Kind == recorded[entry].Kind);
				CHECK(match.Records[entry].Index == recorded[entry].Index);
				CHECK(match.Records[entry].Name == recorded[entry].Name);
				CHECK(match.Changes[entry].Status == SubAssetStatus::Kept);
				CHECK(match.Changes[entry].Path.empty());
			}
		}

		TEST_CASE("SubAssets: a renamed mesh keeps its handle by index" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<SubAssetRecord> recorded = GetShipRecords();
			std::vector<SubAssetDescriptor> found = ToDescriptors(recorded);
			found[1].Name = "Keel";
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, found, IsNeverTaken);
			const SubAssetRecord keel = FindRecord(match, AssetType::Mesh, 0);
			CHECK(keel.Handle == AssetHandle(0xae7b8d32da1f0fff));
			CHECK(keel.Name == "Keel");
			const SubAssetChange change = FindChange(match, keel.Handle);
			CHECK(change.Status == SubAssetStatus::Renamed);
			CHECK(change.Name == "Keel");
			CHECK(change.PreviousName == "Hull");
			CHECK(change.PreviousIndex == 0);
		}

		TEST_CASE("SubAssets: reordered, uniquely named meshes keep their handles" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<SubAssetRecord> recorded = GetShipRecords();
			std::vector<SubAssetDescriptor> found = ToDescriptors(recorded);
			found[1].Index = 1; // Hull
			found[2].Index = 0; // Mast
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, found, IsNeverTaken);
			const SubAssetRecord mast = FindRecord(match, AssetType::Mesh, 0);
			const SubAssetRecord hull = FindRecord(match, AssetType::Mesh, 1);
			CHECK(mast.Name == "Mast");
			CHECK(mast.Handle == AssetHandle(0x22cef15cb85f3a7d));
			CHECK(hull.Name == "Hull");
			CHECK(hull.Handle == AssetHandle(0xae7b8d32da1f0fff));
			const SubAssetChange change = FindChange(match, hull.Handle);
			CHECK(change.Status == SubAssetStatus::Reindexed);
			CHECK(change.Index == 1);
			CHECK(change.PreviousIndex == 0);

			// The table stays in .meta order: Kind name, then Index
			REQUIRE(match.Records.size() == 5);
			CHECK(match.Records[1].Handle == mast.Handle);
			CHECK(match.Records[2].Handle == hull.Handle);
		}

		TEST_CASE("SubAssets: duplicate names fall back to index" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<SubAssetRecord> recorded = {
				{ .Handle = AssetHandle(0x5a11000000000002), .Kind = AssetType::Mesh, .Index = 2, .Name = "Sail" },
				{ .Handle = AssetHandle(0x5a11000000000003), .Kind = AssetType::Mesh, .Index = 3, .Name = "Sail" },
			};
			// The found names are shared too, so neither name decides: each index keeps its handle
			const std::vector<SubAssetDescriptor> found = {
				{ .Kind = AssetType::Mesh, .Index = 2, .Name = "Sail" },
				{ .Kind = AssetType::Mesh, .Index = 3, .Name = "Sail" },
			};
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, found, IsNeverTaken);
			CHECK(FindRecord(match, AssetType::Mesh, 2).Handle == AssetHandle(0x5a11000000000002));
			CHECK(FindRecord(match, AssetType::Mesh, 3).Handle == AssetHandle(0x5a11000000000003));

			// A name that is unique in found but not in recorded matches by index as well
			const std::vector<SubAssetDescriptor> renamed = {
				{ .Kind = AssetType::Mesh, .Index = 2, .Name = "Sail" },
				{ .Kind = AssetType::Mesh, .Index = 3, .Name = "Jib" },
			};
			const SubAssetMatch renamedMatch = MatchSubAssets(ShipHandle, recorded, renamed, IsNeverTaken);
			CHECK(FindRecord(renamedMatch, AssetType::Mesh, 2).Handle == AssetHandle(0x5a11000000000002));
			CHECK(FindRecord(renamedMatch, AssetType::Mesh, 3).Handle == AssetHandle(0x5a11000000000003));
			CHECK(FindChange(renamedMatch, AssetHandle(0x5a11000000000003)).Status == SubAssetStatus::Renamed);
		}

		TEST_CASE("SubAssets: added and vanished entries are reported" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<SubAssetRecord> recorded = GetShipRecords();
			std::vector<SubAssetDescriptor> found = ToDescriptors(recorded);
			found.erase(found.begin() + 2); // Mast vanishes
			found.push_back({ .Kind = AssetType::Mesh, .Index = 2, .Name = "Rudder" });
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, found, IsNeverTaken);

			const AssetHandle rudder = ComputeSubAssetHandle(ShipHandle, AssetType::Mesh, "Rudder", 0);
			CHECK(FindRecord(match, AssetType::Mesh, 2).Handle == rudder);
			CHECK(FindChange(match, rudder).Status == SubAssetStatus::Added);
			const SubAssetChange mast = FindChange(match, AssetHandle(0x22cef15cb85f3a7d));
			CHECK(mast.Status == SubAssetStatus::Vanished);
			CHECK(mast.Name == "Mast");

			// The found entries come first in .meta order, then the vanished ones
			REQUIRE(match.Records.size() == 5);
			REQUIRE(match.Changes.size() == 6);
			CHECK(match.Changes.back().Handle == AssetHandle(0x22cef15cb85f3a7d));
		}

		TEST_CASE("SubAssets: first-import handles equal the section 2.2 example values" * OX_TEST_PENDING("3.1"))
		{
			const std::vector<SubAssetRecord> expected = GetShipRecords();
			for (const SubAssetRecord& record : expected)
			{
				CAPTURE(record.Name);
				CHECK(ComputeSubAssetHandle(ShipHandle, record.Kind, record.Name, 0) == record.Handle);
			}

			// A first import (nothing recorded) assigns exactly those handles, every entry Added
			const SubAssetMatch match = MatchSubAssets(ShipHandle, {}, ToDescriptors(expected), IsNeverTaken);
			REQUIRE(match.Records.size() == expected.size());
			for (size_t entry = 0; entry < expected.size(); ++entry)
			{
				CAPTURE(entry);
				CHECK(match.Records[entry].Handle == expected[entry].Handle);
				CHECK(match.Changes[entry].Status == SubAssetStatus::Added);
			}

			// An empty or shared name uses "#<Index>" as its identity
			const std::vector<SubAssetDescriptor> unnamed = { { .Kind = AssetType::Mesh, .Index = 4, .Name = "" } };
			const SubAssetMatch unnamedMatch = MatchSubAssets(ShipHandle, {}, unnamed, IsNeverTaken);
			REQUIRE(unnamedMatch.Records.size() == 1);
			CHECK(unnamedMatch.Records[0].Handle == ComputeSubAssetHandle(ShipHandle, AssetType::Mesh, "#4", 0));
		}

		TEST_CASE("SubAssets: the salt skips taken values and every handle is at least FirstGenerated"
			* OX_TEST_PENDING("3.1"))
		{
			const AssetHandle unsalted = ComputeSubAssetHandle(ShipHandle, AssetType::Mesh, "Hull", 0);
			const AssetHandle firstSalt = ComputeSubAssetHandle(ShipHandle, AssetType::Mesh, "Hull", 1);
			const AssetHandle secondSalt = ComputeSubAssetHandle(ShipHandle, AssetType::Mesh, "Hull", 2);
			CHECK(unsalted != firstSalt);
			CHECK(firstSalt != secondSalt);

			// Handles that the registry holds for other assets are skipped in salt order
			const std::set<AssetHandle> taken = { unsalted, firstSalt };
			const std::vector<SubAssetDescriptor> found = { { .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" } };
			const SubAssetMatch match =
				MatchSubAssets(ShipHandle, {}, found, [&taken](AssetHandle handle) { return taken.contains(handle); });
			REQUIRE(match.Records.size() == 1);
			CHECK(match.Records[0].Handle == secondSalt);

			// No assigned handle is ever reserved. The salt's branch for a value below FirstGenerated needs an FNV
			// output below 0x10000 (about 2^-48), so no input reaches it and review covers it; this checks the result.
			const std::vector<SubAssetRecord> records = GetShipRecords();
			const SubAssetMatch all =
				MatchSubAssets(AssetHandle(AssetHandle::FirstGenerated), {}, ToDescriptors(records), IsNeverTaken);
			for (const SubAssetRecord& record : all.Records)
				CHECK(record.Handle.GetValue() >= AssetHandle::FirstGenerated);
		}

		TEST_CASE(
			"SubAssets: null, reserved and repeated recorded handles get first-import handles" * OX_TEST_PENDING("3.1"))
		{
			// A .meta may hold such handles (DeserializeAssetMeta reads them as written, Design/Assets.md §2.2). The
			// match counts those recorded entries as absent instead of asserting, so each of their found entries is
			// Added with its first-import handle, and nothing is reported as vanished.
			const std::vector<SubAssetRecord> expected = GetShipRecords();
			const AssetHandle hull = expected[1].Handle;
			std::vector<SubAssetRecord> recorded = expected;
			recorded[0].Handle = AssetHandle();       // Material Wood: null
			recorded[2].Handle = hull;                // Mesh Mast: repeats the handle of Hull, the earlier entry
			recorded[3].Handle = AssetHandle(0x1234); // Texture Wood_BaseColor: reserved
			const SubAssetMatch match = MatchSubAssets(ShipHandle, recorded, ToDescriptors(expected), IsNeverTaken);

			REQUIRE(match.Records.size() == expected.size());
			REQUIRE(match.Changes.size() == expected.size());
			CHECK(FindRecord(match, AssetType::Mesh, 0).Handle == hull);
			CHECK(FindChange(match, hull).Status == SubAssetStatus::Kept);
			CHECK(FindRecord(match, AssetType::Texture, 3).Handle == expected[4].Handle);
			CHECK(FindChange(match, expected[4].Handle).Status == SubAssetStatus::Kept);
			for (const size_t entry : { size_t{ 0 }, size_t{ 2 }, size_t{ 3 } })
			{
				// The first-import handles of the absent entries are the section 2.2 example values
				const SubAssetRecord& record = expected[entry];
				CAPTURE(record.Name);
				CHECK(FindRecord(match, record.Kind, record.Index).Handle == record.Handle);
				CHECK(FindChange(match, record.Handle).Status == SubAssetStatus::Added);
			}
		}
	}

}
