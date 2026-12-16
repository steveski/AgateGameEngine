#pragma once

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Unit/Tools/Import/GltfDocument.h"

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// The ship of the cooker tests (Design/Assets.md §13): Ship.gltf with its external buffer Ship.bin, so every cook
// reads a dependency too. It holds the material Paint (Material 0) and two one-triangle meshes that use it, the hull
// (Mesh 0) and Mast (Mesh 1), each under a root node of its own: four products, one .oxmodel, two .oxmesh and one
// .oxmat. Cases rename the hull or break the mast. Main thread.
namespace Onyx::Testing {

	// The ship's project paths, the folder layout that the files keep wherever they are written
	inline constexpr std::string_view ShipGltfPath = "Assets/Models/Ship.gltf";
	inline constexpr std::string_view ShipBinPath = "Assets/Models/Ship.bin";
	inline constexpr std::string_view ShipMetaPath = "Assets/Models/Ship.gltf.meta";

	// The two files of one ship
	struct ShipFiles
	{
		Buffer Gltf = {}; // Ship.gltf, which names Ship.bin as buffer 0
		Buffer Bin = {};  // Ship.bin
	};

	// The ship whose Mesh 0 and its node are named hullName; breakMast puts a NaN into the mast's first position,
	// which the importer refuses
	inline ShipFiles MakeShipFiles(std::string_view hullName = "Hull", bool breakMast = false)
	{
		GltfDocument document;
		document.Add("materials",
			JSON{ { "name", "Paint" },
				{ "pbrMetallicRoughness",
					{ { "baseColorFactor", { 0.8, 0.2, 0.1, 1.0 } }, { "metallicFactor", 0.0 },
						{ "roughnessFactor", 0.25 } } } });

		// One triangle of positions, drawn with material 0, as the mesh name under a root node of that name
		const auto addMesh = [&document](std::string_view name, std::span<const float> positions,
								 const std::array<float, 3>& translation) {
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			const uint32_t positionAccessor = document.AddFloatAccessor(positions, "VEC3");
			const uint32_t indexAccessor = document.AddIndexAccessor(Indices);
			JSON primitive = GltfDocument::MakePrimitive(JSON{ { "POSITION", positionAccessor } }, indexAccessor);
			primitive["material"] = 0;
			const uint32_t mesh = document.AddMesh(std::move(primitive), name);
			document.AddNode(JSON{ { "mesh", mesh }, { "name", std::string(name) }, { "translation", translation } });
		};

		constexpr std::array<float, 9> HullPositions = { 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };
		std::array<float, 9> mastPositions = { 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 3.0f, 0.0f };
		if (breakMast)
			mastPositions[0] = std::numeric_limits<float>::quiet_NaN();
		addMesh(hullName, HullPositions, { 0.0f, 0.0f, 0.0f });
		addMesh("Mast", mastPositions, { 1.0f, 0.5f, -0.5f });
		return ShipFiles{ .Gltf = document.ToGltf("Ship.bin"), .Bin = Buffer::Copy(document.GetBinary()) };
	}

}
