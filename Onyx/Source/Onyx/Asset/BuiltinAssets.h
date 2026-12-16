#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"

#include <string_view>

// The built-in assets (Design/Assets.md §8, Arch §9.4): fixed handles in 0x01-0xff with read-only Builtin/ paths, so a
// game needs no authoring for primitives, default materials, fallback textures, environments and fonts. A released
// handle never changes meaning; 0x06-0x0f, 0x1a-0x1f, 0x24-0x2f, 0x32-0x3f and 0x42-0xff are reserved.
namespace Onyx {

	class AssetRegistry;
	struct MaterialAsset;
	struct MeshData;
	struct TextureData;

	// Handles are named <Name><Kind>. The functions are pure and run on any thread, except Register (main thread, like
	// the registry).
	class BuiltinAssets
	{
	public:
		BuiltinAssets() = delete;

		// Builtin/Meshes/<Name>: analytic geometry, one submesh with DefaultMaterialIndex (§8 table)
		static constexpr AssetHandle CubeMesh = AssetHandle(0x01);     // 1 m edge, centered
		static constexpr AssetHandle SphereMesh = AssetHandle(0x02);   // Radius 0.5
		static constexpr AssetHandle PlaneMesh = AssetHandle(0x03);    // 1 × 1 m in XZ, normal +Y
		static constexpr AssetHandle CapsuleMesh = AssetHandle(0x04);  // Radius 0.5, height 2 along Y
		static constexpr AssetHandle CylinderMesh = AssetHandle(0x05); // Radius 0.5, height 1 along Y

		// Builtin/Materials/<Name>: Lit, Opaque, Metallic 0, Roughness 0.5, BaseColor #RRGGBB / 255 (sRGB)
		static constexpr AssetHandle DefaultMaterial = AssetHandle(0x10); // #CCCCCC
		static constexpr AssetHandle WhiteMaterial = AssetHandle(0x11);   // #FFFFFF
		static constexpr AssetHandle BlackMaterial = AssetHandle(0x12);   // #000000
		static constexpr AssetHandle GrayMaterial = AssetHandle(0x13);    // #808080
		static constexpr AssetHandle RedMaterial = AssetHandle(0x14);     // #E53935
		static constexpr AssetHandle GreenMaterial = AssetHandle(0x15);   // #43A047
		static constexpr AssetHandle BlueMaterial = AssetHandle(0x16);    // #1E88E5
		static constexpr AssetHandle YellowMaterial = AssetHandle(0x17);  // #FDD835
		static constexpr AssetHandle OrangeMaterial = AssetHandle(0x18);  // #FB8C00
		static constexpr AssetHandle PurpleMaterial = AssetHandle(0x19);  // #8E24AA

		// Builtin/Textures/<Name>: 1 × 1 RGBA8UNORM, except Checker (64 × 64 RGBA8SRGB, 8-pixel squares #FF00FF and
		// #202020, 7 mips), the error fallback
		static constexpr AssetHandle WhiteTexture = AssetHandle(0x20);      // (255, 255, 255, 255)
		static constexpr AssetHandle BlackTexture = AssetHandle(0x21);      // (0, 0, 0, 255)
		static constexpr AssetHandle FlatNormalTexture = AssetHandle(0x22); // (128, 128, 255, 255)
		static constexpr AssetHandle CheckerTexture = AssetHandle(0x23);

		// Builtin/Environments/<Name>: Engine/Environments/<Name>.oxenv, cooked at build time from Poly Haven
		static constexpr AssetHandle StudioEnvironment = AssetHandle(0x30);  // studio_small_09, 2k
		static constexpr AssetHandle OutdoorEnvironment = AssetHandle(0x31); // kloofendal_48d_partly_cloudy_puresky

		// Builtin/Fonts/<Name>: Engine/Fonts/<File>.ttf, copied from Vendor/ImGui/misc/fonts/
		static constexpr AssetHandle DefaultFont = AssetHandle(0x40); // Roboto-Medium
		static constexpr AssetHandle MonoFont = AssetHandle(0x41);    // Cousine-Regular

		// Adds every built-in to registry: Type, Path "Builtin/<Folder>/<Name>", Name "<Name>" and the type's default
		// settings, except that a texture's ColorSpace is its §8 format's (SRGB for Checker, Linear for the RGBA8UNORM
		// White, Black and FlatNormal), so that ValidateMaterialTextures judges it as the renderer does, by its format
		// (Renderer.md §7). Asserts that none of them is registered yet. Main thread.
		static void Register(AssetRegistry& registry);
		// The geometry of a built-in mesh (§8): counter-clockwise outward winding, analytic normals and tangents (w =
		// +1), UVs and bounds. Asserts that mesh is one of the five mesh handles.
		static MeshData CreateMesh(AssetHandle mesh);
		// The material of a built-in material handle (§8); asserts that material is one of the ten
		static MaterialAsset CreateMaterial(AssetHandle material);
		// The pixels of a built-in texture handle (§8), every mip included; asserts that texture is one of the four
		static TextureData CreateTexture(AssetHandle texture);
		// The VFS path of the engine file behind a built-in environment or font ("Engine/Environments/Studio.oxenv",
		// "Engine/Fonts/Roboto-Medium.ttf"), which the data sources read; empty for any other handle
		static std::string_view GetEngineResourcePath(AssetHandle builtin);
	};

}
