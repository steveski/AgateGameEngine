#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Scene/Internal/Core/SceneImplementation.h"
#include "Onyx/Scene/Internal/Core/SceneStringRule.h"

#include <glm/common.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

// The scene's construction, creation, lookups and invariant check (Design/Scene.md §5, §10) and the name and tag
// validators (§3.3, Arch D39). Hierarchy.cpp, TransformSystem.cpp, ActiveState.cpp and DestroyQueue.cpp implement the
// rest of Scene, with the state and helpers of Internal/Core/SceneImplementation.h.
namespace Onyx {

	namespace {

		// Entity names: 1-256 code points (Arch §10.3, D39)
		constexpr Utils::SceneStringRule EntityNameRule = { .Subject = "The entity name",
			.Hint =
				"An entity name is 1 to 256 Unicode code points of UTF-8 without control characters (U+0000-U+001F, "
				"U+007F-U+009F)",
			.MinimumLength = 1,
			.MaximumLength = 256 };
		// Tags: 1-64 code points (Arch §10.3, D39)
		constexpr Utils::SceneStringRule TagRule = { .Subject = "The tag",
			.Hint = "A tag is 1 to 64 Unicode code points of UTF-8 without control characters (U+0000-U+001F, "
					"U+007F-U+009F)",
			.MinimumLength = 1,
			.MaximumLength = 64 };

		bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// The storage of T in a registry, looked up once: the registry's const all_of and try_get look it up on every
		// call, which a check of a million entities would repeat some twenty times per entity. Contains and TryGet
		// return exactly what those two do, so in a registry without the storage no entity holds T. A reader serves one
		// check of a registry that nothing changes meanwhile, so the storage that it found stays valid.
		template<typename T>
		class StorageReader
		{
		public:
			explicit StorageReader(const entt::registry& registry)
				: m_Storage(registry.storage<T>())
			{}

			// registry.all_of<T>(entity)
			bool Contains(entt::entity entity) const { return m_Storage != nullptr && m_Storage->contains(entity); }
			// registry.try_get<T>(entity)
			const T* TryGet(entt::entity entity) const { return Contains(entity) ? &m_Storage->get(entity) : nullptr; }
		private:
			const entt::storage_for_t<T>* m_Storage = nullptr;
		};

		template<typename List>
		class ComponentCounter;

		// Counts the components of a list that an entity holds, with one StorageReader per component
		template<typename... Component>
		class ComponentCounter<ComponentList<Component...>>
		{
		public:
			explicit ComponentCounter(const entt::registry& registry)
				: m_Readers(StorageReader<Component>(registry)...)
			{}

			// The number of the list's components that entity holds
			size_t Count(entt::entity entity) const
			{
				return std::apply(
					[entity](const StorageReader<Component>&... readers) {
						return (static_cast<size_t>(readers.Contains(entity)) + ...);
					},
					m_Readers);
			}
		private:
			std::tuple<StorageReader<Component>...> m_Readers;
		};

		// Checks Design/Scene.md §10's invariants 1-3 in O(n) on a scene whose state may be corrupted: the registry is
		// read only through its entity storage's live range, valid, and the contains and get of its component storages,
		// each looked up once (StorageReader), the UUID map only through find and size, and the walk marks what it
		// visited, so every corruption ends in a failure message, never in an assertion or an endless loop. Invariants
		// 4 and 5 are properties of operations, which the tests prove.
		class InvariantChecker
		{
		public:
			InvariantChecker(const entt::registry& registry, const std::unordered_map<UUID, entt::entity>& entities,
				std::span<const entt::entity> roots, std::string& failure)
				: m_Registry(registry),
				  m_Entities(entities),
				  m_Roots(roots),
				  m_Failure(failure),
				  m_IDs(registry),
				  m_Names(registry),
				  m_Relationships(registry),
				  m_Transforms(registry),
				  m_WorldTransforms(registry),
				  m_Disabled(registry),
				  m_InactiveInHierarchy(registry),
				  m_Tags(registry),
				  m_Colliders(registry)
			{}

