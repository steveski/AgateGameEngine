#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/TransformMath.h"

#include <glm/common.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// The hierarchy, sibling order and scene order (Design/Scene.md §5, §5.1, Arch §10.2). SetParent is the only mutator
// of relationships besides creation and destruction, and every walk is iterative (§11).
namespace Onyx {

	namespace {

		// The relative tolerance below which a Scale counts as uniform: DecomposeTransform's shear tolerance
		constexpr float UniformScaleTolerance = 1.0e-4f;

		// The hint of SetParent's refusal of an entity whose destruction is being applied
		constexpr const char* DyingHint =
			"Inside OnEntitiesDestroying the entities being destroyed are neither moved nor given children";

		bool IsFinite(const glm::mat4& matrix)
		{
			for (glm::length_t column = 0; column < 4; column++)
			{
				for (glm::length_t row = 0; row < 4; row++)
				{
					if (!std::isfinite(matrix[column][row]))
						return false;
				}
			}
			return true;
		}

		bool IsUniform(const glm::vec3& scale)
		{
			const glm::vec3 magnitude = glm::abs(scale);
			const float largest = std::max({ magnitude.x, magnitude.y, magnitude.z });
			const float smallest = std::min({ magnitude.x, magnitude.y, magnitude.z });
			return largest - smallest <= UniformScaleTolerance * largest;
		}

		// "'Name' (0123456789abcdef)" for messages
		std::string Describe(Entity entity)
		{
			return fmt::format("'{}' ({})", entity.GetName(), entity.GetUUID().ToString());
		}

	}

