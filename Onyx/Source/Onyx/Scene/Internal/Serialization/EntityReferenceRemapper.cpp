#include "oxpch.h"

#include "Onyx/Scene/Internal/Serialization/EntityReferenceRemapper.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The member of field within instance (Core.md §2.6: generic code reaches members through Offset and Kind)
		void* GetMember(void* instance, const FieldInfo& field)
		{
			return static_cast<std::byte*>(instance) + field.Offset;
		}

		// A reflected instance that the walk has still to visit
		struct PendingInstance
		{
			const TypeInfo* Type = nullptr;
			void* Instance = nullptr;
		};

		// RemapFields over entity's T, when T has entity references; an empty component has no fields
		template<typename T>
		void RemapComponent([[maybe_unused]] const EntityReferenceRemapper& remapper, [[maybe_unused]] Entity entity)
		{
			if constexpr (!std::is_empty_v<T>)
			{
				// Judged once per type, so a type without references costs one test per entity
				static const bool TypeHasReferences = EntityReferenceRemapper::HasEntityReferences(GetTypeInfo<T>());
				if (!TypeHasReferences)
					return;
				if (T* component = entity.TryGetComponent<T>(); component != nullptr)
					remapper.RemapFields(GetTypeInfo<T>(), component);
			}
		}

		template<typename... Component>
		void RemapEveryComponent(const EntityReferenceRemapper& remapper, Entity entity, ComponentList<Component...>)
		{
			(RemapComponent<Component>(remapper, entity), ...);
		}

	}

	void EntityReferenceRemapper::Add(UUID original, UUID copy)
	{
		OX_CORE_ASSERT(!original.IsNull() && !copy.IsNull(), "A copied entity and its copy have non-null UUIDs");
		const bool isNew = m_Copies.emplace(original, copy).second;
		OX_CORE_ASSERT(isNew, "Entity {} is copied twice in one copy", original.ToString());
	}

	UUID EntityReferenceRemapper::Remap(UUID reference) const
	{
		const auto copy = m_Copies.find(reference);
		return copy == m_Copies.end() ? reference : copy->second;
	}

	void EntityReferenceRemapper::RemapFields(const TypeInfo& type, void* instance) const
	{
		std::vector<PendingInstance> pending = { PendingInstance{ .Type = &type, .Instance = instance } };
		while (!pending.empty())
		{
			const PendingInstance current = pending.back();
			pending.pop_back();
			for (const FieldInfo& field : current.Type->GetFields())
			{
				void* member = GetMember(current.Instance, field);
				switch (field.Kind)
				{
					case FieldKind::EntityRef:
					{
						UUID& reference = *static_cast<UUID*>(member);
						reference = Remap(reference);
						break;
					}
					case FieldKind::EntityRefList:
					{
						const size_t count = field.List->GetSize(member);
						for (size_t index = 0; index < count; index++)
						{
							UUID& reference = *static_cast<UUID*>(field.List->GetElement(member, index));
							reference = Remap(reference);
						}
						break;
					}
					case FieldKind::Optional:
					{
						if (field.OptionalKind != FieldKind::EntityRef || !field.Optional->HasValue(member))
							break;
						// OptionalOperations reads a value through a const address and writes one through Emplace
						const UUID reference = *static_cast<const UUID*>(field.Optional->GetValue(member));
						if (const UUID copy = Remap(reference); copy != reference)
							*static_cast<UUID*>(field.Optional->Emplace(member)) = copy;
						break;
					}
					case FieldKind::Struct:
						pending.push_back(PendingInstance{ .Type = field.StructType, .Instance = member });
						break;
					case FieldKind::StructList:
					{
						const size_t count = field.List->GetSize(member);
						for (size_t index = 0; index < count; index++)
						{
							pending.push_back(PendingInstance{
								.Type = field.StructType, .Instance = field.List->GetElement(member, index) });
						}
						break;
					}
					default:
						// Values, strings, asset references and JSON hold no entity reference
						break;
				}
			}
		}
	}

	void EntityReferenceRemapper::RemapComponents(Entity entity, const ScriptFieldTypeResolver& resolveFieldType) const
	{
		RemapEveryComponent(*this, entity, AllComponents{});

		// Script.Fields is JSON, whose entries only the script's declarations type (Design/Scripting.md §5.2)
		if (!resolveFieldType)
			return;
		ScriptComponent* script = entity.TryGetComponent<ScriptComponent>();
		if (script == nullptr || !script->Fields.is_object())
			return;
		for (auto field = script->Fields.begin(); field != script->Fields.end(); ++field)
		{
			JSON& value = field.value();
			if (!value.is_string() || resolveFieldType(script->Script, field.key()) != ScriptFieldType::Entity)
				continue;
			const std::optional<UUID> reference = UUID::Parse(value.get_ref<const std::string&>());
			if (!reference.has_value())
				continue;
			if (const UUID copy = Remap(*reference); copy != *reference)
				value = copy.ToString();
		}
	}

	bool EntityReferenceRemapper::HasEntityReferences(const TypeInfo& type)
	{
		// Each nested type is judged once, so a type that nests itself through a list ends too
		std::vector<const TypeInfo*> pending = { &type };
		std::vector<const TypeInfo*> judged;
		while (!pending.empty())
		{
			const TypeInfo* current = pending.back();
			pending.pop_back();
			if (std::ranges::find(judged, current) != judged.end())
				continue;
			judged.push_back(current);
			for (const FieldInfo& field : current->GetFields())
			{
				if (field.Kind == FieldKind::EntityRef || field.Kind == FieldKind::EntityRefList
					|| (field.Kind == FieldKind::Optional && field.OptionalKind == FieldKind::EntityRef))
				{
					return true;
				}
				if (field.Kind == FieldKind::Struct || field.Kind == FieldKind::StructList)
					pending.push_back(field.StructType);
			}
		}
		return false;
	}

}
