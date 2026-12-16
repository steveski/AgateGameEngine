#pragma once

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The staging half of CookSource (Design/Assets.md §3.1, §5; docs/Decisions.md R-a and 3.amend-5's Q-f): every product
// that an importer writes goes to an AtomicFileWriter temporary file beside its cache entry, named by its cook key, and
// that file is closed as soon as the product is written, so a cook holds one product file open however many products it
// stages. Publishing the staged products is CookSource's. Private to OnyxTools' Cook area (Arch D28); one instance per
// cook, used on one thread.
namespace Onyx::Utils {

	// One product that StagingSink staged: written and closed, not yet published
	struct StagedProduct
	{
		AssetType Type = AssetType::None; // The source's type for its own product, else the sub-asset's Kind
		uint32_t Index = 0;               // 0 for the source's own product, else the sub-asset's Index
		std::string Name = {};            // The sub-asset's name (may be empty); empty for the source's own product
		AssetHandle Handle = {};          // The source's handle for its own product, else the sub-asset's
		CookKey Key = {};                 // MakeCookKeyInputs' key of the product (§5)
		std::string File = {};            // The entry: <outputDirectory>/<ToHex(Key)><GetCookedExtension(Type)>
		// The closed temporary file beside File, which Commit publishes; destroyed before Commit, it removes the file
		Scope<AtomicFileWriter> Writer = {};
	};

	// The cook-key sources of source (§5): the SHA-256 digest of source.Bytes, then that of each Files entry in its
	// order, nullopt for a missing one. Pure; any thread.
	std::vector<std::optional<Digest256>> ComputeSourceDigests(const ImportSource& source);

	// The IProductSink of a cook: stages each product of the source that meta describes in outputDirectory. meta holds
	// the key inputs, the source's type and import settings and the matched sub-asset table (its handle is no key
	// input), and sources the digests of ComputeSourceDigests. The source's type must be cooked, which excludes Font
	// and Script (asserted): their importers write no product.
	class StagingSink final : public IProductSink
	{
	public:
		StagingSink(AssetMeta meta, std::vector<std::optional<Digest256>> sources, std::string_view outputDirectory);

		// Stages product (type, index): computes its key, creates the temporary file of its entry with
		// AtomicFileWriter::Create, writes cookedBytes and closes it. The product is (the source's type, 0) or a
		// sub-asset of meta's table, and products come in ascending (Type, Index) order, AssetType by value, each once
		// (IAssetImporter's contract, asserted). A failed step is an IOError naming the product and the entry, after
		// which the product's temporary file is gone; every later Write returns that error again and stages nothing.
		Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) override;

		// True once a Write has failed
		bool HasFailed() const { return m_Failure.has_value(); }
		// The products staged so far, in the order they were written; the caller publishes or destroys them
		std::vector<StagedProduct>& GetProducts() { return m_Products; }
	private:
		// The record of sub-asset (kind, index) in the table; nullptr when the table has none
		const SubAssetRecord* FindSubAsset(AssetType kind, uint32_t index) const;
		// The position of the table's entry entryIndex in the order of the products
		uint64_t GetEntryOrder(size_t entryIndex) const;
		// The cook key of product (type, index)
		CookKey ComputeKey(AssetType type, uint32_t index);
	private:
		AssetMeta m_Meta;
		std::vector<std::optional<Digest256>> m_Sources;
		std::string m_OutputDirectory;
		// The indices of the table's entries ordered by (Kind value, Index), the order of the products, for the
		// lookups of Write
		std::vector<size_t> m_ProductOrder;
		// MakeCookKeyInputs' inputs of the last product type that Write keyed; only ProductIndex differs between the
		// products of one type, so the canonical .meta texts are written once per type rather than once per product
		std::optional<CookKeyInputs> m_KeyInputs;
		std::vector<StagedProduct> m_Products;
		std::optional<Error> m_Failure;
	};

}
