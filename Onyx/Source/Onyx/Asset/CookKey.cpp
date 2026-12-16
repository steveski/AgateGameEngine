#include "oxpch.h"

#include "Onyx/Asset/CookKey.h"

#include "Onyx/Core/Log.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The key is all zeros, the inputs are empty and the dependency scan reports Unsupported.
namespace Onyx {

	CookKey ComputeCookKey(const CookKeyInputs&)
	{
		return {};
	}

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of the frozen interface; WP 3.1 keeps the sources
	CookKeyInputs MakeCookKeyInputs(const AssetMeta&, AssetType, uint32_t, std::vector<std::optional<Digest256>>)
	{
		return {};
	}

	Result<std::vector<std::string>> FindGltfDependencies(const Buffer&, std::string_view sourcePath)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message =
				fmt::format("FindGltfDependencies(\"{}\") is unsupported: the Asset module is a stub", sourcePath),
			.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
	}

}
