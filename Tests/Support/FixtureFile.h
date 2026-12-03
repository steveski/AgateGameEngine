#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>

namespace Onyx::Testing {

	// Reads the committed fixture repositoryPath (relative to the repository root, '/'-separated, without "." or ".."
	// segments; asserted) whole and in binary mode, with the standard library only, so Core's tests (WP 2.2) run before
	// Platform's FileSystem exists; every later test reads fixtures through Platform (Design/Testing.md §3). NotFound
	// when the file does not exist and IOError for any other failure, both naming the path. Thread-safe.
	Result<std::string> ReadFixtureFile(std::string_view repositoryPath);

}
