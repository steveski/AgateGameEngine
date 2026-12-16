#include "oxpch.h"

#include "Onyx/Asset/ScriptAsset.h"

#include "Onyx/Core/Log.h"

#include <string_view>

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every script fails with Unsupported.
namespace Onyx {

	Result<ScriptAsset> ReadScriptAsset(const Buffer&, std::string_view path)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = fmt::format("ReadScriptAsset(\"{}\") is unsupported: the Asset module is a stub", path),
			.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
	}

}
