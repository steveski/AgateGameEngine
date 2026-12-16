#pragma once

#include "Onyx/Core/Buffer.h"
#include "Support/GeneratedFixture.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

// Sets of generated fixtures under Tests/Data (Design/Testing.md §3, "Generated fixtures"), each set checked by one
// generator case of the importer and cook tests. Main thread, inside a running doctest case, as CheckGeneratedFixture
// requires.
namespace Onyx::Testing {

	// One generated fixture: its repository path ("Tests/Data/Gltf/TwoNodes.gltf") and its bytes
	struct GeneratedFile
	{
		std::string Path = {};
		Buffer Bytes = {};
	};

	// CHECKs each of files with CheckGeneratedFixture, which writes the candidate of each missing or different one
	inline void CheckGeneratedFiles(const std::vector<GeneratedFile>& files)
	{
		for (const GeneratedFile& file : files)
		{
			CAPTURE(file.Path);
			CHECK(CheckGeneratedFixture(file.Path, file.Bytes.GetBytes()));
		}
	}

}
