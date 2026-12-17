#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/AudioClipAsset.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "OnyxTools/Import/ImageImporter.h"
#include "Support/GeneratedFixture.h"
#include "Support/Testing.h"
#include "Unit/FeatureTest/FeatureTestAssets.h"
#include "Unit/FeatureTest/FeatureTestProject.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The unit cases of the Feature Test project's generated binary assets (Design/Testing.md §3, §5.1): the committed
// files are their generators' output, and a cooked copy of the project gives the products that they specify
namespace Onyx {

	namespace {

		constexpr std::string_view GridFile = "Tests/FeatureTest/Assets/Textures/Grid.png";

		// The value of result; an error fails the running case with its text
		template<typename T>
		T RequireValue(Result<T> result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
			return std::move(result).GetValue();
		}

		// Keeps the products of one in-memory import
		class ProductCapture final : public IProductSink
		{
		public:
			Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) override
			{
				m_Products.push_back(Product{ .Type = type, .Index = index, .Bytes = std::move(cookedBytes) });
				return {};
			}

			// The bytes of product (type, index); nullptr when the importer wrote none
			const Buffer* FindProduct(AssetType type, uint32_t index) const
			{
				const auto found = std::ranges::find_if(m_Products,
					[type, index](const Product& product) { return product.Type == type && product.Index == index; });
				return found == m_Products.end() ? nullptr : &found->Bytes;
			}
		private:
			struct Product
			{
				AssetType Type = AssetType::None;
				uint32_t Index = 0;
				Buffer Bytes = {};
			};

			std::vector<Product> m_Products;
		};

		// The texture that the engine's image importer decodes from PNG bytes (ImageImporter, Assets.md §3.3): SRGB
		// without mips, so its pixels are the file's texels as stored. REQUIREs, so call it as a statement (S4).
		TextureData DecodePNG(std::span<const std::byte> bytes)
		{
			const ImportSource source{ .Path = "Assets/Textures/Grid.png",
				.Bytes = Buffer::Copy(bytes),
				.Handle = Testing::GridTextureHandle,
				.Settings = TextureImportSettings{ .ColorSpace = TextureColorSpace::SRGB, .GenerateMips = false } };
			ProductCapture products;
			const ImportResult result = ImageImporter().Import(source, {}, products);
			REQUIRE(result.Succeeded);
			CHECK(result.Diagnostics.empty());
			const Buffer* product = products.FindProduct(AssetType::Texture, 0);
			REQUIRE(product != nullptr);
			return RequireValue(ReadCookedTexture(*product));
		}

		// The runtime bytes of handle, read through manager; REQUIREs, so call it as a statement (S4)
		Buffer ReadProduct(AssetManager& manager, AssetHandle handle)
		{
			return RequireValue(manager.ReadRuntimeData(handle));
		}

