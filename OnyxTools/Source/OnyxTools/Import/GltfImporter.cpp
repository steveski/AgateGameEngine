#include "oxpch.h"

#include "OnyxTools/Import/GltfImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Cook/CookedWriters.h"
#include "OnyxTools/Import/Internal/GltfMaterialBuilder.h"
#include "OnyxTools/Import/Internal/GltfMeshBuilder.h"
#include "OnyxTools/Import/Internal/GltfModelBuilder.h"
#include "OnyxTools/Import/Internal/GltfSource.h"
#include "OnyxTools/Import/Internal/GltfSubAssets.h"
#include "OnyxTools/Import/Internal/GltfWarnings.h"
#include "OnyxTools/Import/Internal/ImageTexture.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		// The extensions that the importer implements (§3.2), which therefore draw no warning here;
		// EXT_mesh_gpu_instancing warns at each node that uses it instead (the Other extensions row)
		constexpr std::array<std::string_view, 6> HandledExtensions = { "EXT_mesh_gpu_instancing",
			"KHR_lights_punctual", "KHR_materials_emissive_strength", "KHR_materials_unlit", "KHR_mesh_quantization",
			"KHR_texture_transform" };

		// Writes product (type, index) to sink: false, with the writer's or the sink's error as an Error diagnostic
		// naming path, when either fails
		bool WriteProduct(IProductSink& sink, AssetType type, uint32_t index, Result<Buffer> product,
			std::string_view path, std::vector<AssetDiagnostic>& diagnostics)
		{
			if (!product.IsOk())
			{
				diagnostics.push_back(Utils::MakeErrorDiagnostic(path, product.GetError()));
				return false;
			}
			const Result<void> written = sink.Write(type, index, std::move(product).GetValue());
			if (!written.IsOk())
			{
				diagnostics.push_back(Utils::MakeErrorDiagnostic(path, written.GetError()));
				return false;
			}
			return true;
		}

		// One warning per extension that extensionsUsed names and the importer ignores (§3.2 Other extensions row),
		// at its first entry; required ones never get here, since Load refused them
		Result<void> WarnUnhandledExtensions(
			const cgltf_data& data, std::string_view sourcePath, const Utils::GltfWarnings& warnings)
		{
			std::vector<std::string> reported;
			for (size_t index = 0; index < data.extensions_used_count; ++index)
			{
				const std::string pointer = AppendJSONPointer("/extensionsUsed", index);
				Result<std::string> name = Utils::DecodeGltfString(data.extensions_used[index], sourcePath, pointer);
				if (!name.IsOk())
					return name.GetError();
				if (std::ranges::find(HandledExtensions, name.GetValue()) != HandledExtensions.end()
					|| std::ranges::find(reported, name.GetValue()) != reported.end())
				{
					continue;
				}
				warnings.Warn(pointer,
					fmt::format(
						"the extension {} is not implemented, so the data that it adds is ignored", name.GetValue()));
				reported.push_back(std::move(name).GetValue());
			}
			return {};
		}

		// Cooks and writes the Texture products in index order, 2 × image + 0 in SRGB and + 1 in Linear, each with the
		// full mip chain. An image that is missing or undecodable has no product: it gets one warning, and its
		// texture indices go to missingTextures, so the slots that use it stay null. False after an Error diagnostic.
		bool WriteTextures(Utils::GltfSource& gltf, std::span<const SubAssetDescriptor> subAssets, IProductSink& sink,
			std::vector<uint32_t>& missingTextures, std::vector<AssetDiagnostic>& diagnostics)
		{
			const std::string& path = gltf.GetSource().Path;
			const Utils::GltfWarnings warnings(path, diagnostics);
			std::optional<size_t> failedImage; // The two textures of an image are adjacent
			for (const SubAssetDescriptor& subAsset : subAssets)
			{
				if (subAsset.Kind != AssetType::Texture)
					continue;
				const size_t image = subAsset.Index / 2;
				if (failedImage == image)
				{
					missingTextures.push_back(subAsset.Index);
					continue;
				}

				Buffer storage;
				const Result<std::span<const std::byte>> bytes = gltf.GetImageBytes(image, storage);
				if (!bytes.IsOk())
				{
					warnings.Warn(bytes.GetError().Pointer,
						fmt::format("{}; the material slots that use the image stay empty",
							Utils::DescribeError(bytes.GetError())));
					failedImage = image;
					missingTextures.push_back(subAsset.Index);
					continue;
				}

				const std::string pointer = AppendJSONPointer("/images", image);
				const TextureImportSettings settings{ .ColorSpace = subAsset.Index % 2 == 0 ? TextureColorSpace::SRGB
																							: TextureColorSpace::Linear,
					.GenerateMips = true };
				const size_t diagnosticCount = diagnostics.size();
				const Result<TextureData> texture =
					Utils::DecodeImageTexture(bytes.GetValue(), settings, diagnostics, path);
				for (size_t index = diagnosticCount; index < diagnostics.size(); ++index)
					diagnostics[index].Pointer = pointer;
				if (!texture.IsOk())
				{
					warnings.Warn(pointer,
						fmt::format("{}: image {} cannot be decoded, so the material slots that use it stay empty: {}",
							path, image, Utils::DescribeError(texture.GetError())));
					failedImage = image;
					missingTextures.push_back(subAsset.Index);
					continue;
				}
				if (!WriteProduct(sink, AssetType::Texture, subAsset.Index, WriteCookedTexture(texture.GetValue()),
						path, diagnostics))
				{
					return false;
				}
			}
			return true;
		}

		// Cooks and writes the Material products in index order, the default material last; stops at the first Error
		// diagnostic
		void WriteMaterials(const cgltf_data& data, std::span<const SubAssetDescriptor> subAssets,
			const Utils::GltfSubAssetTable& handles, std::span<const uint32_t> missingTextures, std::string_view path,
			IProductSink& sink, std::vector<AssetDiagnostic>& diagnostics)
		{
			const Utils::GltfWarnings warnings(path, diagnostics);
			Utils::GltfMaterialBuilder builder(data, handles, missingTextures, warnings);
			for (const SubAssetDescriptor& subAsset : subAssets)
			{
				if (subAsset.Kind != AssetType::Material)
					continue;
				const Result<MaterialAsset> material = builder.Build(subAsset.Index);
				if (!material.IsOk())
				{
					diagnostics.push_back(Utils::MakeErrorDiagnostic(path, material.GetError()));
					return;
				}
				if (!WriteProduct(sink, AssetType::Material, subAsset.Index, WriteCookedMaterial(material.GetValue()),
						path, diagnostics))
				{
					return;
				}
			}
		}

	}

	Result<std::vector<SubAssetDescriptor>> GltfImporter::ListSubAssets(const ImportSource& source) const
	{
		const Result<Scope<Utils::GltfSource>> gltf = Utils::GltfSource::Parse(source);
		if (!gltf.IsOk())
			return gltf.GetError();
		return Utils::ListGltfSubAssets(gltf.GetValue()->GetData(), source.Path);
	}

	ImportResult GltfImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const
	{
		const auto* settings = std::get_if<ModelImportSettings>(&source.Settings);
		OX_CORE_ASSERT(settings != nullptr, "A Model source takes ModelImportSettings, not settings alternative {}",
			source.Settings.index());
		OX_CORE_ASSERT(std::isfinite(settings->Scale) && settings->Scale > 0.0f,
			"The .meta reader admits only a Scale in 0.0001-10000, not {}", settings->Scale);

		// Steps 1-4 of §3.2 check the whole document before the first product is cooked; an error that step 5 finds
		// in a mesh's data still fails the import, and the caller discards the products written before it
		std::vector<AssetDiagnostic> diagnostics;
		const Result<Scope<Utils::GltfSource>> parsed = Utils::GltfSource::Parse(source);
		if (!parsed.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, parsed.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		Utils::GltfSource& gltf = *parsed.GetValue();
		const Result<std::vector<SubAssetDescriptor>> listed = Utils::ListGltfSubAssets(gltf.GetData(), source.Path);
		if (!listed.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, listed.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		if (!gltf.Load(diagnostics))
			return Utils::MakeImportResult(std::move(diagnostics));
		const cgltf_data& data = gltf.GetData();
		const Result<void> extensions =
			WarnUnhandledExtensions(data, source.Path, Utils::GltfWarnings(source.Path, diagnostics));
		if (!extensions.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, extensions.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}

		// Step 5: the products in (Type, Index) order, each written as soon as it is cooked, so the pixels of one
		// texture at most are held at a time. The materials come last: their slots need to know which images failed.
		std::vector<uint32_t> missingTextures;
		if (!WriteTextures(gltf, listed.GetValue(), sink, missingTextures, diagnostics))
			return Utils::MakeImportResult(std::move(diagnostics));

		const Utils::GltfSubAssetTable handles(subAssets);
		const Result<ModelData> model = Utils::BuildGltfModel(data, handles, *settings, source.Path, diagnostics);
		if (!model.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, model.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		if (!WriteProduct(sink, AssetType::Model, 0, WriteCookedModel(model.GetValue()), source.Path, diagnostics))
			return Utils::MakeImportResult(std::move(diagnostics));

		for (size_t mesh = 0; mesh < data.meshes_count; ++mesh)
		{
			const Result<MeshData> built = Utils::BuildGltfMesh(data, mesh, *settings, source.Path, diagnostics);
			if (!built.IsOk())
			{
				diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, built.GetError()));
				return Utils::MakeImportResult(std::move(diagnostics));
			}
			// ListGltfSubAssets bounds the mesh count by MaxSubAssets
			if (!WriteProduct(sink, AssetType::Mesh, static_cast<uint32_t>(mesh), WriteCookedMesh(built.GetValue()),
					source.Path, diagnostics))
			{
				return Utils::MakeImportResult(std::move(diagnostics));
			}
		}

		// ListGltfSubAssets lists the textures, so missingTextures is sorted
		WriteMaterials(data, listed.GetValue(), handles, missingTextures, source.Path, sink, diagnostics);
		return Utils::MakeImportResult(std::move(diagnostics));
	}

}
