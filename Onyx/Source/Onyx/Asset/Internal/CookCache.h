#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	class AssetRegistry;

}

// The cook cache of a project directory (Design/Assets.md §5, §6): the entry paths, and the .meta mirror and product
// list that keys come from, plus what this process remembers about cooks (A12): the last cook or validation of each
// source file with the products that a successful cook did not publish, the digests of the fonts that a validation
// accepted (Q-c) and the glTF dependency lists of model sources. 3.1 never writes or deletes a cache entry; the cook
// function does. Module-private (Arch D28); main thread.
namespace Onyx::Utils {

	// One product of a cooked source (§5): the source's own, or one of its sub-assets'
	struct ProductID
	{
		AssetType Type = AssetType::None;
		uint32_t Index = 0; // 0 for the file's own product; the sub-asset Index otherwise

		bool operator==(const ProductID& other) const = default;
	};

	// "<projectDirectory>/.onyx/Cache/Cooked/<ToHex(key)><GetCookedExtension(productType)>", the entry that
	// AssetCooker publishes (§5). Asserts that productType has a cooked extension.
	std::string GetCookedEntryPath(std::string_view projectDirectory, const CookKey& key, AssetType productType);
	// The .meta that the registry mirrors for the registered file record file: its type, handle and settings, and
	// GetSubAssets as the sub-asset table
	AssetMeta MakeMetaMirror(const AssetRegistry& registry, const AssetMetadata& file);
	// The products of a cooked source that meta describes: (AssetType, 0), then each sub-asset's (Kind, Index) in
	// .meta order
	std::vector<ProductID> GetCookedProducts(const AssetMeta& meta);
	// The identity of a Font or Script validation (A12, Q-c): a SHA-256 over the file's digest (nullopt when it has
	// none) and the canonical text of its .meta Importer, so it changes exactly when one of them does
	Digest256 ComputeValidationIdentity(const std::optional<Digest256>& digest, const ImportSettings& importer);

	// The last cook or validation of one source file in this process
	struct CookAttempt
	{
		// The key inputs it ran with: the key of the source's own product (cooked types) or ComputeValidationIdentity
		// (Font, Script). nullopt after a successful cook that a read started and that rewrote the sub-asset table, a
		// key input that the registry learns only with the next scan, which then adopts the inputs it finds.
		std::optional<Digest256> Identity = {};
		bool Succeeded = false;
		std::vector<AssetDiagnostic> Diagnostics = {};
		// The products of the .meta table that a successful cook with Identity did not publish, such as the textures
		// of a glTF image that is missing or undecodable (Design/Assets.md §3.2): the same key inputs cook the same
		// products, so these stay unpublished until a key input changes. Empty until SetUnpublished.
		std::vector<ProductID> Unpublished = {};
	};

	// What one data source remembers about its cooks
	class CookCache
	{
	public:
		// The last attempt of source; nullptr when none is remembered
		const CookAttempt* FindAttempt(AssetHandle source) const;
		// True when the last attempt of source ran with identity, whatever its outcome
		bool HasAttempted(AssetHandle source, const Digest256& identity) const;
		// True when the last attempt of source failed with identity: A12's "not retried until an input changes"
		bool HasFailed(AssetHandle source, const Digest256& identity) const;
		// Remembers an attempt of source, replacing the previous one
		void RecordAttempt(AssetHandle source, CookAttempt attempt);
		// Sets the identity of the remembered attempt of source and forgets its unpublished products, which belong to
		// the identity it had; nothing when there is none
		void SetIdentity(AssetHandle source, const std::optional<Digest256>& identity);
		// Sets the unpublished products of the remembered attempt of source when it is a successful one with identity;
		// nothing otherwise
		void SetUnpublished(AssetHandle source, const Digest256& identity, std::vector<ProductID> products);
		// True when the last attempt of source succeeded with identity and did not publish product
		bool IsUnpublished(AssetHandle source, const Digest256& identity, const ProductID& product) const;
		// Reconciles the attempt of source with identity, the key inputs that a scan found: an attempt without known
		// inputs adopts them, and one made with other inputs is forgotten, so a failed cook runs again (A12) and the
		// diagnostics of a successful one, which no longer describe the source, give way to a cache hit's none
		void ReconcileAttempt(AssetHandle source, const Digest256& identity);
		// Forgets the attempts of every source for which keep returns false
		void PruneAttempts(const std::function<bool(AssetHandle source)>& keep);

		// True when a successful Font validation in this process read bytes with digest
		bool IsValidatedFont(const Digest256& digest) const;
		void AddValidatedFont(const Digest256& digest);

		// FindGltfDependencies' result for the model at path when its bytes had sourceDigest; nullptr when none is
		// remembered for these bytes
		const Result<std::vector<std::string>>* FindDependencies(
			std::string_view path, const Digest256& sourceDigest) const;
		void SetDependencies(
			std::string_view path, const Digest256& sourceDigest, Result<std::vector<std::string>> dependencies);
		// Forgets the dependency lists of every path for which keep returns false
		void PruneDependencies(const std::function<bool(std::string_view path)>& keep);
	private:
		struct DependencyList
		{
			Digest256 SourceDigest = {};
			Result<std::vector<std::string>> Dependencies = std::vector<std::string>();
		};

		std::map<AssetHandle, CookAttempt> m_Attempts;
		std::set<Digest256> m_ValidatedFonts;
		std::map<std::string, DependencyList, std::less<>> m_Dependencies;
	};

}
