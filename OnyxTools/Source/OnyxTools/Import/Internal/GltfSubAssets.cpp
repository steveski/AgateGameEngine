#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfSubAssets.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "OnyxTools/Import/Internal/GltfSource.h"

#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	// cgltf holds at most MaxGltfAllocationSize bytes of images, so 2 × image index + 1 always fits a uint32_t
	static_assert(MaxGltfAllocationSize / sizeof(cgltf_image) <= (std::numeric_limits<uint32_t>::max() - 1) / 2);

	namespace {

		// The texture views of the material slots that Onyx maps, with their color spaces (§3.2 Texture slot row)
		std::array<std::pair<const cgltf_texture_view*, GltfColorSpace>, 5> GetMaterialSlots(
			const cgltf_material& material)
		{
			return { { { &material.pbr_metallic_roughness.base_color_texture, GltfColorSpace::SRGB },
				{ &material.emissive_texture, GltfColorSpace::SRGB },
				{ &material.pbr_metallic_roughness.metallic_roughness_texture, GltfColorSpace::Linear },
				{ &material.normal_texture, GltfColorSpace::Linear },
				{ &material.occlusion_texture, GltfColorSpace::Linear } } };
		}

		// The file name of an image's URI, which Parse has JSON-decoded, after percent-decoding; empty for a data: URI
		std::string GetUriFileName(const char* uri)
		{
			if (uri == nullptr)
				return {};
			std::string text(uri);
			if (text.starts_with("data:"))
				return {};
			text.resize(cgltf_decode_uri(text.data()));
			const size_t slash = text.find_last_of('/');
			return slash == std::string::npos ? text : text.substr(slash + 1);
		}

		uint32_t ToIndex(size_t index)
		{
			OX_CORE_ASSERT(index <= std::numeric_limits<uint32_t>::max(), "Index {} exceeds a sub-asset index", index);
			return static_cast<uint32_t>(index);
		}

	}

	bool IsGltfTrianglePrimitive(const cgltf_primitive& primitive)
	{
		const bool isTriangles = primitive.type == cgltf_primitive_type_triangles
			|| primitive.type == cgltf_primitive_type_triangle_strip
			|| primitive.type == cgltf_primitive_type_triangle_fan;
		return isTriangles && cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0) != nullptr;
	}

	std::optional<uint32_t> GetGltfTextureIndex(
		const cgltf_data& data, const cgltf_texture_view& view, GltfColorSpace colorSpace)
	{
		if (view.texture == nullptr || view.texture->image == nullptr)
			return std::nullopt;
		const size_t image = GetGltfIndex(data.images, view.texture->image);
		return static_cast<uint32_t>(2 * image + static_cast<uint32_t>(colorSpace));
	}

	Result<std::vector<SubAssetDescriptor>> ListGltfSubAssets(const cgltf_data& data, std::string_view sourcePath)
	{
		std::vector<uint32_t> textures;
		for (size_t material = 0; material < data.materials_count; ++material)
		{
			for (const auto& [view, colorSpace] : GetMaterialSlots(data.materials[material]))
			{
				if (const std::optional<uint32_t> texture = GetGltfTextureIndex(data, *view, colorSpace))
					textures.push_back(*texture);
			}
		}
		std::ranges::sort(textures);
		const auto duplicates = std::ranges::unique(textures);
		textures.erase(duplicates.begin(), duplicates.end());

		bool hasDefaultMaterial = false;
		for (size_t mesh = 0; mesh < data.meshes_count && !hasDefaultMaterial; ++mesh)
		{
			const std::span<const cgltf_primitive> primitives(
				data.meshes[mesh].primitives, data.meshes[mesh].primitives_count);
			hasDefaultMaterial = std::ranges::any_of(primitives, [](const cgltf_primitive& primitive) {
				return primitive.material == nullptr && IsGltfTrianglePrimitive(primitive);
			});
		}

		const uint64_t count = static_cast<uint64_t>(textures.size()) + data.meshes_count + data.materials_count
			+ (hasDefaultMaterial ? 1u : 0u);
		if (count > MaxSubAssets)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{} defines {} sub-assets ({} meshes, {} materials and {} textures), more than "
									   "the {} that a model may define",
					sourcePath, count, data.meshes_count, data.materials_count, textures.size(), MaxSubAssets) };
		}

		std::vector<SubAssetDescriptor> descriptors;
		descriptors.reserve(static_cast<size_t>(count));
		for (const uint32_t texture : textures)
		{
			const cgltf_image& image = data.images[texture / 2];
			const std::string pointer = AppendJSONPointer(AppendJSONPointer("/images", texture / 2), "name");
			Result<std::string> name = DecodeGltfString(image.name, sourcePath, pointer);
			if (!name.IsOk())
				return name.GetError();
			std::string text = std::move(name).GetValue();
			if (text.empty())
				text = GetUriFileName(image.uri);
			descriptors.push_back(
				SubAssetDescriptor{ .Kind = AssetType::Texture, .Index = texture, .Name = std::move(text) });
		}
		for (size_t mesh = 0; mesh < data.meshes_count; ++mesh)
		{
			const std::string pointer = AppendJSONPointer(AppendJSONPointer("/meshes", mesh), "name");
			Result<std::string> name = DecodeGltfString(data.meshes[mesh].name, sourcePath, pointer);
			if (!name.IsOk())
				return name.GetError();
			descriptors.push_back(SubAssetDescriptor{
				.Kind = AssetType::Mesh, .Index = ToIndex(mesh), .Name = std::move(name).GetValue() });
		}
		for (size_t material = 0; material < data.materials_count; ++material)
		{
			const std::string pointer = AppendJSONPointer(AppendJSONPointer("/materials", material), "name");
			Result<std::string> name = DecodeGltfString(data.materials[material].name, sourcePath, pointer);
			if (!name.IsOk())
				return name.GetError();
			descriptors.push_back(SubAssetDescriptor{
				.Kind = AssetType::Material, .Index = ToIndex(material), .Name = std::move(name).GetValue() });
		}
		if (hasDefaultMaterial)
			descriptors.push_back(SubAssetDescriptor{ .Kind = AssetType::Material, .Index = DefaultMaterialIndex });
		return descriptors;
	}

	GltfSubAssetTable::GltfSubAssetTable(std::span<const SubAssetRecord> records)
	{
		m_Entries.reserve(records.size());
		for (const SubAssetRecord& record : records)
			m_Entries.push_back(Entry{ .Kind = record.Kind, .Index = record.Index, .Handle = record.Handle });
		std::ranges::sort(m_Entries, [](const Entry& first, const Entry& second) {
			return std::pair(first.Kind, first.Index) < std::pair(second.Kind, second.Index);
		});
	}

	std::optional<AssetHandle> GltfSubAssetTable::Find(AssetType kind, uint32_t index) const
	{
		const auto entry = std::ranges::lower_bound(m_Entries, std::pair(kind, index), std::less<>(),
			[](const Entry& candidate) { return std::pair(candidate.Kind, candidate.Index); });
		if (entry == m_Entries.end() || entry->Kind != kind || entry->Index != index)
			return std::nullopt;
		return entry->Handle;
	}

}
