#pragma once

#include "OnyxCooker/CookerArguments.h"
#include "OnyxCooker/CookerExit.h"

// The cook form of OnyxCooker (Design/Assets.md §8)
namespace Onyx::Cooker {

	// Cooks every product of the source arguments.Input into the directory arguments.Output and reports the cook. Paths
	// are made absolute (FileSystem::MakeAbsolute), each on its own: one that cannot be (the working directory cannot
	// be read) is an Error diagnostic that names its flag and ends the cook, while a --report file that resolves still
	// receives the report. The source's project path is "Assets/<file name>": its type comes from GetAssetTypeForPath,
	// and its glTF dependencies are read beside it (ReadImportSource). Without --meta the source has its type's default
	// settings, no recorded sub-asset table and the parent handle made of its SHA-256 digest: the first 8 bytes read
	// big-endian, with bit 63 set. With --meta the .meta's Handle, Importer and SubAssets apply; it is read strictly
	// (DeserializeAssetMeta), its AssetType must be the source's, and its handles must be neither null nor reserved,
	// since OnyxCooker cannot re-key (§2.2), with each sub-asset's handle differing from the source's. The output
	// directory is created with its missing parents, then CookSource runs, with the source's handle as the only one
	// taken. A type without an importer, an unusable .meta (Path "Assets/<file name>.meta", with the JSON Pointer of
	// the offending field), a failed read and a failed directory creation are Error diagnostics that end the cook
	// before anything is written, and so is std::bad_alloc. Never writes a .meta.
	// The report (CookReport.h) lists CookSource's Products, SubAssets and Diagnostics (no products and the recorded
	// table when the cook stopped earlier). Its canonical text is written to arguments.Report atomically, when given
	// (the file's directory must exist), then printed on stdout. Every diagnostic is also logged on stderr at its
	// severity (CookerOutput.h). Success when no diagnostic is an Error and both writes succeeded; else Failure, after
	// an Error log line for each failed write (the products that the cook published stay). Main thread.
	CookerExit RunSourceCook(const CookerArguments& arguments);

}
