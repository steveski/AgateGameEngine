#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"

#include <unordered_map>

namespace Onyx {

	class TypeInfo;

}

// The remap step of a copy (Design/Scene.md §7): Scene::Instantiate and DuplicateEntity build their copies with the
// references of the originals, then point every reference into the copied subtree at the copy. Module-private
// (Arch D28): Prefab.cpp and its unit tests use it.
namespace Onyx::Utils {

	// The original UUID of each entity of one copied subtree with the UUID of its copy. A reference to an original
	// becomes its copy's UUID; a null reference and one to an entity outside the subtree are kept (Scene.md §7's
	// table). Parent links are the hierarchy's own and asset handles are never touched. Lookups only, never iterated
	// (Arch §14). Main thread, like the scenes whose components it changes.
	class EntityReferenceRemapper
	{
	public:
		// Records copy as the copy of original; asserts that both are non-null and that original is new
		void Add(UUID original, UUID copy);
		// The copy of reference when reference is an original, else reference itself
		UUID Remap(UUID reference) const;

		// Remaps the entity references of instance, an instance of type: every EntityRef field, every element of an
		// EntityRefList field and every Optional EntityRef field that holds a value, also inside Struct and StructList
		// fields at any depth (iterative, so nesting costs no stack). Every other field is kept.
		void RemapFields(const TypeInfo& type, void* instance) const;
		// RemapFields over every component of entity whose type has entity references (HasEntityReferences; none of the
		// v1 components has one, but the walk is generic), then over the Script.Fields entries that resolveFieldType
		// types as Entity, each an entity UUID string or null; without a resolver those entries are kept verbatim
		void RemapComponents(Entity entity, const ScriptFieldTypeResolver& resolveFieldType) const;

		// Whether type has an EntityRef, EntityRefList or Optional EntityRef field, itself or in a type that it nests
		static bool HasEntityReferences(const TypeInfo& type);
	private:
		std::unordered_map<UUID, UUID> m_Copies;
	};

}
