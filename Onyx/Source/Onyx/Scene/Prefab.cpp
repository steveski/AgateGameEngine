#include "oxpch.h"

#include "Onyx/Scene/Prefab.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Internal/Serialization/EntityReferenceRemapper.h"
#include "Onyx/Scene/Internal/Serialization/InstanceCreation.h"
#include "Onyx/Scene/Internal/Serialization/SceneDocumentReader.h"
#include "Onyx/Scene/SceneSerializer.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Prefabs, duplication and undo restore (Design/Scene.md §7): Prefab::Load validates a Prefab document into a private
// template scene, and Scene::Instantiate and DuplicateEntity copy one subtree in the steps of §7: checks, UUIDs, a
// silent build (CreateEntityUnannounced, SetParent and descriptor copies, which no callback reports while the entities
// are unannounced), the remap, the root overrides and one announcement (AnnounceCreatedSubtree).
namespace Onyx {

	namespace {

		constexpr size_t NoParent = std::numeric_limits<size_t>::max();

		// One entity of a subtree to copy
		struct SubtreeEntity
		{
			Entity Original = {};
			size_t ParentIndex = NoParent; // Its parent's index in the subtree order; NoParent for the subtree's root
		};

		// root's subtree in scene order: root, then each child's subtree in sibling order. Iterative, so a deep chain
		// costs no stack (Scene.md S4).
		std::vector<SubtreeEntity> CollectSubtree(const Scene& scene, Entity root)
		{
			std::vector<SubtreeEntity> subtree;
			std::vector<SubtreeEntity> pending = { SubtreeEntity{ .Original = root } };
			while (!pending.empty())
			{
				const SubtreeEntity current = pending.back();
				pending.pop_back();
				const size_t index = subtree.size();
				subtree.push_back(current);
				// Pushed last to first, so the first child comes next
				const std::vector<Entity> children = scene.GetChildren(current.Original);
				for (auto child = children.rbegin(); child != children.rend(); ++child)
					pending.push_back(SubtreeEntity{ .Original = *child, .ParentIndex = index });
			}
			return subtree;
		}

		// Steps (3) and (4) of §7, silently: each entity of subtree is created by createUnannounced with its original's
		// name and own Active flag and the UUID at its index, linked at once (the root under parent at siblingIndex,
		// every other entity at the back of its parent's copy, so siblings keep their order and each link moves the
		// newest root, an O(1) unlink) and given a copy of each of the original's components through its descriptor.
		// Returns the copies in subtree order.
		template<typename CreateFunction>
		std::vector<Entity> BuildCopy(Scene& scene, std::span<const SubtreeEntity> subtree, std::span<const UUID> uuids,
			Entity parent, uint32_t siblingIndex, const CreateFunction& createUnannounced)
		{
			const std::span<const ComponentDescriptor> descriptors = ComponentRegistry::GetAll();
			std::vector<Entity> copies;
			copies.reserve(subtree.size());
			for (size_t index = 0; index < subtree.size(); index++)
			{
				const SubtreeEntity& entry = subtree[index];
				// A copy of the name: the original may live in this scene, whose storage the creation may grow
				const std::string name = entry.Original.GetName();
				const Entity copy = createUnannounced(name, uuids[index], entry.Original.IsActive());
				const bool isRoot = entry.ParentIndex == NoParent;
				const Entity copyParent = isRoot ? parent : copies[entry.ParentIndex];
				OX_CORE_VERIFY(
					scene.SetParent(copy, copyParent, false, isRoot ? siblingIndex : Scene::AppendSibling).IsOk(),
					"Linking the copy {} of entity {} failed", uuids[index].ToString(),
					entry.Original.GetUUID().ToString());
				for (const ComponentDescriptor& descriptor : descriptors)
				{
					if (descriptor.Has(entry.Original))
						descriptor.Copy(entry.Original, copy);
				}
				copies.push_back(copy);
			}
			return copies;
		}

		// Step (5) of §7: every reference into the subtree follows the copy, the Script.Fields entries that
		// resolveFieldType types as Entity included; references outside the subtree are kept
		void RemapCopy(std::span<const SubtreeEntity> subtree, std::span<const UUID> uuids,
			std::span<const Entity> copies, const ScriptFieldTypeResolver& resolveFieldType)
		{
			Utils::EntityReferenceRemapper remapper;
			for (size_t index = 0; index < subtree.size(); index++)
				remapper.Add(subtree[index].Original.GetUUID(), uuids[index]);
			for (const Entity copy : copies)
				remapper.RemapComponents(copy, resolveFieldType);
		}

	}

	Prefab::Prefab(ConstructionKey, Scope<Scene> templateScene)
		: m_Template(std::move(templateScene))
	{
		OX_CORE_ASSERT(m_Template != nullptr, "A prefab takes a template scene");
		OX_CORE_ASSERT(!m_Template->IsDeferring(), "A prefab's template scene defers nothing");
		const std::vector<Entity> roots = m_Template->GetRootEntities();
		OX_CORE_ASSERT(roots.size() == 1, "A prefab's template scene holds exactly one root, not {}", roots.size());
		m_RootID = roots.front().GetUUID();
		m_Name = roots.front().GetName();
	}

