#include "oxpch.h"

#include "Onyx/Asset/BuiltinAssets.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/Internal/BuiltinMeshes.h"
#include "Onyx/Asset/Internal/BuiltinTextures.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Result.h"

#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace Onyx {

	namespace {

		// One row of the §8 table
		struct BuiltinRow
		{
			AssetHandle Handle = {};
			AssetType Type = AssetType::None;
			std::string_view Path = {}; // "Builtin/<Folder>/<Name>"
		};

		constexpr std::array<BuiltinRow, 23> BuiltinRows = {
			BuiltinRow{ BuiltinAssets::CubeMesh, AssetType::Mesh, "Builtin/Meshes/Cube" },
			BuiltinRow{ BuiltinAssets::SphereMesh, AssetType::Mesh, "Builtin/Meshes/Sphere" },
			BuiltinRow{ BuiltinAssets::PlaneMesh, AssetType::Mesh, "Builtin/Meshes/Plane" },
			BuiltinRow{ BuiltinAssets::CapsuleMesh, AssetType::Mesh, "Builtin/Meshes/Capsule" },
			BuiltinRow{ BuiltinAssets::CylinderMesh, AssetType::Mesh, "Builtin/Meshes/Cylinder" },
			BuiltinRow{ BuiltinAssets::DefaultMaterial, AssetType::Material, "Builtin/Materials/Default" },
			BuiltinRow{ BuiltinAssets::WhiteMaterial, AssetType::Material, "Builtin/Materials/White" },
			BuiltinRow{ BuiltinAssets::BlackMaterial, AssetType::Material, "Builtin/Materials/Black" },
			BuiltinRow{ BuiltinAssets::GrayMaterial, AssetType::Material, "Builtin/Materials/Gray" },
			BuiltinRow{ BuiltinAssets::RedMaterial, AssetType::Material, "Builtin/Materials/Red" },
			BuiltinRow{ BuiltinAssets::GreenMaterial, AssetType::Material, "Builtin/Materials/Green" },
			BuiltinRow{ BuiltinAssets::BlueMaterial, AssetType::Material, "Builtin/Materials/Blue" },
			BuiltinRow{ BuiltinAssets::YellowMaterial, AssetType::Material, "Builtin/Materials/Yellow" },
			BuiltinRow{ BuiltinAssets::OrangeMaterial, AssetType::Material, "Builtin/Materials/Orange" },
			BuiltinRow{ BuiltinAssets::PurpleMaterial, AssetType::Material, "Builtin/Materials/Purple" },
			BuiltinRow{ BuiltinAssets::WhiteTexture, AssetType::Texture, "Builtin/Textures/White" },
			BuiltinRow{ BuiltinAssets::BlackTexture, AssetType::Texture, "Builtin/Textures/Black" },
			BuiltinRow{ BuiltinAssets::FlatNormalTexture, AssetType::Texture, "Builtin/Textures/FlatNormal" },
			BuiltinRow{ BuiltinAssets::CheckerTexture, AssetType::Texture, "Builtin/Textures/Checker" },
			BuiltinRow{ BuiltinAssets::StudioEnvironment, AssetType::Environment, "Builtin/Environments/Studio" },
			BuiltinRow{ BuiltinAssets::OutdoorEnvironment, AssetType::Environment, "Builtin/Environments/Outdoor" },
			BuiltinRow{ BuiltinAssets::DefaultFont, AssetType::Font, "Builtin/Fonts/Default" },
			BuiltinRow{ BuiltinAssets::MonoFont, AssetType::Font, "Builtin/Fonts/Mono" },
		};

		// A built-in material's base color as authored: #RRGGBB, sRGB (D15)
		struct MaterialColor
		{
			AssetHandle Material = {};
			uint32_t Color = 0; // 0xRRGGBB
		};

		constexpr std::array<MaterialColor, 10> MaterialColors = {
			MaterialColor{ BuiltinAssets::DefaultMaterial, 0xCCCCCC },
			MaterialColor{ BuiltinAssets::WhiteMaterial, 0xFFFFFF },
			MaterialColor{ BuiltinAssets::BlackMaterial, 0x000000 },
			MaterialColor{ BuiltinAssets::GrayMaterial, 0x808080 },
			MaterialColor{ BuiltinAssets::RedMaterial, 0xE53935 },
			MaterialColor{ BuiltinAssets::GreenMaterial, 0x43A047 },
			MaterialColor{ BuiltinAssets::BlueMaterial, 0x1E88E5 },
			MaterialColor{ BuiltinAssets::YellowMaterial, 0xFDD835 },
			MaterialColor{ BuiltinAssets::OrangeMaterial, 0xFB8C00 },
			MaterialColor{ BuiltinAssets::PurpleMaterial, 0x8E24AA },
		};

		// The §8 format of a built-in texture: the Checker holds sRGB-encoded color, the 1 × 1 textures linear data
		TextureFormat GetBuiltinTextureFormat(AssetHandle texture)
		{
			return texture == BuiltinAssets::CheckerTexture ? Utils::CheckerTextureFormat : Utils::SolidTextureFormat;
		}

		// The color space in which the renderer reads a texture of format (Renderer.md §7): SRGB for RGBA8SRGB,
		// Linear for the linear formats
		TextureColorSpace GetFormatColorSpace(TextureFormat format)
		{
			return format == TextureFormat::RGBA8SRGB ? TextureColorSpace::SRGB : TextureColorSpace::Linear;
		}

		// The value of channel byte (0 for red, 1 for green, 2 for blue) of 0xRRGGBB, as a 0-1 float
		float GetColorChannel(uint32_t color, uint32_t channel)
		{
			const uint32_t shift = 8 * (2 - channel);
			return static_cast<float>((color >> shift) & 0xFFu) / 255.0f;
		}

	}

	void BuiltinAssets::Register(AssetRegistry& registry)
	{
		for (const BuiltinRow& row : BuiltinRows)
		{
			ImportSettings settings = GetDefaultImportSettings(row.Type);
			// A texture's color space is its format's, as the renderer judges it, so ValidateMaterialTextures warns
			// exactly where the renderer binds a slot's fallback
			if (auto* texture = std::get_if<TextureImportSettings>(&settings); texture != nullptr)
				texture->ColorSpace = GetFormatColorSpace(GetBuiltinTextureFormat(row.Handle));
			const Result<void> added = registry.Add(AssetMetadata{ .Handle = row.Handle,
				.Type = row.Type,
				.Path = std::string(row.Path),
				.Name = std::string(row.Path.substr(row.Path.rfind('/') + 1)),
				.Settings = settings });
			OX_CORE_ASSERT(added.IsOk(), "BuiltinAssets::Register cannot add {}; is it registered already? {}",
				row.Path, added.GetError().Message);
		}
	}

	MeshData BuiltinAssets::CreateMesh(AssetHandle mesh)
	{
		switch (mesh.GetValue())
		{
			case CubeMesh.GetValue():
				return Utils::CreateCubeMesh();
			case SphereMesh.GetValue():
				return Utils::CreateSphereMesh();
			case PlaneMesh.GetValue():
				return Utils::CreatePlaneMesh();
			case CapsuleMesh.GetValue():
				return Utils::CreateCapsuleMesh();
			case CylinderMesh.GetValue():
				return Utils::CreateCylinderMesh();
			default:
				OX_CORE_ASSERT(false, "BuiltinAssets::CreateMesh of {}, which is no built-in mesh", mesh.ToString());
				return {};
		}
	}

	MaterialAsset BuiltinAssets::CreateMaterial(AssetHandle material)
	{
		for (const MaterialColor& row : MaterialColors)
		{
			if (row.Material != material)
				continue;
			// Lit, Opaque, Metallic 0 and Roughness 0.5 are a material's defaults (§7.1)
			MaterialAsset asset;
			asset.BaseColor = glm::vec4(
				GetColorChannel(row.Color, 0), GetColorChannel(row.Color, 1), GetColorChannel(row.Color, 2), 1.0f);
			return asset;
		}
		OX_CORE_ASSERT(
			false, "BuiltinAssets::CreateMaterial of {}, which is no built-in material", material.ToString());
		return {};
	}

	TextureData BuiltinAssets::CreateTexture(AssetHandle texture)
	{
		switch (texture.GetValue())
		{
			case WhiteTexture.GetValue():
				return Utils::CreateSolidTexture({ 255, 255, 255, 255 });
			case BlackTexture.GetValue():
				return Utils::CreateSolidTexture({ 0, 0, 0, 255 });
			case FlatNormalTexture.GetValue():
				return Utils::CreateSolidTexture({ 128, 128, 255, 255 });
			case CheckerTexture.GetValue():
				return Utils::CreateCheckerTexture();
			default:
				OX_CORE_ASSERT(
					false, "BuiltinAssets::CreateTexture of {}, which is no built-in texture", texture.ToString());
				return {};
		}
	}

	std::string_view BuiltinAssets::GetEngineResourcePath(AssetHandle builtin)
	{
		switch (builtin.GetValue())
		{
			case StudioEnvironment.GetValue():
				return "Engine/Environments/Studio.oxenv";
			case OutdoorEnvironment.GetValue():
				return "Engine/Environments/Outdoor.oxenv";
			case DefaultFont.GetValue():
				return "Engine/Fonts/Roboto-Medium.ttf";
			case MonoFont.GetValue():
				return "Engine/Fonts/Cousine-Regular.ttf";
			default:
				return {};
		}
	}

}