			// Whether the invariants hold; otherwise describes the first violation found in the failure string
			bool Check()
			{
				const auto& storage = *m_Registry.storage<entt::entity>();
				m_Live = std::span<const entt::entity>(storage.data(), storage.free_list());
				if (m_Live.size() > Scene::MaxEntities)
				{
					return Fail(
						fmt::format("Invariant 1 (count): the scene holds {} entities, more than MaxEntities ({})",
							m_Live.size(), Scene::MaxEntities));
				}
				uint32_t highestIndex = 0;
				for (const entt::entity entity : m_Live)
					highestIndex = std::max(highestIndex, entt::to_entity(entity));
				m_Marks.assign(m_Live.empty() ? 0 : size_t{ highestIndex } + 1, 0);
				return CheckIdentities() && CheckLinks() && CheckRoots() && CheckForest();
			}
		private:
			// The bits that the walks note per entity index
			static constexpr uint8_t ListedMark = 1;     // In the Children of its parent
			static constexpr uint8_t RootListedMark = 2; // In the root list
			static constexpr uint8_t VisitedMark = 4;    // Reached from the roots

			// Invariant 1: core components, non-null and unique IDs, and a UUID map of exactly the live entities
			bool CheckIdentities()
			{
				for (const entt::entity entity : m_Live)
				{
					const std::string_view missing = FindMissingCoreComponent(entity);
					if (!missing.empty())
						return Fail(
							fmt::format("Invariant 1 (core components): {} has no {}", Describe(entity), missing));
					const UUID id = GetID(entity);
					if (id.IsNull())
						return Fail(fmt::format("Invariant 1 (identity): {} has a null ID", Describe(entity)));
					const auto mapped = m_Entities.find(id);
					if (mapped == m_Entities.end())
						return Fail(fmt::format("Invariant 1 (UUID map): {} is not in the UUID map", Describe(entity)));
					if (mapped->second != entity)
					{
						// The other entity may come later in this loop, so its components are not checked yet
						const entt::entity other = mapped->second;
						const IDComponent* otherID = IsLive(other) ? m_IDs.TryGet(other) : nullptr;
						if (otherID != nullptr && otherID->ID == id)
						{
							return Fail(fmt::format(
								"Invariant 1 (identity): {} has the ID of {}", Describe(entity), Describe(other)));
						}
						return Fail(
							fmt::format("Invariant 1 (UUID map): the UUID map maps the ID of {} to another entity",
								Describe(entity)));
					}
				}
				if (m_Entities.size() != m_Live.size())
				{
					return Fail(
						fmt::format("Invariant 1 (UUID map): the UUID map holds {} entries for {} live entities",
							m_Entities.size(), m_Live.size()));
				}
				return true;
			}

			// Invariant 2: c is in p's Children exactly when c's Parent is p, and nobody is listed twice
			bool CheckLinks()
			{
				for (const entt::entity entity : m_Live)
				{
					const UUID id = GetID(entity);
					for (const UUID childID : GetRelationship(entity).Children)
					{
						const entt::entity child = Find(childID);
						if (child == entt::null)
						{
							return Fail(
								fmt::format("Invariant 2 (forest): the Children of {} list {}, which is no live entity",
									Describe(entity), childID.ToString()));
						}
						const UUID childParent = GetRelationship(child).Parent;
						if (childParent != id)
						{
							return Fail(fmt::format("Invariant 2 (forest): {} is in the Children of {}, but {}",
								Describe(child), Describe(entity),
								childParent.IsNull() ? std::string("it has no parent")
													 : fmt::format("its Parent is {}", DescribeID(childParent))));
						}
						uint8_t& mark = GetMark(child);
						if ((mark & ListedMark) != 0)
						{
							return Fail(fmt::format("Invariant 2 (forest): {} is listed twice in the Children of {}",
								Describe(child), Describe(entity)));
						}
						mark |= ListedMark;
					}
				}
				for (const entt::entity entity : m_Live)
				{
					const UUID parentID = GetRelationship(entity).Parent;
					if (parentID.IsNull() || (GetMark(entity) & ListedMark) != 0)
						continue;
					if (Find(parentID) == entt::null)
					{
						return Fail(fmt::format("Invariant 2 (forest): the Parent of {} is {}, which is no live entity",
							Describe(entity), parentID.ToString()));
					}
					return Fail(fmt::format("Invariant 2 (forest): {} names the parent {}, but is not in its Children",
						Describe(entity), DescribeID(parentID)));
				}
				return true;
			}

