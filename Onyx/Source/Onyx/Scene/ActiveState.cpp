#include "oxpch.h"

#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Scene.h"

#include <vector>

// Active state (Design/Scene.md §5.2): ActiveInHierarchy(e) = ¬Disabled(e) ∧ ActiveInHierarchy(parent(e)), stored as
// InactiveInHierarchyComponent and refreshed over the affected subtree only. The walks are iterative (§11).
namespace Onyx {

	namespace {

		// An entity to refresh and the new state of its parent
		struct PendingState
		{
			entt::entity Entity = entt::null;
			bool IsParentActive = true;
		};

		void SetInactiveInHierarchy(entt::registry& registry, entt::entity entity, bool isInactive)
		{
			if (!isInactive)
				registry.remove<InactiveInHierarchyComponent>(entity);
			else if (!registry.all_of<InactiveInHierarchyComponent>(entity))
				registry.emplace<InactiveInHierarchyComponent>(entity);
		}

	}

	void Scene::SetActive(Entity entity, bool active)
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "SetActive takes a valid entity of this scene");
		Implementation::Submit(*this,
			Implementation::Request{
				.Kind = Implementation::RequestKind::SetActive, .Target = entity.GetUUID(), .Active = active });
	}

	void Scene::Implementation::RefreshActiveState(Scene& scene, entt::entity root, std::vector<Entity>& flips)
	{
		entt::registry& registry = scene.m_Registry;
		const entt::entity parent = GetParentHandle(scene, root);
		PendingState next = { .Entity = root,
			.IsParentActive = parent == entt::null || !registry.all_of<InactiveInHierarchyComponent>(parent) };
		std::vector<PendingState> pending;
		while (true)
		{
			const bool isActive = next.IsParentActive && !registry.all_of<DisabledComponent>(next.Entity);
			if (isActive == registry.all_of<InactiveInHierarchyComponent>(next.Entity))
			{
				SetInactiveInHierarchy(registry, next.Entity, !isActive);
				flips.push_back(MakeEntity(scene, next.Entity));
				// Only below a flip can a state change: each child's follows its own flag and this state
				const std::vector<UUID>& children = registry.get<RelationshipComponent>(next.Entity).Children;
				for (auto child = children.rbegin(); child != children.rend(); ++child)
					pending.push_back(PendingState{ .Entity = FindHandle(scene, *child), .IsParentActive = isActive });
			}
			if (pending.empty())
				return;
			next = pending.back();
			pending.pop_back();
		}
	}

	void Scene::Implementation::InitializeActiveState(Scene& scene, entt::entity root)
	{
		entt::registry& registry = scene.m_Registry;
		const entt::entity parent = GetParentHandle(scene, root);
		PendingState next = { .Entity = root,
			.IsParentActive = parent == entt::null || !registry.all_of<InactiveInHierarchyComponent>(parent) };
		std::vector<PendingState> pending;
		while (true)
		{
			const bool isActive = next.IsParentActive && !registry.all_of<DisabledComponent>(next.Entity);
			SetInactiveInHierarchy(registry, next.Entity, !isActive);
			const std::vector<UUID>& children = registry.get<RelationshipComponent>(next.Entity).Children;
			for (auto child = children.rbegin(); child != children.rend(); ++child)
				pending.push_back(PendingState{ .Entity = FindHandle(scene, *child), .IsParentActive = isActive });
			if (pending.empty())
				return;
			next = pending.back();
			pending.pop_back();
		}
	}

	void Scene::Implementation::ApplySetActive(Scene& scene, entt::entity entity, bool active)
	{
		entt::registry& registry = scene.m_Registry;
		// Judged at its turn: a flag that already equals active makes the request a no-op
		if (registry.all_of<DisabledComponent>(entity) != active)
			return;
		if (active)
			registry.remove<DisabledComponent>(entity);
		else
			registry.emplace<DisabledComponent>(entity);

		std::vector<Entity> flips;
		RefreshActiveState(scene, entity, flips);
		if (!flips.empty())
		{
			Notify(scene, Notification{ .Kind = NotificationKind::ActiveInHierarchyChanged, .Entities = flips });
		}
	}

}
