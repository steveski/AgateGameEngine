#pragma once

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"

#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// The handle types of Design/Scene.md §5. Entity.h does not include Scene.h: the templates below reach the registry
// through private members that Scene's implementation defines, so Scene.h can define its own templates with a complete
// Entity.
namespace Onyx {

	class Scene;

	// The handle that caches keep across frames (Lua proxies, RPC): Scene::Resolve accepts it only while the EnTT
	// entity (index and version) and the UUID both still match, because EnTT versions wrap after 4095 recycles of a
	// slot (Sim D8). Plain value.
	struct EntityHandle
	{
		entt::entity Handle = entt::null;
		UUID ID = {};

		bool operator==(const EntityHandle& other) const = default;
	};

	// Non-owning {entt::entity, Scene*} handle of one entity, valid until that entity is destroyed and never kept
	// across frames (Arch §7; caches keep EntityHandle). A default Entity is invalid. Copies are free; equality
	// compares the EnTT entity and the scene. Like a pointer, the handle is shallow: one obtained from a const Scene
	// still reaches mutable components, and read-only consumers (renderer, physics bridge, serializer) promise not to
	// mutate through it. Every member except the constructors, IsValid, operator bool, the conversions, operator== and
	// GetScene asserts a valid handle (a programmer error, Design/Scene.md §11). Main thread only (Arch §6).
	class Entity
	{
	public:
		Entity() = default;
		// Wraps handle of scene (not owned), for example one of Scene::GetAllEntitiesWith's view
		Entity(entt::entity handle, Scene* scene)
			: m_Handle(handle), m_Scene(scene)
		{}

		// Adds T, aggregate-initialized from args (none: the defaults), and notifies the observer's OnComponentAdded.
		// Immediate even while the scene defers (Arch §5). T is a component of AllComponents (a compile error
		// otherwise). Asserts that the entity has no T, not even one pending removal, and, for a collider, no other
		// collider (Arch §10.4). Returns the stored T, or nothing for an empty T (AudioListenerComponent), of which
		// EnTT keeps no instance (Design/Scene.md §2).
		template<typename T, typename... Args>
		decltype(auto) AddComponent(Args&&... args)
		{
			static_assert(ContainsComponent<T>(AllComponents{}), "AddComponent takes a component of AllComponents");
			entt::registry& registry = GetValidRegistry();
			OX_CORE_ASSERT(!registry.all_of<T>(m_Handle), "The entity already has {}", entt::type_name<T>::value());
			if constexpr (ContainsComponent<T>(ColliderComponents{}))
				OX_CORE_ASSERT(!HasAnyComponent(ColliderComponents{}), "An entity holds at most one collider");

			if constexpr (std::is_empty_v<T>)
			{
				static_assert(sizeof...(Args) == 0, "An empty component takes no arguments");
				registry.emplace<T>(m_Handle);
				NotifyComponentAdded(ComponentRegistry::Get<T>());
			}
			else
			{
				registry.emplace<T>(m_Handle, std::forward<Args>(args)...);
				NotifyComponentAdded(ComponentRegistry::Get<T>());
				// Looked up again: the observer may have changed T's storage
				return registry.get<T>(m_Handle);
			}
		}

		// The stored T, which the entity must have (EnTT asserts it through OX_CORE_ASSERT). T is a core or serialized
		// component and not empty (a compile error otherwise). The reference is invalidated when any entity loses its
		// T (swap-and-pop) and is never kept across a frame (Design/Scene.md §2).
		template<typename T>
		T& GetComponent()
		{
			static_assert(IsSceneComponent<T>(), "GetComponent takes a scene component");
			static_assert(!std::is_empty_v<T>, "An empty component has no instance: use HasComponent");
			return GetValidRegistry().get<T>(m_Handle);
		}
		template<typename T>
		const T& GetComponent() const
		{
			static_assert(IsSceneComponent<T>(), "GetComponent takes a scene component");
			static_assert(!std::is_empty_v<T>, "An empty component has no instance: use HasComponent");
			const entt::registry& registry = GetValidRegistry();
			return registry.get<T>(m_Handle);
		}

		// The stored T, or nullptr when the entity has none; T as for GetComponent, with the same lifetime
		template<typename T>
		T* TryGetComponent()
		{
			static_assert(IsSceneComponent<T>(), "TryGetComponent takes a scene component");
			static_assert(!std::is_empty_v<T>, "An empty component has no instance: use HasComponent");
			return GetValidRegistry().try_get<T>(m_Handle);
		}
		template<typename T>
		const T* TryGetComponent() const
		{
			static_assert(IsSceneComponent<T>(), "TryGetComponent takes a scene component");
			static_assert(!std::is_empty_v<T>, "An empty component has no instance: use HasComponent");
			const entt::registry& registry = GetValidRegistry();
			return registry.try_get<T>(m_Handle);
		}

		// Whether the entity has T (empty components included); a component pending removal still counts
		template<typename T>
		bool HasComponent() const
		{
			static_assert(IsSceneComponent<T>(), "HasComponent takes a scene component");
			return GetValidRegistry().all_of<T>(m_Handle);
		}

