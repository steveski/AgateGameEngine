#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"

#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The scene (Design/Scene.md §5): entities, hierarchy, scene order, world transforms, active state, tags and the
// structural-change queue. Hierarchy and transform code (Hierarchy.cpp, TransformSystem.cpp) is iterative, so depth
// never depends on the stack (§11).
namespace Onyx {

	class Prefab;
	class SceneObserver;
	struct InstantiateOptions;
	struct ModelData;

	// One scene: an EnTT registry, the UUID map (lookups only), the ordered roots, the request FIFO, the deferral depth
	// and the observer. Scene order is the depth-first pre-order from the roots with siblings in Children order (Arch
	// §10.2); it depends on the hierarchy only, never on EnTT ids, and every deterministic walk uses it (Arch §14).
	// Not copyable or movable (copies go through JSON, Arch D5); the main thread owns it (Arch §6), and separate scenes
	// share no mutable state, so tools and tests may use them on separate threads. Asserts cover programmer errors
	// (an invalid or foreign Entity, a null or reused UUID, an invalid name or tag from C++); data problems return
	// Result or fill ReadDiagnostics (§11).
	class Scene
	{
	public:
		// Live entities per scene; below EnTT's 20 index bits
		static constexpr uint32_t MaxEntities = 1'000'000;
		// Requests one flush applies; the rest wait for the next flush, with one error log that names this cap (§5.3)
		static constexpr uint32_t MaxRequestsPerFlush = 65'536;
		// The sibling index that appends after the last sibling
		static constexpr uint32_t AppendSibling = std::numeric_limits<uint32_t>::max();

		// An empty scene named name (the document's Name)
		explicit Scene(std::string name = "Untitled");
		// Destroys every entity and notifies nobody: the runtime tears its systems down first
		~Scene();

		Scene(const Scene&) = delete;
		Scene& operator=(const Scene&) = delete;
		Scene(Scene&&) = delete;
		Scene& operator=(Scene&&) = delete;

		// Entity names: 1-256 Unicode code points of valid UTF-8 without control characters (Arch D39). Tags: 1-64 code
		// points, same alphabet. Failures carry code (the caller's, Arch D33: InvalidArgument for commands and Lua,
		// ParseError for documents), pointer (the caller's JSON Pointer) and a message naming the rule. Pure; any
		// thread.
		static Result<void> ValidateEntityName(
			std::string_view name, std::string_view pointer = {}, ErrorCode code = ErrorCode::InvalidArgument);
		static Result<void> ValidateTag(
			std::string_view tag, std::string_view pointer = {}, ErrorCode code = ErrorCode::InvalidArgument);

		// An active root after the last root, with ID, Name, Relationship, Transform and WorldTransform; one
		// OnEntitiesCreated. Asserts a valid name and a non-null UUID unused in this scene, so a caller that draws uuid
		// from a generator draws again while the drawn UUID is in use (§7). Immediate even while deferring. At
		// MaxEntities: an invalid Entity and one error log that names MaxEntities.
		Entity CreateEntity(const std::string& name, UUID uuid);
		// Destroys entity and its subtree, children first (§5.3); queued while deferring; repeats and an entity that
		// is already gone at the flush are no-ops
		void DestroyEntity(Entity entity);
		// A copy of prefab's template under parent (invalid: a root), all-or-nothing (§7): fresh UUIDs from
		// options.Generator in template scene order (options.RootID, when set, for the root), or the template's own
		// with options.PreserveUUIDs; internal references remapped; root overrides applied; then one
		// OnEntitiesCreated. A drawn UUID that is in use in this scene or equals options.RootID is drawn again, so no
		// collision reaches CreateEntity's assert and a given scene and generator state give one result. Returns the
		// root, or an invalid Entity and one error log that names MaxEntities when the copy would exceed it. Immediate
		// even while deferring. Asserts a valid parent of this scene and the option rules of InstantiateOptions.
		Entity Instantiate(const Prefab& prefab, Entity parent, const InstantiateOptions& options);
		// The same copy of entity's own subtree, placed right after entity under its parent, names kept (§7): fresh
		// UUIDs from options.Generator (options.RootID for the root when set), drawn again as for Instantiate;
		// options.SiblingIndex is ignored and PreserveUUIDs must be false. Returns the new root, or an invalid Entity
		// and one error log at MaxEntities.
		Entity DuplicateEntity(Entity entity, const InstantiateOptions& options);
		// A root named rootName (the caller's name, else the model file's stem; never ModelData::Name) with an
		// identity transform under parent, and one entity per node beneath it in node order (§8); UUIDs (drawn again
		// as for Instantiate), overrides, notification and capacity as for Instantiate. Asserts a valid rootName.
		Entity InstantiateModel(
			const ModelData& model, const std::string& rootName, Entity parent, const InstantiateOptions& options);

