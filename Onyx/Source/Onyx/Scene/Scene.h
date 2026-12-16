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
	// (an invalid or foreign Entity, though SetParent returns InvalidArgument for an entity of another scene, a null
	// or reused UUID, an invalid name or tag from C++); data problems return Result or fill ReadDiagnostics (§11).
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
		// OnEntitiesCreated, then the end-of-call flush. Asserts a valid name and a non-null UUID unused in this scene,
		// so a caller that draws uuid from a generator draws again while the drawn UUID is in use (§7). Immediate even
		// while deferring. At MaxEntities: an invalid Entity and one error log that names MaxEntities.
		// The end-of-call flush (§5.3), which SetParent, Instantiate, DuplicateEntity and InstantiateModel end with
		// too: the scene holds its own deferral level during every observer callback, so requests that callbacks make
		// are queued, and a creating or reparenting call ends with one FlushStructuralChanges, which applies the whole
		// FIFO in order, only when its own callbacks queued requests and no deferral level is held. A call that
		// notified nobody never flushes, and neither do Entity::AddComponent and AddTag.
		Entity CreateEntity(const std::string& name, UUID uuid);
		// Destroys entity and its subtree, children first (§5.3); queued while deferring; repeats and an entity that
		// is already gone at the flush are no-ops
		void DestroyEntity(Entity entity);
		// A copy of prefab's template under parent (invalid: a root), all-or-nothing (§7): fresh UUIDs from
		// options.Generator in template scene order (options.RootID, when set, for the root), or the template's own
		// with options.PreserveUUIDs; internal references remapped; root overrides applied; the entities built
		// silently, with no callback and no flush; then one OnEntitiesCreated and the end-of-call flush (CreateEntity).
		// A drawn UUID that is in use in this scene, equals options.RootID or was drawn earlier in the same call is
		// drawn again, since every UUID is drawn before any entity exists, so no collision reaches CreateEntity's
		// assert and a given scene and generator state give one result. Returns the root, or an invalid Entity and one
		// error log when the copy would exceed MaxEntities (naming it) or parent is being destroyed (its destruction is
		// being applied, inside OnEntitiesDestroying). Immediate even while deferring. Asserts a valid parent of this
		// scene and the option rules of InstantiateOptions.
		Entity Instantiate(const Prefab& prefab, Entity parent, const InstantiateOptions& options);
		// The same copy of entity's own subtree, placed right after entity under its parent, names kept (§7): fresh
		// UUIDs from options.Generator (options.RootID for the root when set), drawn again as for Instantiate, within
		// the call too; options.SiblingIndex is ignored and PreserveUUIDs must be false. Built silently, then one
		// OnEntitiesCreated and the end-of-call flush, as for Instantiate. Returns the new root, or an invalid Entity
		// and one error log at MaxEntities or when entity's parent is being destroyed, as for Instantiate.
		Entity DuplicateEntity(Entity entity, const InstantiateOptions& options);
		// A root named rootName (the caller's name, else the model file's stem; never ModelData::Name) with an
		// identity transform under parent, and one entity per node beneath it in node order (§8); UUIDs (drawn again
		// as for Instantiate, within the call too), overrides, the silent build, notification, the end-of-call flush,
		// capacity and the refusal of a parent that is being destroyed as for Instantiate. model is data, so each of
		// its records is checked again and never asserted on (ModelInstantiation.h): a name that ValidateEntityName
		// rejects becomes "Node <i>", i being the node's index in ModelData, and light and camera values outside the
		// component rules are clamped, with one warning per clamped record naming the node. Asserts a valid rootName
		// and the node tree, which the .oxmodel reader guarantees: a Parent that is no earlier node is a programmer's
		// ModelData, whose node goes under the root where asserts are compiled out (§8).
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

		// Moves child under parent (a default Entity makes it a root; a stale handle asserts) at siblingIndex, clamped
		// to the sibling count (within one parent: the index after removal). With keepWorldTransform, child's local
		// transform becomes Decompose(inverse(newParentWorld) · oldWorld) (§5.1); a dropped shear logs one warning
		// naming child and the nearest non-uniformly scaled ancestor, searched on the new parent's chain first, then on
		// the old one, since keep-world shear can come from either, and the call still succeeds. When child's world
		// matrix, the new parent's or the relative matrix is not finite (products of valid scales can overflow), child
		// keeps its local transform instead, with one warning naming child, since its world transform cannot be kept,
		// and the call still succeeds and relinks. A move within one parent only reorders, without keep-world
		// decomposition. Then active state is refreshed, its flips are reported, the observer gets OnParentChanged, and
		// the end-of-call flush follows (CreateEntity). A call that changes nothing (the same parent and position) is a
		// no-op without callbacks. The only relationship mutator; immediate. Costs: the cycle check O(min(depth of the
		// new parent, size of child's subtree)); unlinking and inserting O(1) amortized at the back of a parent's
		// children and at either end of the roots, else O(siblings); keepWorldTransform O(depth of child + depth of the
		// new parent); child's subtree is walked only when its active state flips. InvalidArgument for a cycle (parent
		// in child's subtree), an entity of another scene, or a child or parent whose destruction is being applied
		// (inside OnEntitiesDestroying); asserts a valid child.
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
		// Whether a deferral level is held, the one that the scene holds itself during every observer callback included
		// (§5.3)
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
		// Whether entity's destruction is being applied: it belongs to the batch of the running OnEntitiesDestroying
		// (§5.3). SetParent refuses such a child or parent, and Instantiate, DuplicateEntity and InstantiateModel such
		// a parent, so nothing is attached to an entity about to go (Scene.md §5, §7).
		bool IsDying(Entity entity) const;
	private:
		// The UUID map, roots, request FIFO, deferral depths, observer, traversal guard and the unannounced and dying
		// marks (Internal/Core/SceneImplementation.h)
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