			// Invariant 2: the root list holds exactly the entities without a parent, each once
			bool CheckRoots()
			{
				size_t parentlessCount = 0;
				for (const entt::entity entity : m_Live)
				{
					if (GetRelationship(entity).Parent.IsNull())
						parentlessCount++;
				}
				for (const entt::entity root : m_Roots)
				{
					if (!IsLive(root))
						return Fail("Invariant 2 (roots): the root list holds an entity that is not alive");
					if (!GetRelationship(root).Parent.IsNull())
					{
						return Fail(fmt::format("Invariant 2 (roots): {} is in the root list, but has the parent {}",
							Describe(root), DescribeID(GetRelationship(root).Parent)));
					}
					uint8_t& mark = GetMark(root);
					if ((mark & RootListedMark) != 0)
						return Fail(fmt::format("Invariant 2 (roots): {} is twice in the root list", Describe(root)));
					mark |= RootListedMark;
				}
				if (m_Roots.size() == parentlessCount)
					return true;
				for (const entt::entity entity : m_Live)
				{
					if (GetRelationship(entity).Parent.IsNull() && (GetMark(entity) & RootListedMark) == 0)
					{
						return Fail(fmt::format(
							"Invariant 2 (roots): {} has no parent, but is not in the root list", Describe(entity)));
					}
				}
				return Fail("Invariant 2 (roots): the root list does not match the entities without a parent");
			}

			// Invariants 2 and 3: every entity is reached from the roots, so no cycle exists, and each reached entity
			// holds the active state of §5.2 and the values that Scene owns
			bool CheckForest()
			{
				// Entities to visit with the expected state of their parent, in scene order
				struct PendingEntity
				{
					entt::entity Entity = entt::null;
					bool IsParentInactive = false;
				};
				std::vector<PendingEntity> pending;
				for (auto root = m_Roots.rbegin(); root != m_Roots.rend(); ++root)
					pending.push_back(PendingEntity{ .Entity = *root });
				size_t visitedCount = 0;
				while (!pending.empty())
				{
					const PendingEntity next = pending.back();
					pending.pop_back();
					uint8_t& mark = GetMark(next.Entity);
					if ((mark & VisitedMark) != 0)
						continue;
					mark |= VisitedMark;
					visitedCount++;

					const bool isInactive = next.IsParentInactive || m_Disabled.Contains(next.Entity);
					const bool hasInactive = m_InactiveInHierarchy.Contains(next.Entity);
					if (isInactive && !hasInactive)
					{
						return Fail(
							fmt::format("Invariant 3 (active state): {} lacks InactiveInHierarchy, but it or an "
										"ancestor is disabled",
								Describe(next.Entity)));
					}
					if (!isInactive && hasInactive)
					{
						return Fail(
							fmt::format("Invariant 3 (active state): {} has InactiveInHierarchy, but neither it "
										"nor an ancestor is disabled",
								Describe(next.Entity)));
					}
					if (!CheckValues(next.Entity))
						return false;

					const std::vector<UUID>& children = GetRelationship(next.Entity).Children;
					for (auto child = children.rbegin(); child != children.rend(); ++child)
						pending.push_back(PendingEntity{ .Entity = Find(*child), .IsParentInactive = isInactive });
				}
				if (visitedCount == m_Live.size())
					return true;
				for (const entt::entity entity : m_Live)
				{
					if ((GetMark(entity) & VisitedMark) == 0)
					{
						return Fail(fmt::format("Invariant 2 (no cycles): {} is not reached from the roots, so its "
												"ancestors form a cycle",
							Describe(entity)));
					}
				}
				return Fail("Invariant 2 (no cycles): the walk from the roots missed live entities");
			}

			// Invariant 3: at most one collider, a valid name, valid unique tags and a finite Transform whose every
			// |Scale| component is at least MinimumScale
			bool CheckValues(entt::entity entity)
			{
				const size_t colliderCount = m_Colliders.Count(entity);
				if (colliderCount > 1)
				{
					return Fail(fmt::format("Invariant 3 (colliders): {} holds {} colliders, at most one",
						Describe(entity), colliderCount));
				}
				const Result<void> name = Scene::ValidateEntityName(m_Names.TryGet(entity)->Name);
				if (!name.IsOk())
				{
					return Fail(fmt::format(
						"Invariant 3 (name): {} has an invalid name: {}", Describe(entity), name.GetError().Message));
				}
				if (const TagComponent* tags = m_Tags.TryGet(entity))
				{
					std::vector<std::string_view> sorted(tags->Tags.begin(), tags->Tags.end());
					for (const std::string_view tag : sorted)
					{
						const Result<void> valid = Scene::ValidateTag(tag);
						if (!valid.IsOk())
						{
							return Fail(fmt::format("Invariant 3 (tags): {} has an invalid tag: {}", Describe(entity),
								valid.GetError().Message));
						}
					}
					std::ranges::sort(sorted);
					const auto duplicate = std::ranges::adjacent_find(sorted);
					if (duplicate != sorted.end())
					{
						return Fail(fmt::format(
							"Invariant 3 (tags): {} lists the tag '{}' twice", Describe(entity), *duplicate));
					}
				}
				const TransformComponent& transform = *m_Transforms.TryGet(entity);
				if (!IsFinite(transform.Translation) || !IsFinite(transform.Rotation) || !IsFinite(transform.Scale))
					return Fail(fmt::format(
						"Invariant 3 (transform): {} has a Transform that is not finite", Describe(entity)));
				const glm::vec3 scale = glm::abs(transform.Scale);
				if (std::min({ scale.x, scale.y, scale.z }) < TransformComponent::MinimumScale)
				{
					return Fail(fmt::format("Invariant 3 (transform): {} has a Scale component below MinimumScale ({})",
						Describe(entity), TransformComponent::MinimumScale));
				}
				return true;
			}

