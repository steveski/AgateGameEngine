#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace Onyx {

	struct SceneReadContext;

}

// The strict reader behind SceneSerializer::Deserialize and Prefab::Load (Design/Scene.md §6.1, §7). Module-private
// (Arch D28): Scene's serializer, Prefab and their unit tests reach it through SceneSerializer and Prefab.
namespace Onyx::Utils {

	// One strict read of a Scene or Prefab document in the passes of Design/Scene.md §6.1: (1) MigrateDocument with
	// context.Migrations, else the production table of the document's Type; (2) the root's and each entity's keys and
	// JSON types, entity names and IDs; (3) unique IDs; (4) parents that name an ID of the document and form no cycle,
	// and for a prefab read, when the read has no error so far, the one root that names the prefab; (5) the entities
	// created in file order (deterministic EnTT ids) and, when the read has no error so far, linked in file order and
	// given their Active flags; (6) the components through their descriptors; (7) when nothing failed, the world
	// transforms and the uniqueness warnings; (8) the result. The read runs on a copy of the context whose diagnostics
	// start empty, so at most ReadDiagnostics::MaxErrors errors belong to it whatever the caller's diagnostics held;
	// its errors (up to the cap) and warnings are then appended to the caller's. Messages are prefixed with the source
	// name (MigrateDocument's name it already). Linking moves each entity while it is the first of the roots, so a
	// document in scene order costs O(1) per link (Scene::SetParent's costs), and the whole read is linear in the
	// document's size. Never logs, apart from MigrateDocument's Info lines, and never asserts on data. Main thread.
	class SceneDocumentReader
	{
	public:
		// The documents that a read accepts
		enum class DocumentKind : uint8_t
		{
			// SceneSerializer::Deserialize: a Scene or a Prefab document, whose Type picks the production table
			SceneOrPrefab = 0,
			// Prefab::Load: a Prefab document alone (an injected context.Migrations must be a Prefab table; asserted),
			// which must hold exactly one root, else an error at /Entities, and whose Name, when present, must equal
			// the root's name, else an error at /Name whose hint names the root's name; an absent Name is the root's
			Prefab
		};

		// The scene of document, or the first error with "(and N more)" appended
		static Result<Scope<Scene>> Read(
			const JSON& document, SceneReadContext& context, DocumentKind kind = DocumentKind::SceneOrPrefab);
	private:
		static constexpr size_t NoIndex = std::numeric_limits<size_t>::max();

		// What passes 2 to 5 learned about one element of Entities
		struct EntityRecord
		{
			const JSON* Components = nullptr; // The Components object, when present and an object
			std::string Name = {};            // A valid entity name: the document's, else the default
			UUID ID = {};                     // Null when missing, invalid or repeated: such an element is not created
			UUID Parent = {};                 // Null for a root and when Parent is invalid
			size_t ParentIndex = NoIndex;     // The parent's index in Entities, once pass 4 found it
			bool Active = true;
			Entity Created = {};
		};

		SceneDocumentReader(SceneReadContext& context, DocumentKind kind);

		// The passes on the read's own context; null when the read failed
		Scope<Scene> ReadDocument(const JSON& document);
		// Pass 1: the document to read (document itself when it is current, else the migrated copy), or nullptr after
		// adding MigrateDocument's error
		const JSON* Migrate(const JSON& document);
		// Pass 2 for the root: its keys, Name and the type of Entities; the Entities array, or nullptr when it is
		// absent or unusable
		const JSON* ReadRoot(const JSON& root);
		// Pass 2 for the element at index of Entities
		void ReadEntity(const JSON& value, size_t index);
		// Pass 3
		void CheckUniqueIDs();
		// Pass 4
		void ResolveParents();
		void CheckParentCycles();
		// Pass 4 of a prefab read without an error so far: exactly one root, whose name the document's Name equals
		void CheckPrefabRoot();
		// Pass 5
		Scope<Scene> CreateScene();
		// Pass 6
		void ReadComponents();
		// Pass 7
		void AddUniquenessWarnings(Scene& scene);

		// Adds error to the read's diagnostics, its message prefixed with the source name; dropped at MaxErrors
		void AddError(Error error);
		void AddWarning(Error warning);
		bool HasErrors() const;
		bool IsFull() const;
	private:
		SceneReadContext& m_Context;
		DocumentKind m_Kind = DocumentKind::SceneOrPrefab;
		JSON m_MigratedDocument;             // The migrated copy of a document below the current version
		std::string m_TypeName;              // The document's Type, which messages name its root by
		std::string m_SceneName;             // A valid scene name: the document's, else the default
		bool m_HasName = false;              // Whether the document's root has a Name key
		std::vector<EntityRecord> m_Records; // One per element of Entities, in file order
		// The index of each valid ID's first element; lookups only, never iterated (Arch §14)
		std::unordered_map<UUID, size_t> m_IndexByID;
	};

}
