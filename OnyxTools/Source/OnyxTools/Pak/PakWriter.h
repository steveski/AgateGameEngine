#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace Onyx {

	// Builds a pak (format v1, Core.md §3.2, C14; the layout is in Onyx/Platform/PakFile.h) from project paths and
	// their bytes, and writes it deterministically: the table of contents and the data follow the path byte order
	// whatever the order of the AddFile calls, the first entry's data starts at byte 64 and every later entry's (and
	// the table of contents) at the next multiple of 16 after the previous end, gaps are zero, and no timestamp, host
	// value or output path enters the bytes, so the same files always give the same pak (Export.md §4, §11). It holds
	// every byte until Write (v1 games are small, Export.md §16). One owning thread.
	class PakWriter
	{
	public:
		// Adds data under path. path must pass ValidateProjectPath (its error is returned). Conflict, naming both
		// paths, when path was added before, when it or one of its directories folds equal to another spelling of an
		// added path or of one of its directories (as ProjectPathSet, Core.md C11: "textures/B.oxtex" beside
		// "Textures/A.oxtex"), when it is the directory of an added path or when it lies below an added file
		// ("Textures" and "Textures/Wall.oxtex" cannot both be files). InvalidArgument when the pak would exceed the
		// format's limits (2^32 - 1 entries, 4 GiB of path bytes). A failed call adds nothing.
		Result<void> AddFile(std::string_view path, Buffer data);

		// Writes the pak to outputPath atomically, as AtomicFileWriter does: the old file at outputPath stays untouched
		// unless the whole pak was written. The parent directory must exist. Errors are AtomicFileWriter's (IOError
		// with the OS message). A writer without files writes a valid empty pak; writing again gives the same bytes.
		Result<void> Write(std::string_view outputPath) const;

		// The number of files added
		size_t GetFileCount() const { return m_Files.size(); }
	private:
		std::map<std::string, Buffer, std::less<>> m_Files; // Path → bytes, in path byte order
		ProjectPathSet m_Paths;                             // Every added path, for the collision check
		uint64_t m_PathBytes = 0;                           // The size of the path table
	};

}
