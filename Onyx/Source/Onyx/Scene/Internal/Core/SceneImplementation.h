#pragma once

#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Internal/Core/RootList.h"
#include "Onyx/Scene/Scene.h"

#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// Scene::Implementation, which Scene.h declares: the state of one scene beside its registry, and the helpers that the
// Scene core's sources share (Scene.cpp, Entity.cpp, Hierarchy.cpp, TransformSystem.cpp, ActiveState.cpp and
// DestroyQueue.cpp; Design/Scene.md §5). Two seams carry every structural change: Notify sends every observer callback
// inside the scene's own deferral level, and Submit appends every request to the FIFO, which FlushStructuralChanges
// applies in request order (§5.3). The helpers are static members, since only Scene's members and friends may name this
// type. Module-private (Arch D28); main thread only, like its Scene (Arch §6).
namespace Onyx {

	struct Scene::Implementation
	{
		// The callbacks of SceneObserver
		enum class NotificationKind : uint8_t
		{
			EntitiesCreated,
			ComponentAdded,
			EntitiesDestroying,
			ComponentRemoving,
			ParentChanged,
			ActiveInHierarchyChanged
		};

		// One observer callback: its entities in the callback's order (exactly one for ComponentAdded,
		// ComponentRemoving and ParentChanged), and the component of ComponentAdded and ComponentRemoving
		struct Notification
		{
			NotificationKind Kind = NotificationKind::EntitiesCreated;
			std::span<const Entity> Entities = {};
			const ComponentDescriptor* Component = nullptr;
		};

		// The requests of Design/Scene.md §5.3
		enum class RequestKind : uint8_t
		{
			Destroy,
			SetActive,
			RemoveComponent,
			ReplaceComponent
		};

		// One request of the FIFO, which finds its target by UUID at its turn, so a target destroyed by then is skipped
		struct Request
		{
			RequestKind Kind = RequestKind::Destroy;
			UUID Target = {};
			entt::id_type Storage = 0;                      // RemoveComponent, ReplaceComponent: T's EnTT storage id
			const ComponentDescriptor* Component = nullptr; // RemoveComponent, ReplaceComponent: T's descriptor
			bool Active = false;                            // SetActive: the requested own flag
		};

		// An entity whose world matrix follows its parent's in a world-transform walk
		struct PendingChild
		{
			entt::entity Entity = entt::null;
			entt::entity Parent = entt::null;
		};

		// How a scene-order walk goes on after visiting an entity
		enum class WalkAction : uint8_t
		{
			Continue,     // On to the entity's children
			SkipChildren, // Past the entity's subtree
			Stop          // The walk ends
		};

		// Marks a running VisitSceneOrder for its lifetime, during which creating, applying a destroy and reparenting
		// assert (Scene.h). The destructor only counts down, so the scene stays usable when the visitor's assertion
		// throws (Testing::AssertionFailure). Not copyable or movable.
		class TraversalGuard
		{
		public:
			explicit TraversalGuard(Implementation& implementation)
				: m_Implementation(implementation)
			{
				m_Implementation.TraversalDepth++;
			}
			~TraversalGuard() { m_Implementation.TraversalDepth--; }

			TraversalGuard(const TraversalGuard&) = delete;
			TraversalGuard& operator=(const TraversalGuard&) = delete;
			TraversalGuard(TraversalGuard&&) = delete;
			TraversalGuard& operator=(TraversalGuard&&) = delete;
		private:
			Implementation& m_Implementation;
		};

		// Holds one of the scene's own deferral levels for its lifetime: around every observer callback and every
		// flush, so the requests made meanwhile queue (Design/Scene.md §5.3) and IsDeferring is true. Callers'
		// EndDeferral never releases it. The destructor only counts down, so a callback that throws (a test's
		// Testing::AssertionFailure) releases it too. Not copyable or movable.
		class OwnDeferralLevel
		{
		public:
			explicit OwnDeferralLevel(Implementation& implementation)
				: m_Implementation(implementation)
			{
				m_Implementation.OwnDeferralDepth++;
			}
			~OwnDeferralLevel() { m_Implementation.OwnDeferralDepth--; }

			OwnDeferralLevel(const OwnDeferralLevel&) = delete;
			OwnDeferralLevel& operator=(const OwnDeferralLevel&) = delete;
			OwnDeferralLevel(OwnDeferralLevel&&) = delete;
			OwnDeferralLevel& operator=(OwnDeferralLevel&&) = delete;
		private:
			Implementation& m_Implementation;
		};

