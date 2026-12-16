#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The importer contract (Design/Assets.md §3.1, Arch D6, §9.2): an importer turns the bytes of one source file, its
// dependency files, its import settings and its final sub-asset table into cooked products and diagnostics. Importers
// are pure: equal source bytes, dependency bytes, settings and sub-asset tables give equal diagnostics and equal
// product bytes, so a product's cook key (Onyx/Asset/CookKey.h) names its bytes. They never throw (their decoders are
// C libraries; AssetCooker catches std::bad_alloc) and never assert on data: every problem with the data is an
// AssetDiagnostic, whose Pointer is an RFC 6901 pointer into the glTF JSON when one applies. They read no file system,
// VFS, clock or global state. The concrete importers are GltfImporter, ImageImporter, EnvironmentImporter,
// AudioClipImporter, FontImporter and ScriptImporter; OnyxTools/Cook/AssetCooker.h runs them.
namespace Onyx {

	// One file of a source's dependency list (§5) as an importer receives it
	struct ImportFile
	{
		std::string Path = {};            // Project path, as FindGltfDependencies lists it ("Assets/Models/Ship.bin")
		std::optional<Buffer> Bytes = {}; // The whole file, at most MaxSourceFileSize bytes; nullopt when it is missing
	};

	// Everything an importer reads (§3.1). Owns its bytes; a value that the caller keeps alive across ListSubAssets and
	// Import.
	struct ImportSource
	{
		// Project path of the source ("Assets/Models/Ship.gltf"). It names the source in diagnostics and is the base
		// that a glTF's relative URIs resolve against (cgltf's gltf_path), as FindGltfDependencies resolves them, so
		// each Files path is the one the importer looks up. Products never depend on it (§5: paths are no key input).
		std::string Path = {};
		Buffer Bytes = {};       // The whole source file, at most MaxSourceFileSize bytes
		AssetHandle Handle = {}; // The source's handle, the parent of its sub-assets; products never depend on it (§5)
		// The alternative of the importer's source type (GetDefaultImportSettings shows which); a different one is a
		// programmer error (asserted)
		ImportSettings Settings = {};
		// FindGltfDependencies(Bytes, Path) in its order, each with its bytes: the only other files an importer reads.
		// Empty for every type but Model.
		std::vector<ImportFile> Files = {};
	};

	// Receives the products of one import as soon as each is ready, so memory stays bounded: CookSource's sink
	// (OnyxTools/Cook/AssetCooker.h) streams each product to its staged temporary file. Implemented by that sink and by
	// tests. Called on the importing thread only.
	class IProductSink
	{
	public:
		virtual ~IProductSink() = default;

		// Takes product (type, index): (the source's type, 0) for the file's own product, else (Kind, Index) of a
		// sub-asset of the final table. Importers write in ascending (Type, Index) order, AssetType by value, and
		// each product once; cookedBytes is the whole cooked file of OnyxTools/Cook/CookedWriters.h, moved in. An
		// error (an IOError while staging the product) ends the import: Import reports it as an Error diagnostic
		// naming the source and returns Succeeded false, so the cook publishes nothing.
		virtual Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) = 0;
	};

	// Imports one source type. Pure and stateless, so one instance serves any number of sources; main thread in v1
	// (Arch §6), and any thread is safe because nothing is shared. Never throws, and logs nothing: problems are
	// diagnostics, which reach the log through the caller's report (§10).
	class IAssetImporter
	{
	public:
		virtual ~IAssetImporter() = default;

		// The source type this importer reads: Model, Texture, Environment, AudioClip, Font or Script
		virtual AssetType GetSourceType() const = 0;
		// The sub-assets the source defines, each (Kind, Index) once, in ascending (Kind, Index) order, Kind by
		// AssetType value as for IProductSink::Write (glTF: read from the JSON only, without buffers or images). Empty
		// for the single-product types. ParseError naming
		// source.Path, with the JSON Pointer when there is one, when the source cannot be parsed far enough to list
		// them or exceeds a §10 limit (MaxSubAssets, MaxGltfNodes, MaxSourceFileSize); the cook reports that error as
		// an Error diagnostic.
		virtual Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const = 0;
		// Validates source and cooks every product with the final handle table subAssets (§2.3: ListSubAssets' entries
		// with their matched handles, MatchSubAssets' Records, in .meta order), writing each product to sink.
		// Diagnostics name source.Path, or a dependency's path for a problem in that file. ImportResult::Succeeded is
		// false exactly when Diagnostics holds an Error; the importer may stop at the first error, and the caller
		// decides what becomes of the products written before it (CookSource publishes nothing of an import that
		// raised an Error, a sink's included, and discards every product staged before it: a cook is all-or-nothing
		// as to import errors, OnyxTools/Cook/AssetCooker.h).
		virtual ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const = 0;
	};

}