			// The name of the first core component that entity lacks; empty when it has them all
			std::string_view FindMissingCoreComponent(entt::entity entity) const
			{
				if (!m_IDs.Contains(entity))
					return "IDComponent";
				if (!m_Names.Contains(entity))
					return "NameComponent";
				if (!m_Relationships.Contains(entity))
					return "RelationshipComponent";
				if (!m_Transforms.Contains(entity))
					return "TransformComponent";
				if (!m_WorldTransforms.Contains(entity))
					return "WorldTransformComponent";
				return {};
			}

			bool IsLive(entt::entity entity) const { return m_Registry.valid(entity); }
			// The live entity that the UUID map gives for id, or entt::null
			entt::entity Find(UUID id) const
			{
				const auto mapped = m_Entities.find(id);
				if (mapped == m_Entities.end() || !IsLive(mapped->second))
					return entt::null;
				return mapped->second;
			}
			// The accessors below read components that CheckIdentities found on every live entity
			UUID GetID(entt::entity entity) const { return m_IDs.TryGet(entity)->ID; }
			const RelationshipComponent& GetRelationship(entt::entity entity) const
			{
				return *m_Relationships.TryGet(entity);
			}
			// The mark of a live entity, whose index is at most the highest live index
			uint8_t& GetMark(entt::entity entity) { return m_Marks[entt::to_entity(entity)]; }

			// "'Name' (0123456789abcdef)", from whichever of the two components the entity holds. A name that breaks
			// the name rule is quoted and escaped instead ("Tab\tName", fmt's debug format), so the failure text
			// stays printable UTF-8 whatever bytes a corrupted name holds.
			std::string Describe(entt::entity entity) const
			{
				const NameComponent* name = m_Names.TryGet(entity);
				const IDComponent* id = m_IDs.TryGet(entity);
				const std::string idText = id != nullptr ? id->ID.ToString() : "<no ID>";
				if (name == nullptr)
					return fmt::format("<no name> ({})", idText);
				if (!Scene::ValidateEntityName(name->Name).IsOk())
					return fmt::format("{:?} ({})", name->Name, idText);
				return fmt::format("'{}' ({})", name->Name, idText);
			}
			// Describe for the live entity with id, else the UUID alone
			std::string DescribeID(UUID id) const
			{
				const entt::entity entity = Find(id);
				return entity == entt::null ? id.ToString() : Describe(entity);
			}

			bool Fail(std::string message)
			{
				m_Failure = std::move(message);
				return false;
			}
		private:
			const entt::registry& m_Registry;
			const std::unordered_map<UUID, entt::entity>& m_Entities;
			std::span<const entt::entity> m_Roots;
			std::string& m_Failure;
			std::span<const entt::entity> m_Live;
			std::vector<uint8_t> m_Marks; // Mark bits per entity index
			StorageReader<IDComponent> m_IDs;
			StorageReader<NameComponent> m_Names;
			StorageReader<RelationshipComponent> m_Relationships;
			StorageReader<TransformComponent> m_Transforms;
			StorageReader<WorldTransformComponent> m_WorldTransforms;
			StorageReader<DisabledComponent> m_Disabled;
			StorageReader<InactiveInHierarchyComponent> m_InactiveInHierarchy;
			StorageReader<TagComponent> m_Tags;
			ComponentCounter<ColliderComponents> m_Colliders;
		};

	}

	Scene::Scene(std::string name)
		: m_Name(std::move(name)), m_Implementation(CreateScope<Implementation>())
	{}

	// The members release everything themselves: no callback and no walk, so even a corrupted scene goes safely
	Scene::~Scene() = default;