		// Marks a destroy batch as dying (Scene::IsDying) for its lifetime, which spans its OnEntitiesDestroying
		// (Design/Scene.md §5.3): the constructor replaces the entities in Dying with the batch, marks left behind by a
		// callback that threw included, and raises HasDyingBatch. The destructor only lowers the flag, so no mark
		// outlives a callback that throws (a test's Testing::AssertionFailure). A deferral level is held while the
		// batch is marked, so no other destruction applies meanwhile. Not copyable or movable.
		class DyingBatchMarks
		{
		public:
			DyingBatchMarks(Implementation& implementation, std::span<const Entity> batch)
				: m_Implementation(implementation)
			{
				m_Implementation.Dying.clear();
				for (const Entity entity : batch)
					m_Implementation.Dying.push(entity);
				m_Implementation.HasDyingBatch = true;
			}
			~DyingBatchMarks() { m_Implementation.HasDyingBatch = false; }

			DyingBatchMarks(const DyingBatchMarks&) = delete;
			DyingBatchMarks& operator=(const DyingBatchMarks&) = delete;
			DyingBatchMarks(DyingBatchMarks&&) = delete;
			DyingBatchMarks& operator=(DyingBatchMarks&&) = delete;
		private:
			Implementation& m_Implementation;
		};

		// Every live entity by UUID: lookups only, never iterated (Arch §14)
		std::unordered_map<UUID, entt::entity> Entities;
		// The roots in sibling order
		Utils::RootList Roots;
		// The request FIFO (Design/Scene.md §5.3, C4: a vector with a head index, never std::deque): the queued
		// requests are Requests[RequestHead] onwards, in request order. A flush that empties it clears it; one that
		// stops at MaxRequestsPerFlush moves the rest to the front, so they stay first in line.
		std::vector<Request> Requests;
		size_t RequestHead = 0;
		// Not owned; nullptr when none is attached
		SceneObserver* Observer = nullptr;
		// The deferral levels that callers hold (BeginDeferral, DeferralScope)
		uint32_t DeferralDepth = 0;
		// The deferral levels that the scene holds itself (OwnDeferralLevel)
		uint32_t OwnDeferralDepth = 0;
		// The running VisitSceneOrder calls (TraversalGuard)
		uint32_t TraversalDepth = 0;
		// Entities that CreateEntityUnannounced made and AnnounceCreatedSubtree has not announced yet: no callback
		// names them (SceneObserver.h)
		entt::sparse_set Unannounced;
		// The batch of the running OnEntitiesDestroying while HasDyingBatch is set (DyingBatchMarks); stale otherwise
		entt::sparse_set Dying;
		bool HasDyingBatch = false;

		// The Entity of handle in scene. A const scene still yields a handle that reaches mutable components, as
		// Entity.h's shallow handle allows.
		static Entity MakeEntity(const Scene& scene, entt::entity handle)
		{
			return Entity(handle, const_cast<Scene*>(&scene));
		}
		// Whether entity is a live entity of scene
		static bool IsOwnEntity(const Scene& scene, Entity entity)
		{
			return entity.GetScene() == &scene && scene.m_Registry.valid(entity);
		}
		// The live entity with uuid, or entt::null
		static entt::entity FindHandle(const Scene& scene, UUID uuid)
		{
			const auto found = scene.m_Implementation->Entities.find(uuid);
			if (found == scene.m_Implementation->Entities.end())
				return entt::null;
			return found->second;
		}
		// The parent of the live entity, or entt::null for a root
		static entt::entity GetParentHandle(const Scene& scene, entt::entity entity)
		{
			const UUID parent = scene.m_Registry.get<RelationshipComponent>(entity).Parent;
			if (parent.IsNull())
				return entt::null;
			return FindHandle(scene, parent);
		}
		// Pushes the children of entity onto pending, the last child first, so that the first one is taken first
		static void PushChildren(const Scene& scene, entt::entity entity, std::vector<entt::entity>& pending)
		{
			const std::vector<UUID>& children = scene.m_Registry.get<RelationshipComponent>(entity).Children;
			for (auto child = children.rbegin(); child != children.rend(); ++child)
				pending.push_back(FindHandle(scene, *child));
		}

		// Visits root's subtree in scene order, depth-first pre-order with siblings in Children order, calling
		// visit(entt::entity) for each entity and going on as it returns (WalkAction). Iterative (Design/Scene.md §11):
		// pending holds the unvisited siblings along the current path and ends as it began, so a leaf allocates
		// nothing. Returns false when visit stopped the walk. visit must not change the hierarchy.
		template<typename Visit>
		static bool WalkSubtree(
			const Scene& scene, entt::entity root, std::vector<entt::entity>& pending, Visit&& visit)
		{
			const size_t base = pending.size();
			entt::entity entity = root;
			while (true)
			{
				const WalkAction action = visit(entity);
				if (action == WalkAction::Stop)
				{
					pending.resize(base);
					return false;
				}
				if (action == WalkAction::Continue)
					PushChildren(scene, entity, pending);
				if (pending.size() == base)
					return true;
				entity = pending.back();
				pending.pop_back();
			}
		}
		// Visits every entity in scene order, root after root, as WalkSubtree does
		template<typename Visit>
		static void WalkSceneOrder(const Scene& scene, Visit&& visit)
		{
			std::vector<entt::entity> pending;
			for (const entt::entity root : scene.m_Implementation->Roots.GetRoots())
			{
				if (!WalkSubtree(scene, root, pending, visit))
					return;
			}
		}

