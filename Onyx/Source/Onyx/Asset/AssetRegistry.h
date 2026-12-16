#pragma once

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	struct DocumentMigrations;

	// The AssetRegistry.json document version (Type "AssetRegistry") that a pak carries (Design/Assets.md §9)
	inline constexpr uint32_t AssetRegistryFormatVersion = 1;

	// The handle and path index of every registered file, sub-asset and built-in (Design/Assets.md §2.4, Arch §9.1).
	// Owns its records; the pointers it returns stay valid until that record is replaced or removed or the registry is
	// destroyed. Paths compare as exact bytes; ordering never depends on hashing (Arch §14). Main thread only, asserted
	// outside Dist (§10).
	class AssetRegistry
	{
	public:
		AssetRegistry();
		~AssetRegistry();

		AssetRegistry(const AssetRegistry&) = delete;
		AssetRegistry& operator=(const AssetRegistry&) = delete;
		AssetRegistry(AssetRegistry&& other) noexcept;
		AssetRegistry& operator=(AssetRegistry&& other) noexcept;

		// The record of handle; nullptr when it is not registered
		const AssetMetadata* Find(AssetHandle handle) const;
		// The handle registered at path, as exact bytes: a file ("Assets/Models/Ship.glb"), a built-in
		// ("Builtin/Meshes/Cube") or a §2.3 sub-asset path ("Assets/Models/Ship.glb/Mesh/Hull",
		// ".../Mesh/#1"); a null handle when nothing matches or a sub-asset name is ambiguous
		AssetHandle FindByPath(std::string_view path) const;
		// The sub-asset of kind and index under parent; a null handle when there is none
		AssetHandle FindSubAsset(AssetHandle parent, AssetType kind, uint32_t index) const;
		// The sub-assets of parent in .meta order (Kind name, then Index); empty for a file without sub-assets
		std::vector<const AssetMetadata*> GetSubAssets(AssetHandle parent) const;
		// Every record: files and built-ins in path byte order, each file followed by its sub-assets in .meta order
		std::vector<const AssetMetadata*> GetAll() const;
		// The number of records, sub-assets and built-ins included
		size_t GetCount() const;

		// The registered file or built-in path that equals path under ProjectPathSet folding but differs in bytes
		// ("Assets/a.LUA" for "Assets/A.lua"): the hint of a failed lookup. nullopt when there is none, and for a path
		// that fails ValidateProjectPath, as for ProjectPathSet::FindEquivalent.
		std::optional<std::string> FindEquivalentPath(std::string_view path) const;
		// The path that resolves to handle under ResolveAssetReference: a file's or built-in's Path, or a sub-asset's
		// "<file>/<Kind>/<Name>" when that path passes ValidateProjectPath and FindByPath reads it back as handle (so
		// never for an empty name or one shared among its parent's entries of that kind), else
		// "<file>/<Kind>/#<Index>". Empty for an unregistered handle. Never written to documents (writers store
		// handles).
		std::string GetReferencePath(AssetHandle handle) const;

		// Registers metadata. InvalidArgument for a null handle, a None type, a path that fails ValidateProjectPath
		// or lies outside Assets/ and Builtin/, and a sub-asset whose parent is unknown, is itself a sub-asset or is
		// no Model (only a Model file has sub-assets, §2.1), whose Path differs from its parent's or whose type is not
		// Mesh, Material or Texture; Conflict for a registered handle, a registered (Kind, Index) under the parent,
		// and a file path that is registered, collides with a registered one under ProjectPathSet folding (also
		// through a directory), naming both spellings, or, in any spelling, equals the directory of a registered file
		// or lies below a registered file (§2.2), so a sub-asset path names one file. A failed Add changes nothing.
		Result<void> Add(AssetMetadata metadata);
		// Replaces the record of metadata.Handle after the checks of Add against every other record (NotFound when
		// the handle is not registered; its Parent must not change, InvalidArgument; a file that has sub-assets stays
		// a Model, InvalidArgument). A file's new Path moves its sub-assets with it. A failed Replace changes nothing.
		Result<void> Replace(AssetMetadata metadata);
		// Unregisters handle and, for a file, its sub-assets; nothing for an unknown handle
		void Remove(AssetHandle handle);
	private:
		struct Implementation; // Records and handle, path and folded-path indexes; defined by the implementation

		Scope<Implementation> m_Implementation;
	};

	// One entry of a pak's AssetRegistry.json (§9): a packed asset or sub-asset. Other files and built-ins are never
	// packed.
	struct AssetRegistryEntry
	{
		Onyx::AssetType AssetType = Onyx::AssetType::None;
		// The pak path of the runtime bytes: "Cooked/<SHA-256 of the bytes><ext>", or the file's own path (JSON
		// assets, scripts, fonts); an AudioClip's names its .oxclip clip info
		std::string Data = {};
		AssetHandle Handle = {};
		uint32_t Index = 0;           // A sub-asset's Index; 0 otherwise
		std::string Name = {};        // A sub-asset's name; empty for files
		AssetHandle Parent = {};      // Null unless a sub-asset
		std::string Path = {};        // The registry path ("Assets/..."); a sub-asset's is its parent's
		ImportSettings Settings = {}; // The .meta "Importer" of a file (only Stream matters at runtime); {} otherwise
	};

	// The version table of AssetRegistry.json (Type "AssetRegistry", CurrentVersion AssetRegistryFormatVersion; no
	// steps in v1). Lives until exit; any thread.
	const DocumentMigrations& GetAssetRegistryMigrations();
	// The AssetRegistry.json document of entries, "Assets" sorted by Path bytes, then AssetType name, then Index (the
	// .meta order of sub-assets); WriteJSON gives the canonical text that the exporter packs. Pure; any thread.
	JSON SerializeAssetRegistryDocument(std::span<const AssetRegistryEntry> entries);
	// Reads a parsed AssetRegistry.json strictly: MigrateDocument (ParseError, VersionTooNew), then every key with its
	// JSON Pointer ("/Assets/4/Handle"). ParseError for an unknown, missing or ill-typed key, a None or Other type, a
	// Handle below AssetHandle::FirstGenerated (null, built-in or reserved: built-ins are never packed) or one that
	// repeats, a Path or Data that fails ValidateProjectPath or a Path outside Assets/, Settings that are not the
	// type's ({} for a sub-asset), a file entry with an Index or a Name, a file Path that AssetRegistry::Add would
	// refuse beside the earlier ones, a sub-asset that is no Mesh, Material or Texture, whose parent is no file entry
	// or is no Model ("/Assets/2/Parent": only a Model has sub-assets, §2.1) or whose Path differs from its
	// parent's, and entries out of order (by Path, then AssetType name, then Index, each once). Messages name
	// sourceName. Pure; any thread.
	Result<std::vector<AssetRegistryEntry>> DeserializeAssetRegistryDocument(
		const JSON& document, std::string_view sourceName);

}
