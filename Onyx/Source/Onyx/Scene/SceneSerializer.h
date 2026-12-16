#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The canonical writer and strict reader of Scene and Prefab documents (Design/Scene.md §6, Arch §8.2, §10.2). File
// I/O belongs to the callers (Platform's VFS and atomic writes).
namespace Onyx {

	class AssetRegistry;
	struct DocumentMigrations;

	constexpr uint32_t SceneFormatVersion = 1; // Scene and Prefab share the entity schema and bump together

	// Diagnostics of one strict read in document order: errors (at most MaxErrors) fail it; warnings are returned.
	// Each Error has a Message prefixed with the source name, an RFC 6901 Pointer and, where one helps, a Hint.
	struct ReadDiagnostics
	{
		static constexpr size_t MaxErrors = 50;

		std::vector<Error> Errors = {};
		std::vector<Error> Warnings = {};
	};

	// Inputs and diagnostics of one strict read (document, component or patch). Main thread.
	struct SceneReadContext
	{
		const AssetRegistry* Assets = nullptr;                  // Paths → handles and type checks; null = handles only
		std::vector<std::string> PhysicsLayers = { "Default" }; // From ProjectSettings (§9)
		ScriptFieldTypeResolver ResolveScriptFieldType = {};    // Empty until Phase 9 (§7)
		const DocumentMigrations* Migrations = nullptr;         // Null = the production table (§6.4); tests inject one
		std::string SourceName = {};                            // "Assets/Scenes/Main.oxscene"
		// The code of every content error that a read with this context reports (Arch D33; Scene.md §4). ParseError for
		// documents, PrefabLibrary and undo and redo restores: a well-formed handle that names no registered asset is
		// kept with a warning. InvalidArgument for command and Lua input: such a handle is NotFound only where the
		// caller's input supplies it, that is every reference of a FromJSON payload and, for ApplyMergePatch and
		// ApplyComponentsPatch, only the values that the patch sets, so a handle that a component already held keeps
		// its warning. A path that names no registered asset is NotFound under either code. A RigidBody.Layer that
		// names no layer of PhysicsLayers is an error under ParseError; under InvalidArgument it is an error in every
		// FromJSON payload and in a patch that sets Layer, while a layer that a component already held is kept with a
		// NotFound warning.
		ErrorCode Code = ErrorCode::ParseError;
		ReadDiagnostics Diagnostics = {}; // Appended to by every read that uses the context
	};

	// Canonical writer and strict reader of the entity schema. Pure: no file I/O. Main thread.
	class SceneSerializer
	{
	public:
		// The canonical Scene document {Entities[], FormatVersion, Name, Type}: entities in scene order, every field,
		// components keyed by descriptor name; derived data and queued requests are not written. Never fails.
		static JSON Serialize(const Scene& scene);
		// One Entities[] object {Active, Components, ID, Name, Parent} (scene.query, undo snapshots)
		static JSON SerializeEntity(Entity entity);
		// The Prefab document of root's subtree in scene order, named after root; the root's Parent is written as null
		static JSON SerializeSubtree(Entity root);
		// A new scene from a parsed Scene or Prefab document (§6.1; the caller parses the text with ParseJSON, whose
		// MaxDepth pre-scan is pass 1's depth pre-scan): migrated by Type (context.Migrations, else the production
		// table of §6.4), then read strictly in passes, collecting at most ReadDiagnostics::MaxErrors errors in
		// context.Diagnostics. On any error no scene exists and the result is the first error with "(and N more)"
		// appended: ParseError, NotFound for an asset path that names no registered asset (at its pointer, the
		// document rule of Onyx/Asset/AssetReference.h), or VersionTooNew for a newer FormatVersion. Warnings
		// (uniqueness, undeclared script fields, well-formed asset handles that name no registered asset, which are
		// kept) go to context.Diagnostics.Warnings. The scene has no observer, defers nothing and has current world
		// transforms. Logs nothing apart from MigrateDocument's Info lines; the caller reports a returned error in one
		// log line.
		static Result<Scope<Scene>> Deserialize(const JSON& document, SceneReadContext& context);
	};

}