	Result<void> Scene::ValidateEntityName(std::string_view name, std::string_view pointer, ErrorCode code)
	{
		return Utils::ValidateSceneString(name, EntityNameRule, pointer, code);
	}

	Result<void> Scene::ValidateTag(std::string_view tag, std::string_view pointer, ErrorCode code)
	{
		return Utils::ValidateSceneString(tag, TagRule, pointer, code);
	}

	Entity Scene::CreateEntity(const std::string& name, UUID uuid)
	{
		if (GetEntityCount() >= MaxEntities)
		{
			OX_CORE_ERROR("Scene '{}' holds MaxEntities ({}) entities, so entity '{}' ({}) was not created", m_Name,
				MaxEntities, name, uuid.ToString());
			return {};
		}
		const Entity entity = CreateEntityUnannounced(name, uuid, true);
		AnnounceCreatedSubtree(entity);
		return entity;
	}

	Entity Scene::FindEntityByUUID(UUID uuid) const
	{
		const entt::entity entity = Implementation::FindHandle(*this, uuid);
		if (entity == entt::null)
			return {};
		return Implementation::MakeEntity(*this, entity);
	}

	Entity Scene::FindEntityByName(std::string_view name) const
	{
		entt::entity found = entt::null;
		Implementation::WalkSceneOrder(*this, [this, name, &found](entt::entity entity) {
			if (m_Registry.get<NameComponent>(entity).Name != name)
				return Implementation::WalkAction::Continue;
			found = entity;
			return Implementation::WalkAction::Stop;
		});
		if (found == entt::null)
			return {};
		return Implementation::MakeEntity(*this, found);
	}

	Entity Scene::Resolve(const EntityHandle& handle) const
	{
		if (!m_Registry.valid(handle.Handle) || m_Registry.get<IDComponent>(handle.Handle).ID != handle.ID)
			return {};
		return Implementation::MakeEntity(*this, handle.Handle);
	}

	uint32_t Scene::GetEntityIndex(Entity entity) const
	{
		OX_CORE_ASSERT(Implementation::IsOwnEntity(*this, entity), "GetEntityIndex takes a valid entity of this scene");
		return entt::to_entity(static_cast<entt::entity>(entity));
	}

	Entity Scene::FindEntityByIndex(uint32_t index) const
	{
		using Traits = entt::entt_traits<entt::entity>;
		// The index of entt::null and beyond is no slot
		if (index >= Traits::entity_mask)
			return {};
		const entt::entity entity = Traits::construct(index, m_Registry.current(static_cast<entt::entity>(index)));
		if (!m_Registry.valid(entity))
			return {};
		return Implementation::MakeEntity(*this, entity);
	}

	std::vector<Entity> Scene::FindAllWithTag(std::string_view tag) const
	{
		std::vector<Entity> found;
		const auto* tags = m_Registry.storage<TagComponent>();
		if (tags == nullptr || tags->empty())
			return found;
		Implementation::WalkSceneOrder(*this, [this, tag, &found](entt::entity entity) {
			const TagComponent* component = m_Registry.try_get<TagComponent>(entity);
			if (component != nullptr && std::ranges::find(component->Tags, tag) != component->Tags.end())
				found.push_back(Implementation::MakeEntity(*this, entity));
			return Implementation::WalkAction::Continue;
		});
		return found;
	}

	Entity Scene::FindPrimaryCamera() const
	{
		const auto* cameras = m_Registry.storage<CameraComponent>();
		if (cameras == nullptr || cameras->empty())
			return {};
		entt::entity found = entt::null;
		Implementation::WalkSceneOrder(*this, [this, &found](entt::entity entity) {
			// Below an inactive entity everything is inactive too
			if (m_Registry.all_of<InactiveInHierarchyComponent>(entity))
				return Implementation::WalkAction::SkipChildren;
			const CameraComponent* camera = m_Registry.try_get<CameraComponent>(entity);
			if (camera == nullptr || !camera->Primary)
				return Implementation::WalkAction::Continue;
			found = entity;
			return Implementation::WalkAction::Stop;
		});
		if (found == entt::null)
			return {};
		return Implementation::MakeEntity(*this, found);
	}

	size_t Scene::GetEntityCount() const
	{
		return m_Registry.storage<entt::entity>()->free_list();
	}

	bool Scene::CheckInvariants(std::string& failure) const
	{
		InvariantChecker checker(m_Registry, m_Implementation->Entities, m_Implementation->Roots.GetRoots(), failure);
		return checker.Check();
	}

