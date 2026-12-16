#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/SubAssets.h"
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("GltfImporter: an unsupported extensionsRequired entry is an error at /extensionsRequired/0"
			* OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: an accessor whose count times stride overflows is an error, not a crash"
			* OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: data: URIs and GLB BIN chunks load" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: '../x.bin', absolute and https URIs are rejected" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: a file shorter than byteLength is an error" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: strips and fans equal the spec formulas" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: points and lines are dropped with a warning" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: missing normals give flat normals and ignore TANGENT" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: sparse and quantized attributes unpack" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: sparse indices are an error" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE(
			"GltfImporter: Scale is baked into positions, translations, ranges and clips" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: unlit and emissive strength map to ShadingModel and EmissiveStrength"
			* OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: a primitive without a material gets the default material at DefaultMaterialIndex"
			* OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: a slot's texCoord, the transform's texCoord override and texCoord 2 map as section 3.2"
			* OX_TEST_PENDING("3.2"))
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

		TEST_CASE("GltfImporter: a skinned mesh imports in bind pose with a warning" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE(
			"GltfImporter: node names that fail ValidateEntityName fall back with a warning" * OX_TEST_PENDING("3.2"))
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
				  "warnings"
			* OX_TEST_PENDING("3.2"))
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
			// A znear beyond 1e30 m without zfar, a zfar below znear, and an orthographic zfar equal to znear
			const JSON distant = { { "yfov", 0.8 }, { "znear", 1.0e35 } };
			const JSON inverted = { { "yfov", 0.8 }, { "zfar", 5.0 }, { "znear", 10.0 } };
			const JSON flat = { { "xmag", 1.0 }, { "ymag", 1.0 }, { "zfar", 2.0 }, { "znear", 2.0 } };
			document.GetJSON()["cameras"] = JSON::array({ JSON{ { "perspective", distant }, { "type", "perspective" } },
				JSON{ { "perspective", inverted }, { "type", "perspective" } },
				JSON{ { "orthographic", flat }, { "type", "orthographic" } } });
			constexpr uint32_t CameraCount = 3;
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
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
		}
	}

}
