#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// Asset types and the classification of files under Assets/ (Design/Assets.md §2.1, Arch §9.1). AssetHandle itself is
// Core's (Core/UUID.h, Arch D32): 0x01-0xff built-ins, 0x100-0xffff reserved, generated handles >=
// AssetHandle::FirstGenerated.
namespace Onyx {

	// The type of an asset, a sub-asset or a cooked product. Persisted as its value (cooked headers, cook keys) and as
	// its name (.meta files, AssetRegistry.json, commands), so the enum is append-only and never renumbered.
	enum class AssetType : uint32_t
	{
		None = 0,    // No asset; the "any type" wildcard of ResolveAssetReference
		Texture,     // .png .jpg .jpeg .tga .bmp; glTF images (sub-assets); built-ins
		Environment, // .hdr (equirectangular); built-ins
		Model,       // .gltf .glb: the node tree, plus Mesh, Material and Texture sub-assets
		Mesh,        // glTF sub-asset; built-in
		Material,    // .oxmat; glTF sub-asset; built-in
		Prefab,      // .oxprefab
		Scene,       // .oxscene
		Script,      // .lua
		AudioClip,   // .wav .ogg .flac (Arch D42)
		Font,        // .ttf .otf; built-ins
		Other        // Any other file (a glTF .bin, an .mp3): registered, never loaded, never packed
	};

	// The enumerator names, index = value: "None", "Texture", ..., "Other" (the .meta, JSON, Lua and command names)
	template<>
	std::span<const std::string_view> GetEnumNames<AssetType>();

	// The enumerator's name ("AudioClip"). Asserts that type is a declared enumerator. Pure; any thread.
	std::string_view GetAssetTypeName(AssetType type);
	// The enumerator named exactly name (case-sensitive), "None" included; nullopt for any other text. Pure; any
	// thread.
	std::optional<AssetType> ParseAssetType(std::string_view name);

	// The type that a file under Assets/ registers as, by the extension of its last path segment compared ASCII
	// case-insensitively (§2.1): "Assets/Models/Ship.GLB" is Model, "Assets/Shaders/A.glsl" and an .mp3 are Other, and
	// so is a name without an extension. Never None. Pure; any thread.
	AssetType GetAssetTypeForPath(std::string_view path);

	// True when the file named fileName (one path segment) under Assets/ is an asset that needs a sibling .meta
	// (§2.2); false for a name starting with '.' (Platform's atomic-write temporaries among them), a name ending in
	// ".meta", "Thumbs.db" and "desktop.ini", each compared ASCII case-insensitively. Pure; any thread.
	bool IsAssetFileName(std::string_view fileName);

}
