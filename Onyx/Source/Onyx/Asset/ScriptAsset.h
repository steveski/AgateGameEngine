#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>

// A Lua script asset (Design/Assets.md §3.3, §7; Arch §11.1). Scripts load only through AssetManager::Get<ScriptAsset>
// (A17), so hot reload, remembered failures and directory/pak parity have one source. Plain values; thread-compatible.
namespace Onyx {

	// A script's source text (AssetManager::Get<ScriptAsset>)
	struct ScriptAsset
	{
		static constexpr AssetType StaticType = AssetType::Script;

		std::string Source = {};    // UTF-8 text without a byte order mark
		std::string ChunkName = {}; // "@" + the project path ("@Assets/Scripts/Player.lua"): Lua's chunk name
	};

	// The script stored at path from the file's bytes, the one rule of the importer and the loader (§3.3): at most
	// MaxScriptFileSize bytes of well-formed UTF-8 text, a leading UTF-8 byte order mark removed; a binary chunk (first
	// byte 0x1B after the mark) is refused. ParseError naming path and the rule. Pure; any thread.
	Result<ScriptAsset> ReadScriptAsset(const Buffer& bytes, std::string_view path);

}