	Result<Ref<const Prefab>> Prefab::Load(const JSON& document, SceneReadContext& context)
	{
		Result<Scope<Scene>> scene =
			Utils::SceneDocumentReader::Read(document, context, Utils::SceneDocumentReader::DocumentKind::Prefab);
		if (!scene.IsOk())
			return scene.GetError();
		Ref<const Prefab> prefab = CreateRef<Prefab>(ConstructionKey(), std::move(scene).GetValue());
		return prefab;
	}

	size_t Prefab::GetEntityCount() const
	{
		return m_Template->GetEntityCount();
	}

	Entity Scene::Instantiate(const Prefab& prefab, Entity parent, const InstantiateOptions& options)
	{
		OX_CORE_ASSERT(parent.GetScene() == nullptr || (parent.GetScene() == this && parent.IsValid()),
			"Instantiate takes a live parent of this scene, or a default Entity for a root");
		OX_CORE_ASSERT(options.PreserveUUIDs != (options.Generator != nullptr),
			"InstantiateOptions takes exactly one UUID source: Generator, or PreserveUUIDs");
		OX_CORE_ASSERT(!options.PreserveUUIDs || options.RootID.IsNull(), "RootID must be null with PreserveUUIDs");
		OX_CORE_ASSERT(options.RootID.IsNull() || !FindEntityByUUID(options.RootID).IsValid(),
			"RootID {} is in use in scene '{}'", options.RootID.ToString(), m_Name);

		// Step (1): all or nothing
		constexpr std::string_view Kind = "a copy of prefab";
		if (parent.IsValid() && IsDying(parent))
		{
			Utils::LogDyingParentRefusal(*this, Kind, prefab.GetName(), parent);
			return {};
		}
		const Scene& templateScene = *prefab.m_Template;
		if (!Utils::CheckInstanceCapacity(*this, templateScene.GetEntityCount(), Kind, prefab.GetName()))
			return {};

		// Step (2): the UUIDs in template scene order, root first
		const std::vector<SubtreeEntity> subtree =
			CollectSubtree(templateScene, templateScene.FindEntityByUUID(prefab.m_RootID));
		std::vector<UUID> uuids;
		if (options.PreserveUUIDs)
		{
			uuids.reserve(subtree.size());
			for (const SubtreeEntity& entry : subtree)
			{
				const UUID uuid = entry.Original.GetUUID();
				OX_CORE_ASSERT(!FindEntityByUUID(uuid).IsValid(),
					"PreserveUUIDs keeps the template's UUID {}, which is in use in scene '{}'", uuid.ToString(),
					m_Name);
				uuids.push_back(uuid);
			}
		}
		else
			uuids = Utils::DrawInstanceUUIDs(*this, subtree.size(), options);

		// Steps (3) to (6), silently; an undo restore keeps every UUID, so nothing needs remapping
		const std::vector<Entity> copies = BuildCopy(*this, subtree, uuids, parent, options.SiblingIndex,
			[this](const std::string& name, UUID uuid, bool active) {
				return CreateEntityUnannounced(name, uuid, active);
			});
		if (!options.PreserveUUIDs)
			RemapCopy(subtree, uuids, copies, options.ResolveScriptFieldType);
		const Entity root = copies.front();
		Utils::ApplyRootOverrides(root, options);

		// Steps (7) and (8): active state and world transforms, one OnEntitiesCreated, the end-of-call flush
		AnnounceCreatedSubtree(root);
		return root;
	}

	Entity Scene::DuplicateEntity(Entity entity, const InstantiateOptions& options)
	{
		OX_CORE_ASSERT(
			entity.GetScene() == this && entity.IsValid(), "DuplicateEntity takes a live entity of this scene");
		OX_CORE_ASSERT(!options.PreserveUUIDs && options.Generator != nullptr,
			"DuplicateEntity draws fresh UUIDs from options.Generator; PreserveUUIDs must be false");
		OX_CORE_ASSERT(options.RootID.IsNull() || !FindEntityByUUID(options.RootID).IsValid(),
			"RootID {} is in use in scene '{}'", options.RootID.ToString(), m_Name);

		constexpr std::string_view Kind = "a duplicate of";
		const Entity parent = entity.GetParent();
		if (parent.IsValid() && IsDying(parent))
		{
			Utils::LogDyingParentRefusal(*this, Kind, entity.GetName(), parent);
			return {};
		}
		const std::vector<SubtreeEntity> subtree = CollectSubtree(*this, entity);
		if (!Utils::CheckInstanceCapacity(*this, subtree.size(), Kind, entity.GetName()))
			return {};

		const std::vector<UUID> uuids = Utils::DrawInstanceUUIDs(*this, subtree.size(), options);
		// Right after entity among its siblings, so options.SiblingIndex does not apply
		const uint32_t siblingIndex = GetSiblingIndex(entity) + 1;
		const std::vector<Entity> copies = BuildCopy(
			*this, subtree, uuids, parent, siblingIndex, [this](const std::string& name, UUID uuid, bool active) {
				return CreateEntityUnannounced(name, uuid, active);
			});
		RemapCopy(subtree, uuids, copies, options.ResolveScriptFieldType);
		const Entity root = copies.front();
		Utils::ApplyRootOverrides(root, options);
		AnnounceCreatedSubtree(root);
		return root;
	}

}
