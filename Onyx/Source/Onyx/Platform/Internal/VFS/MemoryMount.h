#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Internal/VFS/IndexedMount.h"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	// Files held in memory (Builtin/, tests; Core.md §3.2). Immutable, so every member is thread-safe; the files' bytes
	// live as long as the mount.
	class MemoryMount final : public IndexedMount
	{
	public:
		// Takes files (path below root → bytes). Every path passes ValidateProjectPath (its error is returned), and so
		// does its virtual path "<root>/<path>", which must stay within the 1,024 bytes of a project path; paths that,
		// or whose directories, fold equal to another spelling (as ProjectPathSet), or a file that is also the
		// directory of another, fail with Conflict (ValidateFileTree).
		static Result<Scope<MemoryMount>> Create(std::string_view root, std::map<std::string, Buffer> files);
	private:
		MemoryMount();

		Result<Buffer> ReadData(size_t dataIndex) const override;
		Result<Scope<VFSFile>> OpenData(size_t dataIndex) const override;
	private:
		std::map<std::string, Buffer> m_Files;
		std::vector<const Buffer*> m_Data; // Into m_Files, by data index
	};

}
