#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfMaterialBuilder.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/ColorSpace.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "OnyxTools/Import/Internal/GltfSource.h"

#include <cgltf.h>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Onyx::Utils {

	namespace {

		constexpr double DegreesPerRadian = 180.0 / std::numbers::pi;

		// glTF's sampler values (glTF 2.0 §5.26)
		constexpr int RepeatWrap = 10497;
		constexpr int ClampToEdgeWrap = 33071;
		constexpr int MirroredRepeatWrap = 33648;
		constexpr int NearestFilter = 9728;
		constexpr int LinearFilter = 9729;

		// The material slots that Onyx maps, with their color spaces and the keys of their textureInfo
		struct SlotMapping
		{
			const cgltf_texture_view* View = nullptr;
			GltfColorSpace ColorSpace = GltfColorSpace::SRGB;
			std::string_view Parent = {}; // "pbrMetallicRoughness", or empty for a member of the material itself
			std::string_view Name = {};   // The textureInfo's key
			TextureSlot* Slot = nullptr;
		};

		// The material of the spec's defaults (glTF 2.0 §3.9.6 "Default Material"), every field written explicitly
		MaterialAsset MakeDefaultMaterial()
		{
			MaterialAsset material;
			material.ShadingModel = ShadingModel::Lit;
			material.BaseColor = { 1.0f, 1.0f, 1.0f, 1.0f };
			material.Metallic = 1.0f;
			material.Roughness = 1.0f;
			material.Emissive = { 0.0f, 0.0f, 0.0f };
			material.EmissiveStrength = 1.0f;
			material.NormalScale = 1.0f;
			material.OcclusionStrength = 1.0f;
			material.AlphaMode = AlphaMode::Opaque;
			material.AlphaCutoff = 0.5f;
			material.DoubleSided = false;
			return material;
		}

		// The integer that cgltf stored in an enum field: it stores a JSON value as it is, so the value may name no
		// enumerator, and reading it as the enum would be undefined
		template<typename T>
		std::underlying_type_t<T> GetStoredValue(const T& field)
		{
			std::underlying_type_t<T> value{};
			static_assert(sizeof(value) == sizeof(field));
			std::memcpy(&value, &field, sizeof(value));
			return value;
		}

		// glTF's wrap mode as TextureWrap; nullopt for a value that glTF does not define
		std::optional<TextureWrap> MapWrap(int64_t mode)
		{
			if (mode == RepeatWrap)
				return TextureWrap::Repeat;
			if (mode == ClampToEdgeWrap)
				return TextureWrap::ClampToEdge;
			if (mode == MirroredRepeatWrap)
				return TextureWrap::MirroredRepeat;
			return std::nullopt;
		}

		// value as a float; a finite double beyond the float range is not finite
		std::optional<float> ToFiniteFloat(double value)
		{
			if (!std::isfinite(value) || std::abs(value) > static_cast<double>(std::numeric_limits<float>::max()))
				return std::nullopt;
			return static_cast<float>(value);
		}

	}

	GltfMaterialBuilder::GltfMaterialBuilder(const cgltf_data& data, const GltfSubAssetTable& subAssets,
		std::span<const uint32_t> missingTextures, const GltfWarnings& warnings)
		: m_Data(data),
		  m_SubAssets(subAssets),
		  m_MissingTextures(missingTextures),
		  m_Warnings(warnings),
		  m_Samplers(data.samplers_count)
	{}

	Result<MaterialAsset> GltfMaterialBuilder::Build(uint32_t index)
	{
		MaterialAsset material = MakeDefaultMaterial();
		if (index == DefaultMaterialIndex)
			return material;
		OX_CORE_ASSERT(
			index < m_Data.materials_count, "Material {} does not exist ({} materials)", index, m_Data.materials_count);

		const cgltf_material& source = m_Data.materials[index];
		const std::string pointer = AppendJSONPointer("/materials", index);
		const std::string pbrPointer = AppendJSONPointer(pointer, "pbrMetallicRoughness");
		const cgltf_pbr_metallic_roughness& pbr = source.pbr_metallic_roughness;
		material.ShadingModel = source.unlit ? ShadingModel::Unlit : ShadingModel::Lit;

		// Linear factors become sRGB-encoded floats; alpha stays linear
		std::array<float, 4> baseColor = {};
		std::ranges::copy(pbr.base_color_factor, baseColor.begin());
		m_Warnings.ClampChannels(baseColor, 1.0f, AppendJSONPointer(pbrPointer, "baseColorFactor"),
			"The base color factor (baseColorFactor)");
		material.BaseColor = { LinearToSRGB(baseColor[0]), LinearToSRGB(baseColor[1]), LinearToSRGB(baseColor[2]),
			baseColor[3] };
		std::array<float, 3> emissive = {};
		std::ranges::copy(source.emissive_factor, emissive.begin());
		m_Warnings.ClampChannels(
			emissive, 0.0f, AppendJSONPointer(pointer, "emissiveFactor"), "The emissive factor (emissiveFactor)");
		material.Emissive = { LinearToSRGB(emissive[0]), LinearToSRGB(emissive[1]), LinearToSRGB(emissive[2]) };

		material.Metallic = static_cast<float>(m_Warnings.Clamp(pbr.metallic_factor, 0.0, 1.0, 1.0,
			AppendJSONPointer(pbrPointer, "metallicFactor"), "The metallic factor (metallicFactor)"));
		material.Roughness = static_cast<float>(m_Warnings.Clamp(pbr.roughness_factor, 0.0, 1.0, 1.0,
			AppendJSONPointer(pbrPointer, "roughnessFactor"), "The roughness factor (roughnessFactor)"));
		if (source.has_emissive_strength)
		{
			const std::string strengthPointer = AppendJSONPointer(
				AppendJSONPointer(AppendJSONPointer(pointer, "extensions"), "KHR_materials_emissive_strength"),
				"emissiveStrength");
			material.EmissiveStrength = static_cast<float>(m_Warnings.Clamp(source.emissive_strength.emissive_strength,
				0.0, 1.0e6, 1.0, strengthPointer, "The emissive strength (KHR_materials_emissive_strength)"));
		}
		// cgltf sets a textureInfo's scale and strength to 1 when it parses one; an absent one keeps 0
		if (source.normal_texture.texture != nullptr)
		{
			material.NormalScale = static_cast<float>(m_Warnings.Clamp(source.normal_texture.scale, -100.0, 100.0, 1.0,
				AppendJSONPointer(AppendJSONPointer(pointer, "normalTexture"), "scale"),
				"The normal scale (normalTexture.scale)"));
		}
		if (source.occlusion_texture.texture != nullptr)
		{
			material.OcclusionStrength = static_cast<float>(m_Warnings.Clamp(source.occlusion_texture.scale, 0.0, 1.0,
				1.0, AppendJSONPointer(AppendJSONPointer(pointer, "occlusionTexture"), "strength"),
				"The occlusion strength (occlusionTexture.strength)"));
		}
		switch (source.alpha_mode)
		{
			case cgltf_alpha_mode_opaque:
			case cgltf_alpha_mode_max_enum:
				material.AlphaMode = AlphaMode::Opaque;
				break;
			case cgltf_alpha_mode_mask:
				material.AlphaMode = AlphaMode::Mask;
				break;
			case cgltf_alpha_mode_blend:
				material.AlphaMode = AlphaMode::Blend;
				break;
		}
		material.AlphaCutoff = static_cast<float>(m_Warnings.Clamp(source.alpha_cutoff, 0.0, 1.0, 0.5,
			AppendJSONPointer(pointer, "alphaCutoff"), "The alpha cutoff (alphaCutoff)"));
		material.DoubleSided = source.double_sided != 0;

		const std::array<SlotMapping, 5> slots = {
			SlotMapping{ &pbr.base_color_texture, GltfColorSpace::SRGB, "pbrMetallicRoughness", "baseColorTexture",
				&material.BaseColorTexture },
			SlotMapping{
				&source.emissive_texture, GltfColorSpace::SRGB, "", "emissiveTexture", &material.EmissiveTexture },
			SlotMapping{ &pbr.metallic_roughness_texture, GltfColorSpace::Linear, "pbrMetallicRoughness",
				"metallicRoughnessTexture", &material.MetallicRoughnessTexture },
			SlotMapping{
				&source.occlusion_texture, GltfColorSpace::Linear, "", "occlusionTexture", &material.OcclusionTexture },
			SlotMapping{ &source.normal_texture, GltfColorSpace::Linear, "", "normalTexture", &material.NormalTexture }
		};
		for (const SlotMapping& mapping : slots)
		{
			const std::string& owner = mapping.Parent.empty() ? pointer : pbrPointer;
			Result<TextureSlot> slot =
				MakeSlot(*mapping.View, mapping.ColorSpace, AppendJSONPointer(owner, mapping.Name));
			if (!slot.IsOk())
				return slot.GetError();
			*mapping.Slot = std::move(slot).GetValue();
		}
		return material;
	}

	Result<TextureSlot> GltfMaterialBuilder::MakeSlot(
		const cgltf_texture_view& view, GltfColorSpace colorSpace, const std::string& pointer)
	{
		TextureSlot slot;
		if (view.texture == nullptr)
			return slot;

		const size_t texture = GetGltfIndex(m_Data.textures, view.texture);
		const std::optional<uint32_t> subAsset = GetGltfTextureIndex(m_Data, view, colorSpace);
		if (!subAsset.has_value())
		{
			m_Warnings.Warn(AppendJSONPointer(pointer, "index"),
				fmt::format("texture {} has no PNG or JPEG image: its source is missing, or only KHR_texture_basisu or "
							"EXT_texture_webp provides one, which Onyx does not decode; the slot stays empty",
					texture));
		}
		else if (!std::ranges::binary_search(m_MissingTextures, *subAsset))
		{
			const std::optional<AssetHandle> handle = m_SubAssets.Find(AssetType::Texture, *subAsset);
			OX_CORE_ASSERT(
				handle.has_value(), "The sub-asset table lacks (Texture, {}), which ListSubAssets lists", *subAsset);
			if (!handle.has_value())
			{
				return Error{ .Code = ErrorCode::Internal,
					.Message =
						fmt::format("the sub-asset table lacks (Texture, {}), which ListSubAssets lists", *subAsset) };
			}
			slot.Texture = *handle;
		}

		// KHR_texture_transform's texCoord overrides the slot's; meshes carry UV sets 0 and 1 only
		int64_t texCoord = view.texcoord;
		std::string texCoordPointer = AppendJSONPointer(pointer, "texCoord");
		const std::string transformPointer =
			AppendJSONPointer(AppendJSONPointer(pointer, "extensions"), "KHR_texture_transform");
		if (view.has_transform && view.transform.has_texcoord)
		{
			texCoord = view.transform.texcoord;
			texCoordPointer = AppendJSONPointer(transformPointer, "texCoord");
		}
		if (texCoord == 0 || texCoord == 1)
			slot.TexCoord = static_cast<uint32_t>(texCoord);
		else
		{
			m_Warnings.Warn(std::move(texCoordPointer),
				fmt::format("texCoord {} names a UV set that meshes do not keep (only 0 and 1), so the slot reads UV "
							"set 0",
					texCoord));
		}
		if (view.has_transform)
			SetTransform(view.transform, transformPointer, slot);

		if (view.texture->sampler != nullptr)
		{
			const SamplerState& sampler = GetSampler(*view.texture->sampler);
			slot.WrapU = sampler.WrapU;
			slot.WrapV = sampler.WrapV;
			slot.Filter = sampler.Filter;
		}
		return slot;
	}

	void GltfMaterialBuilder::SetTransform(
		const cgltf_texture_transform& transform, const std::string& pointer, TextureSlot& slot) const
	{
		// The fields have no range, so a value that is not finite takes the identity's (§3.2's non-finite numbers)
		if (std::isfinite(transform.offset[0]) && std::isfinite(transform.offset[1]))
			slot.Offset = { transform.offset[0], transform.offset[1] };
		else
		{
			m_Warnings.Warn(AppendJSONPointer(pointer, "offset"),
				"the texture transform's offset is not finite, so it takes its default, (0, 0)");
		}
		if (const std::optional<float> degrees = ToFiniteFloat(transform.rotation * DegreesPerRadian))
			slot.Rotation = *degrees;
		else
		{
			m_Warnings.Warn(AppendJSONPointer(pointer, "rotation"),
				"the texture transform's rotation is not finite in degrees, so it takes its default, 0");
		}
		if (std::isfinite(transform.scale[0]) && std::isfinite(transform.scale[1]))
			slot.Scale = { transform.scale[0], transform.scale[1] };
		else
		{
			m_Warnings.Warn(AppendJSONPointer(pointer, "scale"),
				"the texture transform's scale is not finite, so it takes its default, (1, 1)");
		}
	}

	const GltfMaterialBuilder::SamplerState& GltfMaterialBuilder::GetSampler(const cgltf_sampler& sampler)
	{
		const size_t index = GetGltfIndex(m_Data.samplers, &sampler);
		std::optional<SamplerState>& state = m_Samplers[index];
		if (state.has_value())
			return *state;

		// An invalid value takes the spec's default with one warning per sampler: its first use maps it
		const std::string pointer = AppendJSONPointer("/samplers", index);
		state = SamplerState{};
		const std::array<std::pair<std::string_view, TextureWrap*>, 2> wraps = { std::pair{ "wrapS", &state->WrapU },
			std::pair{ "wrapT", &state->WrapV } };
		const std::array<int64_t, 2> wrapValues = { GetStoredValue(sampler.wrap_s), GetStoredValue(sampler.wrap_t) };
		for (size_t axis = 0; axis < wraps.size(); ++axis)
		{
			if (const std::optional<TextureWrap> wrap = MapWrap(wrapValues[axis]))
				*wraps[axis].second = *wrap;
			else
			{
				m_Warnings.Warn(AppendJSONPointer(pointer, wraps[axis].first),
					fmt::format("{} {} is no glTF wrap mode (10497, 33071 or 33648), so it takes its default, "
								"Repeat",
						wraps[axis].first, wrapValues[axis]));
			}
		}

		// magFilter 9728 is Nearest and 9729 Linear; an absent one (0) leaves the choice to Onyx: Linear
		const int64_t filter = GetStoredValue(sampler.mag_filter);
		if (filter == NearestFilter)
			state->Filter = TextureFilter::Nearest;
		else if (filter != 0 && filter != LinearFilter)
		{
			m_Warnings.Warn(AppendJSONPointer(pointer, "magFilter"),
				fmt::format("magFilter {} is no glTF magnification filter (9728 or 9729), so it takes Linear", filter));
		}
		return *state;
	}

}
