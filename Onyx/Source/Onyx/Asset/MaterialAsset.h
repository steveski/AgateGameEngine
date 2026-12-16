#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// The PBR metallic-roughness material (Design/Assets.md §7.1, Arch §9.4): the .oxmat document, the cooked form of glTF
// materials and the built-in materials. Colors are sRGB-encoded (D15); alpha is linear. glTF materials and built-ins
// are read-only. Plain values; thread-compatible.
namespace Onyx {

	class AssetRegistry;
	struct DocumentMigrations;

	// The .oxmat document version (Type "Material"), also CookedFormatVersion::Material
	inline constexpr uint32_t MaterialFormatVersion = 1;

	// How a surface is shaded
	enum class ShadingModel : uint8_t
	{
		Lit = 0, // PBR lighting
		Unlit    // Base color × texture × vertex color + emissive, no lighting (KHR_materials_unlit)
	};

	// How alpha affects coverage (glTF alphaMode)
	enum class AlphaMode : uint8_t
	{
		Opaque = 0, // Alpha ignored
		Mask,       // Covered where alpha >= AlphaCutoff
		Blend       // Blended over what lies behind by alpha
	};

	// Sampler addressing of one texture axis (glTF wrapS/wrapT)
	enum class TextureWrap : uint8_t
	{
		Repeat = 0,
		ClampToEdge,
		MirroredRepeat
	};

	// Sampler filtering of a texture slot
	enum class TextureFilter : uint8_t
	{
		Linear = 0, // Trilinear plus the quality preset's anisotropy
		Nearest     // Pixel art
	};

	// One texture input of a material with its KHR_texture_transform: uv' = T(Offset) · R(Rotation) · S(Scale) · uv
	struct TextureSlot
	{
		AssetHandle Texture = {};          // A Texture asset; null samples the slot's neutral value
		uint32_t TexCoord = 0;             // UV set, 0-1
		glm::vec2 Offset = { 0.0f, 0.0f }; // Finite
		float Rotation = 0.0f;             // deg, counter-clockwise, finite
		glm::vec2 Scale = { 1.0f, 1.0f };  // Finite
		TextureWrap WrapU = TextureWrap::Repeat;
		TextureWrap WrapV = TextureWrap::Repeat;
		TextureFilter Filter = TextureFilter::Linear;
	};

	// A material (AssetManager::Get<MaterialAsset>); reflected, so material.* commands and the inspector need no extra
	// code. Ranges are enforced by the reflected reader.
	struct MaterialAsset
	{
		static constexpr AssetType StaticType = AssetType::Material;

		Onyx::ShadingModel ShadingModel = Onyx::ShadingModel::Lit;
		glm::vec4 BaseColor = { 1.0f, 1.0f, 1.0f, 1.0f }; // 0-1; multiplies BaseColorTexture and COLOR_0
		float Metallic = 0.0f;                            // 0-1; × texture B
		float Roughness = 0.5f;                           // 0-1, perceptual; × texture G
		glm::vec3 Emissive = { 0.0f, 0.0f, 0.0f };        // 0-1; × EmissiveTexture
		float EmissiveStrength = 1.0f;                    // 0-1e6; exposure-independent multiplier
		float NormalScale = 1.0f;                         // -100-100; scales the tangent-space normal's XY
		float OcclusionStrength = 1.0f;                   // 0-1: 1 + s · (ao - 1), indirect light only
		Onyx::AlphaMode AlphaMode = Onyx::AlphaMode::Opaque;
		float AlphaCutoff = 0.5f;                  // 0-1; the Mask threshold
		bool DoubleSided = false;                  // No culling; back faces flip the normal
		TextureSlot BaseColorTexture = {};         // SRGB; null samples white
		TextureSlot EmissiveTexture = {};          // SRGB; null samples white
		TextureSlot MetallicRoughnessTexture = {}; // Linear; null samples white
		TextureSlot OcclusionTexture = {};         // Linear; null samples white
		TextureSlot NormalTexture = {};            // Linear; null leaves the normal unperturbed
	};

	// The enumerator names, index = value (the .oxmat, Lua and command names)
	template<>
	std::span<const std::string_view> GetEnumNames<ShadingModel>();
	template<>
	std::span<const std::string_view> GetEnumNames<AlphaMode>();
	template<>
	std::span<const std::string_view> GetEnumNames<TextureWrap>();
	template<>
	std::span<const std::string_view> GetEnumNames<TextureFilter>();

	// Reflected (D4): the .oxmat document, material.create/get/set and the material inspector
	template<>
	void DescribeType(TypeBuilder<TextureSlot>& type);
	template<>
	void DescribeType(TypeBuilder<MaterialAsset>& type);

	// The version table of the .oxmat document (Type "Material", CurrentVersion MaterialFormatVersion; no steps in v1).
	// Lives until exit; any thread.
	const DocumentMigrations& GetMaterialMigrations();
	// The .oxmat document of material with every field, texture slots as handles (never paths); WriteJSON gives the
	// canonical text. Pure; any thread.
	JSON SerializeMaterial(const MaterialAsset& material);
	// Reads a parsed .oxmat document strictly (Arch D33: ParseError): MigrateDocument (ParseError, VersionTooNew), then
	// every key with its JSON Pointer ("/Roughness" for 1.5, "/NormalTexture/WrapU" for an unknown name). A slot's
	// Texture follows the document rule of Onyx/Asset/AssetReference.h (§2.4): a well-formed handle that names no
	// registered asset is kept (ValidateMaterialTextures warns about it); with registry, path text and registered
	// handles go through ResolveAssetReference with ParseError, so an unknown path is NotFound, and malformed text or
	// an asset other than a Texture is ParseError, at "/BaseColorTexture/Texture"; without registry, paths fail.
	// Messages name sourceName. Main thread when registry is given (the registry's rule), else any thread.
	Result<MaterialAsset> DeserializeMaterial(
		const JSON& document, std::string_view sourceName, const AssetRegistry* registry);
	// The §7.1 validation warnings of material, stored at path: a slot whose texture has the other color space
	// (BaseColorTexture and EmissiveTexture expect SRGB, the others Linear; a common mistake is an sRGB normal map)
	// warns at "/<Slot>/Texture", naming the texture and the fix, since the renderer binds the slot's fallback for such
	// a texture (Renderer.md §7); a slot whose texture is not registered or is no Texture warns too. A texture's color
	// space is its record's Settings ColorSpace (a file's .meta; for a built-in that of its §8 format, which
	// BuiltinAssets::Register stores: SRGB for Checker, Linear for White, Black and FlatNormal), or for a glTF Texture
	// sub-asset the low bit of its Index (§2.3). No texture is exempt: the built-in White and Black warn in the SRGB
	// slots, where the renderer binds the fallback too, and FlatNormal in NormalTexture does not warn. Main thread (the
	// registry's rule).
	std::vector<AssetDiagnostic> ValidateMaterialTextures(
		const MaterialAsset& material, const AssetRegistry& registry, std::string_view path);

}
