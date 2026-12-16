#include "oxpch.h"

#include "Onyx/Scene/SceneSerializer.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Internal/Serialization/SceneDocumentReader.h"
#include "Onyx/Scene/SceneMigrations.h"

#include <string>
#include <utility>
#include <vector>

// The canonical writer of Design/Scene.md §6 and the entry to its strict reader (Internal/Serialization). Objects are
// nlohmann's sorted maps, so every key comes out in ordinal order and WriteJSON makes the canonical text (Arch §8.2).
namespace Onyx {

	namespace {

		// {Entities, FormatVersion, Name, Type} around entities
		JSON MakeDocument(JSON entities, const std::string& name, const DocumentMigrations& migrations)
		{
			OX_CORE_ASSERT(migrations.CurrentVersion == SceneFormatVersion,
				"The {} table writes version {}, but SceneFormatVersion is {}", migrations.Type,
				migrations.CurrentVersion, SceneFormatVersion);
			JSON document = JSON::object();
			document["Entities"] = std::move(entities);
			document["FormatVersion"] = SceneFormatVersion;
			document["Name"] = name;
			document["Type"] = std::string(migrations.Type);
			return document;
		}

	}

	JSON SceneSerializer::Serialize(const Scene& scene)
	{
		JSON entities = JSON::array();
		scene.ForEachInSceneOrder([&entities](Entity entity) { entities.push_back(SerializeEntity(entity)); });
		return MakeDocument(std::move(entities), scene.GetName(), GetSceneMigrations());
	}

	JSON SceneSerializer::SerializeEntity(Entity entity)
	{
		OX_CORE_ASSERT(entity.IsValid(), "SerializeEntity takes a valid entity");
		// Keys are added in ordinal order, the order of nlohmann's object map, so each one lands at the end in O(1);
		// the descriptors come in that order too
		JSON components(JSON::value_t::object);
		JSON::object_t& componentMembers = components.get_ref<JSON::object_t&>();
		for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
		{
			if (descriptor.Has(entity))
				componentMembers.emplace_hint(componentMembers.end(), descriptor.Name, descriptor.ToJSON(entity));
		}
		const Entity parent = entity.GetParent();

		JSON object(JSON::value_t::object);
		JSON::object_t& members = object.get_ref<JSON::object_t&>();
		members.emplace_hint(members.end(), "Active", entity.IsActive());
		members.emplace_hint(members.end(), "Components", std::move(components));
		members.emplace_hint(members.end(), "ID", entity.GetUUID().ToString());
		members.emplace_hint(members.end(), "Name", entity.GetName());
		members.emplace_hint(
			members.end(), "Parent", parent.IsValid() ? JSON(parent.GetUUID().ToString()) : JSON(nullptr));
		return object;
	}

	JSON SceneSerializer::SerializeSubtree(Entity root)
	{
		OX_CORE_ASSERT(root.IsValid(), "SerializeSubtree takes a valid entity");
		const Scene& scene = *root.GetScene();

		// Scene order within the subtree is its pre-order: a stack of the entities still to write, each entity's
		// children pushed in reverse so that the first child comes out next. Iterative, so depth costs no stack.
		JSON entities = JSON::array();
		std::vector<Entity> pending = { root };
		while (!pending.empty())
		{
			const Entity entity = pending.back();
			pending.pop_back();
			JSON object = SerializeEntity(entity);
			if (entity == root)
				object["Parent"] = nullptr;
			entities.push_back(std::move(object));

			const std::vector<Entity> children = scene.GetChildren(entity);
			pending.insert(pending.end(), children.rbegin(), children.rend());
		}
		return MakeDocument(std::move(entities), root.GetName(), GetPrefabMigrations());
	}

	Result<Scope<Scene>> SceneSerializer::Deserialize(const JSON& document, SceneReadContext& context)
	{
		return Utils::SceneDocumentReader::Read(document, context);
	}

}
