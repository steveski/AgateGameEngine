#pragma once

#include "OnyxCooker/CookerArguments.h"
#include "OnyxCooker/CookerExit.h"

// The engine-environment form of OnyxCooker (Design/Assets.md §8), which cmake/OnyxResources.cmake runs at build time
namespace Onyx::Cooker {

	// Cooks the Radiance HDR file arguments.Input into the engine environment arguments.Output: reads the file
	// (ReadImportSource, at most MaxSourceFileSize bytes, project path "Assets/<file name>"), imports it with
	// EnvironmentImporter and writes its one product, the cooked environment, to the output atomically; the output's
	// directory must exist (OnyxResources creates it). Paths are made absolute (FileSystem::MakeAbsolute). Each
	// diagnostic is logged on stderr at its severity, naming the input file; stdout stays empty. Failure, writing
	// nothing, after an Error diagnostic, a failed read or write (logged) or std::bad_alloc; else Success. Main thread.
	CookerExit RunEnvironmentCook(const CookerArguments& arguments);

}
