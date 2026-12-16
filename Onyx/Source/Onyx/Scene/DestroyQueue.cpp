#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <vector>

// Structural changes and the observer (Design/Scene.md §5.3): the two seams of SceneImplementation.h, Notify for every
// callback and Submit for every request, the deferral depths, the request FIFO and its flush, the end-of-call flush of
// creating and reparenting calls, and the destruction of subtrees with their dying marks.
namespace Onyx {

	void Scene::DestroyEntity(Entity entity)
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "DestroyEntity takes a valid entity of this scene");
		// Asserted before the request joins the FIFO, so it is not applied later
		OX_CORE_ASSERT(m_Implementation->TraversalDepth == 0 || IsDeferring(),
			"DestroyEntity runs inside a scene-order walk, whose visitor must not destroy entities unless the scene "
			"defers");
		Implementation::Submit(
			*this, Implementation::Request{ .Kind = Implementation::RequestKind::Destroy, .Target = entity.GetUUID() });
	}

	void Scene::BeginDeferral()
	{
		m_Implementation->DeferralDepth++;
	}

	void Scene::EndDeferral()
	{
		// The scene's own levels are not the caller's to end
		OX_CORE_ASSERT(m_Implementation->DeferralDepth > 0, "EndDeferral without a matching BeginDeferral");
		m_Implementation->DeferralDepth--;
	}

	bool Scene::IsDeferring() const
	{
		return m_Implementation->DeferralDepth > 0 || m_Implementation->OwnDeferralDepth > 0;
	}

	void Scene::FlushStructuralChanges()
	{
		OX_CORE_ASSERT(!IsDeferring(), "FlushStructuralChanges runs while a deferral level is held");
		Implementation& implementation = *m_Implementation;
		std::vector<Implementation::Request>& requests = implementation.Requests;
		// Requests that callbacks make meanwhile queue behind the others and join this flush
		const Implementation::OwnDeferralLevel level(implementation);
		for (uint32_t taken = 0; implementation.RequestHead < requests.size(); taken++)
		{
			if (taken == MaxRequestsPerFlush)
			{
				// The rest stay first in line for the next flush, so a request chain without end cannot hang a frame
				const size_t left = requests.size() - implementation.RequestHead;
				requests.erase(
					requests.begin(), requests.begin() + static_cast<std::ptrdiff_t>(implementation.RequestHead));
				implementation.RequestHead = 0;
				OX_CORE_ERROR("Scene '{}' took MaxRequestsPerFlush ({}) requests in one flush, so {} queued {} for the "
							  "next flush",
					m_Name, MaxRequestsPerFlush, left, left == 1 ? "request waits" : "requests wait");
				return;
			}

			// A copy, since callbacks may append to the FIFO while the request applies
			const Implementation::Request request = requests[implementation.RequestHead];
			const entt::entity target = Implementation::FindHandle(*this, request.Target);
			// Asserted while the request is still queued, so the scene keeps it
			OX_CORE_ASSERT(request.Kind != Implementation::RequestKind::Destroy || target == entt::null
					|| implementation.TraversalDepth == 0,
				"A destruction is applied inside a scene-order walk, whose visitor must not destroy entities");
			implementation.RequestHead++;
			Implementation::Apply(*this, request, target);
		}
		requests.clear();
		implementation.RequestHead = 0;
	}

	void Scene::SetObserver(SceneObserver* observer)
	{
		OX_CORE_ASSERT(!IsDeferring(), "SetObserver runs while a deferral level is held");
		m_Implementation->Observer = observer;
	}

	bool Scene::IsDying(Entity entity) const
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "IsDying takes a valid entity of this scene");
		const Implementation& implementation = *m_Implementation;
		return implementation.HasDyingBatch && implementation.Dying.contains(entity);
	}

	void Scene::Implementation::Notify(Scene& scene, const Notification& notification)
	{
		Implementation& implementation = *scene.m_Implementation;
		SceneObserver* observer = implementation.Observer;
		if (observer == nullptr || notification.Entities.empty())
			return;

		// No callback names an entity before AnnounceCreatedSubtree announces it (SceneObserver.h)
		std::span<const Entity> entities = notification.Entities;
		std::vector<Entity> announced;
		if (notification.Kind != NotificationKind::EntitiesCreated && !implementation.Unannounced.empty())
		{
			announced.reserve(entities.size());
			std::ranges::copy_if(entities, std::back_inserter(announced),
				[&implementation](Entity entity) { return !implementation.Unannounced.contains(entity); });
			if (announced.empty())
				return;
			entities = announced;
		}

		// The callback runs deferred: its requests queue, so the spans and entities it holds stay valid (§5.3)
		const OwnDeferralLevel level(implementation);
		switch (notification.Kind)
		{
			case NotificationKind::EntitiesCreated:
				observer->OnEntitiesCreated(entities);
				return;
			case NotificationKind::ComponentAdded:
				OX_CORE_ASSERT(notification.Component != nullptr, "OnComponentAdded needs its component");
				observer->OnComponentAdded(entities.front(), *notification.Component);
				return;
			case NotificationKind::EntitiesDestroying:
				observer->OnEntitiesDestroying(entities);
				return;
			case NotificationKind::ComponentRemoving:
				OX_CORE_ASSERT(notification.Component != nullptr, "OnComponentRemoving needs its component");
				observer->OnComponentRemoving(entities.front(), *notification.Component);
				return;
			case NotificationKind::ParentChanged:
				observer->OnParentChanged(entities.front());
				return;
			case NotificationKind::ActiveInHierarchyChanged:
				observer->OnActiveInHierarchyChanged(entities);
				return;
		}
	}

	void Scene::Implementation::Submit(Scene& scene, const Request& request)
	{
		scene.m_Implementation->Requests.push_back(request);
		if (!scene.IsDeferring())
			scene.FlushStructuralChanges();
	}

	void Scene::Implementation::FlushCallbackRequests(Scene& scene, size_t queuedBefore)
	{
		if (scene.m_Implementation->Requests.size() != queuedBefore && !scene.IsDeferring())
			scene.FlushStructuralChanges();
	}

	void Scene::Implementation::Apply(Scene& scene, const Request& request, entt::entity target)
	{
		if (target == entt::null)
			return;
		switch (request.Kind)
		{
			case RequestKind::Destroy:
				ApplyDestroy(scene, target);
				return;
			case RequestKind::SetActive:
				ApplySetActive(scene, target, request.Active);
				return;
			case RequestKind::RemoveComponent:
			case RequestKind::ReplaceComponent:
				break;
		}

		// A component request whose component is gone by its turn is skipped (a removal requested earlier wins)
		const auto holdsComponent = [&scene, &request, target]() {
			const entt::sparse_set* pool = scene.m_Registry.storage(request.Storage);
			return pool != nullptr && pool->contains(target);
		};
		if (!holdsComponent())
			return;
		const Entity entity = MakeEntity(scene, target);
		const std::span<const Entity> entities(&entity, 1);
		Notify(scene,
			Notification{
				.Kind = NotificationKind::ComponentRemoving, .Entities = entities, .Component = request.Component });
		// The callback's own removals only queue, since the scene defers meanwhile
		OX_CORE_ASSERT(
			holdsComponent(), "An OnComponentRemoving callback removed its component behind the scene's back");
		if (request.Kind == RequestKind::RemoveComponent)
		{
			// The storage is looked up again: a callback may have created pools, never moved this one
			scene.m_Registry.storage(request.Storage)->remove(target);
			return;
		}
		// ReplaceComponent keeps the stored data and announces it again
		Notify(scene,
			Notification{
				.Kind = NotificationKind::ComponentAdded, .Entities = entities, .Component = request.Component });
	}

	void Scene::Implementation::ApplyDestroy(Scene& scene, entt::entity root)
	{
		Implementation& implementation = *scene.m_Implementation;
		entt::registry& registry = scene.m_Registry;

		// Post-order, children first in sibling order: the pre-order that takes the last child first, reversed
		std::vector<Entity> batch;
		std::vector<entt::entity> pending = { root };
		while (!pending.empty())
		{
			const entt::entity entity = pending.back();
			pending.pop_back();
			batch.push_back(MakeEntity(scene, entity));
			for (const UUID child : registry.get<RelationshipComponent>(entity).Children)
				pending.push_back(FindHandle(scene, child));
		}
		std::ranges::reverse(batch);
		if (implementation.Observer != nullptr)
		{
			// While the observer hears of the batch, SetParent refuses its entities (IsDying), so the callbacks attach
			// nothing to them and move none of them out of the subtree
			const DyingBatchMarks marks(implementation, batch);
			Notify(scene, Notification{ .Kind = NotificationKind::EntitiesDestroying, .Entities = batch });
		}

		// Only the root leaves a sibling list that survives; its descendants' lists go with them. The callbacks may
		// have moved its siblings, so its position is found now.
		const entt::entity parent = GetParentHandle(scene, root);
		EraseSibling(scene, parent, FindSiblingPosition(scene, parent, root));
		for (const Entity entity : batch)
		{
			implementation.Unannounced.remove(entity);
			implementation.Entities.erase(registry.get<IDComponent>(entity).ID);
			registry.destroy(entity);
		}
	}

}