		// Requests the removal of T (Design/Scene.md §5.3): applied at once (the observer's OnComponentRemoving, then
		// the removal) unless the scene defers; then the request joins the scene's FIFO and T stays readable and
		// writable until the flush. T is a component of AllComponents other than Transform (core components and
		// Transform fail to compile). Asserts that the entity has T.
		template<typename T>
		void RemoveComponent()
		{
			static_assert(ContainsComponent<T>(AllComponents{}), "Core components cannot be removed");
			static_assert(!std::is_same_v<T, TransformComponent>, "Transform cannot be removed");
			OX_CORE_ASSERT(HasComponent<T>(), "The entity has no {} to remove", entt::type_name<T>::value());
			RequestRemoveComponent(ComponentRegistry::Get<T>(), entt::type_hash<T>::value());
		}

		// Requests the replacement of T (Design/Scene.md §5.3), the runtime's answer to a Script.Script write
		// (Runtime.md §3.3): at its turn the observer sees OnComponentRemoving, then OnComponentAdded for the same
		// component, whose stored data stays as written; skipped when the entity or its T is gone by then (a removal
		// requested earlier wins). Applied at once unless the scene defers, like RemoveComponent. T as for
		// RemoveComponent; asserts that the entity has T.
		template<typename T>
		void ReplaceComponent()
		{
			static_assert(ContainsComponent<T>(AllComponents{}), "Core components cannot be replaced");
			static_assert(!std::is_same_v<T, TransformComponent>, "Transform cannot be replaced");
			OX_CORE_ASSERT(HasComponent<T>(), "The entity has no {} to replace", entt::type_name<T>::value());
			RequestReplaceComponent(ComponentRegistry::Get<T>(), entt::type_hash<T>::value());
		}

		// The immutable, non-null identity
		UUID GetUUID() const;
		// The display name; the reference is invalidated by the next destruction in the scene
		const std::string& GetName() const;
		// Asserts that Scene::ValidateEntityName accepts name: data callers validate first (Design/Scene.md §11)
		void SetName(const std::string& name);
		// The parent, or an invalid Entity for a root
		Entity GetParent() const;
		// The cache key {EnTT entity, UUID} that Scene::Resolve accepts
		EntityHandle GetEntityHandle() const;
		// Whether the scene is set and the slot holds this entity (index and version): false for a default Entity and
		// after the entity's destruction, true while a destruction is still queued
		bool IsValid() const;
		explicit operator bool() const { return IsValid(); }
		operator entt::entity() const { return m_Handle; }
		bool operator==(const Entity& other) const = default;
		// The entity's scene, not owned; nullptr for a default Entity
		Scene* GetScene() const { return m_Scene; }

		// The entity's own Active flag: no DisabledComponent
		bool IsActive() const;
		// The effective state (Design/Scene.md §5.2): the entity and every ancestor are active, so no
		// InactiveInHierarchyComponent
		bool IsActiveInHierarchy() const;
		// Forwards to Scene::SetActive: applied at once unless the scene defers
		void SetActive(bool active);

		// Whether the entity's TagComponent lists tag
		bool HasTag(std::string_view tag) const;
		// Appends tag, adding TagComponent first when absent (with OnComponentAdded); false when the tag is present.
		// Asserts that Scene::ValidateTag accepts tag.
		bool AddTag(const std::string& tag);
		// Removes tag and keeps TagComponent, even when it becomes empty; false when the tag is absent
		bool RemoveTag(std::string_view tag);
	private:
		// The registry of the entity's scene; asserts that the scene is set. Defined with Scene, which this header
		// cannot include.
		entt::registry& GetRegistry() const;
		// GetRegistry after asserting that the slot holds this entity
		entt::registry& GetValidRegistry() const
		{
			entt::registry& registry = GetRegistry();
			OX_CORE_ASSERT(
				registry.valid(m_Handle), "Entity {} is not alive in its scene", entt::to_integral(m_Handle));
			return registry;
		}
		// Whether the entity holds any component of the list
		template<typename... Component>
		bool HasAnyComponent(ComponentList<Component...>) const
		{
			return GetValidRegistry().any_of<Component...>(m_Handle);
		}

		// Notifies the scene's observer of an added component; silent while the scene is still creating the entity
		// (Instantiate, DuplicateEntity, InstantiateModel announce the whole subtree at the end)
		void NotifyComponentAdded(const ComponentDescriptor& component);
		// Requests a RemoveComponent or ReplaceComponent (Design/Scene.md §5.3) of the component whose EnTT storage has
		// the id storage: applied at once unless the scene defers
		void RequestRemoveComponent(const ComponentDescriptor& component, entt::id_type storage);
		void RequestReplaceComponent(const ComponentDescriptor& component, entt::id_type storage);
	private:
		entt::entity m_Handle = entt::null;
		Scene* m_Scene = nullptr;
	};

}