	Result<void> Scene::SetParent(Entity child, Entity parent, bool keepWorldTransform, uint32_t siblingIndex)
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, child), "SetParent takes a valid child of this scene");
		OX_CORE_ASSERT(m_Implementation->TraversalDepth == 0,
			"SetParent runs inside a scene-order walk, whose visitor must not reparent entities");
		// A default Entity, which has no scene, makes child a root
		const bool makesRoot = parent.GetScene() == nullptr;
		if (!makesRoot && parent.GetScene() != this)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("SetParent cannot move {} under an entity of scene '{}'", Describe(child),
					parent.GetScene()->GetName()),
				.Hint = "The parent is an entity of the child's own scene, or a default Entity for a root" };
		}
		OX_CORE_ASSERT(makesRoot || m_Registry.valid(parent), "SetParent takes a live parent or a default Entity");
		// Inside OnEntitiesDestroying the batch is about to go: nothing is attached to it or moved out of it (§5.3)
		if (IsDying(child))
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("SetParent cannot move {}, whose destruction is being applied", Describe(child)),
				.Hint = DyingHint };
		}
		if (!makesRoot && IsDying(parent))
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("SetParent cannot move {} under {}, whose destruction is being applied",
					Describe(child), Describe(parent)),
				.Hint = DyingHint };
		}

		const entt::entity childHandle = child;
		const entt::entity newParent =
			makesRoot ? static_cast<entt::entity>(entt::null) : static_cast<entt::entity>(parent);
		if (newParent == childHandle)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("SetParent cannot make {} its own parent", Describe(child)) };
		}
		if (newParent != entt::null && Implementation::IsInSubtree(*this, newParent, childHandle))
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format(
					"SetParent cannot move {} under {}, which lies in its subtree", Describe(child), Describe(parent)),
				.Hint = "A parent outside the child's subtree, or a default Entity for a root, keeps the hierarchy a "
						"forest" };
		}

		const entt::entity oldParent = Implementation::GetParentHandle(*this, childHandle);
		const size_t oldIndex = Implementation::FindSiblingPosition(*this, oldParent, childHandle);
		// The requests that this call's callbacks queue apply when it ends, unless a deferral level is held (§5.3)
		const size_t queuedBefore = m_Implementation->Requests.size();
		if (newParent == oldParent)
		{
			// Within one parent the index is the one after the removal, and a move only reorders
			const size_t newIndex =
				std::min<size_t>(siblingIndex, Implementation::GetSiblingCount(*this, oldParent) - 1);
			if (newIndex == oldIndex)
				return {};
			Implementation::EraseSibling(*this, oldParent, oldIndex);
			Implementation::InsertSibling(*this, oldParent, newIndex, childHandle);
			Implementation::Notify(*this,
				Implementation::Notification{ .Kind = Implementation::NotificationKind::ParentChanged,
					.Entities = std::span<const Entity>(&child, 1) });
			Implementation::FlushCallbackRequests(*this, queuedBefore);
			return {};
		}

		// Keep-world reparenting (Design/Scene.md §5.1) reads both world matrices before any link changes
		bool replacesLocal = false;
		TransformComponent keptLocal;
		if (keepWorldTransform)
		{
			const glm::mat4 oldWorld = ComputeWorldTransform(child);
			const glm::mat4 relative =
				newParent == entt::null ? oldWorld : glm::inverse(ComputeWorldTransform(parent)) * oldWorld;
			if (!IsFinite(relative))
			{
				OX_CORE_WARN("SetParent keeps the local transform of {}: its world matrix or the new parent's is not "
							 "finite, so the world transform cannot be kept",
					Describe(child));
			}
			else
			{
				replacesLocal = true;
				if (!DecomposeTransform(relative, keptLocal))
				{
					// The shear comes from a non-uniform scale on either chain, the new parent's searched first
					entt::entity ancestor = Implementation::FindNonUniformlyScaledAncestor(*this, newParent);
					if (ancestor == entt::null)
						ancestor = Implementation::FindNonUniformlyScaledAncestor(*this, oldParent);
					OX_CORE_WARN(
						"SetParent dropped the shear that keeping the world transform of {} needs; the nearest "
						"non-uniformly scaled ancestor is {}",
						Describe(child),
						ancestor == entt::null ? std::string("none")
											   : Describe(Implementation::MakeEntity(*this, ancestor)));
				}
			}
		}

		Implementation::EraseSibling(*this, oldParent, oldIndex);
		const size_t newIndex = std::min<size_t>(siblingIndex, Implementation::GetSiblingCount(*this, newParent));
		Implementation::InsertSibling(*this, newParent, newIndex, childHandle);
		m_Registry.get<RelationshipComponent>(childHandle).Parent =
			newParent == entt::null ? UUID() : m_Registry.get<IDComponent>(newParent).ID;
		if (replacesLocal)
			m_Registry.get<TransformComponent>(childHandle) = keptLocal;

		// Flips first, then the move itself (Design/Scene.md §5)
		std::vector<Entity> flips;
		Implementation::RefreshActiveState(*this, childHandle, flips);
		if (!flips.empty())
		{
			Implementation::Notify(*this,
				Implementation::Notification{
					.Kind = Implementation::NotificationKind::ActiveInHierarchyChanged, .Entities = flips });
		}
		Implementation::Notify(*this,
			Implementation::Notification{ .Kind = Implementation::NotificationKind::ParentChanged,
				.Entities = std::span<const Entity>(&child, 1) });
		Implementation::FlushCallbackRequests(*this, queuedBefore);
		return {};
	}

	std::vector<Entity> Scene::GetChildren(Entity entity) const
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "GetChildren takes a valid entity of this scene");
		const std::vector<UUID>& children = m_Registry.get<RelationshipComponent>(entity).Children;
		std::vector<Entity> result;
		result.reserve(children.size());
		for (const UUID child : children)
			result.push_back(Implementation::MakeEntity(*this, Implementation::FindHandle(*this, child)));
		return result;
	}

	std::vector<Entity> Scene::GetRootEntities() const
	{
		const std::span<const entt::entity> roots = m_Implementation->Roots.GetRoots();
		std::vector<Entity> result;
		result.reserve(roots.size());
		for (const entt::entity root : roots)
			result.push_back(Implementation::MakeEntity(*this, root));
		return result;
	}

	uint32_t Scene::GetSiblingIndex(Entity entity) const
	{
		OX_CORE_ASSERT(
			Implementation::IsOwnEntity(*this, entity), "GetSiblingIndex takes a valid entity of this scene");
		const entt::entity parent = Implementation::GetParentHandle(*this, entity);
		return static_cast<uint32_t>(Implementation::FindSiblingPosition(*this, parent, entity));
	}

	bool Scene::IsDescendantOf(Entity entity, Entity ancestor) const
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "IsDescendantOf takes a valid entity of this scene");
		OX_CORE_ASSERT(
			Implementation::IsOwnEntity(*this, ancestor), "IsDescendantOf takes a valid ancestor of this scene");
		for (entt::entity current = Implementation::GetParentHandle(*this, entity); current != entt::null;
			current = Implementation::GetParentHandle(*this, current))
		{
			if (current == static_cast<entt::entity>(ancestor))
				return true;
		}
		return false;
	}

	std::vector<Entity> Scene::GetSceneOrder() const
	{
		std::vector<Entity> order;
		order.reserve(GetEntityCount());
		Implementation::WalkSceneOrder(*this, [this, &order](entt::entity entity) {
			order.push_back(Implementation::MakeEntity(*this, entity));
			return Implementation::WalkAction::Continue;
		});
		return order;
	}

	void Scene::VisitSceneOrder(const std::function<void(Entity)>& visitor) const
	{
		const Implementation::TraversalGuard guard(*m_Implementation);
		Implementation::WalkSceneOrder(*this, [this, &visitor](entt::entity entity) {
			visitor(Implementation::MakeEntity(*this, entity));
			return Implementation::WalkAction::Continue;
		});
	}

	size_t Scene::Implementation::GetSiblingCount(const Scene& scene, entt::entity parent)
	{
		if (parent == entt::null)
			return scene.m_Implementation->Roots.GetSize();
		return scene.m_Registry.get<RelationshipComponent>(parent).Children.size();
	}

	size_t Scene::Implementation::FindSiblingPosition(const Scene& scene, entt::entity parent, entt::entity entity)
	{
		if (parent == entt::null)
			return scene.m_Implementation->Roots.Find(entity);
		const std::vector<UUID>& children = scene.m_Registry.get<RelationshipComponent>(parent).Children;
		return Utils::FindSibling(std::span<const UUID>(children), scene.m_Registry.get<IDComponent>(entity).ID);
	}

	void Scene::Implementation::InsertSibling(Scene& scene, entt::entity parent, size_t index, entt::entity entity)
	{
		if (parent == entt::null)
		{
			scene.m_Implementation->Roots.Insert(index, entity);
			return;
		}
		std::vector<UUID>& children = scene.m_Registry.get<RelationshipComponent>(parent).Children;
		OX_CORE_ASSERT(index <= children.size(), "Sibling index {} is beyond the {} children", index, children.size());
		children.insert(
			children.begin() + static_cast<std::ptrdiff_t>(index), scene.m_Registry.get<IDComponent>(entity).ID);
	}

	void Scene::Implementation::EraseSibling(Scene& scene, entt::entity parent, size_t index)
	{
		if (parent == entt::null)
		{
			scene.m_Implementation->Roots.Erase(index);
			return;
		}
		std::vector<UUID>& children = scene.m_Registry.get<RelationshipComponent>(parent).Children;
		OX_CORE_ASSERT(index < children.size(), "Sibling index {} is beyond the {} children", index, children.size());
		children.erase(children.begin() + static_cast<std::ptrdiff_t>(index));
	}

	bool Scene::Implementation::IsInSubtree(const Scene& scene, entt::entity entity, entt::entity root)
	{
		const entt::registry& registry = scene.m_Registry;
		if (registry.get<RelationshipComponent>(root).Children.empty())
			return false;

		// The walk down keeps one frame per entity on its path: the entity and the index of its next child
		struct Frame
		{
			entt::entity Entity = entt::null;
			size_t NextChild = 0;
		};
		std::vector<Frame> frames = { Frame{ .Entity = root } };
		entt::entity ancestor = entity;
		while (true)
		{
			// One step up from entity: reaching root means entity is inside, reaching past a root means outside
			ancestor = GetParentHandle(scene, ancestor);
			if (ancestor == root)
				return true;
			if (ancestor == entt::null)
				return false;

			// One step down root's subtree: finishing it without meeting entity means outside
			if (frames.empty())
				return false;
			Frame& frame = frames.back();
			const std::vector<UUID>& children = registry.get<RelationshipComponent>(frame.Entity).Children;
			if (frame.NextChild == children.size())
			{
				frames.pop_back();
				continue;
			}
			const entt::entity next = FindHandle(scene, children[frame.NextChild]);
			frame.NextChild++;
			if (next == entity)
				return true;
			if (!registry.get<RelationshipComponent>(next).Children.empty())
				frames.push_back(Frame{ .Entity = next });
		}
	}

	entt::entity Scene::Implementation::FindNonUniformlyScaledAncestor(const Scene& scene, entt::entity start)
	{
		for (entt::entity current = start; current != entt::null; current = GetParentHandle(scene, current))
		{
			if (!IsUniform(scene.m_Registry.get<TransformComponent>(current).Scale))
				return current;
		}
		return entt::null;
	}

}
