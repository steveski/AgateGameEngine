#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	class PakFile;

}

// The registry of an exported game: the pak's AssetRegistry.json (Design/Assets.md §9, Export.md §4), every packed
// asset and sub-asset with the pak path of its runtime bytes. Module-private (Arch D28); immutable after Read.
namespace Onyx::Utils {

	class PakRegistry
	{
	public:
		// The pak path of the document
		static constexpr std::string_view DocumentPath = "AssetRegistry.json";

		// Reads the document of pak strictly (DeserializeAssetRegistryDocument): ParseError with its JSON Pointer for
		// a missing, oversized (above the 64 MiB JSON limit) or malformed document, VersionTooNew for a newer
		// FormatVersion, ParseError at "/Assets/<i>/Data" for an entry whose Data the pak lacks, and the pak's errors
		// (a failed CRC-32 is ParseError). Messages name the pak.
		static Result<PakRegistry> Read(const PakFile& pak);

		// Registers every entry, the files before the sub-assets that name them: Changes holds one Added per
		// registered entry, sorted by path then handle, and Diagnostics an Error for each entry that registry refuses
		// (a handle or path that another record holds). Main thread (the registry's rule).
		AssetRefreshReport Register(AssetRegistry& registry) const;
		// The pak path of the runtime bytes of handle; nullptr when no entry has handle
		const std::string* FindData(AssetHandle handle) const;
	private:
		std::vector<AssetRegistryEntry> m_Entries;
		std::map<AssetHandle, size_t> m_Indices; // Handle → index into m_Entries
	};

}