		// The hierarchy (Hierarchy.cpp, Design/Scene.md §5.1); a parent of entt::null stands for the roots
		// The number of children of parent
		static size_t GetSiblingCount(const Scene& scene, entt::entity parent);
		// The position of entity among the children of parent
		static size_t FindSiblingPosition(const Scene& scene, entt::entity parent, entt::entity entity);
		// Inserts entity among the children of parent at index, at most their count; writes neither entity's Parent
		// nor any other link
		static void InsertSibling(Scene& scene, entt::entity parent, size_t index, entt::entity entity);
		// Removes the child at index from the children of parent; writes no other link
		static void EraseSibling(Scene& scene, entt::entity parent, size_t index);
		// Whether entity lies in root's subtree, entity != root: one step up from entity, then one step down root's
		// subtree, in turn, so the cost is O(min(depth of entity, size of root's subtree)) and O(1) for a leaf root
		static bool IsInSubtree(const Scene& scene, entt::entity entity, entt::entity root);
		// The nearest of start and its ancestors whose local Scale is not uniform, or entt::null
		static entt::entity FindNonUniformlyScaledAncestor(const Scene& scene, entt::entity start);

		// Active state (ActiveState.cpp, Design/Scene.md §5.2)
		// Brings InactiveInHierarchy over root's subtree in line with Disabled and the state of root's parent,
		// descending only below entities whose state flipped, and appends the flipped entities in scene order
		static void RefreshActiveState(Scene& scene, entt::entity root, std::vector<Entity>& flips);
		// Sets InactiveInHierarchy over all of root's subtree from Disabled and the state of root's parent, reporting
		// nothing: the first state of a created entity is no flip. parent is GetParentHandle(scene, root), which the
		// caller has at hand already.
		static void InitializeActiveState(Scene& scene, entt::entity root, entt::entity parent);
		// SetActive at its turn: toggles DisabledComponent, refreshes and reports the flips; a no-op when the flag
		// already equals active
		static void ApplySetActive(Scene& scene, entt::entity entity, bool active);

		// World transforms (TransformSystem.cpp, Design/Scene.md §5.1)
		// Stores the world matrix of root's subtree, parents first: root's is parentWorld · Local, or Local when
		// parentWorld is nullptr (a root), and every descendant's is its parent's new matrix · Local, the products of
		// ComputeWorldTransform. pending is the walk's stack, which the call leaves as it found it, so one stack serves
		// many subtrees.
		static void UpdateSubtreeWorldTransforms(
			Scene& scene, entt::entity root, const glm::mat4* parentWorld, std::vector<PendingChild>& pending);

		// Notifications and requests (DestroyQueue.cpp, Design/Scene.md §5.3)
		// The one notifier: sends notification to the observer, if any, without the entities that are still
		// unannounced, and sends nothing when no entity remains. The callback runs inside an OwnDeferralLevel, so the
		// requests that it makes queue; notification's span must point at storage that the notifying call owns.
		static void Notify(Scene& scene, const Notification& notification);
		// The one entry of DestroyEntity, SetActive, RemoveComponent and ReplaceComponent: appends request to the FIFO,
		// then flushes unless the scene defers
		static void Submit(Scene& scene, const Request& request);
		// The end-of-call flush of a creating or reparenting call (Scene.h, Design/Scene.md §5.3): one
		// FlushStructuralChanges when the call's callbacks queued requests, so the FIFO grew beyond queuedBefore, its
		// size before the first callback, and no deferral level is held. The FIFO only grows during a call's
		// callbacks: nothing flushes while the scene holds its own level.
		static void FlushCallbackRequests(Scene& scene, size_t queuedBefore);
		// Applies request at its turn, target being its entity resolved by UUID, or entt::null when the entity is
		// gone; skipped then, and a component request also when its component is gone
		static void Apply(Scene& scene, const Request& request, entt::entity target);
		// Destroys root's subtree: one OnEntitiesDestroying with the subtree in post-order while it is still valid and
		// marked dying, then only root leaves its sibling list, and the entities are unmapped and destroyed children
		// first
		static void ApplyDestroy(Scene& scene, entt::entity root);
	};

}
