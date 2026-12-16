#include "oxpch.h"

#include "Onyx/Scene/Entity.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the entity operations. GetRegistry is real, because the header's templates reach the registry through it; every
// other query returns a neutral value (no entity is valid, active or tagged) and every mutator does nothing.
namespace Onyx {

	entt::registry& Entity::GetRegistry() const
	{
		OX_CORE_ASSERT(m_Scene != nullptr, "The Entity has no scene");
		return m_Scene->m_Registry;
	}

	UUID Entity::GetUUID() const
	{
		return {};
	}

	const std::string& Entity::GetName() const
	{
		static const std::string EmptyName;
		return EmptyName;
	}

	void Entity::SetName(const std::string&)
	{}

	Entity Entity::GetParent() const
	{
		return {};
	}

	EntityHandle Entity::GetEntityHandle() const
	{
		return {};
	}

	bool Entity::IsValid() const
	{
		return false;
	}

	bool Entity::IsActive() const
	{
		return false;
	}

	bool Entity::IsActiveInHierarchy() const
	{
		return false;
	}

	void Entity::SetActive(bool)
	{}

	bool Entity::HasTag(std::string_view) const
	{
		return false;
	}

	bool Entity::AddTag(const std::string&)
	{
		return false;
	}

	bool Entity::RemoveTag(std::string_view)
	{
		return false;
	}

	void Entity::NotifyComponentAdded(const ComponentDescriptor&)
	{}

	void Entity::RequestRemoveComponent(const ComponentDescriptor&, entt::id_type)
	{}

	void Entity::RequestReplaceComponent(const ComponentDescriptor&, entt::id_type)
	{}

}
