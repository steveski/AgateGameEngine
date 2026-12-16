#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"

#include "Onyx/Asset/Internal/SubAssetPath.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		// The .meta document without its envelope (FormatVersion, Type): AssetMeta with the Importer object as
		// written, which DeserializeImportSettings reads once AssetType is known
		struct AssetMetaDocument
		{
			Onyx::AssetType AssetType = Onyx::AssetType::None;
			AssetHandle Handle = {};
			JSON Importer = JSON::object();
			std::vector<SubAssetRecord> SubAssets = {};
		};

		// A failure of the .meta reader: the document's errors name it (Arch §7)
		Error MakeMetaError(std::string_view sourceName, std::string message, std::string pointer, std::string hint)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: {}", sourceName, message),
				.Pointer = std::move(pointer),
				.Hint = std::move(hint) };
		}

		// The properties of one settings type's schema, each description marked as that type's only
		void AddSettingsProperties(JSON& properties, const TypeInfo& type, AssetType assetType)
		{
			JSON schema = GenerateJSONSchema(type);
			for (const auto& property : schema["properties"].items())
			{
				JSON field = property.value();
				const auto documentation = field.find("description");
				const std::string description = documentation != field.end() && documentation->is_string()
					? documentation->get_ref<const JSON::string_t&>()
					: std::string();
				field["description"] = fmt::format(
					"{}{}{} only.", description, description.empty() ? "" : " ", GetAssetTypeName(assetType));
				properties[property.key()] = std::move(field);
			}
		}

	}

	template<>
	void DescribeType(TypeBuilder<AssetMetaDocument>& type)
	{
		type.Name("AssetMeta")
			.Documentation("The .meta file beside an asset file: its handle, type, import settings and sub-assets.");
		type.Field("AssetType", &AssetMetaDocument::AssetType, "The type that the file's extension gives; never None.")
			.Required();
		type.Field("Handle", &AssetMetaDocument::Handle,
				"The file's handle; a scan re-keys a null or reserved one (below 0x10000), and the player refuses it.")
			.Required();
		type.Field("Importer", &AssetMetaDocument::Importer,
				"The import settings of AssetType: TextureImportSettings for a Texture, ModelImportSettings for a "
				"Model, AudioClipImportSettings for an AudioClip and {} for every other type; missing keys take their "
				"defaults.")
			.Required();
		type.Field("SubAssets", &AssetMetaDocument::SubAssets,
				"The sub-assets of a Model, sorted by Kind name, then Index; each (Kind, Index) and each non-null "
				"Handle occurs once. Empty for every other type.")
			.Required();
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureColorSpace>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "SRGB", "Linear" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TangentGeneration>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "IfMissing", "Always" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<TextureImportSettings>& type)
	{
		type.Name("TextureImportSettings").Documentation("How a texture file is imported.");
		type.Field("ColorSpace", &TextureImportSettings::ColorSpace,
			"SRGB for color data (base color, emissive), Linear for data (normals, metallic-roughness, occlusion).");
		type.Field("GenerateMips", &TextureImportSettings::GenerateMips, "Generate the full mip chain down to 1 × 1.");
	}

	template<>
	void DescribeType(TypeBuilder<ModelImportSettings>& type)
	{
		type.Name("ModelImportSettings").Documentation("How a glTF model file is imported.");
		type.Field("Scale", &ModelImportSettings::Scale,
				"Uniform scale baked into positions, translations, light ranges and camera distances.")
			.Range(0.0001, 10000.0);
		type.Field("GenerateTangents", &ModelImportSettings::GenerateTangents,
			"IfMissing keeps valid glTF tangents and generates the rest; Always generates every tangent.");
		type.Field(
			"ImportLights", &ModelImportSettings::ImportLights, "KHR_lights_punctual lights become node lights.");
		type.Field(
			"ImportCameras", &ModelImportSettings::ImportCameras, "glTF cameras become node cameras, never Primary.");
	}

	template<>
	void DescribeType(TypeBuilder<AudioClipImportSettings>& type)
	{
		type.Name("AudioClipImportSettings").Documentation("How an audio clip file is imported.");
		type.Field(
			"Stream", &AudioClipImportSettings::Stream, "Decode while playing instead of loading the whole clip.");
	}

	ImportSettings GetDefaultImportSettings(AssetType type)
	{
		switch (type)
		{
			case AssetType::Texture:
				return TextureImportSettings{};
			case AssetType::Model:
				return ModelImportSettings{};
			case AssetType::AudioClip:
				return AudioClipImportSettings{};
			default:
				return std::monostate();
		}
	}

	bool IsImportSettingsOf(AssetType type, const ImportSettings& settings)
	{
		return settings.index() == GetDefaultImportSettings(type).index();
	}

	const TypeInfo* GetImportSettingsTypeInfo(AssetType type)
	{
		switch (type)
		{
			case AssetType::Texture:
				return &GetTypeInfo<TextureImportSettings>();
			case AssetType::Model:
				return &GetTypeInfo<ModelImportSettings>();
			case AssetType::AudioClip:
				return &GetTypeInfo<AudioClipImportSettings>();
			default:
				return nullptr;
		}
	}

	JSON SerializeImportSettings(const ImportSettings& settings)
	{
		return std::visit(
			[](const auto& value) -> JSON {
				using Settings = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<Settings, std::monostate>)
					return JSON::object();
				else
					return ToJSON(GetTypeInfo<Settings>(), &value);
			},
			settings);
	}

	Result<ImportSettings> DeserializeImportSettings(
		AssetType type, const JSON& importer, const JSONReadOptions& options)
	{
		ImportSettings settings = GetDefaultImportSettings(type);
		if (std::holds_alternative<std::monostate>(settings))
		{
			// A type without settings takes exactly {}; the pointer names the first key in key order
			constexpr std::string_view Hint =
				"Write \"Importer\": {}; only Texture, Model and AudioClip files have import settings";
			if (!importer.is_object())
			{
				return Error{ .Code = options.Code,
					.Message =
						fmt::format("{} has no import settings, so its Importer must be {{}}", GetAssetTypeName(type)),
					.Pointer = options.PointerPrefix,
					.Hint = std::string(Hint) };
			}
			if (!importer.empty())
			{
				return Error{ .Code = options.Code,
					.Message =
						fmt::format("{} has no import settings, so its Importer takes no keys", GetAssetTypeName(type)),
					.Pointer = AppendJSONPointer(options.PointerPrefix, importer.items().begin().key()),
					.Hint = std::string(Hint) };
			}
			return settings;
		}

		const Result<void> read = std::visit(
			[&importer, &options](auto& value) -> Result<void> {
				using Settings = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<Settings, std::monostate>)
					return {};
				else
					return FromJSON(GetTypeInfo<Settings>(), importer, &value, options);
			},
			settings);
		if (!read.IsOk())
			return read.GetError();
		return settings;
	}

	const DocumentMigrations& GetAssetMetaMigrations()
	{
		static const DocumentMigrations AssetMetaMigrations = {
			.Type = "AssetMeta", .CurrentVersion = AssetMetaFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return AssetMetaMigrations;
	}

	JSON SerializeAssetMeta(const AssetMeta& meta)
	{
		OX_CORE_ASSERT(IsImportSettingsOf(meta.AssetType, meta.Importer),
			"The Importer of an AssetMeta holds settings of another type than its AssetType {}",
			GetAssetTypeName(meta.AssetType));
		AssetMetaDocument fields = { .AssetType = meta.AssetType,
			.Handle = meta.Handle,
			.Importer = SerializeImportSettings(meta.Importer),
			.SubAssets = meta.SubAssets };
		std::stable_sort(fields.SubAssets.begin(), fields.SubAssets.end(),
			[](const SubAssetRecord& left, const SubAssetRecord& right) {
				return Utils::IsBeforeInMetaOrder(left.Kind, left.Index, right.Kind, right.Index);
			});
		return ToDocument(GetTypeInfo<AssetMetaDocument>(), &fields, GetAssetMetaMigrations());
	}

	Result<AssetMeta> DeserializeAssetMeta(const JSON& document, std::string_view sourceName)
	{
		// The envelope, every key's presence and JSON type, handles (null and reserved ones included), enumerators
		// and the sub-asset kinds; the errors name sourceName
		AssetMetaDocument fields;
		const Result<void> read = FromDocument(GetTypeInfo<AssetMetaDocument>(), document, &fields,
			GetAssetMetaMigrations(), sourceName, JSONReadOptions{ .Code = ErrorCode::ParseError });
		if (!read.IsOk())
			return read.GetError();

		if (fields.AssetType == AssetType::None)
		{
			return MakeMetaError(sourceName, "AssetType is None, which no file has", "/AssetType",
				"Write the type that the file's extension gives, such as Texture for a .png");
		}

		Result<ImportSettings> importer = DeserializeImportSettings(fields.AssetType, fields.Importer,
			JSONReadOptions{ .Code = ErrorCode::ParseError, .PointerPrefix = "/Importer" });
		if (!importer.IsOk())
		{
			Error error = importer.GetError();
			error.Message = fmt::format("{}: {}", sourceName, error.Message);
			return error;
		}

		// Only a Model has sub-assets (§2.1): the import of every other type makes one product, the file's own
		if (fields.AssetType != AssetType::Model && !fields.SubAssets.empty())
		{
			return MakeMetaError(sourceName,
				fmt::format("only a Model has sub-assets, and this .meta's AssetType is {}",
					GetAssetTypeName(fields.AssetType)),
				AppendJSONPointer("/SubAssets", size_t{ 0 }),
				"Write \"SubAssets\": []; the editor lists a model's sub-assets when it imports the model");
		}

		// Each (Kind, Index) and each non-null handle occurs once; null and reserved handles are the scan's to re-key
		std::set<std::pair<AssetType, uint32_t>> keys;
		std::set<AssetHandle> handles;
		for (size_t row = 0; row < fields.SubAssets.size(); ++row)
		{
			const SubAssetRecord& record = fields.SubAssets[row];
			const std::string rowPointer = AppendJSONPointer("/SubAssets", row);
			if (!keys.emplace(record.Kind, record.Index).second)
			{
				return MakeMetaError(sourceName,
					fmt::format("the sub-asset {} #{} occurs twice", GetAssetTypeName(record.Kind), record.Index),
					AppendJSONPointer(rowPointer, "Index"), "Keep one row of each Kind and Index");
			}
			if (record.Handle.IsValid() && !handles.insert(record.Handle).second)
			{
				return MakeMetaError(sourceName,
					fmt::format("the sub-asset handle {} occurs twice", record.Handle.ToString()),
					AppendJSONPointer(rowPointer, "Handle"),
					"Give each sub-asset its own handle, or null to let the editor assign one");
			}
		}

		AssetMeta meta = { .AssetType = fields.AssetType,
			.Handle = fields.Handle,
			.Importer = std::move(importer).GetValue(),
			.SubAssets = std::move(fields.SubAssets) };
		std::stable_sort(
			meta.SubAssets.begin(), meta.SubAssets.end(), [](const SubAssetRecord& left, const SubAssetRecord& right) {
				return Utils::IsBeforeInMetaOrder(left.Kind, left.Index, right.Kind, right.Index);
			});
		return meta;
	}

	JSON GenerateAssetMetaSchema()
	{
		JSON schema = GenerateDocumentSchema(GetTypeInfo<AssetMetaDocument>(), GetAssetMetaMigrations());
		JSON& properties = schema["properties"];

		// AssetType names a file's type, never None
		JSON types = JSON::array();
		for (const std::string_view name : GetEnumNames<AssetType>())
		{
			if (name != GetAssetTypeName(AssetType::None))
				types.push_back(std::string(name));
		}
		properties["AssetType"]["enum"] = std::move(types);

		// Handles are never asset paths here, unlike in the documents that reference assets
		properties["Handle"]["description"] =
			"The file's handle: 16 lowercase hex digits, not all zeros, or null. A scan re-keys a null or reserved "
			"handle (below 0x10000), and the player refuses it.";

		// Importer is the settings object of AssetType. The schema subset has no combinators (Arch D39), so it accepts
		// the keys of every settings type, each described with the type it belongs to.
		JSON settingsProperties = JSON::object();
		AddSettingsProperties(settingsProperties, GetTypeInfo<TextureImportSettings>(), AssetType::Texture);
		AddSettingsProperties(settingsProperties, GetTypeInfo<ModelImportSettings>(), AssetType::Model);
		AddSettingsProperties(settingsProperties, GetTypeInfo<AudioClipImportSettings>(), AssetType::AudioClip);
		JSON& importer = properties["Importer"];
		importer["type"] = "object";
		importer["additionalProperties"] = false;
		importer["properties"] = std::move(settingsProperties);

		// A sub-asset is a Mesh, a Material or a Texture
		JSON kinds = JSON::array();
		for (const AssetType kind : { AssetType::Mesh, AssetType::Material, AssetType::Texture })
			kinds.push_back(std::string(GetAssetTypeName(kind)));
		JSON& subAssetProperties = properties["SubAssets"]["items"]["properties"];
		subAssetProperties["Kind"]["enum"] = std::move(kinds);
		subAssetProperties["Handle"]["description"] =
			"The sub-asset's handle: 16 lowercase hex digits, not all zeros, or null. A scan re-keys a null or "
			"reserved handle (below 0x10000).";
		return schema;
	}

}
