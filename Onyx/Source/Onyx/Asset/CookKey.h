#pragma once

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Cook-cache keys (Design/Assets.md §5, Arch D6, §9.2): every input that can change a product's bytes is in its key,
// so a changed input misses the cache, while paths, the .meta file's own bytes and the source's handle are not inputs
// (moves and line-ending changes keep the cache). The editor and the player compute the same keys.
namespace Onyx {

	// A SHA-256 digest: Core's SHA256::Finalize result
	using Digest256 = std::array<std::byte, 32>;

	// The cook-key layout version: item 1 of the §5 byte sequence; bump it when the sequence changes
	inline constexpr uint32_t CookKeyLayoutVersion = 1;

	// The inputs of one product's key (§5)
	struct CookKeyInputs
	{
		AssetType ProductType = AssetType::None;
		uint32_t ProductIndex = 0;    // 0 for the file's own product; the sub-asset Index otherwise
		uint32_t ImporterVersion = 0; // GetImporterVersion of the source's type
		uint32_t FormatVersion = 0;   // GetCookedFormatVersion of the product's type
		// The WriteJSON texts of the .meta "Importer" object and "SubAssets" array ("[]" when empty), each without
		// the final newline
		std::string CanonicalSettings = {};
		std::string CanonicalSubAssets = {};
		std::vector<std::optional<Digest256>> Sources = {}; // The file, then its dependencies; nullopt = missing
	};

	// A cache entry's name: ToHex(key), 64 lowercase hex digits, is the file stem of "<key><extension>"
	using CookKey = Digest256;

	// SHA-256 over exactly (integers little-endian): "OnyxCookKey" and a 0 byte, u32 CookKeyLayoutVersion; u32
	// ProductType, u32 ProductIndex; u32 ImporterVersion, u32 FormatVersion; u64 length + CanonicalSettings; u64 length
	// + CanonicalSubAssets; u32 source count, then per source u8 1 + its 32 bytes, or u8 0 when missing. Pure; any
	// thread.
	CookKey ComputeCookKey(const CookKeyInputs& inputs);

	// The key inputs of product (productType, productIndex) of the source described by meta, whose source digests
	// (the file, then FindGltfDependencies' list) are sources: the versions of CookedFormats.h for meta.AssetType and
	// productType, and the canonical text of SerializeAssetMeta's "Importer" and "SubAssets". Asserts that meta's type
	// is cooked and that productType has a cooked format. Pure; any thread.
	CookKeyInputs MakeCookKeyInputs(const AssetMeta& meta, AssetType productType, uint32_t productIndex,
		std::vector<std::optional<Digest256>> sources);

	// The project paths of a .gltf or .glb source's external files, in buffers[] then images[] order, de-duplicated,
	// so the cook key covers every byte the importer reads (A5). Bounded and non-throwing: checks the .glb header and
	// chunk bounds, pre-scans the JSON depth (at most 64), skips data: URIs, percent-decodes like cgltf_decode_uri and
	// resolves each URI against sourcePath's folder. Errors name sourcePath and carry the JSON Pointer
	// ("/buffers/0/uri"): PathOutsideProject for a URI that could leave the folder tree (a ".." segment, an absolute
	// path, a "://" URL; asset.import reports this code), ParseError for malformed content and for a resolved path
	// that fails ValidateProjectPath otherwise. Pure; any thread.
	Result<std::vector<std::string>> FindGltfDependencies(const Buffer& source, std::string_view sourcePath);

}
