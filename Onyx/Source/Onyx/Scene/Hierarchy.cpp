#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the hierarchy and scene order. SetParent reports Unsupported, the traversals visit nothing and the queries
// return neutral values.
namespace Onyx {

	Result<void> Scene::SetParent(Entity, Entity, bool, uint32_t)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "Scene::SetParent is unsupported: the Scene hierarchy is a stub",
			.Hint = "WP 3.3 implements Scene's entities, hierarchy and transforms (Arch D109)" };
	}

	std::vector<Entity> Scene::GetChildren(Entity) const
	{
		return {};
	}

	std::vector<Entity> Scene::GetRootEntities() const
	{
		return {};
	}

	uint32_t Scene::GetSiblingIndex(Entity) const
	{
		return 0;
	}

	bool Scene::IsDescendantOf(Entity, Entity) const
	{
		return false;
	}

	std::vector<Entity> Scene::GetSceneOrder() const
	{
		return {};
	}

	void Scene::VisitSceneOrder(const std::function<void(Entity)>&) const
	{}

}
