#include "oxpch.h"

#include "Onyx/Asset/MaterialAsset.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		// A texture slot of MaterialAsset and the color space that the renderer reads it in (§7.1, Renderer.md §7)
		struct SlotDescription
		{
			std::string_view Name = {};
			TextureSlot MaterialAsset::* Slot = nullptr;
			TextureColorSpace ColorSpace = TextureColorSpace::SRGB;
		};

		// In declaration order, the order of every check and warning
		constexpr std::array<SlotDescription, 5> Slots = {
			SlotDescription{ "BaseColorTexture", &MaterialAsset::BaseColorTexture, TextureColorSpace::SRGB },
			SlotDescription{ "EmissiveTexture", &MaterialAsset::EmissiveTexture, TextureColorSpace::SRGB },
			SlotDescription{
				"MetallicRoughnessTexture", &MaterialAsset::MetallicRoughnessTexture, TextureColorSpace::Linear },
			SlotDescription{ "OcclusionTexture", &MaterialAsset::OcclusionTexture, TextureColorSpace::Linear },
			SlotDescription{ "NormalTexture", &MaterialAsset::NormalTexture, TextureColorSpace::Linear },
		};

		// The JSON Pointer of a slot's texture reference: "/NormalTexture/Texture"
		std::string GetTexturePointer(const SlotDescription& slot)
		{
			return AppendJSONPointer(AppendJSONPointer("", slot.Name), "Texture");
		}

		// The .meta name of colorSpace: "SRGB" or "Linear"
		std::string_view GetColorSpaceName(TextureColorSpace colorSpace)
		{
			return GetEnumNames<TextureColorSpace>()[static_cast<size_t>(colorSpace)];
		}

		// The color space of a registered texture (§7.1): a glTF Texture sub-asset's Index bit (§2.3: 0 SRGB, 1
		// Linear), else its record's ColorSpace setting, which is a file's .meta and a built-in's format
		// (BuiltinAssets::Register). A record without texture settings has the default ones.
		TextureColorSpace GetTextureColorSpace(const AssetMetadata& texture)
		{
			if (texture.Parent.IsValid())
				return (texture.SubAssetIndex & 1u) == 0 ? TextureColorSpace::SRGB : TextureColorSpace::Linear;
			if (const auto* settings = std::get_if<TextureImportSettings>(&texture.Settings); settings != nullptr)
				return settings->ColorSpace;
			return TextureImportSettings{}.ColorSpace;
		}

		// How to give a slot that expects colorSpace a texture of it instead of texture: a file's import setting, the
		// sub-asset of the same glTF image in that color space when there is one, else another texture
		std::string MakeColorSpaceFix(
			const AssetRegistry& registry, const AssetMetadata& texture, TextureColorSpace colorSpace)
		{
			const std::string_view colorSpaceName = GetColorSpaceName(colorSpace);
			if (texture.Parent.IsValid())
			{
				const AssetHandle counterpart =
					registry.FindSubAsset(texture.Parent, AssetType::Texture, texture.SubAssetIndex ^ 1u);
				if (counterpart.IsValid())
				{
					return fmt::format("use {}, the {} texture of the same image",
						registry.GetReferencePath(counterpart), colorSpaceName);
				}
			}
			else if (!texture.Handle.IsBuiltin())
				return fmt::format("set ColorSpace = {} in its import settings", colorSpaceName);
			return fmt::format("use a texture in the {} color space", colorSpaceName);
		}

		// The warning about slot's texture handle, or nullopt when the renderer can bind it (§7.1)
		std::optional<std::string> FindSlotProblem(
			const AssetRegistry& registry, const SlotDescription& slot, AssetHandle handle)
		{
			const AssetMetadata* texture = registry.Find(handle);
			if (texture == nullptr)
			{
				return fmt::format("{} names {}, which is not registered (a deleted file or a vanished sub-asset), so "
								   "the renderer binds the slot's fallback; choose a registered texture",
					slot.Name, handle.ToString());
			}
			if (texture->Type != AssetType::Texture)
			{
				return fmt::format(
					"{} names {}, a {} rather than a Texture, so the renderer binds the slot's fallback; "
					"choose a texture",
					slot.Name, registry.GetReferencePath(handle), GetAssetTypeName(texture->Type));
			}
			const TextureColorSpace colorSpace = GetTextureColorSpace(*texture);
			if (colorSpace == slot.ColorSpace)
				return std::nullopt;
			return fmt::format(
				"{} expects the {} color space, but {} is {}, so the renderer binds the slot's fallback; {}", slot.Name,
				GetColorSpaceName(slot.ColorSpace), registry.GetReferencePath(handle), GetColorSpaceName(colorSpace),
				MakeColorSpaceFix(registry, *texture, slot.ColorSpace));
		}

	}

	template<>
	std::span<const std::string_view> GetEnumNames<ShadingModel>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "Lit", "Unlit" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<AlphaMode>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Opaque", "Mask", "Blend" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureWrap>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Repeat", "ClampToEdge", "MirroredRepeat" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextureFilter>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "Linear", "Nearest" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<TextureSlot>& type)
	{
		type.Name("TextureSlot")
			.Documentation("One texture input of a material, with its KHR_texture_transform and sampler settings.");
		type.Field("Texture", &TextureSlot::Texture, "The Texture asset; null samples the slot's neutral value.")
			.AssetType("Texture");
		type.Field("TexCoord", &TextureSlot::TexCoord, "The UV set that the texture is sampled with.").Range(0.0, 1.0);
		type.Field("Offset", &TextureSlot::Offset,
			"The translation T of the UV transform uv' = T(Offset) · R(Rotation) · S(Scale) · uv.");
		type.Field("Rotation", &TextureSlot::Rotation, "The counter-clockwise rotation R of the UV transform.")
			.Units("deg");
		type.Field("Scale", &TextureSlot::Scale, "The scale S of the UV transform.");
		type.Field("WrapU", &TextureSlot::WrapU, "How the sampler addresses U outside 0-1.");
		type.Field("WrapV", &TextureSlot::WrapV, "How the sampler addresses V outside 0-1.");
		type.Field("Filter", &TextureSlot::Filter,
			"Linear filters trilinearly with the quality preset's anisotropy; Nearest keeps pixel art sharp.");
	}

	template<>
	void DescribeType(TypeBuilder<MaterialAsset>& type)
	{
		type.Name("Material")
			.Documentation(
				"A PBR metallic-roughness material: an .oxmat document, an imported glTF material or a built-in one.");
		type.Field("ShadingModel", &MaterialAsset::ShadingModel,
			"Lit shades with PBR lighting; Unlit draws base color × texture × vertex color + emissive without "
			"lighting.");
		type.Field("BaseColor", &MaterialAsset::BaseColor,
				"The base color, sRGB with linear alpha as opacity; it multiplies BaseColorTexture and the vertex "
				"color.")
			.Color();
		type.Field(
				"Metallic", &MaterialAsset::Metallic, "The metalness; it multiplies MetallicRoughnessTexture's blue.")
			.Range(0.0, 1.0);
		type.Field("Roughness", &MaterialAsset::Roughness,
				"The perceptual roughness; it multiplies MetallicRoughnessTexture's green.")
			.Range(0.0, 1.0);
		type.Field("Emissive", &MaterialAsset::Emissive, "The emitted color, sRGB; it multiplies EmissiveTexture.")
			.Color();
		type.Field("EmissiveStrength", &MaterialAsset::EmissiveStrength,
				"An exposure-independent multiplier of the emitted color.")
			.Range(0.0, 1.0e6);
		type.Field("NormalScale", &MaterialAsset::NormalScale,
				"Scales the X and Y of NormalTexture's tangent-space normal.")
			.Range(-100.0, 100.0);
		type.Field("OcclusionStrength", &MaterialAsset::OcclusionStrength,
				"How much OcclusionTexture darkens indirect light: 1 + strength · (occlusion - 1).")
			.Range(0.0, 1.0);
		type.Field("AlphaMode", &MaterialAsset::AlphaMode,
			"Opaque ignores alpha, Mask covers where alpha is at least AlphaCutoff and Blend blends by alpha.");
		type.Field("AlphaCutoff", &MaterialAsset::AlphaCutoff, "The alpha threshold of the Mask mode.").Range(0.0, 1.0);
		type.Field("DoubleSided", &MaterialAsset::DoubleSided,
			"Draws back faces too, with the normal flipped, instead of culling them.");
		type.Field("BaseColorTexture", &MaterialAsset::BaseColorTexture,
			"The sRGB base color texture; an empty slot samples white.");
		type.Field("EmissiveTexture", &MaterialAsset::EmissiveTexture,
			"The sRGB emissive texture; an empty slot samples white.");
		type.Field("MetallicRoughnessTexture", &MaterialAsset::MetallicRoughnessTexture,
			"The linear texture with roughness in green and metalness in blue; an empty slot samples white.");
		type.Field("OcclusionTexture", &MaterialAsset::OcclusionTexture,
			"The linear ambient occlusion texture, read from red; an empty slot samples white.");
		type.Field("NormalTexture", &MaterialAsset::NormalTexture,
			"The linear tangent-space normal map; an empty slot leaves the normal unperturbed.");
	}

	const DocumentMigrations& GetMaterialMigrations()
	{
		static const DocumentMigrations MaterialMigrations = {
			.Type = "Material", .CurrentVersion = MaterialFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return MaterialMigrations;
	}

	JSON SerializeMaterial(const MaterialAsset& material)
	{
		return ToDocument(GetTypeInfo<MaterialAsset>(), &material, GetMaterialMigrations());
	}

	Result<MaterialAsset> DeserializeMaterial(
		const JSON& document, std::string_view sourceName, const AssetRegistry* registry)
	{
		// The reflected reader takes handle text unchecked and hands every other reference text to the resolver, so
		// paths follow the reference rule with ParseError (§2.4); without a registry, a path fails at its pointer
		JSONReadOptions options = { .Code = ErrorCode::ParseError };
		if (registry != nullptr)
		{
			options.ResolveAssetPath = [registry](std::string_view path, std::string_view assetType) {
				const std::optional<AssetType> expected =
					assetType.empty() ? std::optional<AssetType>(AssetType::None) : ParseAssetType(assetType);
				OX_CORE_ASSERT(expected.has_value(), "The reflected asset type '{}' is no AssetType", assetType);
				return ResolveAssetReference(
					*registry, path, expected.value_or(AssetType::None), {}, ErrorCode::ParseError);
			};
		}

		MaterialAsset material;
		const Result<void> read = FromDocument(
			GetTypeInfo<MaterialAsset>(), document, &material, GetMaterialMigrations(), sourceName, options);
		if (!read.IsOk())
			return read.GetError();

		// A registered handle must name a Texture; one that names no registered asset is kept, and
		// ValidateMaterialTextures warns about it
		if (registry != nullptr)
		{
			for (const SlotDescription& slot : Slots)
			{
				const AssetHandle handle = (material.*slot.Slot).Texture;
				if (!handle.IsValid() || registry->Find(handle) == nullptr)
					continue;
				const Result<AssetHandle> resolved = ResolveAssetReference(
					*registry, handle.ToString(), AssetType::Texture, GetTexturePointer(slot), ErrorCode::ParseError);
				if (!resolved.IsOk())
				{
					Error error = resolved.GetError();
					error.Message = fmt::format("{}: {}", sourceName, error.Message);
					return error;
				}
			}
		}
		return material;
	}

	std::vector<AssetDiagnostic> ValidateMaterialTextures(
		const MaterialAsset& material, const AssetRegistry& registry, std::string_view path)
	{
		std::vector<AssetDiagnostic> diagnostics;
		for (const SlotDescription& slot : Slots)
		{
			const AssetHandle handle = (material.*slot.Slot).Texture;
			if (!handle.IsValid())
				continue;
			std::optional<std::string> problem = FindSlotProblem(registry, slot, handle);
			if (!problem.has_value())
				continue;
			diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
				.Path = std::string(path),
				.Pointer = GetTexturePointer(slot),
				.Message = std::move(*problem) });
		}
		return diagnostics;
	}

}
