#include "oxpch.h"

#include "Onyx/Core/Reflection.h"

#include "Onyx/Core/Internal/Reflection/FieldValues.h"
#include "Onyx/Core/Internal/Reflection/ReflectedJSONReader.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The acronyms of Scripts/Acronyms.json, generated at configure time (Arch D87, Core.md §2.6), so this check
		// and lint rule F14 read one list
		constexpr auto Acronyms = std::to_array<std::string_view>({
#include "Acronyms.inc"
		});

		// Third-party proper names keep their own spelling and are no acronyms (CodeStyle §1). Lint rule F14 takes them
		// out of a name before it judges the words (Scripts/CheckFiles.py, THIRD_PARTY_NAMES, longest first), and so
		// does this check, so both agree on every name.
		constexpr std::array<std::string_view, 11> ThirdPartyNames = { "NlohmannJson", "ImGuizmo", "MoltenVK", "Vulkan",
			"ImGui", "NVRHI", "EnTT", "GLFW", "Jolt", "Mesa", "Lua" };

		// ValidateJSON's limit (Core.md §2.6)
		constexpr size_t MaxValidationErrors = 32;

		bool IsUpper(char character)
		{
			return character >= 'A' && character <= 'Z';
		}

		bool IsLower(char character)
		{
			return character >= 'a' && character <= 'z';
		}

		bool IsDigit(char character)
		{
			return character >= '0' && character <= '9';
		}

		// name with every third-party proper name replaced by "_", scanning left to right as F14's substitution does
		std::string ReplaceThirdPartyNames(std::string_view name)
		{
			std::string replaced;
			size_t index = 0;
			while (index < name.size())
			{
				const auto match = std::find_if(ThirdPartyNames.begin(), ThirdPartyNames.end(),
					[rest = name.substr(index)](
						std::string_view thirdPartyName) { return rest.starts_with(thirdPartyName); });
				if (match != ThirdPartyNames.end())
				{
					replaced += '_';
					index += match->size();
				}
				else
					replaced += name[index++];
			}
			return replaced;
		}

		// The words of name as lint rule F14 splits them (Scripts/CheckFiles.py: [A-Z]+(?=[A-Z][a-z]) | [A-Z][a-z]+ |
		// [A-Z]+ | [a-z]+ | [0-9]+, other characters separate): an acronym before a capitalized word ends before its
		// last capital, so UIText is UI + Text and GPUError is GPU + Error
		std::vector<std::string_view> SplitNameWords(std::string_view name)
		{
			std::vector<std::string_view> words;
			size_t index = 0;
			while (index < name.size())
			{
				size_t end = index + 1;
				if (IsUpper(name[index]))
				{
					while (end < name.size() && IsUpper(name[end]))
						++end;
					if (end < name.size() && IsLower(name[end]))
					{
						if (end - index >= 2)
							--end;
						else
						{
							while (end < name.size() && IsLower(name[end]))
								++end;
						}
					}
				}
				else if (IsLower(name[index]))
				{
					while (end < name.size() && IsLower(name[end]))
						++end;
				}
				else if (IsDigit(name[index]))
				{
					while (end < name.size() && IsDigit(name[end]))
						++end;
				}
				else
				{
					index = end;
					continue;
				}
				words.push_back(name.substr(index, end - index));
				index = end;
			}
			return words;
		}

		std::string ToUpper(std::string_view text)
		{
			std::string upper(text);
			for (char& character : upper)
			{
				if (IsLower(character))
					character = static_cast<char>(character - 'a' + 'A');
			}
			return upper;
		}

		// The kinds that Range and MinimumExclusive fit (also wrapped in Optional)
		bool IsRangeKind(FieldKind kind)
		{
			switch (kind)
			{
				case FieldKind::Float:
				case FieldKind::Int:
				case FieldKind::UInt:
				case FieldKind::Vec2:
				case FieldKind::Vec3:
				case FieldKind::Vec4:
				case FieldKind::Color3:
				case FieldKind::Color4:
					return true;
				default:
					return false;
			}
		}

		// The kinds that Units fit (also wrapped in Optional): numbers and vectors, never colors (sRGB 0-1). Only
		// assertions call it, and Dist compiles them out.
		[[maybe_unused]] bool IsUnitsKind(FieldKind kind)
		{
			return IsRangeKind(kind) && kind != FieldKind::Color3 && kind != FieldKind::Color4;
		}

		// The kinds that Count and Unique fit. Only assertions call it, and Dist compiles them out.
		[[maybe_unused]] bool IsListKind(FieldKind kind)
		{
			return kind == FieldKind::StringList || kind == FieldKind::AssetRefList || kind == FieldKind::EntityRefList
				|| kind == FieldKind::StructList;
		}

		JSON WriteAssetHandle(AssetHandle handle)
		{
			return handle.IsValid() ? JSON(handle.ToString()) : JSON(nullptr);
		}

		JSON WriteEntity(UUID entity)
		{
			return entity.IsNull() ? JSON(nullptr) : JSON(entity.ToString());
		}

		// A glm vector as a JSON array: numbers for float vectors, booleans for glm::bvec3
		template<typename Vector>
		JSON WriteVector(const void* address)
		{
			const Vector& vector = *static_cast<const Vector*>(address);
			JSON array = JSON::array();
			for (glm::length_t index = 0; index < Vector::length(); ++index)
			{
				if constexpr (std::is_same_v<typename Vector::value_type, bool>)
					array.push_back(static_cast<bool>(vector[index]));
				else
					array.push_back(static_cast<double>(vector[index]));
			}
			return array;
		}

		// The JSON of the value of kind at address (Arch §8.2): handles as 16 lowercase hex digits or null, enums by
		// name, colors as sRGB arrays
		JSON WriteValue(FieldKind kind, const FieldInfo& field, const void* address)
		{
			switch (kind)
			{
				case FieldKind::Bool:
					return JSON(*static_cast<const bool*>(address));
				case FieldKind::Float:
					return JSON(static_cast<double>(*static_cast<const float*>(address)));
				case FieldKind::Int:
					if (field.ValueSize == 4)
						return JSON(static_cast<int64_t>(*static_cast<const int32_t*>(address)));
					return JSON(*static_cast<const int64_t*>(address));
				case FieldKind::UInt:
					if (field.ValueSize == 4)
						return JSON(static_cast<uint64_t>(*static_cast<const uint32_t*>(address)));
					return JSON(*static_cast<const uint64_t*>(address));
				case FieldKind::Vec2:
					return WriteVector<glm::vec2>(address);
				case FieldKind::Vec3:
				case FieldKind::Color3:
					return WriteVector<glm::vec3>(address);
				case FieldKind::Vec4:
				case FieldKind::Color4:
					return WriteVector<glm::vec4>(address);
				case FieldKind::BVec3:
					return WriteVector<glm::bvec3>(address);
				case FieldKind::String:
					return JSON(*static_cast<const std::string*>(address));
				case FieldKind::StringList:
				{
					JSON array = JSON::array();
					for (const std::string& text : *static_cast<const std::vector<std::string>*>(address))
						array.push_back(text);
					return array;
				}
				case FieldKind::Enum:
				{
					const uint64_t value = Utils::ReadEnumValue(address, field.ValueSize);
					OX_CORE_ASSERT(value < field.EnumNames.size(),
						"The field '{}' holds the enum value {}, which has no name", field.Name, value);
					return value < field.EnumNames.size() ? JSON(field.EnumNames[value]) : JSON(nullptr);
				}
				case FieldKind::AssetRef:
					return WriteAssetHandle(*static_cast<const AssetHandle*>(address));
				case FieldKind::AssetRefList:
				{
					JSON array = JSON::array();
					for (const AssetHandle handle : *static_cast<const std::vector<AssetHandle>*>(address))
						array.push_back(WriteAssetHandle(handle));
					return array;
				}
				case FieldKind::EntityRef:
					return WriteEntity(*static_cast<const UUID*>(address));
				case FieldKind::EntityRefList:
				{
					JSON array = JSON::array();
					for (const UUID entity : *static_cast<const std::vector<UUID>*>(address))
						array.push_back(WriteEntity(entity));
					return array;
				}
				case FieldKind::Struct:
					return ToJSON(*field.StructType, address);
				case FieldKind::StructList:
				{
					JSON array = JSON::array();
					const size_t count = field.List->GetSize(address);
					for (size_t index = 0; index < count; ++index)
						array.push_back(ToJSON(*field.StructType, field.List->GetConstElement(address, index)));
					return array;
				}
				case FieldKind::JSONObject:
				case FieldKind::JSONValue:
					return *static_cast<const JSON*>(address);
				case FieldKind::Optional:
					break;
			}
			OX_CORE_ASSERT(false, "The field '{}' has no value kind to write", field.Name);
			return JSON(nullptr);
		}

		// The JSON of the member of field at address; an empty Optional is null
		JSON WriteField(const FieldInfo& field, const void* member)
		{
			if (field.Kind == FieldKind::Optional)
			{
				const void* value = field.Optional->GetValue(member);
				return value != nullptr ? WriteValue(field.OptionalKind, field, value) : JSON(nullptr);
			}
			return WriteValue(field.Kind, field, member);
		}

		JSON GenerateObjectSchema(const TypeInfo& type, const void* defaults, std::string_view description);

		// minimum (or exclusiveMinimum) and maximum of Float components: the float32 range intersected with Range, as
		// the reader accepts them (Arch D39), the way integers carry their type's range
		void AddFloatBounds(JSON& schema, const FieldInfo& field)
		{
			const Utils::FloatBounds bounds = Utils::GetFloatBounds(field);
			schema[bounds.MinimumExclusive ? "exclusiveMinimum" : "minimum"] = bounds.Minimum;
			schema["maximum"] = bounds.Maximum;
		}

		// minimum (or exclusiveMinimum) and maximum of an integer: its type's range intersected with Range
		void AddIntegerBounds(JSON& schema, const FieldInfo& field)
		{
			const Utils::IntegerBounds bounds = Utils::GetIntegerBounds(field);
			schema[bounds.MinimumExclusive ? "exclusiveMinimum" : "minimum"] = bounds.Minimum;
			schema["maximum"] = bounds.Maximum;
		}

		void AddLengths(JSON& schema, const FieldInfo& field)
		{
			if (field.MinimumLength.has_value())
				schema["minLength"] = *field.MinimumLength;
			if (field.MaximumLength.has_value())
				schema["maxLength"] = *field.MaximumLength;
		}

		// minItems, maxItems and uniqueItems of a list
		void AddListRules(JSON& schema, const FieldInfo& field)
		{
			if (field.MinimumCount.has_value())
				schema["minItems"] = *field.MinimumCount;
			if (field.MaximumCount.has_value())
				schema["maxItems"] = *field.MaximumCount;
			if (field.Unique)
				schema["uniqueItems"] = true;
		}

		JSON MakeTypeSchema(std::string_view type)
		{
			JSON schema = JSON::object();
			schema["type"] = type;
			return schema;
		}

		// An array of exactly count items of itemSchema
		JSON MakeTupleSchema(JSON itemSchema, size_t count)
		{
			JSON schema = MakeTypeSchema("array");
			schema["items"] = std::move(itemSchema);
			schema["minItems"] = count;
			schema["maxItems"] = count;
			return schema;
		}

		// The schema of a value of kind (Core.md §2.6 table) without description and default; Struct is
		// GenerateObjectSchema's
		JSON GenerateValueSchema(FieldKind kind, const FieldInfo& field)
		{
			switch (kind)
			{
				case FieldKind::Bool:
					return MakeTypeSchema("boolean");
				case FieldKind::Float:
				{
					JSON schema = MakeTypeSchema("number");
					AddFloatBounds(schema, field);
					return schema;
				}
				case FieldKind::Int:
				case FieldKind::UInt:
				{
					JSON schema = MakeTypeSchema("integer");
					AddIntegerBounds(schema, field);
					return schema;
				}
				case FieldKind::Vec2:
				case FieldKind::Vec3:
				case FieldKind::Vec4:
				case FieldKind::Color3:
				case FieldKind::Color4:
				{
					JSON items = MakeTypeSchema("number");
					AddFloatBounds(items, field);
					const size_t count = kind == FieldKind::Vec2               ? 2
						: kind == FieldKind::Vec3 || kind == FieldKind::Color3 ? 3
																			   : 4;
					return MakeTupleSchema(std::move(items), count);
				}
				case FieldKind::BVec3:
					return MakeTupleSchema(MakeTypeSchema("boolean"), 3);
				case FieldKind::String:
				{
					JSON schema = MakeTypeSchema("string");
					AddLengths(schema, field);
					return schema;
				}
				case FieldKind::StringList:
				{
					JSON items = MakeTypeSchema("string");
					AddLengths(items, field);
					JSON schema = MakeTypeSchema("array");
					schema["items"] = std::move(items);
					AddListRules(schema, field);
					return schema;
				}
				case FieldKind::Enum:
				{
					JSON schema = MakeTypeSchema("string");
					JSON names = JSON::array();
					for (const std::string& name : field.EnumNames)
						names.push_back(name);
					schema["enum"] = std::move(names);
					return schema;
				}
				case FieldKind::AssetRef:
				case FieldKind::EntityRef:
				{
					JSON schema = JSON::object();
					schema["type"] = JSON::array({ "string", "null" });
					return schema;
				}
				case FieldKind::AssetRefList:
				case FieldKind::EntityRefList:
				{
					JSON schema = MakeTypeSchema("array");
					schema["items"] = MakeTypeSchema("string");
					AddListRules(schema, field);
					return schema;
				}
				case FieldKind::StructList:
				{
					const TypeInfo& elementType = *field.StructType;
					JSON schema = MakeTypeSchema("array");
					schema["items"] = GenerateObjectSchema(
						elementType, elementType.GetDefaultInstance(), elementType.GetDocumentation());
					AddListRules(schema, field);
					return schema;
				}
				case FieldKind::JSONObject:
					return MakeTypeSchema("object");
				case FieldKind::JSONValue:
					return JSON::object();
				case FieldKind::Struct:
				case FieldKind::Optional:
					break;
			}
			OX_CORE_ASSERT(false, "GenerateValueSchema does not describe the field kind of '{}'", field.Name);
			return JSON::object();
		}

		// Adds "null" to the type (and the enum) of a value schema, for an Optional field (Core.md §2.6)
		void AddNull(JSON& schema)
		{
			JSON& type = schema["type"];
			if (type.is_string())
			{
				const std::string name = type.get<std::string>();
				type = JSON::array({ name, "null" });
			}
			else if (std::find(type.begin(), type.end(), JSON("null")) == type.end())
				type.push_back("null");
			if (schema.contains("enum"))
				schema["enum"].push_back(nullptr);
		}

		// The description of a field's schema: its documentation, then its units and what the subset cannot express
		// (hex colors, reference forms, the asset type and the type's rules that point at this field)
		std::string DescribeFieldSchema(const FieldInfo& field, std::span<const std::string_view> rules)
		{
			std::string description = field.Documentation;
			const auto append = [&description](std::string_view sentence) {
				if (!description.empty())
					description += ' ';
				description += sentence;
			};
			if (!field.Units.empty())
				append(fmt::format("Units: {}.", field.Units));
			switch (Utils::GetValueKind(field))
			{
				case FieldKind::Color3:
					append("Also a \"#RRGGBB\" string in any hex case.");
					break;
				case FieldKind::Color4:
					append("Also a \"#RRGGBB\" (alpha 1) or \"#RRGGBBAA\" string in any hex case.");
					break;
				case FieldKind::AssetRef:
					append("A 16-digit lowercase hex asset handle, an asset path or null.");
					break;
				case FieldKind::AssetRefList:
					append("Each element is a 16-digit lowercase hex asset handle or an asset path.");
					break;
				case FieldKind::EntityRef:
					append("A 16-digit lowercase hex entity UUID, a \"$name\" batch reference or null.");
					break;
				case FieldKind::EntityRefList:
					append("Each element is a 16-digit lowercase hex entity UUID or a \"$name\" batch reference.");
					break;
				default:
					break;
			}
			if (!field.AssetType.empty())
				append(fmt::format("Asset type: {}.", field.AssetType));
			for (const std::string_view rule : rules)
				append(rule);
			return description;
		}

		// The schema of one property: the value schema, its default (the member of the default instance) and its
		// description. A Required field has no default, since its key must be present: the default instance's value of
		// command params (an empty Sources) need not even be valid.
		JSON GenerateFieldSchema(
			const FieldInfo& field, const void* defaultMember, std::span<const std::string_view> rules)
		{
			JSON schema;
			if (field.Kind == FieldKind::Struct)
				schema = GenerateObjectSchema(*field.StructType, defaultMember, {});
			else if (field.Kind == FieldKind::Optional)
			{
				schema = GenerateValueSchema(field.OptionalKind, field);
				AddNull(schema);
			}
			else
				schema = GenerateValueSchema(field.Kind, field);
			if (!field.Required)
				schema["default"] = WriteField(field, defaultMember);
			if (std::string description = DescribeFieldSchema(field, rules); !description.empty())
				schema["description"] = std::move(description);
			return schema;
		}

		JSON GenerateObjectSchema(const TypeInfo& type, const void* defaults, std::string_view description)
		{
			const std::span<const FieldInfo> fields = type.GetFields();
			// A rule joins the description of its first field, the one its errors point at
			std::vector<std::vector<std::string_view>> rules(fields.size());
			for (const ConstraintInfo& constraint : type.GetConstraints())
			{
				// Registration asserted that the rule names fields of the type
				if (const FieldInfo* field = type.FindField(constraint.Fields.front()); field != nullptr)
					rules[static_cast<size_t>(field - fields.data())].push_back(constraint.Rule);
			}

			JSON properties = JSON::object();
			JSON required = JSON::array();
			for (size_t index = 0; index < fields.size(); ++index)
			{
				const FieldInfo& field = fields[index];
				properties[field.Name] =
					GenerateFieldSchema(field, Utils::GetMemberAddress(defaults, field), rules[index]);
				if (field.Required)
					required.push_back(field.Name);
			}

			JSON schema = MakeTypeSchema("object");
			schema["additionalProperties"] = false;
			schema["properties"] = std::move(properties);
			if (!required.empty())
				schema["required"] = std::move(required);
			if (!description.empty())
				schema["description"] = description;
			return schema;
		}

	}

	std::string Detail::GetReflectedNameViolation(std::string_view name)
	{
		if (name.empty())
			return "is empty";
		const bool isPascalCase = IsUpper(name.front()) && std::all_of(name.begin(), name.end(), [](char character) {
			return IsUpper(character) || IsLower(character) || IsDigit(character);
		});
		if (!isPascalCase)
			return "is not PascalCase: it must match ^[A-Z][A-Za-z0-9]*$";

		const std::string words = ReplaceThirdPartyNames(name);
		for (const std::string_view word : SplitNameWords(words))
		{
			// An all-lower-case word is never an acronym violation, as in F14 (FNV1a64 has the word "a")
			const std::string upper = ToUpper(word);
			const bool isLowerCase =
				std::all_of(word.begin(), word.end(), [](char character) { return !IsUpper(character); });
			if (word != upper && !isLowerCase && std::find(Acronyms.begin(), Acronyms.end(), upper) != Acronyms.end())
				return fmt::format("writes the acronym {} as '{}' (Scripts/Acronyms.json, Arch D87)", upper, word);
		}
		return {};
	}

	void Detail::CheckTypeDescription(const TypeInfo& type, size_t aggregateMemberCount)
	{
		const std::string& typeName = type.GetName();
		OX_CORE_ASSERT(!typeName.empty(), "A reflected type with {} fields has no name (TypeBuilder::Name)",
			type.GetFields().size());

		std::set<std::string_view> fieldNames;
		std::set<size_t> offsets;
		for (const FieldInfo& field : type.GetFields())
		{
			const bool isNewName = fieldNames.insert(field.Name).second;
			OX_CORE_ASSERT(isNewName, "'{}' describes the field '{}' twice", typeName, field.Name);
			const bool isNewOffset = offsets.insert(field.Offset).second;
			OX_CORE_ASSERT(isNewOffset, "'{}' describes the member at offset {} twice, the second time as '{}'",
				typeName, field.Offset, field.Name);

			if (Utils::GetValueKind(field) == FieldKind::Enum)
			{
				OX_CORE_ASSERT(!field.EnumNames.empty(), "The enum of '{}.{}' has no names", typeName, field.Name);
				std::set<std::string_view> enumNames;
				for (const std::string& name : field.EnumNames)
				{
					OX_CORE_ASSERT(GetReflectedNameViolation(name).empty(), "The enumerator name '{}' of '{}.{}' {}",
						name, typeName, field.Name, GetReflectedNameViolation(name));
					const bool isNewEnumName = enumNames.insert(name).second;
					OX_CORE_ASSERT(isNewEnumName, "The enum of '{}.{}' names '{}' twice", typeName, field.Name, name);
				}
			}
		}

		// A synonym is only ever a suggestion, so it may neither be a field's name nor point at two fields
		std::set<std::string_view> synonyms;
		for (const FieldInfo& field : type.GetFields())
		{
			for (const std::string& synonym : field.Synonyms)
			{
				OX_CORE_ASSERT(!fieldNames.contains(synonym), "The synonym '{}' of '{}.{}' is a field of '{}'", synonym,
					typeName, field.Name, typeName);
				const bool isNewSynonym = synonyms.insert(synonym).second;
				OX_CORE_ASSERT(isNewSynonym, "The synonym '{}' of '{}.{}' is used twice in '{}'", synonym, typeName,
					field.Name, typeName);
			}
		}

		OX_CORE_ASSERT(type.GetFields().size() == aggregateMemberCount,
			"'{}' describes {} of its {} aggregate members; DescribeType names every member exactly once (Core.md "
			"§2.6)",
			typeName, type.GetFields().size(), aggregateMemberCount);

		for (const ConstraintInfo& constraint : type.GetConstraints())
		{
			for (const std::string& fieldName : constraint.Fields)
			{
				OX_CORE_ASSERT(fieldNames.contains(fieldName),
					"The constraint '{}' of '{}' names '{}', which is no field", constraint.Rule, typeName, fieldName);
			}
		}
	}

	const FieldInfo* TypeInfo::FindField(std::string_view name) const
	{
		const auto found = std::find_if(
			m_Fields.begin(), m_Fields.end(), [name](const FieldInfo& field) { return field.Name == name; });
		return found != m_Fields.end() ? &*found : nullptr;
	}

	ReflectedInstance TypeInfo::CreateInstance() const
	{
		OX_CORE_ASSERT(m_Clone != nullptr, "The TypeInfo '{}' is not built", m_Name);
		return m_Clone(m_DefaultInstance.get());
	}

	ReflectedInstance TypeInfo::CloneInstance(const void* source) const
	{
		OX_CORE_ASSERT(
			m_Clone != nullptr && source != nullptr, "CloneInstance of '{}' needs a built type and a source", m_Name);
		return m_Clone(source);
	}

	void TypeInfo::CopyInstance(const void* source, void* destination) const
	{
		OX_CORE_ASSERT(m_Copy != nullptr && source != nullptr && destination != nullptr,
			"CopyInstance of '{}' needs a built type, a source and a destination", m_Name);
		m_Copy(source, destination);
	}

	FieldBuilder& FieldBuilder::Units(std::string_view units)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		OX_CORE_ASSERT(IsUnitsKind(Utils::GetValueKind(field)) && !units.empty(),
			"Units fit Float, Int, UInt and Vec2-4 fields and are not empty; '{}.{}' takes no units '{}'",
			m_Type.m_Name, field.Name, units);
		field.Units = units;
		return *this;
	}

	FieldBuilder& FieldBuilder::Range(double minimum, double maximum)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		const FieldKind kind = Utils::GetValueKind(field);
		OX_CORE_ASSERT(IsRangeKind(kind), "Range fits Int, UInt, Float, Vec2-4 and Color3/4 fields, not '{}.{}'",
			m_Type.m_Name, field.Name);
		constexpr double Infinity = std::numeric_limits<double>::infinity();
		OX_CORE_ASSERT(!std::isnan(minimum) && !std::isnan(maximum) && minimum <= maximum && minimum != Infinity
				&& maximum != -Infinity,
			"Range({}, {}) of '{}.{}' is no interval", minimum, maximum, m_Type.m_Name, field.Name);
		for (const double bound : { minimum, maximum })
		{
			if (std::isinf(bound))
				continue;
			if (kind == FieldKind::Int || kind == FieldKind::UInt)
			{
				const Utils::IntegerBounds limits = Utils::GetIntegerTypeRange(kind, field.ValueSize);
				OX_CORE_ASSERT(std::trunc(bound) == bound && bound >= static_cast<double>(limits.Minimum)
						&& bound <= static_cast<double>(limits.Maximum),
					"The Range bound {} of the integer field '{}.{}' is no integer of its type", bound, m_Type.m_Name,
					field.Name);
			}
			else if (kind == FieldKind::Color3 || kind == FieldKind::Color4)
			{
				OX_CORE_ASSERT(bound >= 0.0 && bound <= 1.0, "The Range bound {} of the color '{}.{}' is outside 0-1",
					bound, m_Type.m_Name, field.Name);
			}
			else
			{
				OX_CORE_ASSERT(std::abs(bound) <= Utils::FloatRangeLimit,
					"The Range bound {} of '{}.{}' is outside the float32 range", bound, m_Type.m_Name, field.Name);
			}
		}
		field.Minimum = std::isinf(minimum) ? std::nullopt : std::optional<double>(minimum);
		field.Maximum = std::isinf(maximum) ? std::nullopt : std::optional<double>(maximum);
		if (!field.Minimum.has_value())
			field.MinimumExclusive = false;
		return *this;
	}

	FieldBuilder& FieldBuilder::MinimumExclusive()
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		OX_CORE_ASSERT(IsRangeKind(Utils::GetValueKind(field)) && field.Minimum.has_value(),
			"MinimumExclusive of '{}.{}' needs a Range with a minimum", m_Type.m_Name, field.Name);
		field.MinimumExclusive = true;
		return *this;
	}

	FieldBuilder& FieldBuilder::Length(uint32_t minimum, uint32_t maximum)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		const FieldKind kind = Utils::GetValueKind(field);
		OX_CORE_ASSERT(kind == FieldKind::String || kind == FieldKind::StringList,
			"Length fits String and StringList fields, not '{}.{}'", m_Type.m_Name, field.Name);
		OX_CORE_ASSERT(minimum <= maximum, "Length({}, {}) of '{}.{}' is no interval", minimum, maximum, m_Type.m_Name,
			field.Name);
		// A minimum of 0 restricts nothing, so the field and its schema leave it out
		field.MinimumLength = minimum > 0 ? std::optional<uint32_t>(minimum) : std::nullopt;
		field.MaximumLength = maximum;
		return *this;
	}

	FieldBuilder& FieldBuilder::Count(uint32_t minimum, uint32_t maximum)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		OX_CORE_ASSERT(IsListKind(field.Kind), "Count fits the list kinds, not '{}.{}'", m_Type.m_Name, field.Name);
		OX_CORE_ASSERT(
			minimum <= maximum, "Count({}, {}) of '{}.{}' is no interval", minimum, maximum, m_Type.m_Name, field.Name);
		field.MinimumCount = minimum > 0 ? std::optional<uint32_t>(minimum) : std::nullopt;
		field.MaximumCount = maximum;
		return *this;
	}

	FieldBuilder& FieldBuilder::Unique()
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		OX_CORE_ASSERT(IsListKind(field.Kind), "Unique fits the list kinds, not '{}.{}'", m_Type.m_Name, field.Name);
		field.Unique = true;
		return *this;
	}

	FieldBuilder& FieldBuilder::Color()
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		FieldKind& kind = field.Kind == FieldKind::Optional ? field.OptionalKind : field.Kind;
		OX_CORE_ASSERT(kind == FieldKind::Vec3 || kind == FieldKind::Vec4,
			"Color fits Vec3 and Vec4 fields, not '{}.{}'", m_Type.m_Name, field.Name);
		kind = kind == FieldKind::Vec3 ? FieldKind::Color3 : FieldKind::Color4;
		// sRGB channels and linear alpha lie in 0-1 (D15); a Range may narrow them
		OX_CORE_ASSERT(field.Units.empty() && (!field.Minimum.has_value() || *field.Minimum >= 0.0)
				&& (!field.Maximum.has_value() || *field.Maximum <= 1.0),
			"The color '{}.{}' has no units and a Range within 0-1", m_Type.m_Name, field.Name);
		if (!field.Minimum.has_value())
		{
			field.Minimum = 0.0;
			field.MinimumExclusive = false;
		}
		if (!field.Maximum.has_value())
			field.Maximum = 1.0;
		return *this;
	}

	FieldBuilder& FieldBuilder::AssetType(std::string_view assetType)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		const FieldKind kind = Utils::GetValueKind(field);
		OX_CORE_ASSERT(kind == FieldKind::AssetRef || kind == FieldKind::AssetRefList,
			"AssetType fits AssetRef and AssetRefList fields, not '{}.{}'", m_Type.m_Name, field.Name);
		OX_CORE_ASSERT(Detail::GetReflectedNameViolation(assetType).empty(), "The asset type '{}' of '{}.{}' {}",
			assetType, m_Type.m_Name, field.Name, Detail::GetReflectedNameViolation(assetType));
		field.AssetType = assetType;
		return *this;
	}

	FieldBuilder& FieldBuilder::Synonyms(std::initializer_list<std::string_view> synonyms)
	{
		FieldInfo& field = m_Type.m_Fields[m_FieldIndex];
		OX_CORE_ASSERT(synonyms.size() != 0, "Synonyms of '{}.{}' lists none", m_Type.m_Name, field.Name);
		for (const std::string_view synonym : synonyms)
		{
			OX_CORE_ASSERT(Detail::GetReflectedNameViolation(synonym).empty(), "The synonym '{}' of '{}.{}' {}",
				synonym, m_Type.m_Name, field.Name, Detail::GetReflectedNameViolation(synonym));
		}
		field.Synonyms.assign(synonyms.begin(), synonyms.end());
		return *this;
	}

	FieldBuilder& FieldBuilder::Required()
	{
		m_Type.m_Fields[m_FieldIndex].Required = true;
		return *this;
	}

	JSON ToJSON(const TypeInfo& type, const void* instance)
	{
		OX_CORE_ASSERT(instance != nullptr, "ToJSON of '{}' needs an instance", type.GetName());
		JSON object = JSON::object();
		for (const FieldInfo& field : type.GetFields())
			object[field.Name] = WriteField(field, Utils::GetMemberAddress(instance, field));
		return object;
	}

	Result<void> FromJSON(const TypeInfo& type, const JSON& json, void* instance, const JSONReadOptions& options)
	{
		OX_CORE_ASSERT(instance != nullptr, "FromJSON of '{}' needs an instance", type.GetName());
		Utils::ReflectedJSONReader reader(options, 1);
		reader.ReadObject(type, json, instance, options.PointerPrefix);
		std::vector<Error> errors = reader.TakeErrors();
		if (errors.empty())
			return {};
		return std::move(errors.front());
	}

	std::vector<Error> ValidateJSON(const TypeInfo& type, const JSON& json, const JSONReadOptions& options)
	{
		const ReflectedInstance instance = type.CreateInstance();
		Utils::ReflectedJSONReader reader(options, MaxValidationErrors);
		reader.ReadObject(type, json, instance.get(), options.PointerPrefix);
		return reader.TakeErrors();
	}

	JSON GenerateJSONSchema(const TypeInfo& type)
	{
		OX_CORE_ASSERT(type.GetDefaultInstance() != nullptr, "The TypeInfo '{}' is not built", type.GetName());
		return GenerateObjectSchema(type, type.GetDefaultInstance(), type.GetDocumentation());
	}

	std::string MakeDisplayName(std::string_view name, std::string_view units)
	{
		std::string label;
		label.reserve(name.size() + units.size() + 8);
		for (size_t index = 0; index < name.size(); ++index)
		{
			const char character = name[index];
			if (index > 0 && IsUpper(character))
			{
				// A capital starts a word after a lower-case letter or a digit, and so does an acronym's last capital
				// when a lower-case letter follows it (UIText is "UI Text")
				const char previous = name[index - 1];
				const bool isFollowedByLower = index + 1 < name.size() && IsLower(name[index + 1]);
				if (IsLower(previous) || IsDigit(previous) || (IsUpper(previous) && isFollowedByLower))
					label += ' ';
			}
			label += character;
		}
		if (!units.empty())
			label += fmt::format(" ({})", units);
		return label;
	}

}
