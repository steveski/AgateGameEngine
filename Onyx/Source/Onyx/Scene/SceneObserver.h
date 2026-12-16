#pragma once

#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Entity.h"

#include <span>

namespace Onyx {

	// Keeps runtime side tables (bodies, script instances, voices) in step with structural changes. Implemented by
	// SceneRuntime; edit scenes have none. Called on the main thread inside the Scene call that caused the change.
	// Creation callbacks may arrive while a runtime step iterates, so they only record work for the owning step.
	// Spans and entities are valid for the duration of the call only. Entities that Instantiate, DuplicateEntity or
	// InstantiateModel create are announced once, complete, by OnEntitiesCreated: no other callback names them before
	// it (Design/Scene.md §5.3, §7). While ComponentRegistry::ApplyComponentsPatch notifies, an observer must not add
	// or remove components of the entity being patched: the patch was validated without them, so doing so is a
	// programmer error (AddComponent's one-collider rule asserts).
	class SceneObserver
	{
	public:
		virtual ~SceneObserver() = default;

		// One creating call's new entities, complete (hierarchy, active state, world transforms), in scene order
		virtual void OnEntitiesCreated(std::span<const Entity> entities) = 0;
		// A component added to an existing entity (AddComponent, a descriptor, a tag's TagComponent), or the second
		// half of a ReplaceComponent
		virtual void OnComponentAdded(Entity entity, const ComponentDescriptor& component) = 0;
		// One subtree about to be destroyed, children first, all still valid
		virtual void OnEntitiesDestroying(std::span<const Entity> entities) = 0;
		// A component about to be removed, still readable; also the first half of a ReplaceComponent
		virtual void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) = 0;
		// entity has a new parent or sibling index (SetParent)
		virtual void OnParentChanged(Entity entity) = 0;
		// The entities whose active-in-hierarchy state flipped in one change, in scene order
		virtual void OnActiveInHierarchyChanged(std::span<const Entity> entities) = 0;
	};

}
