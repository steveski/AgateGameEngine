#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/VFS/Mount.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	// A mount whose tree is fixed when it is mounted, the base of pak and memory mounts: every file and every directory
	// that holds one sit in one index sorted by path bytes, so a lookup is a binary search and a listing a range. A
	// subclass supplies the files' bytes. Immutable after SetFiles, so every member is thread-safe.
	class IndexedMount : public Mount
	{
	public:
		bool Exists(const VirtualPath& path) const final;
		Result<Buffer> ReadFile(const VirtualPath& path, uint64_t maxSize) const final;
		Result<Scope<VFSFile>> OpenFile(const VirtualPath& path) const final;
		Result<std::vector<VFSEntry>> List(const VirtualPath& path, bool recursive) const final;
		// Unsupported: only directory mounts have modification times
		Result<int64_t> GetModificationTime(const VirtualPath& path) const final;
	protected:
		// One file: its path below the root, its size in bytes and the subclass's index of its data
		struct IndexedFile
		{
			std::string Path = {};
			uint64_t Size = 0;
			size_t DataIndex = 0;
		};

		// kindName names the mount kind in messages ("pak", "memory")
		explicit IndexedMount(std::string_view kindName);

		// Builds the index once, from files whose paths passed ValidateFileTree
		void SetFiles(std::vector<IndexedFile> files);

		// The bytes of the file with dataIndex; a pak checks their CRC-32
		virtual Result<Buffer> ReadData(size_t dataIndex) const = 0;
		// The file with dataIndex for random access
		virtual Result<Scope<VFSFile>> OpenData(size_t dataIndex) const = 0;
	private:
		struct Node
		{
			std::string Path = {}; // Below the root
			bool IsDirectory = false;
			uint64_t Size = 0;    // Of a file
			size_t DataIndex = 0; // Of a file
		};

		const Node* FindNode(std::string_view relativePath) const;
		// The indexed path that relativePath folds equal to, for a hint
		std::optional<std::string_view> FindEquivalent(std::string_view relativePath) const;
	private:
		std::string_view m_KindName;
		std::vector<Node> m_Nodes;    // Files and directories, sorted by Path bytes
		ProjectPathSet m_FoldedPaths; // Every node's path, for case hints
	};

}
