#include "oxpch.h"

#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/TransformMath.h"

#include <glm/mat4x4.hpp>

#include <cstddef>
#include <iterator>
#include <vector>

// World transforms (Design/Scene.md §5.1): World = ParentWorld · Local. ComputeWorldTransform and both
// UpdateWorldTransforms overloads multiply in the same order, from the root down, so a stored matrix equals the
// computed one bit for bit. Every walk is iterative (§11).
namespace Onyx {

	void Scene::UpdateWorldTransforms()
	{
		std::vector<Implementation::PendingChild> pending;
		for (const entt::entity root : m_Implementation->Roots.GetRoots())
			Implementation::UpdateSubtreeWorldTransforms(*this, root, nullptr, pending);
	}

	void Scene::UpdateWorldTransforms(Entity root)
	{
		OX_CORE_ASSERT(
			Implementation::IsOwnEntity(*this, root), "UpdateWorldTransforms takes a valid entity of this scene");
		std::vector<Implementation::PendingChild> pending;
		const entt::entity parent = Implementation::GetParentHandle(*this, root);
		if (parent == entt::null)
		{
			Implementation::UpdateSubtreeWorldTransforms(*this, root, nullptr, pending);
			return;
		}
		// The caller keeps the parent's stored matrix current
		const glm::mat4 parentWorld = m_Registry.get<WorldTransformComponent>(parent).Matrix;
		Implementation::UpdateSubtreeWorldTransforms(*this, root, &parentWorld, pending);
	}

	glm::mat4 Scene::ComputeWorldTransform(Entity entity) const
	{
		OX_CORE_ASSERT(
			Implementation::IsOwnEntity(*this, entity), "ComputeWorldTransform takes a valid entity of this scene");
		entt::entity parent = Implementation::GetParentHandle(*this, entity);
		if (parent == entt::null)
			return ComputeLocalMatrix(m_Registry.get<TransformComponent>(entity));

		// The chain from entity up to its root, multiplied from the root down as the stored matrices are
		std::vector<entt::entity> chain = { entity };
		for (; parent != entt::null; parent = Implementation::GetParentHandle(*this, parent))
			chain.push_back(parent);
		glm::mat4 world = ComputeLocalMatrix(m_Registry.get<TransformComponent>(chain.back()));
		for (auto link = std::next(chain.rbegin()); link != chain.rend(); ++link)
			world = world * ComputeLocalMatrix(m_Registry.get<TransformComponent>(*link));
		return world;
	}

	void Scene::Implementation::UpdateSubtreeWorldTransforms(
		Scene& scene, entt::entity root, const glm::mat4* parentWorld, std::vector<PendingChild>& pending)
	{
		entt::registry& registry = scene.m_Registry;
		const auto pushChildren = [&scene, &registry, &pending](entt::entity parent) {
			const std::vector<UUID>& children = registry.get<RelationshipComponent>(parent).Children;
			for (auto child = children.rbegin(); child != children.rend(); ++child)
				pending.push_back(PendingChild{ .Entity = FindHandle(scene, *child), .Parent = parent });
		};

		const glm::mat4 rootLocal = ComputeLocalMatrix(registry.get<TransformComponent>(root));
		registry.get<WorldTransformComponent>(root).Matrix =
			parentWorld != nullptr ? *parentWorld * rootLocal : rootLocal;
		const size_t base = pending.size();
		pushChildren(root);
		while (pending.size() > base)
		{
			const PendingChild next = pending.back();
			pending.pop_back();
			// The parent's matrix is already this walk's: parents come first
			const glm::mat4 world = registry.get<WorldTransformComponent>(next.Parent).Matrix
				* ComputeLocalMatrix(registry.get<TransformComponent>(next.Entity));
			registry.get<WorldTransformComponent>(next.Entity).Matrix = world;
			pushChildren(next.Entity);
		}
	}

}
