#include "oxpch.h"

#include "Onyx/Scene/Internal/Serialization/InstanceCreation.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"

#include <unordered_set>

namespace Onyx::Utils {

	bool CheckInstanceCapacity(const Scene& scene, size_t count, std::string_view kind, std::string_view name)
	{
		const size_t entityCount = scene.GetEntityCount();
		if (entityCount <= Scene::MaxEntities && count <= Scene::MaxEntities - entityCount)
			return true;
		OX_CORE_ERROR("Scene '{}' holds {} entities, so {} '{}' ({} {}) was not created: it would exceed MaxEntities "
					  "({})",
			scene.GetName(), entityCount, kind, name, count, count == 1 ? "entity" : "entities", Scene::MaxEntities);
		return false;
	}

	void LogDyingParentRefusal(const Scene& scene, std::string_view kind, std::string_view name, Entity parent)
	{
		OX_CORE_ERROR("Scene '{}': {} '{}' was not created under '{}' ({}), whose destruction is being applied",
			scene.GetName(), kind, name, parent.GetName(), parent.GetUUID().ToString());
	}

	std::vector<UUID> DrawInstanceUUIDs(const Scene& scene, size_t count, const InstantiateOptions& options)
	{
		OX_CORE_ASSERT(options.Generator != nullptr, "A copy with fresh UUIDs draws them from options.Generator");
		OX_CORE_ASSERT(count > 0, "A copy has at least its root");
		std::vector<UUID> uuids;
		uuids.reserve(count);
		// Lookups only, never iterated (Arch §14)
		std::unordered_set<UUID> drawn;
		drawn.reserve(count);
		if (!options.RootID.IsNull())
		{
			uuids.push_back(options.RootID);
			drawn.insert(options.RootID);
		}
		while (uuids.size() < count)
		{
			UUID uuid = options.Generator->Next();
			while (drawn.contains(uuid) || scene.FindEntityByUUID(uuid).IsValid())
				uuid = options.Generator->Next();
			drawn.insert(uuid);
			uuids.push_back(uuid);
		}
		return uuids;
	}

	void ApplyRootOverrides(Entity root, const InstantiateOptions& options)
	{
		TransformComponent& transform = root.GetComponent<TransformComponent>();
		if (options.Translation.has_value())
			transform.Translation = *options.Translation;
		if (options.Rotation.has_value())
			transform.Rotation = *options.Rotation;
	}

}
