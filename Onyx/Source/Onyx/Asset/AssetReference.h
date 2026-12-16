#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <string_view>

namespace Onyx {

	class AssetRegistry;

	// The reference rule (Design/Assets.md §2.4, Arch §9.1), used by every JSON reader, command and Lua binding: text
	// matching "^[0-9a-f]{16}$" is a handle, which must be registered; anything else must be an exact registered path:
	// Assets/<file>, a §2.3 sub-asset path with a singular kind folder ("Assets/Models/Ship.glb/Mesh/Hull",
	// ".../Mesh/#1"), or Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name> (plural folders). expected =
	// None accepts any type. Every error carries pointer (the caller's JSON Pointer) and a Hint:
	// - code (the caller's, Arch D33: InvalidArgument for params and Lua, ParseError for documents) for malformed text
	//   (empty, "..", "\", empty segments, uppercase hex, an Engine/ or absolute path, a path outside Assets/ and
	//   Builtin/), for a sub-asset name that several entries of its kind share (hint: their "#<Index>" paths) and for
	//   a wrong type ("Assets/Ship.glb is a Model; Mesh expected", hint: its Mesh sub-asset paths);
	// - NotFound for an unknown handle or path (hint: the registered path that differs only in case, or the other kind
	//   folder form, Mesh ↔ Meshes).
	// Documents and commands (Arch D33): command params and Lua arguments pass InvalidArgument, so an unknown handle or
	// path is NotFound and malformed text or another type is InvalidArgument. Document readers (scenes, prefabs,
	// project settings, materials) pass ParseError and test the handle form themselves: a well-formed handle that
	// names no registered asset is kept with a warning, renders its fallback and fails only project.validate (Export
	// V5), so a deleted file never makes a document unreadable; they call this function for path text and registered
	// handles, so an unknown path is NotFound at its JSON Pointer, and malformed text or another type is ParseError.
	// Writers store the returned handle, never the path. Main thread (the registry's rule).
	Result<AssetHandle> ResolveAssetReference(const AssetRegistry& registry, std::string_view reference,
		AssetType expected = AssetType::None, std::string_view pointer = {},
		ErrorCode code = ErrorCode::InvalidArgument);

}
