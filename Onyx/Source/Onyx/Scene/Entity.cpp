#include "oxpch.h"

#include "Onyx/Scene/Entity.h"

#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Scene.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The entity operations (Design/Scene.md §5). Every member that Entity.h lists asserts a valid handle; notifications
// and requests go through the scene's two seams (Internal/Core/SceneImplementation.h).
namespace Onyx {

	entt::registry& Entity::GetRegistry() const
	{
		OX_CORE_ASSERT(m_Scene != nullptr, "The Entity has no scene");
		return m_Scene->m_Registry;
	}

	UUID Entity::GetUUID() const
	{
		return GetComponent<IDComponent>().ID;
	}

	const std::string& Entity::GetName() const
	{
		return GetComponent<NameComponent>().Name;
	}

	void Entity::SetName(const std::string& name)
	{
		OX_CORE_ASSERT(
			Scene::ValidateEntityName(name).IsOk(), "'{}' is no valid entity name (Scene::ValidateEntityName)", name);
		GetComponent<NameComponent>().Name = name;
	}

	Entity Entity::GetParent() const
	{
		const UUID parent = GetComponent<RelationshipComponent>().Parent;
		if (parent.IsNull())
			return {};
		return m_Scene->FindEntityByUUID(parent);
	}

	EntityHandle Entity::GetEntityHandle() const
	{
		return EntityHandle{ .Handle = m_Handle, .ID = GetUUID() };
	}

	bool Entity::IsValid() const
	{
		return m_Scene != nullptr && m_Scene->m_Registry.valid(m_Handle);
	}

	bool Entity::IsActive() const
	{
		return !HasComponent<DisabledComponent>();
	}

	bool Entity::IsActiveInHierarchy() const
	{
		return !HasComponent<InactiveInHierarchyComponent>();
	}

	void Entity::SetActive(bool active)
	{
		OX_CORE_ASSERT(IsValid(), "SetActive takes a valid Entity");
		m_Scene->SetActive(*this, active);
	}

	bool Entity::HasTag(std::string_view tag) const
	{
		const TagComponent* tags = TryGetComponent<TagComponent>();
		return tags != nullptr && std::ranges::find(tags->Tags, tag) != tags->Tags.end();
	}

	bool Entity::AddTag(const std::string& tag)
	{
		OX_CORE_ASSERT(Scene::ValidateTag(tag).IsOk(), "'{}' is no valid tag (Scene::ValidateTag)", tag);
		if (TagComponent* tags = TryGetComponent<TagComponent>())
		{
			if (std::ranges::find(tags->Tags, tag) != tags->Tags.end())
				return false;
			tags->Tags.push_back(tag);
			return true;
		}
		// Added with the tag in it, so the observer's OnComponentAdded sees the complete component
		AddComponent<TagComponent>(std::vector<std::string>{ tag });
		return true;
	}

	bool Entity::RemoveTag(std::string_view tag)
	{
		TagComponent* tags = TryGetComponent<TagComponent>();
		if (tags == nullptr)
			return false;
		const auto found = std::ranges::find(tags->Tags, tag);
		if (found == tags->Tags.end())
			return false;
		tags->Tags.erase(found);
		return true;
	}

	void Entity::NotifyComponentAdded(const ComponentDescriptor& component)
	{
		using Implementation = Scene::Implementation;
		// The callback holds the scene's own deferral level, so its requests queue; this never flushes, because
		// AddComponent reads the component after the callback returns. The span points at this call's own copy.
		const Entity entity = *this;
		Implementation::Notify(*m_Scene,
			Implementation::Notification{ .Kind = Implementation::NotificationKind::ComponentAdded,
				.Entities = std::span<const Entity>(&entity, 1),
				.Component = &component });
	}

	void Entity::RequestRemoveComponent(const ComponentDescriptor& component, entt::id_type storage)
	{
		using Implementation = Scene::Implementation;
		Implementation::Submit(*m_Scene,
			Implementation::Request{ .Kind = Implementation::RequestKind::RemoveComponent,
				.Target = GetUUID(),
				.Storage = storage,
				.Component = &component });
	}

	void Entity::RequestReplaceComponent(const ComponentDescriptor& component, entt::id_type storage)
	{
		using Implementation = Scene::Implementation;
		Implementation::Submit(*m_Scene,
			Implementation::Request{ .Kind = Implementation::RequestKind::ReplaceComponent,
				.Target = GetUUID(),
				.Storage = storage,
				.Component = &component });
	}

}