		// The paths of the .meta files below directory, relative to it, in path byte order (FileSystem::ListDirectory's
		// order); a listing error fails the running case, so call it as a statement (S4)
		std::vector<std::string> ListMetaFiles(std::string_view directory)
		{
			std::vector<std::string> paths;
			for (const DirectoryEntry& entry : RequireValue(FileSystem::ListDirectory(directory, true)))
			{
				if (entry.Type == FileType::File && GetExtension(entry.Path) == ".meta")
					paths.push_back(entry.Path);
			}
			return paths;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE(
			"FeatureTestAssets: every committed binary asset equals its generator's output and stays within 64 KiB")
		{
			for (const Testing::FeatureTestAsset& asset : Testing::FeatureTestAssets)
			{
				CAPTURE(asset.Path);
				const Buffer bytes = RequireValue(asset.Generate());
				CHECK(Testing::CheckGeneratedFixture(asset.Path, bytes.GetBytes()));
				CHECK(bytes.GetSize() <= Testing::MaxFeatureTestAssetSize);
			}

			// The committed Grid.png, read through Platform (Design/Testing.md §3), decodes through the engine's own
			// image importer to the generator's texels
			const Image grid = Testing::MakeGridImage();
			const Buffer png =
				RequireValue(FileSystem::ReadFile(JoinPath(Testing::GetRepositoryDirectory(), GridFile)));
			const TextureData decoded = DecodePNG(png.GetBytes());
			CHECK(decoded.Width == grid.GetWidth());
			CHECK(decoded.Height == grid.GetHeight());
			CHECK(decoded.MipCount == 1);
			CHECK(decoded.Format == TextureFormat::RGBA8SRGB);
			CHECK(std::ranges::equal(decoded.Pixels.GetBytes(), grid.GetPixels()));
		}

		TEST_CASE("FeatureTestAssets: cooking a copy of the project reports only the clips' Info lines and leaves "
				  "every .meta byte-identical")
		{
			Testing::CookedFeatureTestProject project;
			const AssetManager& manager = project.GetAssetManager();
			const AssetRegistry& registry = manager.GetRegistry();
			const AssetRefreshReport& report = manager.GetInitialScanReport();

			// The cooks report only the facts that AudioClipImporter states, one Info line per clip with its channels,
			// rate and length (Assets.md §3.3): no warning, no error and no line about any other file. GetAll lists
			// files in path order, and the report sorts by path.
			std::vector<std::string> clipPaths;
			for (const AssetMetadata* metadata : registry.GetAll())
			{
				if (metadata->Type == AssetType::AudioClip)
					clipPaths.push_back(metadata->Path);
			}
			CHECK_FALSE(clipPaths.empty());
			std::vector<std::string> reportedPaths;
			for (const AssetDiagnostic& diagnostic : report.Diagnostics)
			{
				CAPTURE(diagnostic.Path);
				CAPTURE(diagnostic.Pointer);
				CAPTURE(diagnostic.Message);
				CHECK(diagnostic.Severity == DiagnosticSeverity::Info);
				reportedPaths.push_back(diagnostic.Path);
			}
			CHECK(reportedPaths == clipPaths);
			// The committed sub-asset tables are the cooker's, so nothing was added, renamed or lost
			CHECK(report.SubAssetChanges.empty());

			// The copy holds exactly the .meta files of the committed project, both listed through Platform in path
			// byte order, and each is still the committed file, byte for byte: a .meta that the cook added, deleted or
			// rewrote fails the case. The list comes from the committed files, so a work package that adds an asset
			// extends it without editing this case.
			const std::string committedDirectory =
				JoinPath(Testing::GetRepositoryDirectory(), Testing::FeatureTestDirectory);
			const std::vector<std::string> committedMetas = ListMetaFiles(committedDirectory);
			const std::vector<std::string> copiedMetas = ListMetaFiles(project.GetDirectory());
			CHECK_FALSE(committedMetas.empty());
			CHECK(copiedMetas == committedMetas);
			for (const std::string& path : committedMetas)
			{
				CAPTURE(path);
				const Buffer committed = RequireValue(FileSystem::ReadFile(JoinPath(committedDirectory, path)));
				const Result<Buffer> copied = FileSystem::ReadFile(JoinPath(project.GetDirectory(), path));
				CHECK(copied.IsOk());
				if (copied.IsOk())
					CHECK(copied.GetValue().GetText() == committed.GetText());
			}
		}

		TEST_CASE("FeatureTestAssets: the clips, the model, the environment and the texture cook to their specified "
				  "products")
		{
			Testing::CookedFeatureTestProject project;
			AssetManager& manager = project.GetAssetManager();
			const AssetRegistry& registry = manager.GetRegistry();

			// Tone.wav: 11,025 stereo frames at 44.1 kHz last 12,000 frames at 48 kHz, and the clip does not stream
			CHECK(registry.FindByPath("Assets/Audio/Tone.wav") == Testing::ToneClipHandle);
			const Buffer toneBytes = ReadProduct(manager, Testing::ToneClipHandle);
			const CookedClipInfo tone = RequireValue(ReadCookedClipInfo(toneBytes));
			CHECK(tone.LengthFrames == 12000);
			CHECK(tone.Channels == 2);
			CHECK(tone.SourceRate == 44100);
			CHECK(tone.SourceFrames == Testing::ToneFrameCount);
			const Ref<const AudioClipAsset> toneClip =
				RequireValue(manager.Get<AudioClipAsset>(Testing::ToneClipHandle));
			CHECK_FALSE(toneClip->Stream);

			// Loop.wav: 24,000 mono frames at 8 kHz last 144,000 frames at 48 kHz, and the clip streams
			CHECK(registry.FindByPath("Assets/Audio/Loop.wav") == Testing::LoopClipHandle);
			const Buffer loopBytes = ReadProduct(manager, Testing::LoopClipHandle);
			const CookedClipInfo loop = RequireValue(ReadCookedClipInfo(loopBytes));
			CHECK(loop.LengthFrames == 144000);
			CHECK(loop.Channels == 1);
			CHECK(loop.SourceRate == Testing::LoopSampleRate);
			CHECK(loop.SourceFrames == Testing::LoopFrameCount);
			const Ref<const AudioClipAsset> loopClip =
				RequireValue(manager.Get<AudioClipAsset>(Testing::LoopClipHandle));
			CHECK(loopClip->Stream);
			CHECK(loopClip->LengthFrames == 144000);

			// Tiny.glb: a parent node and its child, each with a mesh and its materials, all sub-assets of the model;
			// the embedded image is a Texture sub-asset, and the material samples it as its base color
			CHECK(registry.FindByPath("Assets/Models/Tiny.glb") == Testing::TinyModelHandle);
			const Buffer modelBytes = ReadProduct(manager, Testing::TinyModelHandle);
			const ModelData model = RequireValue(ReadCookedModel(modelBytes));
			REQUIRE(model.Nodes.size() == 2);
			CHECK_FALSE(model.Nodes[0].Parent.has_value());
			CHECK(model.Nodes[1].Parent == std::optional<uint32_t>(0));
			for (const ModelNode& node : model.Nodes)
			{
				CAPTURE(node.Name);
				const AssetMetadata* mesh = registry.Find(node.Mesh);
				REQUIRE(mesh != nullptr);
				CHECK(mesh->Type == AssetType::Mesh);
				CHECK(mesh->Parent == Testing::TinyModelHandle);
				CHECK_FALSE(node.Materials.empty());
				for (const AssetHandle materialHandle : node.Materials)
				{
					const AssetMetadata* material = registry.Find(materialHandle);
					REQUIRE(material != nullptr);
					CHECK(material->Type == AssetType::Material);
					CHECK(material->Parent == Testing::TinyModelHandle);
				}
			}
			const AssetHandle texture = registry.FindSubAsset(Testing::TinyModelHandle, AssetType::Texture, 0);
			REQUIRE(texture.IsValid());
			REQUIRE_FALSE(model.Nodes[0].Materials.empty());
			const Ref<const MaterialAsset> material =
				RequireValue(manager.Get<MaterialAsset>(model.Nodes[0].Materials[0]));
			CHECK(material->BaseColorTexture.Texture == texture);
			const Ref<const TextureData> checker = RequireValue(manager.Get<TextureData>(texture));
			CHECK(checker->Width == Testing::TinyCheckerSize);
			CHECK(checker->Height == Testing::TinyCheckerSize);

			// Tiny.hdr: no texel is infinite or NaN (a half whose exponent bits are all set), and the sun is brighter
			// than 1 (half 0x3C00; positive halves order as their bits)
			CHECK(registry.FindByPath("Assets/Environments/Tiny.hdr") == Testing::TinyEnvironmentHandle);
			const Buffer environmentBytes = ReadProduct(manager, Testing::TinyEnvironmentHandle);
			const EnvironmentData environment = RequireValue(ReadCookedEnvironment(environmentBytes));
			CHECK(environment.Width == Testing::TinyHDRWidth);
			CHECK(environment.Height == Testing::TinyHDRHeight);
			const std::span<const std::byte> halves = environment.Pixels.GetBytes();
			size_t nonFiniteCount = 0;
			uint32_t brightest = 0;
			for (size_t offset = 0; offset + 1 < halves.size(); offset += 2)
			{
				const uint32_t bits =
					std::to_integer<uint32_t>(halves[offset]) | (std::to_integer<uint32_t>(halves[offset + 1]) << 8u);
				nonFiniteCount += (bits & 0x7C00u) == 0x7C00u ? 1u : 0u;
				brightest = std::max(brightest, bits & 0x7FFFu);
			}
			CHECK(nonFiniteCount == 0);
			CHECK(brightest > 0x3C00u);

			// Grid.png: its size, with the full mip chain down to 1 × 1
			CHECK(registry.FindByPath("Assets/Textures/Grid.png") == Testing::GridTextureHandle);
			const Buffer gridBytes = ReadProduct(manager, Testing::GridTextureHandle);
			const TextureData grid = RequireValue(ReadCookedTexture(gridBytes));
			CHECK(grid.Width == Testing::GridSize);
			CHECK(grid.Height == Testing::GridSize);
			CHECK(grid.MipCount == GetFullMipCount(Testing::GridSize, Testing::GridSize));
			CHECK(grid.MipCount == 7);
		}
	}

}
