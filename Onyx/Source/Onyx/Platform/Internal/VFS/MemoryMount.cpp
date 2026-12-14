#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/MemoryMount.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/VFS/FileTree.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// A file of a memory mount for random access: copies from bytes that the mount owns and that outlive it
		class MemoryFile final : public VFSFile
		{
		public:
			explicit MemoryFile(std::span<const std::byte> data)
				: m_Data(data)
			{}

			Result<size_t> ReadAt(uint64_t offset, std::span<std::byte> destination) const override
			{
				if (offset >= m_Data.size())
					return size_t{ 0 };
				const std::span<const std::byte> source = m_Data.subspan(static_cast<size_t>(offset));
				const size_t count = std::min(destination.size(), source.size());
				std::copy_n(source.begin(), count, destination.begin());
				return count;
			}

			uint64_t GetSize() const override { return m_Data.size(); }
		private:
			std::span<const std::byte> m_Data;
		};

	}

	MemoryMount::MemoryMount()
		: IndexedMount("memory")
	{}

	Result<Scope<MemoryMount>> MemoryMount::Create(std::string_view root, std::map<std::string, Buffer> files)
	{
		std::vector<std::string_view> paths;
		paths.reserve(files.size());
		for (const auto& file : files)
			paths.emplace_back(file.first);
		OX_TRY(ValidateFileTree(paths));
		// Every file must be reachable through a virtual path that passes ValidateProjectPath
		for (const std::string_view path : paths)
			OX_TRY(ValidateProjectPath(JoinPath(root, path)));

		Scope<MemoryMount> mount(new MemoryMount());
		mount->m_Files = std::move(files);
		std::vector<IndexedFile> indexedFiles;
		indexedFiles.reserve(mount->m_Files.size());
		for (const auto& [path, data] : mount->m_Files)
		{
			indexedFiles.push_back(
				IndexedFile{ .Path = path, .Size = data.GetSize(), .DataIndex = mount->m_Data.size() });
			mount->m_Data.push_back(&data);
		}
		mount->SetFiles(std::move(indexedFiles));
		return mount;
	}

	Result<Buffer> MemoryMount::ReadData(size_t dataIndex) const
	{
		return Buffer::Copy(m_Data[dataIndex]->GetBytes());
	}

	Result<Scope<VFSFile>> MemoryMount::OpenData(size_t dataIndex) const
	{
		return Scope<VFSFile>(CreateScope<MemoryFile>(m_Data[dataIndex]->GetBytes()));
	}

}
