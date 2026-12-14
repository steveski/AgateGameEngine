#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/FileTree.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <algorithm>
#include <functional>
#include <span>
#include <string_view>

namespace Onyx::Utils {

	Result<void> ValidateFileTree(std::span<const std::string_view> paths)
	{
		OX_CORE_ASSERT(std::adjacent_find(paths.begin(), paths.end(), std::greater_equal<>()) == paths.end(),
			"ValidateFileTree takes paths sorted by bytes without duplicates");

		ProjectPathSet foldedPaths;
		for (const std::string_view path : paths)
		{
			OX_TRY(foldedPaths.Insert(path));
			// No directory that holds path may itself be one of the files
			for (size_t separator = path.find('/'); separator != std::string_view::npos;
				separator = path.find('/', separator + 1))
			{
				const std::string_view directory = path.substr(0, separator);
				if (std::binary_search(paths.begin(), paths.end(), directory))
				{
					return Error{ .Code = ErrorCode::Conflict,
						.Message = fmt::format("{} is a file and also the directory of {}",
							NativeFileSystem::QuotePath(directory), NativeFileSystem::QuotePath(path)) };
				}
			}
		}
		return {};
	}

}
