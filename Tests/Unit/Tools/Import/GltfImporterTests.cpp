#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "Support/TempDirectory.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view ModelPath = "Assets/Models/Synthetic.gltf";
		constexpr std::string_view BinaryPath = "Assets/Models/Synthetic.bin";

		// The unit triangle in the XY plane, counter-clockwise seen from +Z, with +Z normals and glTF UVs (v down)
		constexpr std::array<float, 9> TrianglePositions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
		constexpr std::array<float, 9> TriangleNormals = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
		constexpr std::array<float, 6> TriangleTexCoords = { 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f };
		constexpr std::array<uint32_t, 3> TriangleIndices = { 0, 1, 2 };

		// The accessors of the unit triangle appended to document, in the order POSITION (accessor 0 of a fresh
		// document), NORMAL, TEXCOORD_0 and indices (accessor 3), as one triangle primitive
		JSON AddTrianglePrimitive(Testing::GltfDocument& document)
		{
			const uint32_t positions = document.AddFloatAccessor(TrianglePositions, "VEC3");
			const uint32_t normals = document.AddFloatAccessor(TriangleNormals, "VEC3");
			const uint32_t texCoords = document.AddFloatAccessor(TriangleTexCoords, "VEC2");
			const uint32_t indices = document.AddIndexAccessor(TriangleIndices);
			JSON attributes = { { "NORMAL", normals }, { "POSITION", positions }, { "TEXCOORD_0", texCoords } };
			return Testing::GltfDocument::MakePrimitive(std::move(attributes), indices);
		}

		// A document whose one root node, Triangle, holds mesh 0: the unit triangle
		Testing::GltfDocument MakeTriangleDocument()
		{
			Testing::GltfDocument document;
			const uint32_t mesh = document.AddMesh(AddTrianglePrimitive(document), "Triangle");
			document.AddNode(JSON{ { "mesh", mesh }, { "name", "Triangle" } });
			return document;
		}

		// Imports bytes as the .gltf at ModelPath with settings and the dependency files
		Testing::ImportCapture ImportModel(
			Buffer bytes, const ModelImportSettings& settings = {}, std::vector<ImportFile> files = {})
		{
			const GltfImporter importer{};
			return Testing::CaptureImport(
				importer, Testing::MakeImportSource(ModelPath, std::move(bytes), settings, std::move(files)));
		}

		// The one dependency file BinaryPath holding bytes, or missing when bytes is nullopt
		std::vector<ImportFile> MakeBinaryFile(std::optional<std::span<const std::byte>> bytes)
		{
			std::vector<ImportFile> files;
			files.push_back(ImportFile{ .Path = std::string(BinaryPath) });
			if (bytes)
				files.back().Bytes = Buffer::Copy(*bytes);
			return files;
		}

		// True when diagnostic names the file at path, in its Path or its Message
		bool NamesFile(const AssetDiagnostic& diagnostic, std::string_view path)
		{
			return diagnostic.Path == path || diagnostic.Message.find(path) != std::string::npos;
		}

		// Every product of expected exists in actual with equal bytes, and actual has no other
		void CheckSameProducts(const Testing::ImportCapture& expected, const Testing::ImportCapture& actual)
		{
			CHECK(actual.Products.size() == expected.Products.size());
			for (const Testing::CapturedProduct& product : expected.Products)
			{
				CAPTURE(product.Index);
				const Buffer* bytes = actual.FindProduct(product.Type, product.Index);
				REQUIRE(bytes != nullptr);
				CHECK(std::ranges::equal(bytes->GetBytes(), product.Bytes.GetBytes()));
			}
		}

		using Triangle = std::array<glm::vec3, 3>;

		// The triangles of mesh as position triples, in index order
		std::vector<Triangle> GetTriangles(const MeshData& mesh)
		{
			std::vector<Triangle> triangles;
			triangles.reserve(mesh.Indices.size() / 3);
			for (size_t corner = 0; corner + 2 < mesh.Indices.size(); corner += 3)
			{
				triangles.push_back({ mesh.Positions.at(mesh.Indices[corner]),
					mesh.Positions.at(mesh.Indices[corner + 1]), mesh.Positions.at(mesh.Indices[corner + 2]) });
			}
			return triangles;
		}

		// True when mesh has a vertex with exactly these attributes; never throws, so a CHECK may call it
		bool HasVertex(
			const MeshData& mesh, const glm::vec3& position, const glm::vec3& normal, const glm::vec2& texCoord)
		{
			for (size_t vertex = 0; vertex < std::min(mesh.Positions.size(), mesh.Attributes.size()); ++vertex)
			{
				const MeshVertexAttributes& attributes = mesh.Attributes[vertex];
				const bool equal = mesh.Positions[vertex] == position && attributes.Normal == normal;
				if (equal && attributes.TexCoord0 == texCoord)
					return true;
			}
			return false;
		}

		// bytes as text with the first occurrence of placeholder replaced by replacement: raw JSON (an escape, a
		// number) that GltfDocument's canonical writer would not write. A missing placeholder fails the running case.
		Buffer ReplaceText(const Buffer& bytes, std::string_view placeholder, std::string_view replacement)
		{
			std::string text(bytes.GetText());
			const size_t offset = text.find(placeholder);
			REQUIRE(offset != std::string::npos);
			text.replace(offset, placeholder.size(), replacement);
			return Buffer::Copy(std::string_view(text));
		}

		// A 4 x 2 RGBA8 image whose bytes all differ, so a texture that holds them came from it
		Image MakePixels()
		{
			Image pixels(4, 2, ImageFormat::RGBA8);
			const std::span<std::byte> bytes = pixels.GetPixels();
			for (size_t index = 0; index < bytes.size(); ++index)
				bytes[index] = static_cast<std::byte>(index * 7 + 3);
			return pixels;
		}

		// Appends MakePixels() as a PNG in a buffer view, as image 0, and texture 0 that samples it, to a document
		// that has neither; a failed encode fails the running case
		void AddPixelTexture(Testing::GltfDocument& document)
		{
			const Buffer png = Testing::RequireValue(MakePixels().EncodePNG());
			const uint32_t view = document.AddBufferView(png.GetBytes());
			document.Add("images", JSON{ { "bufferView", view }, { "mimeType", "image/png" } });
			document.Add("textures", JSON{ { "source", 0 } });
		}

		// The mesh of a document with one root node, as ImportModel cooks it with settings; a failed import fails the
		// running case
		MeshData ImportMesh(const Testing::GltfDocument& document, const ModelImportSettings& settings = {})
		{
			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			REQUIRE(capture.Succeeded);
			return Testing::ReadMeshProduct(capture, 0);
		}

		// A document of chainCount chains of chainLength nodes without meshes, chain c holding nodes c × chainLength
		// onwards, each node the only child of the one before it, so the last node of a chain lies at depth
		// chainLength. Scene 0, the default scene, holds the first node of each chain. When isClosed, the last node of
		// each chain holds the first instead, so every node has a parent, no root reaches a chain and the document has
		// no scene, which cgltf_parse would refuse for a root with a parent.
		JSON MakeNodeChains(uint32_t chainCount, uint32_t chainLength, bool isClosed)
		{
			JSON nodes = JSON::array();
			JSON roots = JSON::array();
			for (uint32_t chain = 0; chain < chainCount; ++chain)
			{
				const uint32_t first = chain * chainLength;
				const uint32_t last = first + chainLength - 1;
				roots.push_back(first);
				for (uint32_t node = first; node < last; ++node)
					nodes.push_back(JSON{ { "children", JSON::array({ node + 1 }) } });
				nodes.push_back(isClosed ? JSON{ { "children", JSON::array({ first }) } } : JSON::object());
			}
			JSON document = { { "asset", { { "version", "2.0" } } }, { "nodes", std::move(nodes) } };
			if (!isClosed)
			{
				document["scene"] = 0;
				document["scenes"] = JSON::array({ JSON{ { "nodes", std::move(roots) } } });
			}
			return document;
		}

		// Writes document into directory as Synthetic.gltf, then reads and imports it as a cook does: ReadImportSource,
		// which also scans its dependencies, then GltfImporter at ModelPath. A failed write or read fails the running
		// case.
		Testing::ImportCapture CookModelFile(const Testing::TempDirectory& directory, const JSON& document)
		{
			const std::string file = JoinPath(directory.GetPath(), "Synthetic.gltf");
			const Buffer bytes = Testing::GltfDocument::WriteText(document);
			REQUIRE(FileSystem::WriteFileAtomic(file, bytes.GetBytes()).IsOk());
			const ImportSource source = Testing::RequireValue(ReadImportSource(
				file, ModelPath, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{}));
			const GltfImporter importer{};
			return Testing::CaptureImport(importer, source);
		}

		// The number of nodes of model whose Parent is not the node before it within its chain of chainLength nodes
		// (none for each chain's first node), in the pre-order of MakeNodeChains' scene. Never throws, so a CHECK may
		// call it.
		size_t CountChainParentMismatches(const ModelData& model, uint32_t chainLength)
		{
			size_t mismatches = 0;
			for (size_t node = 0; node < model.Nodes.size(); ++node)
			{
				const std::optional<uint32_t> expected =
					node % chainLength == 0 ? std::nullopt : std::optional<uint32_t>(static_cast<uint32_t>(node - 1));
				mismatches += model.Nodes[node].Parent == expected ? 0u : 1u;
			}
			return mismatches;
		}

		// The index of the node that the JSON Pointer "/nodes/<i>" names; nullopt for any other pointer. Never throws,
		// so a CHECK may call it.
		std::optional<uint32_t> GetPointerNode(std::string_view pointer)
		{
			constexpr std::string_view Prefix = "/nodes/";
			if (!pointer.starts_with(Prefix) || pointer.size() == Prefix.size() || pointer.size() > Prefix.size() + 7)
				return std::nullopt;
			uint32_t node = 0;
			for (const char digit : pointer.substr(Prefix.size()))
			{
				if (digit < '0' || digit > '9')
					return std::nullopt;
				node = node * 10 + static_cast<uint32_t>(digit - '0');
			}
			return node;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("GltfImporter: an unsupported extensionsRequired entry is an error at /extensionsRequired/0")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			document.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_draco_mesh_compression" });
			document.GetJSON()["extensionsRequired"] = JSON::array({ "KHR_draco_mesh_compression" });
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			CHECK_FALSE(capture.Succeeded);
			const AssetDiagnostic* error =
				capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/extensionsRequired/0");
			REQUIRE(error != nullptr);
			CHECK(error->Path == ModelPath);
			CHECK(error->Message.find("KHR_draco_mesh_compression") != std::string::npos);

			// Each extension that the importer implements may be required
			for (const std::string_view extension : { "KHR_texture_transform", "KHR_mesh_quantization",
					 "KHR_materials_unlit", "KHR_materials_emissive_strength", "KHR_lights_punctual" })
			{
				CAPTURE(extension);
				Testing::GltfDocument supported = MakeTriangleDocument();
				supported.GetJSON()["extensionsUsed"] = JSON::array({ std::string(extension) });
				supported.GetJSON()["extensionsRequired"] = JSON::array({ std::string(extension) });
				const Testing::ImportCapture accepted = ImportModel(supported.ToGltf());
				CHECK(accepted.Succeeded);
				CHECK(accepted.CountDiagnostics(DiagnosticSeverity::Error) == 0);
			}

			// The pointer names the offending entry, wherever it stands
			Testing::GltfDocument mixed = MakeTriangleDocument();
			mixed.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_materials_unlit", "EXT_mesh_gpu_instancing" });
			mixed.GetJSON()["extensionsRequired"] = JSON::array({ "KHR_materials_unlit", "EXT_mesh_gpu_instancing" });
			const Testing::ImportCapture second = ImportModel(mixed.ToGltf());
			CHECK_FALSE(second.Succeeded);
			CHECK(second.FindDiagnosticUnder(DiagnosticSeverity::Error, "/extensionsRequired/1") != nullptr);
		}

		TEST_CASE("GltfImporter: an accessor whose count times stride overflows is an error, not a crash")
		{
			// Accessor 0 is POSITION: 3 VEC3 floats, the whole 36 bytes of buffer view 0. The first two values wrap to
			// a span that a 64-bit check without overflow detection would find inside the view. cgltf reads a count
			// with a saturating strtoll (Dependencies §6), so a count of 2^63 or more arrives as 2^63 - 1.
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& positions = document.GetJSON()["accessors"][0];
			std::string_view pointer; // The pointer of the error, where one rule decides it
			SUBCASE("A count whose byte size overflows 64 bits")
			{
				positions["count"] = 0x1555555555555556ull; // count × 12 wraps to 8
			}
			SUBCASE("A byteStride whose span overflows 64 bits")
			{
				document.GetJSON()["bufferViews"][0]["byteStride"] = 252;
				positions["count"] = 0x0F3CF3CF3CF3CF3Eull; // 252 × (count - 1) + 12 wraps to 24
			}
			SUBCASE("A count of 2^64 - 1, which cgltf saturates to 2^63 - 1")
			{
				positions["count"] = std::numeric_limits<uint64_t>::max(); // Written as 18446744073709551615
			}
			SUBCASE("A count of 2^63, which cgltf saturates to 2^63 - 1")
			{
				positions["count"] = 0x8000000000000000ull;
			}
			SUBCASE("A count beyond u32 on an accessor without a buffer view")
			{
				// Such an accessor reads as zeros, with no view to bound it, so its count must fit the u32 counts of
				// the mesh product before anything is allocated (§3.2)
				positions.erase("bufferView");
				positions.erase("byteOffset");
				positions["count"] = 0x100000000ull;
				pointer = "/accessors/0/count";
			}
			SUBCASE("A count beyond its buffer view")
			{
				positions["count"] = 4;
			}
			SUBCASE("A byteOffset beyond its buffer view")
			{
				positions["byteOffset"] = 4;
			}
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			if (!pointer.empty())
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, pointer) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("GltfImporter: data: URIs and GLB BIN chunks load")
		{
			const Testing::GltfDocument document = MakeTriangleDocument();
			const GltfImporter importer{};

			// The .gltf with its buffer as a base64 data: URI
			const Testing::ImportCapture embedded = ImportModel(document.ToGltf());
			REQUIRE(embedded.Succeeded);
			const MeshData mesh = Testing::ReadMeshProduct(embedded, 0);
			CHECK(mesh.Positions.size() == 3);
			CHECK(mesh.Indices.size() == 3);

			// The .glb with its buffer as the BIN chunk cooks the same products: paths and containers are no key input
			const Testing::ImportCapture binary = Testing::CaptureImport(importer,
				Testing::MakeImportSource("Assets/Models/Synthetic.glb", document.ToGlb(), ModelImportSettings{}));
			REQUIRE(binary.Succeeded);
			CheckSameProducts(embedded, binary);

			// So does the .gltf whose buffer is the external file served through ImportSource::Files
			const Testing::ImportCapture external =
				ImportModel(document.ToGltf("Synthetic.bin"), {}, MakeBinaryFile(document.GetBinary()));
			REQUIRE(external.Succeeded);
			CheckSameProducts(embedded, external);
		}

		TEST_CASE("GltfImporter: '../x.bin', absolute and https URIs are rejected")
		{
			const Testing::GltfDocument document = MakeTriangleDocument();
			for (const std::string_view uri : { "../x.bin", "Textures/../../x.bin", "%2e%2e/x.bin", "/x.bin",
					 "C:/x.bin", "//server/share/x.bin", "https://example.com/x.bin", "file:///x.bin" })
			{
				CAPTURE(uri);
				// The file that a careless resolver would read for "../x.bin" is at hand, so only the URI rule refuses
				std::vector<ImportFile> files;
				files.push_back(ImportFile{ .Path = "Assets/x.bin", .Bytes = Buffer::Copy(document.GetBinary()) });
				const Testing::ImportCapture capture = ImportModel(document.ToGltf(uri), {}, std::move(files));
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/buffers/0") != nullptr);
			}

			// A cook never gets that far: ReadImportSource refuses the URI before it reads a dependency
			const Testing::TempDirectory directory;
			const std::string file = JoinPath(directory.GetPath(), "Synthetic.gltf");
			const Buffer bytes = document.ToGltf("../x.bin");
			REQUIRE(FileSystem::WriteFileAtomic(file, bytes.GetBytes()).IsOk());
			const Result<ImportSource> source =
				ReadImportSource(file, ModelPath, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{});
			REQUIRE_FALSE(source.IsOk());
			CHECK(source.GetError().Code == ErrorCode::PathOutsideProject);
			CHECK(source.GetError().Pointer == "/buffers/0/uri");
		}

		TEST_CASE("GltfImporter: a file shorter than byteLength is an error")
		{
			const Testing::GltfDocument document = MakeTriangleDocument();
			const std::span<const std::byte> binary = document.GetBinary();

			// The exact file imports
			const Testing::ImportCapture exact =
				ImportModel(document.ToGltf("Synthetic.bin"), {}, MakeBinaryFile(binary));
			CHECK(exact.Succeeded);

			// 4 bytes short of the buffer's byteLength, which cgltf_validate would trust
			const Testing::ImportCapture truncated =
				ImportModel(document.ToGltf("Synthetic.bin"), {}, MakeBinaryFile(binary.first(binary.size() - 4)));
			CHECK_FALSE(truncated.Succeeded);
			const AssetDiagnostic* error = truncated.FindDiagnostic(DiagnosticSeverity::Error);
			REQUIRE(error != nullptr);
			CHECK(NamesFile(*error, BinaryPath));

			// Missing altogether
			const Testing::ImportCapture missing =
				ImportModel(document.ToGltf("Synthetic.bin"), {}, MakeBinaryFile({}));
			CHECK_FALSE(missing.Succeeded);
			CHECK(missing.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);

			// A data: URI that decodes to fewer bytes than its byteLength, which cgltf would allocate first
			JSON json = document.GetGltfJSON();
			json["buffers"][0]["byteLength"] = binary.size() + 4;
			const Testing::ImportCapture shortData = ImportModel(Testing::GltfDocument::WriteText(json));
			CHECK_FALSE(shortData.Succeeded);
			CHECK(shortData.FindDiagnosticUnder(DiagnosticSeverity::Error, "/buffers/0") != nullptr);
		}

		TEST_CASE("GltfImporter: strips and fans equal the spec formulas")
		{
			// Five points of a convex arc, without indices, so the importer generates them
			constexpr std::array<float, 15> ArcPositions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.0f, 1.0f, 0.0f, 2.0f,
				2.0f, 0.0f, 1.0f, 3.0f, 0.0f };
			constexpr std::array<float, 15> ArcNormals = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
				0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
			Testing::GltfDocument document;
			const JSON attributes = { { "NORMAL", document.AddFloatAccessor(ArcNormals, "VEC3") },
				{ "POSITION", document.AddFloatAccessor(ArcPositions, "VEC3") } };
			using Mode = Testing::GltfPrimitiveMode;
			const uint32_t strip = document.AddMesh(
				Testing::GltfDocument::MakePrimitive(attributes, std::nullopt, Mode::TriangleStrip), "Strip");
			const uint32_t fan = document.AddMesh(
				Testing::GltfDocument::MakePrimitive(attributes, std::nullopt, Mode::TriangleFan), "Fan");
			document.AddNode(JSON{ { "mesh", strip }, { "name", "Strip" } });
			document.AddNode(JSON{ { "mesh", fan }, { "name", "Fan" } });
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);

			// Strip triangle i is {v_i, v_(i+1+i%2), v_(i+2-i%2)}, fan triangle i is {v_(i+1), v_(i+2), v_0}; vertices
			// may be renumbered by the re-weld, so triangles compare by position
			const auto vertex = [&ArcPositions](size_t index) {
				return glm::vec3(ArcPositions[3 * index], ArcPositions[3 * index + 1], ArcPositions[3 * index + 2]);
			};
			const std::vector<Triangle> expectedStrip = { { vertex(0), vertex(1), vertex(2) },
				{ vertex(1), vertex(3), vertex(2) }, { vertex(2), vertex(3), vertex(4) } };
			const std::vector<Triangle> expectedFan = { { vertex(1), vertex(2), vertex(0) },
				{ vertex(2), vertex(3), vertex(0) }, { vertex(3), vertex(4), vertex(0) } };
			const std::vector<Triangle> stripTriangles = GetTriangles(Testing::ReadMeshProduct(capture, strip));
			const std::vector<Triangle> fanTriangles = GetTriangles(Testing::ReadMeshProduct(capture, fan));
			CHECK(stripTriangles == expectedStrip);
			CHECK(fanTriangles == expectedFan);
		}

		TEST_CASE("GltfImporter: points and lines are dropped with a warning")
		{
			Testing::GltfDocument document;
			const JSON triangle = AddTrianglePrimitive(document);
			constexpr std::array<uint32_t, 4> LineIndices = { 0, 1, 1, 2 };
			const uint32_t lines = document.AddIndexAccessor(LineIndices);
			const JSON positionsOnly = { { "POSITION", triangle.at("attributes").at("POSITION") } };
			using Mode = Testing::GltfPrimitiveMode;
			const auto makePrimitive = [&positionsOnly](std::optional<uint32_t> indices, Mode mode) {
				return Testing::GltfDocument::MakePrimitive(positionsOnly, indices, mode);
			};
			JSON mesh = { { "name", "Mixed" }, { "primitives", JSON::array() } };
			mesh["primitives"].push_back(makePrimitive(std::nullopt, Mode::Points));
			mesh["primitives"].push_back(makePrimitive(lines, Mode::Lines));
			mesh["primitives"].push_back(makePrimitive(std::nullopt, Mode::LineLoop));
			mesh["primitives"].push_back(makePrimitive(std::nullopt, Mode::LineStrip));
			mesh["primitives"].push_back(triangle);
			const uint32_t meshIndex = document.Add("meshes", std::move(mesh));
			document.AddNode(JSON{ { "mesh", meshIndex }, { "name", "Mixed" } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MeshData cooked = Testing::ReadMeshProduct(capture, meshIndex);
			REQUIRE(cooked.Submeshes.size() == 1);
			CHECK(cooked.Submeshes[0].IndexCount == 3);
			for (uint32_t primitive = 0; primitive < 4; ++primitive)
			{
				CAPTURE(primitive);
				const std::string pointer = "/meshes/0/primitives/" + std::to_string(primitive);
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, pointer) != nullptr);
			}
		}

		TEST_CASE("GltfImporter: missing normals give flat normals and ignore TANGENT")
		{
			// The supplied tangent contradicts the UVs, from which MikkTSpace on (u, 1 - v) gives (1, 0, 0, +1)
			constexpr std::array<float, 12> SuppliedTangents = { 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f,
				1.0f, 0.0f, 1.0f };
			constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
			std::optional<std::array<float, 9>> normals;
			SUBCASE("Without NORMAL")
			{
				normals = std::nullopt;
			}
			SUBCASE("With zero-length normals")
			{
				normals = std::array<float, 9>{};
			}
			SUBCASE("With non-finite normals")
			{
				normals =
					std::array<float, 9>{ NotANumber, 0.0f, 1.0f, NotANumber, 0.0f, 1.0f, NotANumber, 0.0f, 1.0f };
			}

			Testing::GltfDocument document;
			JSON attributes = { { "POSITION", document.AddFloatAccessor(TrianglePositions, "VEC3") },
				{ "TANGENT", document.AddFloatAccessor(SuppliedTangents, "VEC4") },
				{ "TEXCOORD_0", document.AddFloatAccessor(TriangleTexCoords, "VEC2") } };
			if (normals)
				attributes["NORMAL"] = document.AddFloatAccessor(*normals, "VEC3");
			const uint32_t indices = document.AddIndexAccessor(TriangleIndices);
			const uint32_t meshIndex =
				document.AddMesh(JSON{ { "attributes", std::move(attributes) }, { "indices", indices } }, "Flat");
			document.AddNode(JSON{ { "mesh", meshIndex } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MeshData mesh = Testing::ReadMeshProduct(capture, meshIndex);
			REQUIRE(mesh.Attributes.size() == 3);
			for (const MeshVertexAttributes& vertex : mesh.Attributes)
			{
				CHECK(vertex.Normal == glm::vec3(0.0f, 0.0f, 1.0f));
				CHECK(Testing::IsNear(vertex.Tangent, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), 1e-5f));
			}
		}

		TEST_CASE("GltfImporter: sparse and quantized attributes unpack")
		{
			SUBCASE("A sparse POSITION accessor")
			{
				// One substitution moves vertex 2 from (0, 1, 0) to (0.25, 2, 0)
				Testing::GltfDocument document = MakeTriangleDocument();
				constexpr std::array<uint32_t, 1> SparseIndices = { 2 };
				constexpr std::array<float, 3> SparseValues = { 0.25f, 2.0f, 0.0f };
				const uint32_t indexView = document.AddBufferView(std::as_bytes(std::span(SparseIndices)));
				const uint32_t valueView = document.AddBufferView(std::as_bytes(std::span(SparseValues)));
				JSON& positions = document.GetJSON()["accessors"][0];
				positions["sparse"] = JSON{ { "count", 1 },
					{ "indices",
						{ { "bufferView", indexView },
							{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::UnsignedInt) } } },
					{ "values", { { "bufferView", valueView } } } };
				positions["max"] = JSON::array({ 1.0f, 2.0f, 0.0f });

				const Testing::ImportCapture capture = ImportModel(document.ToGltf());
				REQUIRE(capture.Succeeded);
				const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
				CHECK(HasVertex(mesh, { 0.25f, 2.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }));
				CHECK_FALSE(HasVertex(mesh, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }));
			}
			SUBCASE("KHR_mesh_quantization attributes")
			{
				// SHORT positions and normalized BYTE normals with 4-byte aligned strides (glTF's vertex attribute
				// alignment), normalized UNSIGNED_SHORT UVs
				constexpr std::array<int16_t, 12> QuantizedPositions = { 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0 };
				constexpr std::array<int8_t, 12> QuantizedNormals = { 0, 0, 127, 0, 0, 0, 127, 0, 0, 0, 127, 0 };
				constexpr std::array<uint16_t, 6> QuantizedTexCoords = { 0, 65535, 65535, 65535, 0, 0 };
				Testing::GltfDocument document;
				const uint32_t positionView = document.AddBufferView(std::as_bytes(std::span(QuantizedPositions)), 8);
				const uint32_t normalView = document.AddBufferView(std::as_bytes(std::span(QuantizedNormals)), 4);
				const uint32_t positionAccessor = document.Add("accessors",
					JSON{ { "bufferView", positionView },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::Short) }, { "count", 3 },
						{ "max", JSON::array({ 1, 1, 0 }) }, { "min", JSON::array({ 0, 0, 0 }) }, { "type", "VEC3" } });
				const uint32_t normalAccessor = document.Add("accessors",
					JSON{ { "bufferView", normalView },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::Byte) }, { "count", 3 },
						{ "normalized", true }, { "type", "VEC3" } });
				const uint32_t texCoordAccessor = document.AddAccessor(std::as_bytes(std::span(QuantizedTexCoords)),
					Testing::GltfComponentType::UnsignedShort, "VEC2", 3, true);
				const uint32_t indices = document.AddIndexAccessor(TriangleIndices);
				JSON attributes = { { "NORMAL", normalAccessor }, { "POSITION", positionAccessor } };
				attributes["TEXCOORD_0"] = texCoordAccessor;
				const uint32_t meshIndex =
					document.AddMesh(Testing::GltfDocument::MakePrimitive(std::move(attributes), indices), "Quantized");
				document.AddNode(JSON{ { "mesh", meshIndex } });
				document.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_mesh_quantization" });
				document.GetJSON()["extensionsRequired"] = JSON::array({ "KHR_mesh_quantization" });

				const Testing::ImportCapture capture = ImportModel(document.ToGltf());
				REQUIRE(capture.Succeeded);
				const MeshData mesh = Testing::ReadMeshProduct(capture, meshIndex);
				CHECK(mesh.Positions.size() == 3);
				CHECK(HasVertex(mesh, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }));
				CHECK(HasVertex(mesh, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }));
				CHECK(HasVertex(mesh, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }));
			}
		}

		TEST_CASE("GltfImporter: sparse indices are an error")
		{
			// Accessor 3 holds the primitive's indices; one sparse substitution replaces index 0
			Testing::GltfDocument document = MakeTriangleDocument();
			constexpr std::array<uint32_t, 1> SparseIndices = { 0 };
			constexpr std::array<uint32_t, 1> SparseValues = { 2 };
			const uint32_t indexView = document.AddBufferView(std::as_bytes(std::span(SparseIndices)));
			const uint32_t valueView = document.AddBufferView(std::as_bytes(std::span(SparseValues)));
			document.GetJSON()["accessors"][3]["sparse"] = JSON{ { "count", 1 },
				{ "indices",
					{ { "bufferView", indexView },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::UnsignedInt) } } },
				{ "values", { { "bufferView", valueView } } } };

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
		}

		TEST_CASE("GltfImporter: Scale is baked into positions, translations, ranges and clips")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& json = document.GetJSON();
			json["nodes"][0]["translation"] = JSON::array({ 1.0f, 2.0f, 3.0f });
			json["extensionsUsed"] = JSON::array({ "KHR_lights_punctual" });
			json["extensions"]["KHR_lights_punctual"]["lights"] =
				JSON::array({ JSON{ { "intensity", 10.0f }, { "range", 5.0f }, { "type", "point" } } });
			const JSON perspective = { { "yfov", 0.8f }, { "zfar", 100.0f }, { "znear", 0.5f } };
			const JSON orthographic = { { "xmag", 4.0f }, { "ymag", 3.0f }, { "zfar", 100.0f }, { "znear", 0.5f } };
			json["cameras"] = JSON::array({ JSON{ { "perspective", perspective }, { "type", "perspective" } },
				JSON{ { "orthographic", orthographic }, { "type", "orthographic" } } });
			const JSON lamp = { { "KHR_lights_punctual", { { "light", 0 } } } };
			document.AddNode(JSON{ { "extensions", lamp }, { "name", "Lamp" } });
			document.AddNode(JSON{ { "camera", 0 }, { "name", "Perspective" } });
			document.AddNode(JSON{ { "camera", 1 }, { "name", "Orthographic" } });

			ModelImportSettings settings;
			settings.Scale = 2.0f;
			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			REQUIRE(capture.Succeeded);

			const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
			CHECK(HasVertex(mesh, { 2.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }));
			CHECK(HasVertex(mesh, { 0.0f, 2.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }));
			CHECK(mesh.BoundsMin == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(mesh.BoundsMax == glm::vec3(2.0f, 2.0f, 0.0f));
			CHECK(mesh.SphereRadius == doctest::Approx(std::sqrt(2.0)));

			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 4);
			CHECK(model.Nodes[0].Translation == glm::vec3(2.0f, 4.0f, 6.0f));
			REQUIRE(model.Nodes[1].Light.has_value());
			const ModelLight light = model.Nodes[1].Light.value_or(ModelLight{});
			CHECK(light.Range == doctest::Approx(10.0));
			REQUIRE(model.Nodes[2].Camera.has_value());
			const ModelCamera perspectiveCamera = model.Nodes[2].Camera.value_or(ModelCamera{});
			CHECK(perspectiveCamera.NearClip == doctest::Approx(1.0));
			CHECK(perspectiveCamera.FarClip == doctest::Approx(200.0));
			REQUIRE(model.Nodes[3].Camera.has_value());
			const ModelCamera orthographicCamera = model.Nodes[3].Camera.value_or(ModelCamera{});
			CHECK(orthographicCamera.OrthographicSize == doctest::Approx(12.0)); // 2 × ymag × Scale
			CHECK(orthographicCamera.NearClip == doctest::Approx(1.0));
			CHECK(orthographicCamera.FarClip == doctest::Approx(200.0));
		}

		TEST_CASE("GltfImporter: unlit and emissive strength map to ShadingModel and EmissiveStrength")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& json = document.GetJSON();
			json["extensionsUsed"] = JSON::array({ "KHR_materials_emissive_strength", "KHR_materials_unlit" });
			json["materials"] = JSON::array(
				{ JSON{ { "extensions", { { "KHR_materials_unlit", JSON::object() } } }, { "name", "Flat" } },
					JSON{ { "emissiveFactor", JSON::array({ 1.0f, 0.5f, 0.0f }) },
						{ "extensions", { { "KHR_materials_emissive_strength", { { "emissiveStrength", 5.0f } } } } },
						{ "name", "Glow" } } });
			json["meshes"][0]["primitives"][0]["material"] = 0;
			JSON glowing = json["meshes"][0]["primitives"][0];
			glowing["material"] = 1;
			const uint32_t glowingMesh = document.AddMesh(std::move(glowing), "Glowing");
			document.AddNode(JSON{ { "mesh", glowingMesh }, { "name", "Glowing" } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MaterialAsset flat = Testing::ReadMaterialProduct(capture, 0);
			CHECK(flat.ShadingModel == ShadingModel::Unlit);
			CHECK(flat.EmissiveStrength == 1.0f);

			const MaterialAsset glow = Testing::ReadMaterialProduct(capture, 1);
			CHECK(glow.ShadingModel == ShadingModel::Lit);
			CHECK(glow.EmissiveStrength == 5.0f);
			// Linear glTF factors become sRGB-encoded floats, within 2e-6 of the exact OETF (§3.2)
			CHECK(Testing::IsNear(glow.Emissive, Testing::EncodeSRGB(glm::dvec3(1.0, 0.5, 0.0)), 2e-6f));
		}

		TEST_CASE("GltfImporter: a primitive without a material gets the default material at DefaultMaterialIndex")
		{
			// The spec's "Default Material": metallic 1 and roughness 1, every other value at its default. It exists
			// only because a primitive has no material (§2.3).
			const Testing::ImportCapture capture = ImportModel(MakeTriangleDocument().ToGltf());
			REQUIRE(capture.Succeeded);
			const auto isDefaultMaterial = [](const SubAssetRecord& record) {
				return record.Kind == AssetType::Material && record.Index == DefaultMaterialIndex;
			};
			CHECK(std::ranges::count_if(capture.SubAssets, isDefaultMaterial) == 1);
			const MaterialAsset material = Testing::ReadMaterialProduct(capture, DefaultMaterialIndex);
			CHECK(material.ShadingModel == ShadingModel::Lit);
			CHECK(material.BaseColor == glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
			CHECK(material.Metallic == 1.0f);
			CHECK(material.Roughness == 1.0f);
			CHECK(material.Emissive == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(material.AlphaMode == AlphaMode::Opaque);
			CHECK(material.AlphaCutoff == 0.5f);
			CHECK_FALSE(material.DoubleSided);
			CHECK_FALSE(material.BaseColorTexture.Texture.IsValid());
			// The mesh's one submesh draws with it
			const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
			REQUIRE(mesh.Submeshes.size() == 1);
			CHECK(mesh.Submeshes[0].MaterialIndex == DefaultMaterialIndex);

			// When every primitive has a material, there is none
			Testing::GltfDocument painted = MakeTriangleDocument();
			painted.Add("materials", JSON{ { "name", "Paint" } });
			painted.GetJSON()["meshes"][0]["primitives"][0]["material"] = 0;
			const Testing::ImportCapture paintedCapture = ImportModel(painted.ToGltf());
			REQUIRE(paintedCapture.Succeeded);
			CHECK(std::ranges::none_of(paintedCapture.SubAssets, isDefaultMaterial));
			CHECK(paintedCapture.FindProduct(AssetType::Material, DefaultMaterialIndex) == nullptr);
		}

		TEST_CASE(
			"GltfImporter: a slot's texCoord, the transform's texCoord override and texCoord 2 map as section 3.2")
		{
			// One 2 x 2 PNG in a buffer view behind texture 0, so every slot below holds a texture, and a triangle with
			// both UV sets
			const Image pixels(2, 2, ImageFormat::RGBA8);
			const Buffer png = Testing::RequireValue(pixels.EncodePNG());
			Testing::GltfDocument document = MakeTriangleDocument();
			const uint32_t texCoords = document.AddFloatAccessor(TriangleTexCoords, "VEC2");
			const uint32_t view = document.AddBufferView(png.GetBytes());
			document.Add("images", JSON{ { "bufferView", view }, { "mimeType", "image/png" } });
			document.Add("textures", JSON{ { "source", 0 } });
			JSON& json = document.GetJSON();
			json["meshes"][0]["primitives"][0]["attributes"]["TEXCOORD_1"] = texCoords;
			json["meshes"][0]["primitives"][0]["material"] = 0;
			json["extensionsUsed"] = JSON::array({ "KHR_texture_transform" });
			const JSON transform = { { "KHR_texture_transform", { { "texCoord", 1 } } } };
			const JSON pbr = { { "baseColorTexture", { { "index", 0 }, { "texCoord", 1 } } },
				{ "metallicRoughnessTexture", { { "extensions", transform }, { "index", 0 } } } };
			json["materials"] =
				JSON::array({ JSON{ { "name", "Mapped" }, { "normalTexture", { { "index", 0 }, { "texCoord", 2 } } },
					{ "occlusionTexture", { { "index", 0 } } }, { "pbrMetallicRoughness", pbr } } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MaterialAsset material = Testing::ReadMaterialProduct(capture, 0);
			// The slot's own texCoord
			CHECK(material.BaseColorTexture.Texture.IsValid());
			CHECK(material.BaseColorTexture.TexCoord == 1);
			// KHR_texture_transform's texCoord overrides the slot's, here its default 0
			CHECK(material.MetallicRoughnessTexture.Texture.IsValid());
			CHECK(material.MetallicRoughnessTexture.TexCoord == 1);
			// Meshes carry two UV sets, so texCoord 2 becomes 0 with one warning at the slot
			CHECK(material.NormalTexture.Texture.IsValid());
			CHECK(material.NormalTexture.TexCoord == 0);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/materials/0/normalTexture") != nullptr);
			// Without a texCoord the slot reads UV set 0, and nothing warns about the other slots
			CHECK(material.OcclusionTexture.TexCoord == 0);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/materials/0/occlusionTexture") == nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/materials/0/pbrMetallicRoughness")
				== nullptr);
		}

		TEST_CASE("GltfImporter: a skinned mesh imports in bind pose with a warning")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			constexpr std::array<uint8_t, 12> Joints = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
			constexpr std::array<float, 12> Weights = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
				0.0f, 0.0f };
			const uint32_t jointAccessor = document.AddAccessor(
				std::as_bytes(std::span(Joints)), Testing::GltfComponentType::UnsignedByte, "VEC4", 3);
			const uint32_t weightAccessor = document.AddFloatAccessor(Weights, "VEC4");
			const uint32_t bone = document.AddNode(
				JSON{ { "name", "Bone" }, { "translation", JSON::array({ 5.0f, 0.0f, 0.0f }) } }, false);
			JSON& json = document.GetJSON();
			json["meshes"][0]["primitives"][0]["attributes"]["JOINTS_0"] = jointAccessor;
			json["meshes"][0]["primitives"][0]["attributes"]["WEIGHTS_0"] = weightAccessor;
			json["skins"] = JSON::array({ JSON{ { "joints", JSON::array({ bone }) } } });
			json["nodes"][0]["skin"] = 0;
			json["nodes"][0]["children"] = JSON::array({ bone });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) != nullptr);
			// The bind pose: the positions as authored, whatever the joint's transform
			const Triangle authored = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
				glm::vec3(0.0f, 1.0f, 0.0f) };
			const std::vector<Triangle> triangles = GetTriangles(Testing::ReadMeshProduct(capture, 0));
			CHECK(triangles == std::vector<Triangle>{ authored });
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 2);
			CHECK(model.Nodes[1].Name == "Bone");
			CHECK(model.Nodes[1].Parent == std::optional<uint32_t>(0));
		}

		TEST_CASE("GltfImporter: node names that fail ValidateEntityName fall back with a warning")
		{
			// Assets.md section 3.2: a node's name is the first of its own name, its mesh's name and "Node <i>" that
			// Scene::ValidateEntityName accepts (1 to 256 code points of UTF-8 without a control character), i being
			// the node's index in ModelData::Nodes, which lists the nodes in pre-order; each candidate that it rejects
			// is skipped with one warning at its pointer. glTF node 4 is a child of node 0, so the ModelData and glTF
			// indices differ.
			Testing::GltfDocument document = MakeTriangleDocument();
			const uint32_t controlMesh = document.AddMesh(AddTrianglePrimitive(document), "Mesh\x7F"); // U+007F, Cc
			const std::string longName(257, 'x');
			std::string longestName;
			for (uint32_t count = 0; count < 256; ++count)
				longestName += "\xC3\xA9"; // U+00E9: 256 code points in 512 bytes
			document.AddNode(JSON{ { "name", longName } });
			document.AddNode(JSON{ { "name", longestName } });
			document.AddNode(JSON::object());
			const uint32_t child = document.AddNode(JSON{ { "mesh", controlMesh } }, false);
			JSON& json = document.GetJSON();
			json["nodes"][0]["name"] = "Tab\tName";
			json["nodes"][0]["children"] = JSON::array({ child });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 5);
			// Pre-order: glTF node 0, its child glTF node 4, then the roots glTF 1, 2 and 3
			CHECK(model.Nodes[1].Parent == std::optional<uint32_t>(0));
			CHECK(model.Nodes[0].Name == "Triangle");  // A tab in its own name: its mesh's name
			CHECK(model.Nodes[1].Name == "Node 1");    // No name, and its mesh's name holds U+007F
			CHECK(model.Nodes[2].Name == "Node 2");    // 257 code points and no mesh
			CHECK(model.Nodes[3].Name == longestName); // 256 code points pass
			CHECK(model.Nodes[4].Name == "Node 4");    // No name and no mesh: nothing to warn about
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/0/name") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/meshes/1/name") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/1/name") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/2") == nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/3") == nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
		}

		TEST_CASE("GltfImporter: light colors, ranges and camera clips outside the component rules are clamped with "
				  "warnings")
		{
			// Section 3.2 makes every value one that its component accepts, with one warning at each replaced field: a
			// light color clamped to [0, 1] per channel before the OETF, a range that is not positive and finite
			// replaced by the default max(sqrt(intensity / 0.01 lx), 0.1), a NearClip clamped to at most 1e30 m and a
			// FarClip that is not above NearClip replaced by max(1000, 1000 x NearClip)
			JSON lights = JSON::array();
			lights.push_back(JSON{ { "color", JSON::array({ 2.0, -0.5, 0.5 }) }, { "intensity", 100.0 },
				{ "range", 8.0 }, { "type", "point" } });
			lights.push_back(JSON{ { "intensity", 100.0 }, { "range", 0.0 }, { "type", "point" } });
			lights.push_back(JSON{ { "intensity", 100.0 }, { "range", -5.0 }, { "type", "point" } });
			constexpr uint32_t LightCount = 3;
			Testing::GltfDocument document;
			document.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_lights_punctual" });
			document.GetJSON()["extensions"]["KHR_lights_punctual"]["lights"] = std::move(lights);
			for (uint32_t light = 0; light < LightCount; ++light)
			{
				const JSON extensions = { { "KHR_lights_punctual", { { "light", light } } } };
				document.AddNode(JSON{ { "extensions", extensions }, { "name", "Light " + std::to_string(light) } });
			}
			// A znear beyond 1e30 m without zfar, a zfar below znear, an orthographic zfar equal to znear, and a
			// negative znear
			const JSON distant = { { "yfov", 0.8 }, { "znear", 1.0e35 } };
			const JSON inverted = { { "yfov", 0.8 }, { "zfar", 5.0 }, { "znear", 10.0 } };
			const JSON flat = { { "xmag", 1.0 }, { "ymag", 1.0 }, { "zfar", 2.0 }, { "znear", 2.0 } };
			const JSON behind = { { "xmag", 1.0 }, { "ymag", 1.0 }, { "zfar", 10.0 }, { "znear", -1.0 } };
			document.GetJSON()["cameras"] = JSON::array({ JSON{ { "perspective", distant }, { "type", "perspective" } },
				JSON{ { "perspective", inverted }, { "type", "perspective" } },
				JSON{ { "orthographic", flat }, { "type", "orthographic" } },
				JSON{ { "orthographic", behind }, { "type", "orthographic" } } });
			constexpr uint32_t CameraCount = 4;
			for (uint32_t camera = 0; camera < CameraCount; ++camera)
				document.AddNode(JSON{ { "camera", camera }, { "name", "Camera " + std::to_string(camera) } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == LightCount + CameraCount);

			// The color is clamped, then encoded; its valid range stays
			REQUIRE(model.Nodes[0].Light.has_value());
			const ModelLight tinted = model.Nodes[0].Light.value_or(ModelLight{});
			CHECK(Testing::IsNear(tinted.Color, Testing::EncodeSRGB(glm::dvec3(1.0, 0.0, 0.5)), 2e-6f));
			CHECK(tinted.Range == 8.0f);
			constexpr std::string_view LightsPointer = "/extensions/KHR_lights_punctual/lights/";
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, std::string(LightsPointer) + "0/color")
				!= nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, std::string(LightsPointer) + "0/range")
				== nullptr);
			// A range of 0 or below takes the default of 100 cd: sqrt(100 / 0.01) = 100 m
			for (uint32_t light = 1; light < LightCount; ++light)
			{
				CAPTURE(light);
				REQUIRE(model.Nodes[light].Light.has_value());
				CHECK(model.Nodes[light].Light.value_or(ModelLight{}).Range == doctest::Approx(100.0));
				const std::string rangePointer = std::string(LightsPointer) + std::to_string(light) + "/range";
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, rangePointer) != nullptr);
			}

			for (uint32_t camera = 0; camera < CameraCount; ++camera)
				REQUIRE(model.Nodes[LightCount + camera].Camera.has_value());
			// NearClip at most 1e30 m; the absent zfar is the infinite projection, which takes 1000 x NearClip quietly
			const ModelCamera distantCamera = model.Nodes[LightCount].Camera.value_or(ModelCamera{});
			CHECK(distantCamera.NearClip == 1.0e30f);
			CHECK(distantCamera.FarClip == doctest::Approx(1.0e33).epsilon(1.0e-6));
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/0/perspective/znear") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/0/perspective/zfar") == nullptr);
			// A zfar that is not above znear: max(1000, 1000 x NearClip)
			const ModelCamera invertedCamera = model.Nodes[LightCount + 1].Camera.value_or(ModelCamera{});
			CHECK(invertedCamera.NearClip == 10.0f);
			CHECK(invertedCamera.FarClip == 10000.0f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/1/perspective/zfar") != nullptr);
			const ModelCamera flatCamera = model.Nodes[LightCount + 2].Camera.value_or(ModelCamera{});
			CHECK(flatCamera.NearClip == 2.0f);
			CHECK(flatCamera.FarClip == 2000.0f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/2/orthographic/zfar") != nullptr);
			// A negative znear is out of range: NearClip 0.001 m, with a warning
			const ModelCamera behindCamera = model.Nodes[LightCount + 3].Camera.value_or(ModelCamera{});
			CHECK(behindCamera.NearClip == 0.001f);
			CHECK(behindCamera.FarClip == 10.0f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/3/orthographic/znear") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/3/orthographic/zfar") == nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
		}

		TEST_CASE("GltfImporter: a range, zfar or ymag whose product with Scale leaves the float range is replaced")
		{
			// 3.amend-5: each value is a finite float, and its product with the largest Scale is not. The range takes
			// its default, FarClip max(1000, 1000 x NearClip) and OrthographicSize the largest float, each with a
			// warning.
			Testing::GltfDocument document;
			JSON& json = document.GetJSON();
			json["extensionsUsed"] = JSON::array({ "KHR_lights_punctual" });
			json["extensions"]["KHR_lights_punctual"]["lights"] =
				JSON::array({ JSON{ { "intensity", 100.0 }, { "range", 1.0e35 }, { "type", "point" } } });
			const JSON lamp = { { "KHR_lights_punctual", { { "light", 0 } } } };
			document.AddNode(JSON{ { "extensions", lamp }, { "name", "Lamp" } });
			const JSON perspective = { { "yfov", 0.8 }, { "zfar", 1.0e35 }, { "znear", 1.0 } };
			const JSON orthographic = { { "xmag", 1.0e35 }, { "ymag", 1.0e35 }, { "zfar", 2.0 }, { "znear", 1.0 } };
			json["cameras"] = JSON::array({ JSON{ { "perspective", perspective }, { "type", "perspective" } },
				JSON{ { "orthographic", orthographic }, { "type", "orthographic" } } });
			document.AddNode(JSON{ { "camera", 0 }, { "name", "Perspective" } });
			document.AddNode(JSON{ { "camera", 1 }, { "name", "Orthographic" } });

			ModelImportSettings settings;
			settings.Scale = 10000.0f;
			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			REQUIRE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 3);

			// sqrt(100 cd / 0.01 lx) = 100 m
			REQUIRE(model.Nodes[0].Light.has_value());
			CHECK(model.Nodes[0].Light.value_or(ModelLight{}).Range == doctest::Approx(100.0));
			CHECK(capture.FindDiagnosticUnder(
					  DiagnosticSeverity::Warning, "/extensions/KHR_lights_punctual/lights/0/range")
				!= nullptr);

			REQUIRE(model.Nodes[1].Camera.has_value());
			const ModelCamera perspectiveCamera = model.Nodes[1].Camera.value_or(ModelCamera{});
			CHECK(perspectiveCamera.NearClip == 10000.0f);
			CHECK(perspectiveCamera.FarClip == 1.0e7f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/0/perspective/zfar") != nullptr);

			REQUIRE(model.Nodes[2].Camera.has_value());
			const ModelCamera orthographicCamera = model.Nodes[2].Camera.value_or(ModelCamera{});
			CHECK(orthographicCamera.OrthographicSize == std::numeric_limits<float>::max());
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/1/orthographic/ymag") != nullptr);
			// Its clips are in range: 1 x 10000 and 2 x 10000 m
			CHECK(orthographicCamera.NearClip == 10000.0f);
			CHECK(orthographicCamera.FarClip == 20000.0f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/1/orthographic/z") == nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 3);
		}

		TEST_CASE(
			"GltfImporter: a light of an unknown type or a camera without a projection is left out with a warning")
		{
			// Two nodes share each, and each warns once
			Testing::GltfDocument document;
			JSON& json = document.GetJSON();
			json["extensionsUsed"] = JSON::array({ "KHR_lights_punctual" });
			json["extensions"]["KHR_lights_punctual"]["lights"] = JSON::array({ JSON{ { "type", "area" } } });
			json["cameras"] = JSON::array({ JSON{ { "type", "fisheye" } } });
			const JSON lamp = { { "KHR_lights_punctual", { { "light", 0 } } } };
			for (const std::string_view name : { "Lamp", "Second lamp" })
				document.AddNode(JSON{ { "extensions", lamp }, { "name", name } });
			for (const std::string_view name : { "Camera", "Second camera" })
				document.AddNode(JSON{ { "camera", 0 }, { "name", name } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 4);
			for (const ModelNode& node : model.Nodes)
			{
				CAPTURE(node.Name);
				CHECK_FALSE(node.Light.has_value());
				CHECK_FALSE(node.Camera.has_value());
			}
			CHECK(capture.FindDiagnosticUnder(
					  DiagnosticSeverity::Warning, "/extensions/KHR_lights_punctual/lights/0/type")
				!= nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/0") != nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 2);
		}

		TEST_CASE(
			"GltfImporter: material factors are copied with the glTF defaults, and values out of range are clamped")
		{
			// Material 0 sets every factor out of its range; material 1 sets none, so it holds the glTF defaults
			Testing::GltfDocument document = MakeTriangleDocument();
			AddPixelTexture(document);
			JSON& json = document.GetJSON();
			json["extensionsUsed"] = JSON::array({ "KHR_materials_emissive_strength" });
			const JSON pbr = { { "baseColorFactor", JSON::array({ 2.0, -1.0, 0.5, 1.5 }) }, { "metallicFactor", 2.0 },
				{ "roughnessFactor", -1.0 } };
			const JSON strength = { { "KHR_materials_emissive_strength", { { "emissiveStrength", -2.0 } } } };
			json["materials"] =
				JSON::array({ JSON{ { "alphaCutoff", 1.5 }, { "alphaMode", "MASK" }, { "doubleSided", true },
								  { "emissiveFactor", JSON::array({ 1.5, 0.25, -0.5 }) }, { "extensions", strength },
								  { "name", "Wild" }, { "normalTexture", { { "index", 0 }, { "scale", 200.0 } } },
								  { "occlusionTexture", { { "index", 0 }, { "strength", 2.0 } } },
								  { "pbrMetallicRoughness", pbr } },
					JSON{ { "name", "Plain" } } });
			json["meshes"][0]["primitives"][0]["material"] = 0;

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MaterialAsset wild = Testing::ReadMaterialProduct(capture, 0);
			// Each linear channel is clamped to [0, 1], then encoded; alpha stays linear
			const glm::vec3 baseColor = Testing::EncodeSRGB(glm::dvec3(1.0, 0.0, 0.5));
			CHECK(Testing::IsNear(glm::vec3(wild.BaseColor), baseColor, 2e-6f));
			CHECK(wild.BaseColor.a == 1.0f);
			CHECK(Testing::IsNear(wild.Emissive, Testing::EncodeSRGB(glm::dvec3(1.0, 0.25, 0.0)), 2e-6f));
			CHECK(wild.Metallic == 1.0f);
			CHECK(wild.Roughness == 0.0f);
			CHECK(wild.EmissiveStrength == 0.0f);
			CHECK(wild.NormalScale == 100.0f);
			CHECK(wild.OcclusionStrength == 1.0f);
			CHECK(wild.AlphaMode == AlphaMode::Mask);
			CHECK(wild.AlphaCutoff == 1.0f);
			CHECK(wild.DoubleSided);
			for (const std::string_view pointer : { "/materials/0/pbrMetallicRoughness/baseColorFactor",
					 "/materials/0/pbrMetallicRoughness/metallicFactor",
					 "/materials/0/pbrMetallicRoughness/roughnessFactor", "/materials/0/emissiveFactor",
					 "/materials/0/extensions/KHR_materials_emissive_strength/emissiveStrength",
					 "/materials/0/normalTexture/scale", "/materials/0/occlusionTexture/strength",
					 "/materials/0/alphaCutoff" })
			{
				CAPTURE(pointer);
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, pointer) != nullptr);
			}

			const MaterialAsset plain = Testing::ReadMaterialProduct(capture, 1);
			CHECK(plain.ShadingModel == ShadingModel::Lit);
			CHECK(plain.BaseColor == glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
			CHECK(plain.Metallic == 1.0f);
			CHECK(plain.Roughness == 1.0f);
			CHECK(plain.Emissive == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(plain.EmissiveStrength == 1.0f);
			CHECK(plain.NormalScale == 1.0f);
			CHECK(plain.OcclusionStrength == 1.0f);
			CHECK(plain.AlphaMode == AlphaMode::Opaque);
			CHECK(plain.AlphaCutoff == 0.5f);
			CHECK_FALSE(plain.DoubleSided);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/materials/1") == nullptr);
		}

		TEST_CASE("GltfImporter: an image in a buffer view, a data: URI or a file beside the model cooks one texture")
		{
			// The base color slot reads the image as texture 2 x 0 + 0 (SRGB), the normal slot as 2 x 0 + 1 (Linear)
			const Image pixels = MakePixels();
			const Buffer png = Testing::RequireValue(pixels.EncodePNG());
			const auto import = [&png](JSON image, std::vector<ImportFile> files) {
				Testing::GltfDocument document = MakeTriangleDocument();
				if (image.empty())
					image =
						JSON{ { "bufferView", document.AddBufferView(png.GetBytes()) }, { "mimeType", "image/png" } };
				document.Add("images", std::move(image));
				document.Add("textures", JSON{ { "source", 0 } });
				document.Add("materials",
					JSON{ { "name", "Pixels" }, { "normalTexture", { { "index", 0 } } },
						{ "pbrMetallicRoughness", { { "baseColorTexture", { { "index", 0 } } } } } });
				document.GetJSON()["meshes"][0]["primitives"][0]["material"] = 0;
				return ImportModel(document.ToGltf(), {}, std::move(files));
			};

			const Testing::ImportCapture view = import(JSON::object(), {});
			REQUIRE(view.Succeeded);
			CHECK(view.CountDiagnostics(DiagnosticSeverity::Warning) == 0);
			const std::array<TextureFormat, 2> formats = { TextureFormat::RGBA8SRGB, TextureFormat::RGBA8UNORM };
			for (uint32_t index = 0; index < 2; ++index)
			{
				CAPTURE(index);
				const Buffer* product = view.FindProduct(AssetType::Texture, index);
				REQUIRE(product != nullptr);
				const TextureData texture = Testing::RequireValue(ReadCookedTexture(*product));
				CHECK(texture.Width == 4);
				CHECK(texture.Height == 2);
				CHECK(texture.MipCount == GetFullMipCount(4, 2));
				CHECK(texture.Format == formats[index]);
				const std::span<const std::byte> mip0 = texture.Pixels.GetBytes().first(pixels.GetPixels().size());
				CHECK(std::ranges::equal(mip0, pixels.GetPixels()));
			}
			const MaterialAsset material = Testing::ReadMaterialProduct(view, 0);
			CHECK(material.BaseColorTexture.Texture == view.FindSubAsset(AssetType::Texture, 0));
			CHECK(material.NormalTexture.Texture == view.FindSubAsset(AssetType::Texture, 1));

			// The same image as a base64 data: URI and as a file in a folder beside the model cooks the same products.
			// The file's URI is percent-decoded once, as FindGltfDependencies decodes it: "%2541" names "%41", not "A".
			const std::string dataURI = "data:image/png;base64," + Testing::GltfDocument::EncodeBase64(png.GetBytes());
			const Testing::ImportCapture embedded = import(JSON{ { "uri", dataURI } }, {});
			REQUIRE(embedded.Succeeded);
			CHECK(embedded.CountDiagnostics(DiagnosticSeverity::Warning) == 0);
			CheckSameProducts(view, embedded);
			std::vector<ImportFile> files;
			files.push_back(
				ImportFile{ .Path = "Assets/Models/Textures/Pixels%41.png", .Bytes = Buffer::Copy(png.GetBytes()) });
			const Testing::ImportCapture external =
				import(JSON{ { "uri", "Textures/Pixels%2541.png" } }, std::move(files));
			REQUIRE(external.Succeeded);
			CHECK(external.CountDiagnostics(DiagnosticSeverity::Warning) == 0);
			CheckSameProducts(view, external);
		}

		TEST_CASE(
			"GltfImporter: a missing or undecodable image cooks no texture, and its slots stay empty with a warning")
		{
			// Image 0 is a missing file, image 1 bytes that are no PNG or JPEG, used in both color spaces, and image 2
			// a data: URI that is not base64; image 3 is valid
			Testing::GltfDocument document = MakeTriangleDocument();
			const Buffer png = Testing::RequireValue(MakePixels().EncodePNG());
			constexpr std::array<uint8_t, 8> Garbage = { 'N', 'o', 't', ' ', 'a', 'P', 'N', 'G' };
			const uint32_t garbageView = document.AddBufferView(std::as_bytes(std::span(Garbage)));
			const uint32_t pngView = document.AddBufferView(png.GetBytes());
			document.Add("images", JSON{ { "uri", "Missing.png" } });
			document.Add("images", JSON{ { "bufferView", garbageView }, { "mimeType", "image/png" } });
			document.Add("images", JSON{ { "uri", "data:image/png,Pixels" } });
			document.Add("images", JSON{ { "bufferView", pngView }, { "mimeType", "image/png" } });
			for (uint32_t image = 0; image < 4; ++image)
				document.Add("textures", JSON{ { "source", image } });
			const JSON pbr = { { "baseColorTexture", { { "index", 0 } } },
				{ "metallicRoughnessTexture", { { "index", 1 } } } };
			document.Add("materials",
				JSON{ { "emissiveTexture", { { "index", 1 } } }, { "name", "Broken" },
					{ "normalTexture", { { "index", 2 } } }, { "occlusionTexture", { { "index", 3 } } },
					{ "pbrMetallicRoughness", pbr } });
			document.GetJSON()["meshes"][0]["primitives"][0]["material"] = 0;
			std::vector<ImportFile> files;
			files.push_back(ImportFile{ .Path = "Assets/Models/Missing.png" });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), {}, std::move(files));
			REQUIRE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			// One warning per failed image, at its uri or at the image
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/images/0/uri") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/images/1") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/images/2/uri") != nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 3);
			// The sub-asset table keeps every texture, so their handles survive until the images are fixed; only
			// image 3's has a product
			for (const uint32_t index : { 0u, 2u, 3u, 5u, 7u })
			{
				CAPTURE(index);
				CHECK(capture.FindSubAsset(AssetType::Texture, index).IsValid());
				CHECK((capture.FindProduct(AssetType::Texture, index) != nullptr) == (index == 7));
			}
			const MaterialAsset material = Testing::ReadMaterialProduct(capture, 0);
			CHECK_FALSE(material.BaseColorTexture.Texture.IsValid());
			CHECK_FALSE(material.MetallicRoughnessTexture.Texture.IsValid());
			CHECK_FALSE(material.EmissiveTexture.Texture.IsValid());
			CHECK_FALSE(material.NormalTexture.Texture.IsValid());
			CHECK(material.OcclusionTexture.Texture == capture.FindSubAsset(AssetType::Texture, 7));
		}

		TEST_CASE("GltfImporter: samplers map wrap modes and magFilter, and values that glTF does not define warn once")
		{
			// Textures 0-3 sample the one image through samplers 0, 1, none and 2; materials 0-4 use textures 0-3
			// and 3 again
			Testing::GltfDocument document = MakeTriangleDocument();
			AddPixelTexture(document);
			JSON& json = document.GetJSON();
			json["samplers"] = JSON::array({ JSON{ { "magFilter", 9728 }, { "wrapS", 33071 }, { "wrapT", 33648 } },
				JSON{ { "magFilter", 9729 }, { "wrapS", 10497 } },
				JSON{ { "magFilter", 9987 }, { "wrapS", 12345 }, { "wrapT", 33071 } } });
			json["textures"][0]["sampler"] = 0;
			document.Add("textures", JSON{ { "sampler", 1 }, { "source", 0 } });
			document.Add("textures", JSON{ { "source", 0 } });
			document.Add("textures", JSON{ { "sampler", 2 }, { "source", 0 } });
			for (const uint32_t texture : { 0u, 1u, 2u, 3u, 3u })
			{
				const JSON pbr = { { "baseColorTexture", { { "index", texture } } } };
				document.Add("materials", JSON{ { "pbrMetallicRoughness", pbr } });
			}

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			struct Expected
			{
				TextureWrap WrapU = TextureWrap::Repeat;
				TextureWrap WrapV = TextureWrap::Repeat;
				TextureFilter Filter = TextureFilter::Linear;
			};
			// No sampler and absent fields take Repeat, Repeat and Linear; magFilter 9987 is a minification filter
			const std::array<Expected, 5> expected = {
				Expected{ TextureWrap::ClampToEdge, TextureWrap::MirroredRepeat, TextureFilter::Nearest },
				Expected{ TextureWrap::Repeat, TextureWrap::Repeat, TextureFilter::Linear },
				Expected{ TextureWrap::Repeat, TextureWrap::Repeat, TextureFilter::Linear },
				Expected{ TextureWrap::Repeat, TextureWrap::ClampToEdge, TextureFilter::Linear },
				Expected{ TextureWrap::Repeat, TextureWrap::ClampToEdge, TextureFilter::Linear },
			};
			for (uint32_t index = 0; index < expected.size(); ++index)
			{
				CAPTURE(index);
				const TextureSlot slot = Testing::ReadMaterialProduct(capture, index).BaseColorTexture;
				CHECK(slot.Texture == capture.FindSubAsset(AssetType::Texture, 0));
				CHECK(slot.WrapU == expected[index].WrapU);
				CHECK(slot.WrapV == expected[index].WrapV);
				CHECK(slot.Filter == expected[index].Filter);
			}
			// Sampler 2 warns once per field however many slots use it, and the valid samplers not at all
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/samplers/2/wrapS") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/samplers/2/magFilter") != nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 2);
		}

		TEST_CASE("GltfImporter: a texture transform turns radians into degrees, and values that are not finite warn")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			AddPixelTexture(document);
			JSON& json = document.GetJSON();
			json["extensionsUsed"] = JSON::array({ "KHR_texture_transform" });
			const auto makeSlot = [](JSON transform) {
				return JSON{ { "extensions", { { "KHR_texture_transform", std::move(transform) } } }, { "index", 0 } };
			};
			// 1e39 is a finite double that cgltf's float takes to infinity; a rotation of 1e37 rad is finite, but not
			// in degrees
			const JSON mapped = { { "offset", JSON::array({ 0.5, -0.25 }) }, { "rotation", std::numbers::pi / 2.0 },
				{ "scale", JSON::array({ 2.0, 3.0 }) } };
			const JSON infinite = { { "offset", JSON::array({ 1.0e39, 0.5 }) }, { "rotation", 1.0e37 },
				{ "scale", JSON::array({ 2.0, -1.0e39 }) } };
			json["materials"] = JSON::array({ JSON{ { "name", "Mapped" }, { "normalTexture", makeSlot(infinite) },
				{ "pbrMetallicRoughness", { { "baseColorTexture", makeSlot(mapped) } } } } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MaterialAsset material = Testing::ReadMaterialProduct(capture, 0);
			CHECK(material.BaseColorTexture.Offset == glm::vec2(0.5f, -0.25f));
			CHECK(material.BaseColorTexture.Rotation == doctest::Approx(90.0));
			CHECK(material.BaseColorTexture.Scale == glm::vec2(2.0f, 3.0f));
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/materials/0/pbrMetallicRoughness")
				== nullptr);

			CHECK(material.NormalTexture.Offset == glm::vec2(0.0f, 0.0f));
			CHECK(material.NormalTexture.Rotation == 0.0f);
			CHECK(material.NormalTexture.Scale == glm::vec2(1.0f, 1.0f));
			constexpr std::string_view TransformPointer =
				"/materials/0/normalTexture/extensions/KHR_texture_transform/";
			for (const std::string_view field : { "offset", "rotation", "scale" })
			{
				CAPTURE(field);
				const std::string pointer = std::string(TransformPointer) + std::string(field);
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, pointer) != nullptr);
			}
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 3);
		}

		TEST_CASE("GltfImporter: each extension that extensionsUsed lists and the importer ignores warns once")
		{
			// The five that it implements and EXT_mesh_gpu_instancing, which warns at its nodes, draw none here; a
			// repeated name warns at its first entry
			Testing::GltfDocument document = MakeTriangleDocument();
			document.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_materials_sheen", "EXT_mesh_gpu_instancing",
				"KHR_lights_punctual", "KHR_materials_emissive_strength", "KHR_materials_unlit",
				"KHR_mesh_quantization", "KHR_texture_transform", "KHR_materials_sheen", "KHR_materials_clearcoat" });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const AssetDiagnostic* sheen =
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/extensionsUsed/0");
			REQUIRE(sheen != nullptr);
			CHECK(sheen->Message.find("KHR_materials_sheen") != std::string::npos);
			const AssetDiagnostic* clearcoat =
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/extensionsUsed/8");
			REQUIRE(clearcoat != nullptr);
			CHECK(clearcoat->Message.find("KHR_materials_clearcoat") != std::string::npos);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 2);
		}

		TEST_CASE("GltfImporter: JSON escapes in URIs and names decode as FindGltfDependencies decodes them")
		{
			// cgltf keeps a string's escapes, and its cgltf_decode_string would turn the escaped surrogate pair of
			// U+1F600 into CESU-8; the importer decodes as nlohmann does, so its sandbox serves exactly the listed
			// dependency (Design/Assets.md §3.2 step 1), percent-decoding included
			struct EscapedUri
			{
				std::string_view Raw;  // The JSON text between the quotes, '~' for each backslash
				std::string_view Path; // The dependency that it names
			};
			constexpr std::array<EscapedUri, 4> Uris = { EscapedUri{
															 "Sub~/Synthetic.bin", "Assets/Models/Sub/Synthetic.bin" },
				EscapedUri{ "Synth~u0065tic.bin", "Assets/Models/Synthetic.bin" },
				EscapedUri{ "~ud83d~ude00.bin", "Assets/Models/\xF0\x9F\x98\x80.bin" },
				EscapedUri{ "Sub~/Synth%65tic.bin", "Assets/Models/Sub/Synthetic.bin" } };
			const Testing::GltfDocument document = MakeTriangleDocument();
			for (const EscapedUri& uri : Uris)
			{
				const std::string raw = Testing::MakeJSONEscapes(uri.Raw);
				CAPTURE(raw);
				const Buffer bytes = ReplaceText(document.ToGltf("Placeholder.bin"), "Placeholder.bin", raw);
				const Result<std::vector<std::string>> dependencies = FindGltfDependencies(bytes, ModelPath);
				REQUIRE(dependencies.IsOk());
				CHECK(dependencies.GetValue() == std::vector<std::string>{ std::string(uri.Path) });

				std::vector<ImportFile> files;
				files.push_back(
					ImportFile{ .Path = std::string(uri.Path), .Bytes = Buffer::Copy(document.GetBinary()) });
				const Testing::ImportCapture capture = ImportModel(Buffer::Copy(bytes.GetText()), {}, std::move(files));
				CHECK(capture.Succeeded);
				CHECK(capture.FindProduct(AssetType::Mesh, 0) != nullptr);
			}

			// Names decode too: the node's and the mesh's are the characters that the document escapes
			Testing::GltfDocument named = MakeTriangleDocument();
			named.GetJSON()["nodes"][0]["name"] = "NodePlaceholder";
			named.GetJSON()["meshes"][0]["name"] = "MeshPlaceholder";
			const Buffer escapedNode =
				ReplaceText(named.ToGltf(), "NodePlaceholder", Testing::MakeJSONEscapes("Left~/Right"));
			const Testing::ImportCapture capture =
				ImportModel(ReplaceText(escapedNode, "MeshPlaceholder", Testing::MakeJSONEscapes("Caf~u00e9")));
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 1);
			CHECK(model.Nodes[0].Name == "Left/Right");
			const auto mesh = std::ranges::find_if(
				capture.SubAssets, [](const SubAssetRecord& record) { return record.Kind == AssetType::Mesh; });
			REQUIRE(mesh != capture.SubAssets.end());
			CHECK(mesh->Name == "Caf\xC3\xA9");
		}

		TEST_CASE("GltfImporter: ListSubAssets lists textures per color space, meshes and materials without a buffer")
		{
			// The buffer's file is missing, which only Import would notice. Image 0 serves a BaseColor (SRGB) and a
			// Normal (Linear) slot, image 1 an Emissive slot and is named by its URI's file name; mesh 1's points
			// primitive has no material, but it is dropped, so no default material exists.
			Testing::GltfDocument document = MakeTriangleDocument();
			const JSON points = Testing::GltfDocument::MakePrimitive(
				JSON{ { "POSITION", 0 } }, std::nullopt, Testing::GltfPrimitiveMode::Points);
			document.AddMesh(points, "Points");
			JSON& json = document.GetJSON();
			json["images"] = JSON::array({ JSON{ { "name", "Albedo" }, { "uri", "Albedo.png" } },
				JSON{ { "uri", "Textures/Wood%20Grain.png" } } });
			json["textures"] = JSON::array({ JSON{ { "source", 0 } }, JSON{ { "source", 1 } } });
			const JSON pbr = { { "baseColorTexture", { { "index", 0 } } } };
			json["materials"] = JSON::array({ JSON{ { "name", "Painted" }, { "normalTexture", { { "index", 0 } } },
												  { "pbrMetallicRoughness", pbr } },
				JSON{ { "emissiveTexture", { { "index", 1 } } }, { "name", "Glowing" } } });
			json["meshes"][0]["primitives"][0]["material"] = 0;

			const GltfImporter importer{};
			const Result<std::vector<SubAssetDescriptor>> listed = importer.ListSubAssets(
				Testing::MakeImportSource(ModelPath, document.ToGltf("Missing.bin"), ModelImportSettings{}));
			REQUIRE(listed.IsOk());
			const std::vector<SubAssetDescriptor>& found = listed.GetValue();
			const std::array<SubAssetDescriptor, 7> expected = { SubAssetDescriptor{ AssetType::Texture, 0, "Albedo" },
				SubAssetDescriptor{ AssetType::Texture, 1, "Albedo" },
				SubAssetDescriptor{ AssetType::Texture, 2, "Wood Grain.png" },
				SubAssetDescriptor{ AssetType::Mesh, 0, "Triangle" },
				SubAssetDescriptor{ AssetType::Mesh, 1, "Points" },
				SubAssetDescriptor{ AssetType::Material, 0, "Painted" },
				SubAssetDescriptor{ AssetType::Material, 1, "Glowing" } };
			REQUIRE(found.size() == expected.size());
			for (size_t entry = 0; entry < expected.size(); ++entry)
			{
				CAPTURE(entry);
				CHECK(found[entry].Kind == expected[entry].Kind);
				CHECK(found[entry].Index == expected[entry].Index);
				CHECK(found[entry].Name == expected[entry].Name);
			}

			// A kept primitive without a material adds the unnamed default material, last
			const Result<std::vector<SubAssetDescriptor>> defaulted = importer.ListSubAssets(
				Testing::MakeImportSource(ModelPath, MakeTriangleDocument().ToGltf(), ModelImportSettings{}));
			REQUIRE(defaulted.IsOk());
			REQUIRE(defaulted.GetValue().size() == 2);
			CHECK(defaulted.GetValue()[1].Kind == AssetType::Material);
			CHECK(defaulted.GetValue()[1].Index == DefaultMaterialIndex);
			CHECK(defaulted.GetValue()[1].Name.empty());
		}

		TEST_CASE("GltfImporter: buffer views, accessors and sparse ranges are checked before cgltf_validate")
		{
			// MakeTriangleDocument's views 0-3 (POSITION, NORMAL, TEXCOORD_0, indices) fill bytes 0-107; view 4 holds
			// two u32 sparse indices and view 5, which ends the 128-byte buffer, one VEC3 of sparse values
			Testing::GltfDocument document = MakeTriangleDocument();
			constexpr std::array<uint32_t, 2> SparseIndices = { 0, 1 };
			constexpr std::array<float, 3> SparseValues = { 0.5f, 0.5f, 0.0f };
			const uint32_t indexView = document.AddBufferView(std::as_bytes(std::span(SparseIndices)));
			const uint32_t valueView = document.AddBufferView(std::as_bytes(std::span(SparseValues)));
			JSON& json = document.GetJSON();
			JSON& positions = json["accessors"][0];
			JSON sparse = { { "count", 1 },
				{ "indices",
					{ { "bufferView", indexView },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::UnsignedInt) } } },
				{ "values", { { "bufferView", valueView } } } };
			std::string_view pointer;
			SUBCASE("A buffer view beyond its buffer")
			{
				json["bufferViews"][valueView]["byteLength"] = 16;
				pointer = "/bufferViews/5/byteLength";
			}
			SUBCASE("A byteOffset that misaligns the accessor's floats")
			{
				positions["byteOffset"] = 2;
				positions["count"] = 2;
				pointer = "/accessors/0/byteOffset";
			}
			SUBCASE("A count of 0")
			{
				positions["count"] = 0;
				pointer = "/accessors/0/count";
			}
			SUBCASE("An unknown type")
			{
				positions["type"] = "VEC5";
				pointer = "/accessors/0/type";
			}
			SUBCASE("An unknown componentType")
			{
				positions["componentType"] = 5124;
				pointer = "/accessors/0/componentType";
			}
			SUBCASE("No sparse substitution")
			{
				sparse["count"] = 0;
				positions["sparse"] = sparse;
				pointer = "/accessors/0/sparse/count";
			}
			SUBCASE("More sparse substitutions than elements")
			{
				sparse["count"] = 4;
				positions["sparse"] = sparse;
				pointer = "/accessors/0/sparse/count";
			}
			SUBCASE("Sparse indices that are no unsigned integers")
			{
				sparse["indices"]["componentType"] = static_cast<uint32_t>(Testing::GltfComponentType::Float);
				positions["sparse"] = sparse;
				pointer = "/accessors/0/sparse/indices/componentType";
			}
			SUBCASE("Sparse indices beyond their view")
			{
				sparse["count"] = 2;
				sparse["indices"]["byteOffset"] = 4;
				positions["sparse"] = sparse;
				pointer = "/accessors/0/sparse/indices";
			}
			SUBCASE("Sparse values beyond their view")
			{
				sparse["count"] = 2;
				positions["sparse"] = sparse;
				pointer = "/accessors/0/sparse/values";
			}
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			CHECK_FALSE(capture.Succeeded);
			const AssetDiagnostic* error = capture.FindDiagnostic(DiagnosticSeverity::Error);
			REQUIRE(error != nullptr);
			CHECK(error->Pointer == pointer);
			CHECK(error->Path == ModelPath);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("GltfImporter: a GLB whose BIN chunk is shorter than buffer 0 is an error at its byteLength")
		{
			// The JSON chunk declares 4 bytes more than the BIN chunk holds; the number keeps its width, so the chunk
			// lengths stay valid
			const Testing::GltfDocument document = MakeTriangleDocument();
			const size_t size = document.GetBinary().size();
			const std::string declared = "\"byteLength\": " + std::to_string(size);
			const std::string longer = "\"byteLength\": " + std::to_string(size + 4);
			REQUIRE(declared.size() == longer.size());
			const GltfImporter importer{};
			const Testing::ImportCapture capture = Testing::CaptureImport(importer,
				Testing::MakeImportSource("Assets/Models/Synthetic.glb",
					ReplaceText(document.ToGlb(), declared, longer), ModelImportSettings{}));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/buffers/0/byteLength") != nullptr);
		}

		TEST_CASE("GltfImporter: a data: URI that is not base64 is an error at its uri")
		{
			const Testing::GltfDocument document = MakeTriangleDocument();
			const std::string uri =
				"data:application/octet-stream," + Testing::GltfDocument::EncodeBase64(document.GetBinary());
			const Testing::ImportCapture capture = ImportModel(document.ToGltf(uri));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/buffers/0/uri") != nullptr);
		}

		TEST_CASE("GltfImporter: positions that are not finite once Scale applies are an error")
		{
			std::array<float, 9> positions = TrianglePositions;
			ModelImportSettings settings;
			SUBCASE("NaN")
			{
				positions[4] = std::numeric_limits<float>::quiet_NaN();
			}
			SUBCASE("Infinity")
			{
				positions[4] = std::numeric_limits<float>::infinity();
			}
			SUBCASE("A finite value that Scale takes beyond the float range")
			{
				positions[4] = 3.0e38f;
				settings.Scale = 10.0f;
			}
			Testing::GltfDocument document;
			const uint32_t accessor = document.AddFloatAccessor(positions, "VEC3");
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", accessor } }), "Broken");
			document.AddNode(JSON{ { "mesh", mesh } });
			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/meshes/0/primitives/0/attributes/POSITION")
				!= nullptr);
			CHECK(capture.FindProduct(AssetType::Mesh, 0) == nullptr);
		}

		TEST_CASE("GltfImporter: a primitive above MaxMeshVertices vertices is an error before it is read")
		{
			// An accessor without a buffer view reads as zeros, so a file of a few hundred bytes may declare any count
			// up to 2^32 - 1; the importer refuses one above the mesh limit before it allocates the vertices
			Testing::GltfDocument document;
			const uint32_t positions = document.Add("accessors",
				JSON{ { "componentType", static_cast<uint32_t>(Testing::GltfComponentType::Float) },
					{ "count", MaxMeshVertices + 1 }, { "max", JSON::array({ 0, 0, 0 }) },
					{ "min", JSON::array({ 0, 0, 0 }) }, { "type", "VEC3" } });
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", positions } }), "Huge");
			document.AddNode(JSON{ { "mesh", mesh } });
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Error, "/meshes/0/primitives/0/attributes/POSITION")
				!= nullptr);
		}

		TEST_CASE("GltfImporter: index-degenerate triangles are removed and the bounds enclose every vertex")
		{
			Testing::GltfDocument document;
			const JSON attributes = { { "NORMAL", document.AddFloatAccessor(TriangleNormals, "VEC3") },
				{ "POSITION", document.AddFloatAccessor(TrianglePositions, "VEC3") } };
			constexpr std::array<uint32_t, 12> Indices = { 0, 1, 2, 0, 0, 1, 2, 2, 2, 1, 2, 1 };
			const uint32_t indices = document.AddIndexAccessor(Indices);
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(attributes, indices), "Degenerate");
			document.AddNode(JSON{ { "mesh", mesh } });

			const MeshData cooked = ImportMesh(document);
			const Triangle kept = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
				glm::vec3(0.0f, 1.0f, 0.0f) };
			CHECK(GetTriangles(cooked) == std::vector<Triangle>{ kept });
			REQUIRE(cooked.Submeshes.size() == 1);
			CHECK(cooked.Submeshes[0].IndexOffset == 0);
			CHECK(cooked.Submeshes[0].IndexCount == 3);
			CHECK(cooked.BoundsMin == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(cooked.BoundsMax == glm::vec3(1.0f, 1.0f, 0.0f));
			CHECK(cooked.SphereCenter == glm::vec3(0.5f, 0.5f, 0.0f));
			// sqrt(0.5) rounded up to a float, so the sphere holds every vertex
			CHECK(static_cast<double>(cooked.SphereRadius) >= std::sqrt(0.5));
			CHECK(cooked.SphereRadius == doctest::Approx(std::sqrt(0.5)).epsilon(1e-6));
		}

		TEST_CASE("GltfImporter: a triangle of zero area without NORMAL gets the normal (0, 1, 0)")
		{
			constexpr std::array<float, 9> Collinear = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f };
			Testing::GltfDocument document;
			const JSON attributes = { { "POSITION", document.AddFloatAccessor(Collinear, "VEC3") } };
			const uint32_t mesh = document.AddMesh(Testing::GltfDocument::MakePrimitive(attributes), "Line");
			document.AddNode(JSON{ { "mesh", mesh } });

			const MeshData cooked = ImportMesh(document);
			REQUIRE(cooked.Attributes.size() == 3);
			for (const MeshVertexAttributes& vertex : cooked.Attributes)
			{
				CHECK(vertex.Normal == glm::vec3(0.0f, 1.0f, 0.0f));
				CHECK(std::abs(glm::dot(glm::vec3(vertex.Tangent), vertex.Normal)) <= 1e-6f);
			}
		}

		TEST_CASE("GltfImporter: the model holds the default scene, else scene 0, else every root node, in pre-order")
		{
			// Node 0 holds node 1; nodes 2 and 3 are roots. Scene 0 holds node 3, scene 1 nodes 2 and 0.
			Testing::GltfDocument document;
			for (const std::string_view name : { "Parent", "Child", "Second", "Third" })
				document.AddNode(JSON{ { "name", std::string(name) } }, false);
			JSON& json = document.GetJSON();
			json["nodes"][0]["children"] = JSON::array({ 1 });
			json["scenes"] = JSON::array({ JSON{ { "name", "First" }, { "nodes", JSON::array({ 3 }) } },
				JSON{ { "name", "Main" }, { "nodes", JSON::array({ 2, 0 }) } } });
			constexpr std::array<std::string_view, 3> DefaultSceneNodes = { "Second", "Parent", "Child" };
			constexpr std::array<std::string_view, 1> FirstSceneNodes = { "Third" };
			constexpr std::array<std::string_view, 4> RootNodes = { "Parent", "Child", "Second", "Third" };
			std::span<const std::string_view> expected;
			std::string_view sceneName;
			SUBCASE("The default scene")
			{
				json["scene"] = 1;
				expected = DefaultSceneNodes;
				sceneName = "Main";
			}
			SUBCASE("Scene 0 when there is no default scene")
			{
				expected = FirstSceneNodes;
				sceneName = "First";
			}
			SUBCASE("Every root node when there is no scene")
			{
				json.erase("scenes");
				expected = RootNodes;
			}

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			CHECK(model.Name == sceneName);
			REQUIRE(model.Nodes.size() == expected.size());
			for (size_t node = 0; node < expected.size(); ++node)
			{
				CAPTURE(node);
				CHECK(model.Nodes[node].Name == expected[node]);
				// Only the child has a parent, the node before it
				const std::optional<uint32_t> parent =
					expected[node] == "Child" ? std::optional<uint32_t>(static_cast<uint32_t>(node - 1)) : std::nullopt;
				CHECK(model.Nodes[node].Parent == parent);
			}
		}

		TEST_CASE("GltfImporter: a scene root listed twice imports once with a warning")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			document.GetJSON()["scenes"][0]["nodes"].push_back(0);
			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			CHECK(model.Nodes.size() == 1);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/scenes/0/nodes/1") != nullptr);
		}

		TEST_CASE("GltfImporter: a matrix node decomposes, and one that is no translation, rotation and scale warns")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& node = document.GetJSON()["nodes"][0];
			ModelImportSettings settings;
			glm::vec3 translation(0.0f);
			glm::vec3 rotation(0.0f);
			glm::vec3 scale(1.0f);
			bool isWarned = true;
			SUBCASE("Translation (1, 2, 3), 90 degrees about Z and scale 2, imported with Scale 2")
			{
				// Column-major, as glTF stores it
				node["matrix"] =
					JSON::array({ 0.0, 2.0, 0.0, 0.0, -2.0, 0.0, 0.0, 0.0, 0.0, 0.0, 2.0, 0.0, 1.0, 2.0, 3.0, 1.0 });
				settings.Scale = 2.0f;
				translation = { 2.0f, 4.0f, 6.0f };
				rotation = { 0.0f, 0.0f, 90.0f };
				scale = { 2.0f, 2.0f, 2.0f };
				isWarned = false;
			}
			SUBCASE("A shear, which the decomposition drops")
			{
				// Y = (0.5, 1, 0): its length is the Y scale, and orthonormalizing it after X leaves the identity
				node["matrix"] =
					JSON::array({ 1.0, 0.0, 0.0, 0.0, 0.5, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0 });
				scale = { 1.0f, static_cast<float>(std::sqrt(1.25)), 1.0f };
			}
			SUBCASE("A projection")
			{
				node["matrix"] =
					JSON::array({ 1.0, 0.0, 0.0, 0.5, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0 });
			}
			SUBCASE("A value beyond the float range, which takes the identity")
			{
				node["matrix"] =
					JSON::array({ 1.0e39, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 5.0, 0.0, 0.0, 1.0 });
			}

			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 1);
			CHECK(Testing::IsNear(model.Nodes[0].Translation, translation, 1e-6f));
			CHECK(Testing::IsNear(model.Nodes[0].Rotation, rotation, 1e-4f));
			CHECK(Testing::IsNear(model.Nodes[0].Scale, scale, 1e-6f));
			CHECK((capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/0/matrix") != nullptr) == isWarned);
		}

		TEST_CASE("GltfImporter: node TRS values are converted, and values that are not finite take their defaults")
		{
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& node = document.GetJSON()["nodes"][0];
			ModelImportSettings settings;
			SUBCASE("A rotation of 90 degrees about Z, not of unit length, and Scale 2")
			{
				node["translation"] = JSON::array({ 1.0, -2.0, 3.0 });
				node["rotation"] = JSON::array({ 0.0, 0.0, 1.41421356, 1.41421356 });
				node["scale"] = JSON::array({ 2.0, 3.0, 4.0 });
				settings.Scale = 2.0f;
				const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
				REQUIRE(capture.Succeeded);
				const ModelData model = Testing::ReadModelProduct(capture);
				REQUIRE(model.Nodes.size() == 1);
				CHECK(model.Nodes[0].Translation == glm::vec3(2.0f, -4.0f, 6.0f));
				CHECK(Testing::IsNear(model.Nodes[0].Rotation, glm::vec3(0.0f, 0.0f, 90.0f), 1e-4f));
				CHECK(model.Nodes[0].Scale == glm::vec3(2.0f, 3.0f, 4.0f));
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/0") == nullptr);
			}
			SUBCASE("Values beyond the float range and a zero quaternion")
			{
				node["translation"] = JSON::array({ 1.0e39, 0.0, 0.0 });
				node["rotation"] = JSON::array({ 0.0, 0.0, 0.0, 0.0 });
				node["scale"] = JSON::array({ 2.0, 1.0e39, 2.0 });
				const Testing::ImportCapture capture = ImportModel(document.ToGltf());
				REQUIRE(capture.Succeeded);
				const ModelData model = Testing::ReadModelProduct(capture);
				REQUIRE(model.Nodes.size() == 1);
				CHECK(model.Nodes[0].Translation == glm::vec3(0.0f, 0.0f, 0.0f));
				CHECK(model.Nodes[0].Rotation == glm::vec3(0.0f, 0.0f, 0.0f));
				CHECK(model.Nodes[0].Scale == glm::vec3(1.0f, 1.0f, 1.0f));
				for (const std::string_view pointer : { "/nodes/0/translation", "/nodes/0/rotation", "/nodes/0/scale" })
				{
					CAPTURE(pointer);
					CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, pointer) != nullptr);
				}
			}
			SUBCASE("A finite translation that Scale takes beyond the float range")
			{
				node["translation"] = JSON::array({ -3.0e38, 1.0, 0.0 });
				settings.Scale = 10.0f;
				const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
				REQUIRE(capture.Succeeded);
				const ModelData model = Testing::ReadModelProduct(capture);
				REQUIRE(model.Nodes.size() == 1);
				CHECK(model.Nodes[0].Translation == glm::vec3(-std::numeric_limits<float>::max(), 10.0f, 0.0f));
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/0/translation") != nullptr);
			}
		}

		TEST_CASE("GltfImporter: COLOR_0 and both UV sets are kept, a VEC3 color with alpha 1, clamped with a warning")
		{
			constexpr std::array<float, 9> Colors = { 0.5f, 2.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f };
			constexpr std::array<float, 6> SecondTexCoords = { 0.25f, 0.5f, 0.75f, 0.5f, 0.25f, 0.0f };
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& attributes = document.GetJSON()["meshes"][0]["primitives"][0]["attributes"];
			attributes["COLOR_0"] = document.AddFloatAccessor(Colors, "VEC3");
			const auto texCoord = [](std::span<const float> values, size_t vertex) {
				return glm::vec2(values[2 * vertex], values[2 * vertex + 1]);
			};
			std::span<const float> secondSet = TriangleTexCoords; // TEXCOORD_1 defaults to TEXCOORD_0
			SUBCASE("Without TEXCOORD_1")
			{}
			SUBCASE("With TEXCOORD_1")
			{
				attributes["TEXCOORD_1"] = document.AddFloatAccessor(SecondTexCoords, "VEC2");
				secondSet = SecondTexCoords;
			}

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
			// One triangle in index order: the re-weld keeps the source's vertex order
			REQUIRE(mesh.Attributes.size() == 3);
			CHECK(mesh.Attributes[0].Color == glm::u16vec4(32768, 65535, 0, 65535));
			CHECK(mesh.Attributes[1].Color == glm::u16vec4(0, 0, 0, 65535));
			CHECK(mesh.Attributes[2].Color == glm::u16vec4(65535, 65535, 65535, 65535));
			for (size_t vertex = 0; vertex < 3; ++vertex)
			{
				CAPTURE(vertex);
				CHECK(mesh.Attributes[vertex].TexCoord0 == texCoord(TriangleTexCoords, vertex));
				CHECK(mesh.Attributes[vertex].TexCoord1 == texCoord(secondSet, vertex));
			}
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/meshes/0/primitives/0/attributes/COLOR_0")
				!= nullptr);
		}

		TEST_CASE("GltfImporter: normalized colors need no clamp, and UVs that are not finite become 0 with a warning")
		{
			constexpr std::array<uint8_t, 12> Colors = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 0 };
			std::array<float, 6> texCoords = { 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f };
			texCoords[0] = std::numeric_limits<float>::quiet_NaN();
			Testing::GltfDocument document;
			JSON attributes = { { "COLOR_0",
									document.AddAccessor(std::as_bytes(std::span(Colors)),
										Testing::GltfComponentType::UnsignedByte, "VEC4", 3, true) },
				{ "NORMAL", document.AddFloatAccessor(TriangleNormals, "VEC3") },
				{ "POSITION", document.AddFloatAccessor(TrianglePositions, "VEC3") } };
			attributes["TEXCOORD_0"] = document.AddFloatAccessor(texCoords, "VEC2");
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(std::move(attributes)), "Mixed");
			document.AddNode(JSON{ { "mesh", mesh } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const MeshData cooked = Testing::ReadMeshProduct(capture, mesh);
			REQUIRE(cooked.Attributes.size() == 3);
			CHECK(cooked.Attributes[0].Color == glm::u16vec4(65535, 0, 0, 65535));
			CHECK(cooked.Attributes[2].Color == glm::u16vec4(0, 0, 65535, 0));
			CHECK(cooked.Attributes[0].TexCoord0 == glm::vec2(0.0f, 1.0f));
			const std::string attributesPointer = "/meshes/0/primitives/0/attributes/";
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, attributesPointer + "COLOR_0") == nullptr);
			CHECK(
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, attributesPointer + "TEXCOORD_0") != nullptr);
		}

		TEST_CASE("GltfImporter: a valid TANGENT is kept under IfMissing, renormalized with w snapped to +1 or -1")
		{
			// Every vertex supplies (0, 2, 0, -0.5); MikkTSpace on the UVs would give (1, 0, 0, +1)
			std::array<float, 12> tangents = { 0.0f, 2.0f, 0.0f, -0.5f, 0.0f, 2.0f, 0.0f, -0.5f, 0.0f, 2.0f, 0.0f,
				-0.5f };
			ModelImportSettings settings;
			glm::vec4 expected(0.0f, 1.0f, 0.0f, -1.0f);
			bool isWarned = false;
			SUBCASE("IfMissing keeps it")
			{}
			SUBCASE("Always generates every tangent")
			{
				settings.GenerateTangents = TangentGeneration::Always;
				expected = { 1.0f, 0.0f, 0.0f, 1.0f };
			}
			SUBCASE("A zero-length tangent under IfMissing generates the primitive's tangents with a warning")
			{
				tangents[5] = 0.0f;
				expected = { 1.0f, 0.0f, 0.0f, 1.0f };
				isWarned = true;
			}
			Testing::GltfDocument document = MakeTriangleDocument();
			document.GetJSON()["meshes"][0]["primitives"][0]["attributes"]["TANGENT"] =
				document.AddFloatAccessor(tangents, "VEC4");

			const Testing::ImportCapture capture = ImportModel(document.ToGltf(), settings);
			REQUIRE(capture.Succeeded);
			const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
			REQUIRE(mesh.Attributes.size() == 3);
			for (const MeshVertexAttributes& vertex : mesh.Attributes)
				CHECK(Testing::IsNear(vertex.Tangent, expected, 1e-5f));
			const AssetDiagnostic* warning =
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/meshes/0/primitives/0/attributes/TANGENT");
			CHECK((warning != nullptr) == isWarned);
		}

		TEST_CASE("GltfImporter: MikkTSpace reads the UV set of the material's normal texture")
		{
			// TEXCOORD_0 runs u along +X, TEXCOORD_1 along +Y with a mirrored (u, 1 - v) frame, so the tangent shows
			// the set that MikkTSpace read: (1, 0, 0, +1) for set 0, (0, 1, 0, -1) for set 1
			constexpr std::array<float, 6> RotatedTexCoords = { 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f };
			const glm::vec4 firstSet(1.0f, 0.0f, 0.0f, 1.0f);
			const glm::vec4 secondSet(0.0f, 1.0f, 0.0f, -1.0f);
			const Image pixels(2, 2, ImageFormat::RGBA8);
			const Buffer png = Testing::RequireValue(pixels.EncodePNG());
			Testing::GltfDocument document = MakeTriangleDocument();
			const uint32_t rotated = document.AddFloatAccessor(RotatedTexCoords, "VEC2");
			const uint32_t view = document.AddBufferView(png.GetBytes());
			document.Add("images", JSON{ { "bufferView", view }, { "mimeType", "image/png" } });
			document.Add("textures", JSON{ { "source", 0 } });
			JSON& json = document.GetJSON();
			JSON& primitive = json["meshes"][0]["primitives"][0];
			primitive["attributes"]["TEXCOORD_1"] = rotated;
			const auto useMaterial = [&json, &primitive](JSON material) {
				json["materials"] = JSON::array({ std::move(material) });
				primitive["material"] = 0;
			};
			glm::vec4 expected = firstSet;
			SUBCASE("Set 0 without a material")
			{}
			SUBCASE("Set 0 for a material without a normal texture")
			{
				const JSON pbr = { { "baseColorTexture", { { "index", 0 }, { "texCoord", 1 } } } };
				useMaterial(JSON{ { "pbrMetallicRoughness", pbr } });
			}
			SUBCASE("The normal texture's set 1")
			{
				useMaterial(JSON{ { "normalTexture", { { "index", 0 }, { "texCoord", 1 } } } });
				expected = secondSet;
			}
			SUBCASE("KHR_texture_transform's texCoord 1 over the slot's 0")
			{
				json["extensionsUsed"] = JSON::array({ "KHR_texture_transform" });
				const JSON transform = { { "KHR_texture_transform", { { "texCoord", 1 } } } };
				useMaterial(JSON{ { "normalTexture", { { "extensions", transform }, { "index", 0 } } } });
				expected = secondSet;
			}
			SUBCASE("Set 0 when the normal texture's set 1 is absent")
			{
				primitive["attributes"].erase("TEXCOORD_1");
				useMaterial(JSON{ { "normalTexture", { { "index", 0 }, { "texCoord", 1 } } } });
			}
			SUBCASE("Set 1 when set 0 is absent")
			{
				primitive["attributes"].erase("TEXCOORD_0");
				expected = secondSet;
			}

			const MeshData mesh = ImportMesh(document);
			REQUIRE(mesh.Attributes.size() == 3);
			for (const MeshVertexAttributes& vertex : mesh.Attributes)
				CHECK(Testing::IsNear(vertex.Tangent, expected, 1e-5f));
		}

		TEST_CASE("GltfImporter: without UVs, each tangent is Duff et al.'s orthonormal tangent with w = +1")
		{
			// +Z, -Z (where the classic Frisvad basis fails) and +X
			constexpr std::array<float, 9> Normals = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, 0.0f };
			Testing::GltfDocument document;
			const JSON attributes = { { "NORMAL", document.AddFloatAccessor(Normals, "VEC3") },
				{ "POSITION", document.AddFloatAccessor(TrianglePositions, "VEC3") } };
			const uint32_t mesh = document.AddMesh(Testing::GltfDocument::MakePrimitive(attributes), "Plain");
			document.AddNode(JSON{ { "mesh", mesh } });

			const MeshData cooked = ImportMesh(document);
			REQUIRE(cooked.Attributes.size() == 3);
			for (size_t vertex = 0; vertex < 3; ++vertex)
			{
				CAPTURE(vertex);
				const glm::vec3 normal(Normals[3 * vertex], Normals[3 * vertex + 1], Normals[3 * vertex + 2]);
				const MeshVertexAttributes& cookedVertex = cooked.Attributes[vertex];
				CHECK(cookedVertex.Normal == normal);
				const glm::vec3 tangent(cookedVertex.Tangent);
				CHECK(std::abs(glm::length(tangent) - 1.0f) <= 1e-6f);
				CHECK(std::abs(glm::dot(tangent, normal)) <= 1e-6f);
				CHECK(cookedVertex.Tangent.w == 1.0f);
			}
			CHECK(Testing::IsNear(cooked.Attributes[0].Tangent, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), 1e-6f));
		}

		TEST_CASE("GltfImporter: sparse substitutions apply to accessors without a view and to interleaved ones")
		{
			// Sparse values are tightly packed whatever the base accessor's stride; cgltf 1.15 steps through them with
			// the base stride, so the importer applies them itself
			constexpr std::array<uint32_t, 2> SparseIndices = { 1, 2 };
			constexpr std::array<float, 6> SparseValues = { 2.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f };
			Testing::GltfDocument document;
			JSON positions = { { "componentType", static_cast<uint32_t>(Testing::GltfComponentType::Float) },
				{ "count", 3 }, { "max", JSON::array({ 2.0f, 2.0f, 0.0f }) },
				{ "min", JSON::array({ 0.0f, 0.0f, 0.0f }) }, { "type", "VEC3" } };
			JSON attributes = JSON::object();
			const Triangle expected = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f),
				glm::vec3(0.0f, 2.0f, 0.0f) };
			SUBCASE("An interleaved POSITION accessor")
			{
				// Position and normal of each vertex, 24 bytes apart
				constexpr std::array<float, 18> Interleaved = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f,
					0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f };
				const uint32_t view = document.AddBufferView(std::as_bytes(std::span(Interleaved)), 24);
				positions["bufferView"] = view;
				attributes["NORMAL"] = document.Add("accessors",
					JSON{ { "bufferView", view }, { "byteOffset", 12 },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::Float) }, { "count", 3 },
						{ "type", "VEC3" } });
			}
			SUBCASE("A POSITION accessor without a buffer view, whose zeros the substitutions replace")
			{
				// Vertex 0 keeps its zeros; without NORMAL the triangle gets its flat normal
			}
			const uint32_t indexView = document.AddBufferView(std::as_bytes(std::span(SparseIndices)));
			const uint32_t valueView = document.AddBufferView(std::as_bytes(std::span(SparseValues)));
			positions["sparse"] = JSON{ { "count", 2 },
				{ "indices",
					{ { "bufferView", indexView },
						{ "componentType", static_cast<uint32_t>(Testing::GltfComponentType::UnsignedInt) } } },
				{ "values", { { "bufferView", valueView } } } };
			attributes["POSITION"] = document.Add("accessors", std::move(positions));
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(std::move(attributes)), "Sparse");
			document.AddNode(JSON{ { "mesh", mesh } });

			const MeshData cooked = ImportMesh(document);
			CHECK(GetTriangles(cooked) == std::vector<Triangle>{ expected });
		}

		TEST_CASE("GltfImporter: morph targets and EXT_mesh_gpu_instancing are ignored with a warning")
		{
			constexpr std::array<float, 9> Offsets = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
			constexpr std::array<float, 6> Translations = { 0.0f, 0.0f, 0.0f, 5.0f, 0.0f, 0.0f };
			Testing::GltfDocument document = MakeTriangleDocument();
			const uint32_t target = document.AddFloatAccessor(Offsets, "VEC3");
			const uint32_t instances = document.AddFloatAccessor(Translations, "VEC3");
			JSON& json = document.GetJSON();
			json["meshes"][0]["primitives"][0]["targets"] = JSON::array({ JSON{ { "POSITION", target } } });
			json["extensionsUsed"] = JSON::array({ "EXT_mesh_gpu_instancing" });
			json["nodes"][0]["extensions"]["EXT_mesh_gpu_instancing"]["attributes"]["TRANSLATION"] = instances;

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			CHECK(
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/meshes/0/primitives/0/targets") != nullptr);
			CHECK(
				capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/nodes/0/extensions/EXT_mesh_gpu_instancing")
				!= nullptr);
			// One instance at the node's transform, in the base shape
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 1);
			CHECK(model.Nodes[0].Translation == glm::vec3(0.0f, 0.0f, 0.0f));
			const Triangle authored = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
				glm::vec3(0.0f, 1.0f, 0.0f) };
			const MeshData cooked = Testing::ReadMeshProduct(capture, 0);
			CHECK(GetTriangles(cooked) == std::vector<Triangle>{ authored });
		}

		TEST_CASE("GltfImporter: a node's mesh and materials name the sub-assets, one material per kept primitive")
		{
			// Mesh 0: a points primitive (dropped), a triangle with material 1 and one without a material
			Testing::GltfDocument document = MakeTriangleDocument();
			JSON& json = document.GetJSON();
			JSON& primitives = json["meshes"][0]["primitives"];
			JSON painted = primitives[0];
			painted["material"] = 1;
			const JSON points = Testing::GltfDocument::MakePrimitive(
				JSON{ { "POSITION", 0 } }, std::nullopt, Testing::GltfPrimitiveMode::Points);
			primitives = JSON::array({ points, std::move(painted), primitives[0] });
			json["materials"] = JSON::array({ JSON{ { "name", "Unused" } }, JSON{ { "name", "Paint" } } });

			const Testing::ImportCapture capture = ImportModel(document.ToGltf());
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 1);
			const ModelNode& node = model.Nodes[0];
			CHECK(node.Mesh == capture.FindSubAsset(AssetType::Mesh, 0));
			REQUIRE(node.Materials.size() == 2);
			CHECK(node.Materials[0] == capture.FindSubAsset(AssetType::Material, 1));
			CHECK(node.Materials[1] == capture.FindSubAsset(AssetType::Material, DefaultMaterialIndex));
			CHECK(node.Materials[1].IsValid());

			const MeshData mesh = Testing::ReadMeshProduct(capture, 0);
			REQUIRE(mesh.Submeshes.size() == 2);
			CHECK(mesh.Submeshes[0].MaterialIndex == 1);
			CHECK(mesh.Submeshes[1].IndexOffset == 3);
			CHECK(mesh.Submeshes[1].MaterialIndex == DefaultMaterialIndex);
		}

		TEST_CASE("GltfImporter: a chain of MaxGltfNodeDepth nodes cooks")
		{
			// Its last node lies at depth 1024, the limit itself
			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture = CookModelFile(directory, MakeNodeChains(1, MaxGltfNodeDepth, false));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Diagnostics.empty());
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == MaxGltfNodeDepth);
			CHECK(CountChainParentMismatches(model, MaxGltfNodeDepth) == 0);
		}

		TEST_CASE("GltfImporter: a chain of MaxGltfNodeDepth + 1 nodes is an error at node 1024 that names the limit")
		{
			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture =
				CookModelFile(directory, MakeNodeChains(1, MaxGltfNodeDepth + 1, false));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.Products.empty());
			REQUIRE(capture.Diagnostics.size() == 1);
			const AssetDiagnostic& error = capture.Diagnostics[0];
			CHECK(error.Severity == DiagnosticSeverity::Error);
			CHECK(error.Path == ModelPath);
			CHECK(error.Pointer == "/nodes/1024");
			CHECK(error.Message.find("node 1024 ") != std::string::npos);
			CHECK(error.Message.find("depth 1025") != std::string::npos);
			CHECK(error.Message.find(fmt::format("{} (MaxGltfNodeDepth)", MaxGltfNodeDepth)) != std::string::npos);
		}

		TEST_CASE(
			"GltfImporter: of several nodes deeper than MaxGltfNodeDepth, the error names the first in index order")
		{
			// A chain of 1030 nodes numbered from its leaf: node i holds node i - 1, and scene 0 holds node 1029, so
			// nodes 0 to 5 lie at depths 1030 down to 1025
			constexpr uint32_t ChainLength = MaxGltfNodeDepth + 6;
			JSON nodes = JSON::array({ JSON::object() });
			for (uint32_t node = 1; node < ChainLength; ++node)
				nodes.push_back(JSON{ { "children", JSON::array({ node - 1 }) } });
			const JSON document = { { "asset", { { "version", "2.0" } } }, { "scene", 0 },
				{ "scenes", JSON::array({ JSON{ { "nodes", JSON::array({ ChainLength - 1 }) } } }) },
				{ "nodes", std::move(nodes) } };

			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture = CookModelFile(directory, document);
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.Products.empty());
			REQUIRE(capture.Diagnostics.size() == 1);
			const AssetDiagnostic& error = capture.Diagnostics[0];
			CHECK(error.Pointer == "/nodes/0");
			CHECK(error.Message.find("node 0 ") != std::string::npos);
			CHECK(error.Message.find("depth 1030") != std::string::npos);
		}

		TEST_CASE("GltfImporter: a chain of 2^17 nodes is an error at node 1024, before cgltf_validate")
		{
			// cgltf_validate walks up from every node to its root, in time quadratic in the depth: this chain took
			// 12.7 s to 32.6 s to cook in Clang Debug without the depth check, which is linear in the node count and
			// refuses it before cgltf_validate runs, so the error is not cgltf's
			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture = CookModelFile(directory, MakeNodeChains(1, 1u << 17u, false));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.Products.empty());
			REQUIRE(capture.Diagnostics.size() == 1);
			const AssetDiagnostic& error = capture.Diagnostics[0];
			CHECK(error.Severity == DiagnosticSeverity::Error);
			CHECK(error.Pointer == "/nodes/1024");
			CHECK(error.Message.find("MaxGltfNodeDepth") != std::string::npos);
			CHECK(error.Message.find("cgltf's validation") == std::string::npos);
		}

		TEST_CASE("GltfImporter: a parent cycle that no root reaches is an error at one of its nodes")
		{
			// cgltf_parse refuses a node with two parents and a scene root with a parent, so a cycle is a closed chain
			// of single parents, possibly with trees hanging from it. cgltf_validate would refuse it too, but without
			// naming a node; the cycle check, which runs first, names one of its nodes at its JSON Pointer.
			JSON document;
			std::vector<uint32_t> cycle; // The nodes that form the cycle
			SUBCASE("A closed chain of 2^16 nodes")
			{
				constexpr uint32_t CycleLength = 1u << 16u;
				document = MakeNodeChains(1, CycleLength, true);
				for (uint32_t node = 0; node < CycleLength; ++node)
					cycle.push_back(node);
			}
			SUBCASE("A node that is its own child")
			{
				document = MakeNodeChains(1, 1, true);
				cycle = std::vector<uint32_t>{ 0 };
			}
			SUBCASE("A chain that hangs from a cycle of three nodes")
			{
				// Nodes 2, 3 and 4 hold each other in turn; node 3 also holds node 0, which holds node 1, so the walk
				// up from node 0, the first in index order, enters the cycle at node 3
				document = { { "asset", { { "version", "2.0" } } },
					{ "nodes",
						JSON::array({ JSON{ { "children", JSON::array({ 1 }) } }, JSON::object(),
							JSON{ { "children", JSON::array({ 3 }) } }, JSON{ { "children", JSON::array({ 4, 0 }) } },
							JSON{ { "children", JSON::array({ 2 }) } } }) } };
				cycle = std::vector<uint32_t>{ 2, 3, 4 };
			}

			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture = CookModelFile(directory, document);
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.Products.empty());
			REQUIRE(capture.Diagnostics.size() == 1);
			const AssetDiagnostic& error = capture.Diagnostics[0];
			CHECK(error.Severity == DiagnosticSeverity::Error);
			CHECK(error.Path == ModelPath);
			CAPTURE(error.Pointer);
			CAPTURE(error.Message);
			const std::optional<uint32_t> pointerNode = GetPointerNode(error.Pointer);
			REQUIRE(pointerNode.has_value());
			const uint32_t named = pointerNode.value_or(0);
			CHECK(std::ranges::find(cycle, named) != cycle.end());
			CHECK(error.Message.find(fmt::format("node {} ", named)) != std::string::npos);
			CHECK(error.Message.find("cycle") != std::string::npos);
		}

		TEST_CASE("GltfImporter: a forest of chains that each reach MaxGltfNodeDepth cooks")
		{
			constexpr uint32_t ChainCount = 4;
			const Testing::TempDirectory directory;
			const Testing::ImportCapture capture =
				CookModelFile(directory, MakeNodeChains(ChainCount, MaxGltfNodeDepth, false));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Diagnostics.empty());
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == size_t{ ChainCount } * MaxGltfNodeDepth);
			CHECK(CountChainParentMismatches(model, MaxGltfNodeDepth) == 0);
		}
	}

}