	Entity Scene::FindFirstActiveWith(entt::id_type storage) const
	{
		const entt::sparse_set* pool = m_Registry.storage(storage);
		if (pool == nullptr || pool->empty())
			return {};
		entt::entity found = entt::null;
		Implementation::WalkSceneOrder(*this, [this, pool, &found](entt::entity entity) {
			// Below an inactive entity everything is inactive too
			if (m_Registry.all_of<InactiveInHierarchyComponent>(entity))
				return Implementation::WalkAction::SkipChildren;
			if (!pool->contains(entity))
				return Implementation::WalkAction::Continue;
			found = entity;
			return Implementation::WalkAction::Stop;
		});
		if (found == entt::null)
			return {};
		return Implementation::MakeEntity(*this, found);
	}

	Entity Scene::CreateEntityUnannounced(const std::string& name, UUID uuid, bool active)
	{
		Implementation& implementation = *m_Implementation;
		OX_CORE_ASSERT(implementation.TraversalDepth == 0,
			"Entity '{}' is created inside a scene-order walk, whose visitor must not create entities", name);
		OX_CORE_ASSERT(
			ValidateEntityName(name).IsOk(), "'{}' is no valid entity name (Scene::ValidateEntityName)", name);
		OX_CORE_ASSERT(!uuid.IsNull(), "Entity '{}' needs a non-null UUID", name);
		OX_CORE_ASSERT(!implementation.Entities.contains(uuid), "UUID {} of entity '{}' is in use in scene '{}'",
			uuid.ToString(), name, m_Name);

		const entt::entity entity = m_Registry.create();
		m_Registry.emplace<IDComponent>(entity, uuid);
		m_Registry.emplace<NameComponent>(entity, name);
		m_Registry.emplace<RelationshipComponent>(entity);
		m_Registry.emplace<TransformComponent>(entity);
		m_Registry.emplace<WorldTransformComponent>(entity);
		if (!active)
		{
			// As a root its state is its own flag; AnnounceCreatedSubtree brings in the parent's
			m_Registry.emplace<DisabledComponent>(entity);
			m_Registry.emplace<InactiveInHierarchyComponent>(entity);
		}
		implementation.Roots.Insert(implementation.Roots.GetSize(), entity);
		implementation.Entities.emplace(uuid, entity);
		implementation.Unannounced.push(entity);
		return Entity(entity, this);
	}

	void Scene::AnnounceCreatedSubtree(Entity root)
	{
		OX_CORE_ASSERT(
			Implementation::IsOwnEntity(*this, root), "AnnounceCreatedSubtree takes a valid entity of this scene");
		Implementation& implementation = *m_Implementation;
		OX_CORE_ASSERT(implementation.Unannounced.contains(root), "Entity {} was announced already",
			m_Registry.get<IDComponent>(root).ID.ToString());

		// One parent lookup serves the active state and the world transforms, both of which root's parent seeds
		const entt::entity parent = Implementation::GetParentHandle(*this, root);
		Implementation::InitializeActiveState(*this, root, parent);
		std::vector<Implementation::PendingChild> pendingChildren;
		if (parent == entt::null)
		{
			Implementation::UpdateSubtreeWorldTransforms(*this, root, nullptr, pendingChildren);
		}
		else
		{
			// The parent's stored matrix may be stale; ComputeWorldTransform is always current
			const glm::mat4 parentWorld = ComputeWorldTransform(Entity(parent, this));
			Implementation::UpdateSubtreeWorldTransforms(*this, root, &parentWorld, pendingChildren);
		}

		// The marks go before the observer hears of the subtree, in scene order; a leaf needs no list
		std::vector<Entity> created;
		std::span<const Entity> announced(&root, 1);
		if (m_Registry.get<RelationshipComponent>(root).Children.empty())
		{
			implementation.Unannounced.remove(root);
		}
		else
		{
			std::vector<entt::entity> pending;
			Implementation::WalkSubtree(*this, root, pending, [this, &implementation, &created](entt::entity entity) {
				implementation.Unannounced.remove(entity);
				created.push_back(Entity(entity, this));
				return Implementation::WalkAction::Continue;
			});
			announced = created;
		}
		const size_t queuedBefore = implementation.Requests.size();
		Implementation::Notify(*this,
			Implementation::Notification{
				.Kind = Implementation::NotificationKind::EntitiesCreated, .Entities = announced });
		Implementation::FlushCallbackRequests(*this, queuedBefore);
	}

}
