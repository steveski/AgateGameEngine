#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Internal/VFS/IndexedMount.h"
#include "Onyx/Platform/PakFile.h"

#include <cstddef>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	// The entries of a pak below a prefix (Core.md §3.2): entry "<prefix>/<path>" is "<root>/<path>". Reads go to the
	// PakFile, whose positional reads are thread-safe, and check each entry's CRC-32 (ReadFile on every read, OpenFile
	// once). Immutable, so every member is thread-safe; the mount keeps the pak alive.
	class PakMount final : public IndexedMount
	{
	public:
		// Mounts the entries of pak below prefix ("" for every entry). Each virtual path "<root>/<path>" must pass
		// ValidateProjectPath (its error is returned), so every mounted entry can be looked up.
		static Result<Scope<PakMount>> Create(std::string_view root, Ref<const PakFile> pak, std::string_view prefix);
	private:
		PakMount();

		Result<Buffer> ReadData(size_t dataIndex) const override;
		Result<Scope<VFSFile>> OpenData(size_t dataIndex) const override;
	private:
		Ref<const PakFile> m_Pak;
		std::vector<const PakEntry*> m_Entries; // Into m_Pak's entries, by data index
	};

}