		// The entity with uuid, or an invalid Entity
		Entity FindEntityByUUID(UUID uuid) const;
		// The first entity in scene order named exactly name, or an invalid Entity
		Entity FindEntityByName(std::string_view name) const;
		// The entity of handle while its EnTT index, version and UUID all match, else an invalid Entity
		Entity Resolve(const EntityHandle& handle) const;
		// The EnTT entity index of entity (entt::to_entity); ObjectData.EntityID = index + 1 (Arch §13.3). An index
		// is recycled after a destruction, so pickers map indices to UUIDs with the table captured when they rendered.
		uint32_t GetEntityIndex(Entity entity) const;
		// The live entity whose EnTT index is index, or an invalid Entity for a free or out-of-range slot
		Entity FindEntityByIndex(uint32_t index) const;
		// Every entity whose TagComponent lists tag, in scene order
		std::vector<Entity> FindAllWithTag(std::string_view tag) const;
		// The first active-in-hierarchy CameraComponent with Primary set, in scene order: the game camera
		Entity FindPrimaryCamera() const;
		// The first active-in-hierarchy entity with T in scene order (Environment, PostProcess, AudioListener: the
		// first active one wins), or an invalid Entity
		template<typename T>
		Entity FindFirstActive() const
		{
			static_assert(ContainsComponent<T>(AllComponents{}), "FindFirstActive takes a component of AllComponents");
			return FindFirstActiveWith(entt::type_hash<T>::value());
		}

		// Every entity in scene order
		std::vector<Entity> GetSceneOrder() const;
		// Calls callback(Entity) for every entity that has all of C (every entity without C), in scene order. The
		// callback must not create, destroy or reparent entities (asserted); requests queued by a deferring scene are
		// fine.
		template<typename... C, typename F>
		void ForEachInSceneOrder(F&& callback) const
		{
			VisitSceneOrder([&callback](Entity entity) {
				if ((entity.HasComponent<C>() && ...))
					callback(entity);
			});
		}
		// An EnTT view of the entities that have every C and none of the excluded types (entt::exclude<...>), in
		// unspecified order: for order-free work only (Arch §14). No structural change inside the loop (§2).
		template<typename... C, typename... Excluded>
		auto GetAllEntitiesWith(entt::exclude_t<Excluded...> excluded = entt::exclude_t{})
		{
			static_assert(sizeof...(C) > 0, "GetAllEntitiesWith takes at least one component");
			return m_Registry.view<C...>(excluded);
		}
		template<typename... C, typename... Excluded>
		auto GetAllEntitiesWith(entt::exclude_t<Excluded...> excluded = entt::exclude_t{}) const
		{
			static_assert(sizeof...(C) > 0, "GetAllEntitiesWith takes at least one component");
			return m_Registry.view<C...>(excluded);
		}
		// The number of live entities, queued destructions included
		size_t GetEntityCount() const;

		// Moves child under parent (invalid: makes it a root) at siblingIndex, clamped to the sibling count (within one
		// parent: the index after removal). With keepWorldTransform, child's local transform becomes
		// Decompose(inverse(newParentWorld) · oldWorld) (§5.1); a dropped shear logs one warning naming child and the
		// nearest non-uniformly scaled ancestor, searched on the new parent's chain first, then on the old one, since
		// keep-world shear can come from either, and the call still succeeds. Then active state is refreshed and the
		// observer gets OnParentChanged. The only relationship mutator; immediate. Costs O(depth of child + depth of
		// the new parent) and walks child's subtree only when its active state flips. InvalidArgument for a cycle
		// (parent in child's subtree) or an entity of another scene; asserts a valid child.
		Result<void> SetParent(
			Entity child, Entity parent, bool keepWorldTransform, uint32_t siblingIndex = AppendSibling);
		// The children of entity in sibling order
		std::vector<Entity> GetChildren(Entity entity) const;
		// The roots in sibling order
		std::vector<Entity> GetRootEntities() const;
		// The position of entity among its siblings (the roots for a root)
		uint32_t GetSiblingIndex(Entity entity) const;
		// Whether ancestor is a proper ancestor of entity: false for entity itself
		bool IsDescendantOf(Entity entity, Entity ancestor) const;

