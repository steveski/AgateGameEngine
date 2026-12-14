#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <span>
#include <string_view>

// The rule that makes a set of file paths a tree the VFS can mount (Core.md §3.2, C11), shared by the pak reader and
// memory mounts. Module-private (Arch D28).
namespace Onyx::Utils {

	// Checks paths, sorted by bytes and without duplicates (asserted), in order: each passes ValidateProjectPath (its
	// error is returned), neither it nor one of its directories folds equal to another spelling of an earlier path or
	// of one of its directories (Conflict naming both, as ProjectPathSet: "Textures/A.png" and "textures/B.png"), and
	// none is also the directory of a later one (Conflict: "Textures" and "Textures/Wall.png" cannot both be files).
	// The first problem is returned. Thread-safe.
	Result<void> ValidateFileTree(std::span<const std::string_view> paths);

}
