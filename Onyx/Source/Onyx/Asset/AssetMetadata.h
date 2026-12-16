#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Registry records, import settings and the .meta document (Design/Assets.md §2.1, §2.2, §2.4; Arch §9.1)
namespace Onyx {

	class TypeInfo;
	struct DocumentMigrations;
	struct JSONReadOptions;

	// The .meta document version (Type "AssetMeta"); migrations follow Arch §8.2
	inline constexpr uint32_t AssetMetaFormatVersion = 1;

	// A texture's color space: how the importer decodes it and how the renderer samples it (§2.1). The value is also
	// the low bit of a Texture sub-asset index (2 × image index + color space, §2.3).
	enum class TextureColorSpace : uint8_t
	{
		SRGB = 0, // Color data: base color, emissive
		Linear    // Data: normals, metallic-roughness, occlusion
	};

	// When the Model importer runs MikkTSpace (§3.2)
	enum class TangentGeneration : uint8_t
	{
		IfMissing = 0, // Keeps valid glTF TANGENTs, generates the rest
		Always         // Generates every tangent
	};

	// Texture import settings (.meta "Importer" of a Texture)
	struct TextureImportSettings
	{
		TextureColorSpace ColorSpace = TextureColorSpace::SRGB;
		bool GenerateMips = true; // The full chain down to 1 × 1 (§3.3)
	};

	// Model import settings (.meta "Importer" of a Model)
	struct ModelImportSettings
	{
		float Scale = 1.0f; // 0.0001-10000; baked into positions, translations, light ranges and camera distances (A7)
		TangentGeneration GenerateTangents = TangentGeneration::IfMissing;
		bool ImportLights = true;  // KHR_lights_punctual lights become node lights
		bool ImportCameras = true; // glTF cameras become node cameras, never Primary (A8)
	};

	// AudioClip import settings (.meta "Importer" of an AudioClip)
	struct AudioClipImportSettings
	{
		bool Stream = false; // Decode while playing instead of loading the whole clip (Audio.md)
	};

	// The import settings of one asset: std::monostate for the types without settings ("Importer": {}), else the
	// struct of the asset's type (Texture, Model, AudioClip)
	using ImportSettings =
		std::variant<std::monostate, TextureImportSettings, ModelImportSettings, AudioClipImportSettings>;

	// The registry's record of a file, a sub-asset or a built-in; never serialized (AssetMeta is the file form)
	struct AssetMetadata
	{
		AssetHandle Handle = {};
		AssetType Type = AssetType::None;
		std::string Path = {};      // "Assets/..." or "Builtin/..."; a sub-asset carries its parent's path
		AssetHandle Parent = {};    // Null unless a sub-asset
		uint32_t SubAssetIndex = 0; // A sub-asset's Index (§2.3); 0 otherwise
		std::string Name = {};      // A sub-asset's name (may be empty) or a built-in's ("Cube"); empty for files
		ImportSettings Settings = {};
	};

	// The .meta document (§2.2): root keys AssetType, FormatVersion, Handle, Importer, SubAssets, Type "AssetMeta"
	struct AssetMeta
	{
		Onyx::AssetType AssetType = Onyx::AssetType::None;
		AssetHandle Handle = {};
		ImportSettings Importer = {};               // The alternative of AssetType (GetDefaultImportSettings)
		std::vector<SubAssetRecord> SubAssets = {}; // A Model's only (§2.1); sorted by Kind name, then Index
	};

	// The enumerator names, index = value (.meta and command names)
	template<>
	std::span<const std::string_view> GetEnumNames<TextureColorSpace>();
	template<>
	std::span<const std::string_view> GetEnumNames<TangentGeneration>();

	// Reflected (D4): .meta reads and writes, asset.set_import_settings validation and schema.get
	template<>
	void DescribeType(TypeBuilder<TextureImportSettings>& type);
	template<>
	void DescribeType(TypeBuilder<ModelImportSettings>& type);
	template<>
	void DescribeType(TypeBuilder<AudioClipImportSettings>& type);

	// The default settings of type: the type's struct with its defaults, std::monostate for the types without
	// settings. Pure; any thread.
	ImportSettings GetDefaultImportSettings(AssetType type);
	// True when settings holds the alternative of type (std::monostate for the types without settings). Pure.
	bool IsImportSettingsOf(AssetType type, const ImportSettings& settings);
	// The TypeInfo of type's settings struct; nullptr for the types without settings. Any thread.
	const TypeInfo* GetImportSettingsTypeInfo(AssetType type);

	// The "Importer" object of settings with every field (Core ToJSON): {} for std::monostate. Its canonical text is
	// a cook-key input (§5) and AssetRegistry.json's "Settings" (§9). Pure; any thread.
	JSON SerializeImportSettings(const ImportSettings& settings);
	// Reads an "Importer" object strictly for type: missing keys keep their defaults; an unknown key fails with a
	// suggestion ("ColourSpace": did you mean "ColorSpace"?), and so does any key of a type without settings; errors
	// carry options.Code and the pointer options.PointerPrefix + "/<Key>". Pure; any thread.
	Result<ImportSettings> DeserializeImportSettings(
		AssetType type, const JSON& importer, const JSONReadOptions& options);

	// The version table of the .meta document (Type "AssetMeta", CurrentVersion AssetMetaFormatVersion; no steps in
	// v1). Lives until exit; any thread.
	const DocumentMigrations& GetAssetMetaMigrations();
	// The .meta document of meta, sub-assets sorted by (Kind name, Index); WriteJSON gives the canonical text. Writers
	// write it only when the .meta's content changes (a missing .meta, a new handle, new settings, a cook's new
	// sub-asset table), never to reformat one, so a hand-formatted or CRLF .meta stays as it is. Asserts that
	// meta.Importer is the alternative of meta.AssetType. Pure; any thread.
	JSON SerializeAssetMeta(const AssetMeta& meta);
	// Reads a parsed .meta document strictly: MigrateDocument (ParseError, VersionTooNew), then every key with its
	// JSON Pointer. ParseError for a missing, unknown or ill-typed key ("/Importer/ColourSpace" with a suggestion), an
	// AssetType that is None, any sub-asset entry of an AssetType other than Model ("/SubAssets/0": only a Model has
	// sub-assets, §2.1), and a sub-asset entry whose kind is not Mesh, Material or Texture or whose (Kind, Index) or
	// non-null handle repeats ("/SubAssets/3/Handle"). Handles are read as written, null and reserved ones included,
	// and left to the scan (§2.2): the editor re-keys a file with AssetHandle::Generate and a sub-asset with its
	// first-import handle, warns and rewrites the .meta; the player reports an Error, and the asset is unavailable;
	// OnyxCooker --meta reports an Error and exits 1. Messages name sourceName. Pure; any thread.
	Result<AssetMeta> DeserializeAssetMeta(const JSON& document, std::string_view sourceName);
	// The JSON Schema of the .meta document (Arch D39) that schema.get serves: "Importer" is one of the settings
	// schemas, chosen by "AssetType". Pure; any thread.
	JSON GenerateAssetMetaSchema();

}