		// Sets entity's own Active flag (DisabledComponent), refreshes InactiveInHierarchyComponent over its subtree
		// and reports the flipped entities to OnActiveInHierarchyChanged in scene order (§5.2). Applied at once, or
		// queued while deferring and applied at the flush in request order (§5.3): the last request wins, and every
		// applied request that changes the flag reports its own flips. A request that finds the flag already equal,
		// or the entity gone at the flush, is a no-op.
		void SetActive(Entity entity, bool active);

		// Recomputes every WorldTransformComponent, parents first
		void UpdateWorldTransforms();
		// Recomputes the subtree of root, whose parent's stored matrix must be current; parents first
		void UpdateWorldTransforms(Entity root);
		// ParentWorld · T · R · S of entity from its ancestors' local transforms: always current, O(depth)
		glm::mat4 ComputeWorldTransform(Entity entity) const;

		// Enters one level of deferral: until the outermost EndDeferral, DestroyEntity, RemoveComponent,
		// ReplaceComponent and SetActive only queue (§5.3). Nestable. Edit scenes never defer.
		void BeginDeferral();
		// Leaves one level; asserts a matching BeginDeferral. Applies nothing: the owner flushes.
		void EndDeferral();
		// Whether a deferral level is held
		bool IsDeferring() const;
		// Applies the queued requests in request order (§5.3), requests made by observer callbacks included, up to
		// MaxRequestsPerFlush; the rest stay queued with one error log that names MaxRequestsPerFlush. Asserts
		// !IsDeferring().
		void FlushStructuralChanges();
		// Attaches observer (not owned; nullptr detaches), which receives every later structural change. Asserts
		// !IsDeferring().
		void SetObserver(SceneObserver* observer);

		// Checks the invariants of §10 in O(n) for tests; on a violation returns false and describes it in failure
		bool CheckInvariants(std::string& failure) const;
		// The document's Name
		const std::string& GetName() const { return m_Name; }
		void SetName(const std::string& name) { m_Name = name; }
	private:
		// FindFirstActive<T>'s non-template half: storage is the EnTT storage id of T
		Entity FindFirstActiveWith(entt::id_type storage) const;
		// Calls visitor for every entity in scene order; asserts that the visit creates, destroys and reparents nothing
		void VisitSceneOrder(const std::function<void(Entity)>& visitor) const;
		// For Instantiate, DuplicateEntity and InstantiateModel: CreateEntity with the given own Active flag and no
		// notification of any kind until AnnounceCreatedSubtree; capacity is the caller's check
		Entity CreateEntityUnannounced(const std::string& name, UUID uuid, bool active);
		// Ends the silent creation of root's subtree: refreshes its active state and world transforms, then one
		// OnEntitiesCreated with the subtree in scene order
		void AnnounceCreatedSubtree(Entity root);
	private:
		// The UUID map, roots, request FIFO, deferral depth, observer and traversal guard (Scene.cpp)
		struct Implementation;

		entt::registry m_Registry;
		std::string m_Name;
		Scope<Implementation> m_Implementation;

		friend class Entity;
	};

	// Holds one deferral level of scene for its lifetime (Scene::BeginDeferral, EndDeferral); the owner flushes after
	// it ends. Not copyable or movable.
	class DeferralScope
	{
	public:
		explicit DeferralScope(Scene& scene)
			: m_Scene(scene)
		{
			m_Scene.BeginDeferral();
		}
		~DeferralScope() { m_Scene.EndDeferral(); }

		DeferralScope(const DeferralScope&) = delete;
		DeferralScope& operator=(const DeferralScope&) = delete;
		DeferralScope(DeferralScope&&) = delete;
		DeferralScope& operator=(DeferralScope&&) = delete;
	private:
		Scene& m_Scene;
	};

}
