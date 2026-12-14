#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/PakMount.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	PakMount::PakMount()
		: IndexedMount("pak")
	{}

	Result<Scope<PakMount>> PakMount::Create(std::string_view root, Ref<const PakFile> pak, std::string_view prefix)
	{
		Scope<PakMount> mount(new PakMount());
		std::vector<IndexedFile> files;
		// The pak's paths passed ValidateFileTree when it was opened, and so do their parts below a common prefix
		const std::string directoryPrefix = prefix.empty() ? std::string() : fmt::format("{}/", prefix);
		for (const PakEntry& entry : pak->GetEntries())
		{
			const std::string_view entryPath = entry.Path;
			if (!entryPath.starts_with(directoryPrefix))
				continue;
			const std::string_view path = entryPath.substr(directoryPrefix.size());
			if (const Result<void> valid = ValidateProjectPath(JoinPath(root, path)); !valid.IsOk())
			{
				Error error = valid.GetError();
				error.Message = fmt::format("Cannot mount the pak {} at {}: {}",
					NativeFileSystem::QuotePath(pak->GetPath()), NativeFileSystem::QuotePath(root), error.Message);
				return error;
			}
			files.push_back(
				IndexedFile{ .Path = std::string(path), .Size = entry.Size, .DataIndex = mount->m_Entries.size() });
			mount->m_Entries.push_back(&entry);
		}
		mount->m_Pak = std::move(pak);
		mount->SetFiles(std::move(files));
		return mount;
	}

	Result<Buffer> PakMount::ReadData(size_t dataIndex) const
	{
		return m_Pak->Read(*m_Entries[dataIndex]);
	}

	Result<Scope<VFSFile>> PakMount::OpenData(size_t dataIndex) const
	{
		return m_Pak->OpenStream(*m_Entries[dataIndex]);
	}

}
