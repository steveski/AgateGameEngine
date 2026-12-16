#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// In-memory imports for the importer and cooker tests (Design/Assets.md §3.1, §13): a case runs an importer as
// CookSource runs it (ListSubAssets, MatchSubAssets for the first-import handles, Import) but keeps the products in
// memory, so it checks diagnostics and cooked bytes without a cache directory. Main thread.
namespace Onyx::Testing {

	// The handle of every in-memory import's source: a fixed generated value, so sub-asset handles repeat run to run
	inline constexpr AssetHandle ImportSourceHandle{ 0x5d2c8e41a7f30b96 };

	// One product that an importer wrote
	struct CapturedProduct
	{
		AssetType Type = AssetType::None;
		uint32_t Index = 0;
		Buffer Bytes = {};
	};

	// What one in-memory import produced
	struct ImportCapture
	{
		bool Succeeded = false; // ImportResult::Succeeded; false when ListSubAssets failed
		// Import's diagnostics; when ListSubAssets failed, its error as one Error diagnostic, as CookSource reports it
		std::vector<AssetDiagnostic> Diagnostics = {};
		std::vector<SubAssetRecord> SubAssets = {}; // The first-import table that Import received, in .meta order
		std::vector<CapturedProduct> Products = {}; // In the order the importer wrote them

		// The bytes of product (type, index); nullptr when the importer wrote none
		const Buffer* FindProduct(AssetType type, uint32_t index) const
		{
			for (const CapturedProduct& product : Products)
			{
				if (product.Type == type && product.Index == index)
					return &product.Bytes;
			}
			return nullptr;
		}

		// The first diagnostic of severity; nullptr when there is none
		const AssetDiagnostic* FindDiagnostic(DiagnosticSeverity severity) const
		{
			for (const AssetDiagnostic& diagnostic : Diagnostics)
			{
				if (diagnostic.Severity == severity)
					return &diagnostic;
			}
			return nullptr;
		}

		// The first diagnostic of severity whose Pointer is pointer or lies below it ("/buffers/0" also finds
		// "/buffers/0/uri"); nullptr when there is none
		const AssetDiagnostic* FindDiagnosticUnder(DiagnosticSeverity severity, std::string_view pointer) const
		{
			for (const AssetDiagnostic& diagnostic : Diagnostics)
			{
				const std::string_view found = diagnostic.Pointer;
				const bool isBelow =
					found.size() > pointer.size() && found.starts_with(pointer) && found[pointer.size()] == '/';
				if (diagnostic.Severity == severity && (found == pointer || isBelow))
					return &diagnostic;
			}
			return nullptr;
		}

		// The first diagnostic of severity whose Message contains part; nullptr when there is none
		const AssetDiagnostic* FindDiagnosticNaming(DiagnosticSeverity severity, std::string_view part) const
		{
			for (const AssetDiagnostic& diagnostic : Diagnostics)
			{
				if (diagnostic.Severity == severity && diagnostic.Message.find(part) != std::string::npos)
					return &diagnostic;
			}
			return nullptr;
		}

		// The number of diagnostics of severity
		size_t CountDiagnostics(DiagnosticSeverity severity) const
		{
			return static_cast<size_t>(std::count_if(Diagnostics.begin(), Diagnostics.end(),
				[severity](const AssetDiagnostic& diagnostic) { return diagnostic.Severity == severity; }));
		}

		// The handle of sub-asset (kind, index) in SubAssets; a null handle when the importer listed none
		AssetHandle FindSubAsset(AssetType kind, uint32_t index) const
		{
			for (const SubAssetRecord& record : SubAssets)
			{
				if (record.Kind == kind && record.Index == index)
					return record.Handle;
			}
			return {};
		}
	};

	namespace Detail {

		// Keeps every product an importer writes, in order
		class ProductCollector final : public IProductSink
		{
		public:
			Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) override
			{
				m_Products.push_back(CapturedProduct{ .Type = type, .Index = index, .Bytes = std::move(cookedBytes) });
				return {};
			}

