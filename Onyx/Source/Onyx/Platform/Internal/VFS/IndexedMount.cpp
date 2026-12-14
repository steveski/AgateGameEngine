#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/IndexedMount.h"

#include "Onyx/Core/Assert.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	IndexedMount::IndexedMount(std::string_view kindName)
		: m_KindName(kindName)
	{}

	void IndexedMount::SetFiles(std::vector<IndexedFile> files)
	{
		// The directories are implied by the files' paths
		std::set<std::string, std::less<>> directories;
		for (const IndexedFile& file : files)
		{
			for (size_t separator = file.Path.find('/'); separator != std::string::npos;
				separator = file.Path.find('/', separator + 1))
			{
				directories.emplace(file.Path.substr(0, separator));
			}
		}

		m_Nodes.clear();
		m_Nodes.reserve(files.size() + directories.size());
		for (IndexedFile& file : files)
		{
			m_Nodes.push_back(Node{
				.Path = std::move(file.Path), .IsDirectory = false, .Size = file.Size, .DataIndex = file.DataIndex });
		}
		for (const std::string& directory : directories)
			m_Nodes.push_back(Node{ .Path = directory, .IsDirectory = true });
		std::sort(m_Nodes.begin(), m_Nodes.end(),
			[](const Node& first, const Node& second) { return first.Path < second.Path; });

		// ValidateFileTree refused every path that, or whose directory, folds equal to another spelling, so every file
		// and directory enters the hint index
		for (const Node& node : m_Nodes)
		{
			const Result<void> inserted = m_FoldedPaths.Insert(node.Path);
			OX_CORE_ASSERT(inserted.IsOk(), "The {} mount indexes paths that ValidateFileTree refuses: {}", m_KindName,
				inserted.GetError().Message);
		}
	}

	bool IndexedMount::Exists(const VirtualPath& path) const
	{
		return path.Relative.empty() || FindNode(path.Relative) != nullptr;
	}

	Result<Buffer> IndexedMount::ReadFile(const VirtualPath& path, uint64_t maxSize) const
	{
		if (path.Relative.empty())
			return MakeDirectoryReadError(path);
		const Node* node = FindNode(path.Relative);
		if (node == nullptr)
			return MakeMissingPathError(path, FindEquivalent(path.Relative));
		if (node->IsDirectory)
			return MakeDirectoryReadError(path);
		if (node->Size > maxSize)
			return MakeFileTooLargeError(path, node->Size, maxSize);
		return ReadData(node->DataIndex);
	}

	Result<Scope<VFSFile>> IndexedMount::OpenFile(const VirtualPath& path) const
	{
		if (path.Relative.empty())
			return MakeDirectoryReadError(path);
		const Node* node = FindNode(path.Relative);
		if (node == nullptr)
			return MakeMissingPathError(path, FindEquivalent(path.Relative));
		if (node->IsDirectory)
			return MakeDirectoryReadError(path);
		return OpenData(node->DataIndex);
	}

	Result<std::vector<VFSEntry>> IndexedMount::List(const VirtualPath& path, bool recursive) const
	{
		if (!path.Relative.empty())
		{
			const Node* node = FindNode(path.Relative);
			if (node == nullptr)
				return MakeMissingPathError(path, FindEquivalent(path.Relative));
			if (!node->IsDirectory)
				return MakeFileListError(path);
		}

		// Everything below a directory is one range of the index: the paths that start with "<directory>/"
		const std::string prefix = path.Relative.empty() ? std::string() : fmt::format("{}/", path.Relative);
		auto node = std::lower_bound(m_Nodes.begin(), m_Nodes.end(), std::string_view(prefix),
			[](const Node& candidate, std::string_view value) { return std::string_view(candidate.Path) < value; });
		std::vector<VFSEntry> entries;
		for (; node != m_Nodes.end() && std::string_view(node->Path).starts_with(prefix); ++node)
		{
			const std::string_view relativePath = std::string_view(node->Path).substr(prefix.size());
			if (!recursive && relativePath.find('/') != std::string_view::npos)
				continue;
			entries.push_back(VFSEntry{ .Path = std::string(relativePath),
				.IsDirectory = node->IsDirectory,
				.Size = node->IsDirectory ? 0 : node->Size });
		}
		return entries;
	}

	Result<int64_t> IndexedMount::GetModificationTime(const VirtualPath& path) const
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = fmt::format(
				"The virtual path {} lies in a {} mount, which has no modification times", path.Full, m_KindName),
			.Hint = "Only directory mounts report modification times (hot reload polls loose project files)" };
	}

	const IndexedMount::Node* IndexedMount::FindNode(std::string_view relativePath) const
	{
		const auto node = std::lower_bound(m_Nodes.begin(), m_Nodes.end(), relativePath,
			[](const Node& candidate, std::string_view value) { return std::string_view(candidate.Path) < value; });
		if (node == m_Nodes.end() || node->Path != relativePath)
			return nullptr;
		return &*node;
	}

	std::optional<std::string_view> IndexedMount::FindEquivalent(std::string_view relativePath) const
	{
		// Only a node that relativePath folds equal to as a whole is a hint, as in a directory mount: the directory of
		// relativePath that ProjectPathSet reports when nothing below it folds equal names no file. Folding keeps
		// every '/'.
		const std::optional<std::string_view> equivalent = m_FoldedPaths.FindEquivalent(relativePath);
		if (!equivalent.has_value()
			|| std::count(equivalent->begin(), equivalent->end(), '/')
				!= std::count(relativePath.begin(), relativePath.end(), '/'))
			return std::nullopt;
		return equivalent;
	}

}
