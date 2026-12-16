#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Scene.h"

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// Prefabs, duplication and undo restore (Design/Scene.md §7, Arch §10.5). There is no live link: an instance is a
// plain copy of the template.
namespace Onyx {

	struct SceneReadContext;

	// How Scene::Instantiate, DuplicateEntity and InstantiateModel create their entities. Exactly one UUID source:
	// Generator, or PreserveUUIDs (Instantiate only). Scene's draws skip UUIDs in use (§7): a drawn UUID that is in use
	// in the scene, equals RootID or was drawn earlier in the same call (every UUID is drawn before any entity exists)
	// is drawn again, so no collision reaches CreateEntity's assert and a given scene and generator state still give
	// one result. Plain value.
	struct InstantiateOptions
	{
		UUIDGenerator* Generator = nullptr; // Fresh UUIDs in template scene order; required unless PreserveUUIDs
		bool PreserveUUIDs = false;         // Undo restore: template UUIDs kept (asserted unused), nothing remapped
		// Non-null: the new root's UUID (asserted unused), so a caller-chosen ID makes the copy reproducible
		// (scene.instantiate {ID}); the generator then draws only the descendants' UUIDs. Must be null with
		// PreserveUUIDs (asserted).
		UUID RootID = {};
		uint32_t SiblingIndex = Scene::AppendSibling; // Index among the parent's children, clamped
		// Overrides of the root's local Translation (m) and Rotation (deg), applied before the observer runs
		std::optional<glm::vec3> Translation = {};
		std::optional<glm::vec3> Rotation = {};
		ScriptFieldTypeResolver ResolveScriptFieldType = {}; // Finds Entity-typed Script.Fields
	};

	// Validated, immutable template: one root subtree in a private Scene. Load once, instantiate many times; Scene is a
	// friend, so Scene::Instantiate reads the template directly. Shared as Ref<const Prefab> (the PrefabLibrary
	// cache) and never changed after construction; instantiation runs on the main thread like every Scene call.
	class Prefab
	{
	public:
		// The constructor's passkey (§7): only Prefab and Scene can make one, so CreateRef<Prefab> works while only
		// Prefab::Load and Scene build prefabs, and no other caller turns an unvalidated scene into a template
		class ConstructionKey
		{
		private:
			ConstructionKey() = default;

			friend class Prefab;
			friend class Scene;
		};

		// Takes over templateScene, which must hold exactly one root and defer nothing (both asserted); its entities
		// must keep the data rules of Design/Scene.md §3.2-§3.3, as every engine-built scene does. The prefab's name
		// is the root's name. Load is the validating path for documents.
		Prefab(ConstructionKey key, Scope<Scene> templateScene);

		// Strict read of a Prefab document: every §6.1 rule plus exactly one root (else an error at /Entities), whose
		// name the document's Name must equal (else a ParseError at /Name whose hint names the root's name). Errors as
		// for SceneSerializer::Deserialize: ParseError, NotFound for an asset path that names no registered asset (at
		// its JSON Pointer) or VersionTooNew, details in context.Diagnostics. Logs nothing apart from
		// MigrateDocument's Info lines; the caller reports a returned error in one log line.
		static Result<Ref<const Prefab>> Load(const JSON& document, SceneReadContext& context);

		// The root's name: the document's Name
		const std::string& GetName() const { return m_Name; }
		// The number of entities that one instantiation creates
		size_t GetEntityCount() const;
	private:
		Scope<Scene> m_Template;
		UUID m_RootID = {};
		std::string m_Name;

		friend class Scene;
	};

}