			// The products written so far; the collector is empty afterwards
			std::vector<CapturedProduct> TakeProducts() { return std::exchange(m_Products, {}); }
		private:
			std::vector<CapturedProduct> m_Products;
		};

	}

	// The value of result; an error fails the running case with its text
	template<typename T>
	T RequireValue(Result<T> result)
	{
		if (!result.IsOk())
			FAIL(result.GetError().ToString());
		return std::move(result).GetValue();
	}

	// The import source of bytes at the project path path ("Assets/Models/Ship.gltf") with ImportSourceHandle, settings
	// (the alternative of the importer's type) and the dependency files
	inline ImportSource MakeImportSource(
		std::string_view path, Buffer bytes, ImportSettings settings, std::vector<ImportFile> files = {})
	{
		return ImportSource{ .Path = std::string(path),
			.Bytes = std::move(bytes),
			.Handle = ImportSourceHandle,
			.Settings = settings,
			.Files = std::move(files) };
	}

	// Runs importer on source as CookSource does: ListSubAssets, MatchSubAssets against no recorded table and no taken
	// handle (the first-import handles of §2.3), then Import into memory
	inline ImportCapture CaptureImport(const IAssetImporter& importer, const ImportSource& source)
	{
		ImportCapture capture;
		const Result<std::vector<SubAssetDescriptor>> found = importer.ListSubAssets(source);
		if (!found.IsOk())
		{
			const Error& error = found.GetError();
			capture.Diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = source.Path,
				.Pointer = error.Pointer,
				.Message = error.Message });
			return capture;
		}
		capture.SubAssets =
			MatchSubAssets(source.Handle, {}, found.GetValue(), [](AssetHandle) { return false; }).Records;
		Detail::ProductCollector collector;
		ImportResult result = importer.Import(source, capture.SubAssets, collector);
		capture.Succeeded = result.Succeeded;
		capture.Diagnostics = std::move(result.Diagnostics);
		capture.Products = collector.TakeProducts();
		return capture;
	}

	// The bytes of product (type, index) of capture; a missing product fails the running case
	inline const Buffer& RequireProduct(const ImportCapture& capture, AssetType type, uint32_t index)
	{
		INFO("Product (", static_cast<uint32_t>(type), ", ", index, ")");
		const Buffer* bytes = capture.FindProduct(type, index);
		REQUIRE(bytes != nullptr);
		return *bytes;
	}

	// The products of capture read back through their readers (Onyx/Asset/CookedFormats.h, MaterialAsset.h); a
	// missing or unreadable product fails the running case
	inline MeshData ReadMeshProduct(const ImportCapture& capture, uint32_t index)
	{
		return RequireValue(ReadCookedMesh(RequireProduct(capture, AssetType::Mesh, index)));
	}

	inline ModelData ReadModelProduct(const ImportCapture& capture)
	{
		return RequireValue(ReadCookedModel(RequireProduct(capture, AssetType::Model, 0)));
	}

	inline MaterialAsset ReadMaterialProduct(const ImportCapture& capture, uint32_t index)
	{
		const JSON document = RequireValue(ParseJSON(RequireProduct(capture, AssetType::Material, index).GetText()));
		return RequireValue(DeserializeMaterial(document, "the cooked material", nullptr));
	}

	inline TextureData ReadTextureProduct(const ImportCapture& capture, uint32_t index)
	{
		return RequireValue(ReadCookedTexture(RequireProduct(capture, AssetType::Texture, index)));
	}

	inline EnvironmentData ReadEnvironmentProduct(const ImportCapture& capture)
	{
		return RequireValue(ReadCookedEnvironment(RequireProduct(capture, AssetType::Environment, 0)));
	}

	inline CookedClipInfo ReadClipInfoProduct(const ImportCapture& capture)
	{
		return RequireValue(ReadCookedClipInfo(RequireProduct(capture, AssetType::AudioClip, 0)));
	}

	// The committed file repositoryPath (relative to the repository root), read through Platform's FileSystem; a read
	// error fails the running case
	inline Buffer ReadRepositoryFile(std::string_view repositoryPath)
	{
		return RequireValue(FileSystem::ReadFile(JoinPath(GetRepositoryDirectory(), repositoryPath)));
	}

	// The exact sRGB OETF of linear in double precision, rounded once to float: the reference of the imported material
	// and light colors, which Design/Assets.md §3.2 puts within 2e-6 of it
	inline float EncodeSRGB(double linear)
	{
		const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
		return static_cast<float>(encoded);
	}

	inline glm::vec3 EncodeSRGB(const glm::dvec3& linear)
	{
		return { EncodeSRGB(linear.x), EncodeSRGB(linear.y), EncodeSRGB(linear.z) };
	}

	// True when every component of actual lies within tolerance of expected's. Never throws, so a CHECK may call it.
	template<glm::length_t Length>
	bool IsNear(const glm::vec<Length, float>& actual, const glm::vec<Length, float>& expected, float tolerance)
	{
		return glm::all(glm::lessThanEqual(glm::abs(actual - expected), glm::vec<Length, float>(tolerance)));
	}

}
