#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Entity.h"

#include <cstddef>
#include <string_view>
#include <vector>

namespace Onyx {

	class Scene;
	struct InstantiateOptions;

}

// What Scene's creating calls share: Instantiate, DuplicateEntity (Prefab.cpp) and InstantiateModel
// (ModelInstantiation.cpp), Design/Scene.md §7 and §8. Module-private (Arch D28). Main thread, like every Scene call.
namespace Onyx::Utils {

	// Whether scene can take count more entities within Scene::MaxEntities. When it cannot, logs the refused call's
	// one error (§7), which names MaxEntities, scene and the copy that was not created: kind and name, such as
	// "a copy of prefab" and "Turret".
	bool CheckInstanceCapacity(const Scene& scene, size_t count, std::string_view kind, std::string_view name);
	// Logs the one error of a creating call that refuses parent, whose destruction is being applied (Scene::IsDying),
	// naming the copy as CheckInstanceCapacity does
	void LogDyingParentRefusal(const Scene& scene, std::string_view kind, std::string_view name, Entity parent);

	// The UUIDs of a copy of count entities (count > 0) in its scene order, root first (§7, Arch §14):
	// options.RootID for the root when it is set, else a draw from options.Generator (asserted), then one draw per
	// other entity. A drawn UUID that is in use in scene, equals RootID or was drawn earlier in the same call is drawn
	// again, so every UUID is new to scene and a given scene and generator state give one result.
	std::vector<UUID> DrawInstanceUUIDs(const Scene& scene, size_t count, const InstantiateOptions& options);
	// The root overrides of options: the local Translation (m) and Rotation (deg) of root's Transform, where set
	void ApplyRootOverrides(Entity root, const InstantiateOptions& options);

}
