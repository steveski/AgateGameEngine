#pragma once

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/AggregateMembers.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// One reflection system (Arch D4, §10.1; Core.md §2.6): components, asset documents, settings and command params and
// results describe their fields once, and JSON reading and writing, JSON Schema, the inspector, Lua properties and docs
// derive from that description. A reflected type is a base-less aggregate T with a DescribeType<T> specialization
// (Core/Reflection/Declarations.h); GetTypeInfo<T>() builds its TypeInfo on first use. WP 2.2 completes the template
// code of this header and of Reflection/** (Arch D109).
namespace Onyx {

	// How a field is stored, read, written and described. TypeBuilder::Field derives the kind from the C++ member type;
	// FieldBuilder::Color() turns Vec3 and Vec4 into Color3 and Color4.
	enum class FieldKind : uint8_t
	{
		Bool = 0,      // bool: JSON true/false
		Float,         // float: any number in float range, rounded to float32
		Int,           // int32_t, int64_t (ValueSize 4 or 8): integers and integral numbers
		UInt,          // uint32_t, uint64_t (ValueSize 4 or 8)
		Vec2,          // glm::vec2: exactly 2 numbers
		Vec3,          // glm::vec3
		Vec4,          // glm::vec4
		BVec3,         // glm::bvec3: exactly 3 booleans
		Color3,        // glm::vec3 + Color(): sRGB 0-1 (D15), 3 numbers or "#RRGGBB"
		Color4,        // glm::vec4 + Color(): 4 numbers, "#RRGGBB" (alpha 1) or "#RRGGBBAA"
		String,        // std::string: UTF-8
		StringList,    // std::vector<std::string>
		Enum,          // An enum class dense from 0 with GetEnumNames<E>(): the enumerator name
		AssetRef,      // AssetHandle: 16 lowercase hex digits, an asset path (ResolveAssetPath) or null
		AssetRefList,  // std::vector<AssetHandle>
		EntityRef,     // UUID: 16 lowercase hex digits, "$name" (ResolveEntityReference) or null
		EntityRefList, // std::vector<UUID>
		Struct,        // A reflected aggregate: a nested object
		StructList,    // std::vector of a reflected aggregate: an array of objects
		JSONObject,    // JSON whose default value is an object (Script.Fields, CoverageDump.Entries): any object
		JSONValue,     // JSON whose default value is not an object: any JSON value
		Optional       // std::optional of any kind above except lists, structs and JSON: null or absent = nullopt
	};

	// Access to a list member, generated from the member type so generic code never assumes a library's layout. Every
	// pointer argument is the address of the member (the std::vector).
	struct ListOperations
	{
		size_t (*GetSize)(const void* list) = nullptr;
		void (*Resize)(void* list, size_t count) = nullptr;                       // New elements are value-initialized
		void* (*GetElement)(void* list, size_t index) = nullptr;                  // Asserts index < size
		const void* (*GetConstElement)(const void* list, size_t index) = nullptr; // Asserts index < size
	};

	// Access to a std::optional member, generated from the member type. Every pointer argument is the address of the
	// member.
	struct OptionalOperations
	{
		bool (*HasValue)(const void* optional) = nullptr;
		const void* (*GetValue)(const void* optional) = nullptr; // The value's address, or nullptr when empty
		void* (*Emplace)(void* optional) = nullptr;              // Replaces any value by a default one; its address
		void (*Reset)(void* optional) = nullptr;
	};

	// Destroys a type-erased instance that a TypeInfo created
	struct ReflectedInstanceDeleter
	{
		void (*Destroy)(void* instance) = nullptr;

		void operator()(void* instance) const { Destroy(instance); }
	};

	// An owned, type-erased instance of a reflected type (TypeInfo::CreateInstance, CloneInstance)
	using ReflectedInstance = std::unique_ptr<void, ReflectedInstanceDeleter>;

	class TypeInfo;

	// One reflected field, in declaration order (the inspector's order). Generic code reaches the member through Offset
	// and Kind, plus ValueSize for the integer and enum widths; List and Optional are generated from the member type,
	// so generic code never assumes a library's layout. Immutable once its TypeInfo is built.
	struct FieldInfo
	{
		std::string Name = {};          // PascalCase; the JSON key, Lua property and C++ member name
		std::string Documentation = {}; // One sentence: inspector tooltip, schema description, LuaLS
		FieldKind Kind = FieldKind::Float;
		FieldKind OptionalKind = FieldKind::Float;  // The wrapped value's kind when Kind is Optional
		std::string Units = {};                     // "m", "kg", "deg", "s", "lux", "cd", "cd/m²", "EV", "px" or ""
		std::optional<double> Minimum = {};         // Inclusive (see MinimumExclusive), per vector component
		std::optional<double> Maximum = {};         // Inclusive, per vector component
		bool MinimumExclusive = false;              // Minimum is exclusive: "> 0" (Arch §10.3)
		bool Required = false;                      // A missing key is an error (command params)
		std::optional<uint32_t> MinimumLength = {}; // Unicode code points (JSON Schema); per element for StringList
		std::optional<uint32_t> MaximumLength = {}; // Unicode code points; per element for StringList
		std::optional<uint32_t> MinimumCount = {};  // List elements
		std::optional<uint32_t> MaximumCount = {};  // List elements
		bool Unique = false;                        // List elements are distinct
		std::vector<std::string> EnumNames = {};    // Enum (also wrapped in Optional): index = enumerator value
		std::vector<std::string> Synonyms = {};     // Suggestion-only names for did-you-mean; never accepted as keys
		std::string AssetType = {};                 // AssetRef(List): "Mesh", "Material", ...; "" = any (Asset checks)
		const TypeInfo* StructType = nullptr;       // Struct, StructList: the nested type
		size_t Offset = 0;                          // Byte offset of the member within its aggregate
		size_t ValueSize = 0;                       // sizeof the member's value (the wrapped value for Optional)
		const ListOperations* List = nullptr;       // Every *List kind; null otherwise
		const OptionalOperations* Optional = nullptr; // The Optional kind; null otherwise
	};

	// A cross-field rule (TypeBuilder::Constraint), checked after reading. Its sentence joins the schema description
	// and every error it causes; errors point at the first field, and Lua write errors name the others and the order to
	// write in (Arch §10.3).
	struct ConstraintInfo
	{
		std::string Rule = {};                                  // "FarClip must be greater than NearClip."
		std::vector<std::string> Fields = {};                   // The fields the rule reads; the first gets the pointer
		std::function<bool(const void* instance)> IsValid = {}; // The predicate on an instance of the owning type
	};

	namespace Detail {

		// Builds the TypeInfo of T from DescribeType<T>; only GetTypeInfo<T>() calls it
		template<typename T>
		TypeInfo BuildTypeInfo();

	}

	// One reflected aggregate (component, asset document, settings, command params or result): built once by
	// GetTypeInfo<T>(), then immutable, so every read is thread-safe (Arch §6). Identity is the object's address.
	class TypeInfo
	{
	public:
		TypeInfo(TypeInfo&& other) = default;
		TypeInfo(const TypeInfo&) = delete;
		TypeInfo& operator=(const TypeInfo&) = delete;
		TypeInfo& operator=(TypeInfo&&) = delete;
		~TypeInfo() = default;

		// PascalCase type name: the JSON, Lua and automation name ("RigidBody" for RigidBodyComponent)
		const std::string& GetName() const { return m_Name; }
		// One sentence: inspector tooltip, schema description, LuaLS comment
		const std::string& GetDocumentation() const { return m_Documentation; }
		// In declaration order, which is the inspector order
		std::span<const FieldInfo> GetFields() const { return m_Fields; }
		// The field named exactly name, or nullptr
		const FieldInfo* FindField(std::string_view name) const;
		// The cross-field rules, in the order DescribeType added them
		std::span<const ConstraintInfo> GetConstraints() const { return m_Constraints; }
		// The value-initialized instance T {}: the defaults of ToJSON, schemas and the inspector's Reset
		const void* GetDefaultInstance() const { return m_DefaultInstance.get(); }
		// The member count of the aggregate, which completeness makes equal to GetFields().size()
		size_t GetAggregateMemberCount() const { return m_Fields.size(); }

		// A new instance equal to the default instance
		ReflectedInstance CreateInstance() const;
		// A new instance equal to source, an instance of this type
		ReflectedInstance CloneInstance(const void* source) const;
		// Assigns source to destination, both instances of this type
		void CopyInstance(const void* source, void* destination) const;
	private:
		TypeInfo() = default;
	private:
		std::string m_Name;
		std::string m_Documentation;
		std::vector<FieldInfo> m_Fields;
		std::vector<ConstraintInfo> m_Constraints;
		ReflectedInstance m_DefaultInstance;
		// Type-erased lifetime of T, set by TypeBuilder<T>
		ReflectedInstance (*m_Clone)(const void* source) = nullptr;
		void (*m_Copy)(const void* source, void* destination) = nullptr;

		friend class FieldBuilder;
		template<typename T>
		friend class TypeBuilder;
		template<typename T>
		friend TypeInfo Detail::BuildTypeInfo();
	};

	// Refines the field that TypeBuilder::Field just added; each modifier returns *this. A modifier that does not fit
	// the field's kind asserts (programmer error).
	class FieldBuilder
	{
	public:
		// The unit shown by the inspector and the schema: "m", "kg", "deg", "s", "lux", "cd", "cd/m²", "EV", "px"
		FieldBuilder& Units(std::string_view units);
		// Inclusive bounds of Int, UInt, Float, Vec2-4 and Color3/4 (per component), also wrapped in Optional; an
		// infinite bound leaves that side open (Minimum or Maximum stays empty). Integer fields keep type ∩ range.
		FieldBuilder& Range(double minimum, double maximum);
		// Makes the minimum of Range exclusive ("> 0", Arch §10.3); asserts that Range set a minimum
		FieldBuilder& MinimumExclusive();
		// Length bounds in Unicode code points of String, and of each element of StringList
		FieldBuilder& Length(uint32_t minimum, uint32_t maximum);
		// Element count bounds of every *List kind
		FieldBuilder& Count(uint32_t minimum, uint32_t maximum);
		// The elements of a *List kind must be distinct
		FieldBuilder& Unique();
		// Vec3 → Color3, Vec4 → Color4: sRGB colors (D15) that also read "#RRGGBB[AA]"
		FieldBuilder& Color();
		// Restricts AssetRef and AssetRefList to one asset type name ("Mesh"); Asset checks it
		FieldBuilder& AssetType(std::string_view assetType);
		// Suggestion-only names for did-you-mean messages (Translation: Position, Location); never accepted as keys
		FieldBuilder& Synonyms(std::initializer_list<std::string_view> synonyms);
		// A missing key is an error instead of keeping the instance's value (command params)
		FieldBuilder& Required();
	private:
		FieldBuilder(TypeInfo& type, size_t fieldIndex)
			: m_Type(type), m_FieldIndex(fieldIndex)
		{}
	private:
		TypeInfo& m_Type;
		size_t m_FieldIndex = 0; // An index, not a reference: adding fields may reallocate the field list

		template<typename T>
		friend class TypeBuilder;
	};

	// Describes the reflected aggregate T inside its DescribeType<T> specialization (Arch §10.1):
	//     type.Name("RigidBody").Documentation("Simulated body; ...");
	//     type.Field("Mass", &RigidBodyComponent::Mass, "Mass of a dynamic body.").Units("kg").Range(0.001, 1.0e6);
	// Fields are described in declaration order, each member exactly once, with its name equal to the member's name
	// (lint rule F8). Only GetTypeInfo<T>() creates builders.
	template<typename T>
	class TypeBuilder
	{
	public:
		static_assert(std::is_class_v<T> && std::is_aggregate_v<T>, "Reflected types are aggregates (Core.md C7)");
		static_assert(
			std::is_default_constructible_v<T> && std::is_copy_constructible_v<T> && std::is_copy_assignable_v<T>,
			"Reflected types are default-constructible and copyable");

		// The type's name: PascalCase ("^[A-Z][A-Za-z0-9]*$") with acronyms in their listed casing (Arch D87); asserted
		TypeBuilder& Name(std::string_view name);
		// One sentence describing the type
		TypeBuilder& Documentation(std::string_view documentation);
		// Adds the field for member, named like it (same rules as Name), with a one-sentence documentation. The kind,
		// value size, enum names (GetEnumNames<E>()), nested type (GetTypeInfo<S>()) and list or optional operations
		// come from M; a JSON member is JSONObject when its default value is an object, else JSONValue.
		template<typename M>
		FieldBuilder Field(std::string_view name, M T::* member, std::string_view documentation);
		// A cross-field rule checked after reading ("FarClip must be greater than NearClip."): rule is one sentence,
		// fields names the fields it reads (the first gets the JSON Pointer), isValid is the predicate (a captureless
		// lambda converts to it)
		TypeBuilder& Constraint(
			std::string_view rule, std::initializer_list<std::string_view> fields, bool (*isValid)(const T&));
	private:
		explicit TypeBuilder(TypeInfo& type);

		// Asserts the name rules, completeness (CountAggregateMembers<T>() equals the described fields; no repeated
		// names or offsets) and the constraints' field names, then sets the default instance and the lifetime
		// operations
		void Finish();
	private:
		TypeInfo& m_Type;

		friend TypeInfo Detail::BuildTypeInfo<T>();
	};

	template<typename T>
	TypeBuilder<T>::TypeBuilder(TypeInfo& type)
		: m_Type(type)
	{}

	template<typename T>
	TypeBuilder<T>& TypeBuilder<T>::Name(std::string_view name)
	{
		m_Type.m_Name = name;
		return *this;
	}

	template<typename T>
	TypeBuilder<T>& TypeBuilder<T>::Documentation(std::string_view documentation)
	{
		m_Type.m_Documentation = documentation;
		return *this;
	}

	template<typename T>
	template<typename M>
	FieldBuilder TypeBuilder<T>::Field(std::string_view name, M T::* member, std::string_view documentation)
	{
		// Stub until WP 2.2 (Arch D109): records only the name and documentation and asserts
		OX_CORE_ASSERT(false, "TypeBuilder::Field('{}') of '{}' is completed by WP 2.2", name, m_Type.m_Name);
		static_cast<void>(member);
		FieldInfo& field = m_Type.m_Fields.emplace_back();
		field.Name = name;
		field.Documentation = documentation;
		return FieldBuilder(m_Type, m_Type.m_Fields.size() - 1);
	}

	template<typename T>
	TypeBuilder<T>& TypeBuilder<T>::Constraint(
		std::string_view rule, std::initializer_list<std::string_view> fields, bool (*isValid)(const T&))
	{
		OX_CORE_ASSERT(isValid != nullptr, "Constraint '{}' of '{}' has no predicate", rule, m_Type.m_Name);
		ConstraintInfo& constraint = m_Type.m_Constraints.emplace_back();
		constraint.Rule = rule;
		for (std::string_view field : fields)
			constraint.Fields.emplace_back(field);
		constraint.IsValid = [isValid](const void* instance) { return isValid(*static_cast<const T*>(instance)); };
		return *this;
	}

	template<typename T>
	void TypeBuilder<T>::Finish()
	{
		// Stub until WP 2.2 (Arch D109): asserts instead of checking and completing the type
		OX_CORE_ASSERT(false, "TypeBuilder::Finish of '{}' is completed by WP 2.2", m_Type.m_Name);
	}

	namespace Detail {

		template<typename T>
		TypeInfo BuildTypeInfo()
		{
			TypeInfo type;
			TypeBuilder<T> builder(type);
			DescribeType(builder);
			builder.Finish();
			return type;
		}

	}

	// The TypeInfo of T. The first call builds it from DescribeType<T> (thread-safe static initialization) and asserts
	// its completeness and name rules; afterwards it is immutable and lives until exit.
	template<typename T>
	const TypeInfo& GetTypeInfo()
	{
		static const TypeInfo Instance = Detail::BuildTypeInfo<T>();
		return Instance;
	}

	// Options of FromJSON, ValidateJSON and FromDocument
	struct JSONReadOptions
	{
		// Code of data errors (Arch D33): InvalidArgument for command params and Lua arguments, ParseError for
		// documents
		ErrorCode Code = ErrorCode::InvalidArgument;
		// Prepended to every error Pointer ("/Components/Transform")
		std::string PointerPrefix = {};
		// Turns an asset path into a handle of assetType ("" = any); without it, asset paths fail
		std::function<Result<AssetHandle>(std::string_view path, std::string_view assetType)> ResolveAssetPath = {};
		// Turns a "$name" batch reference into an entity UUID (scene.batch); without it, "$name" fails
		std::function<Result<UUID>(std::string_view reference)> ResolveEntityReference = {};
	};

	// The object with every field of instance, defaults included (Arch §8.2): handles as 16 lowercase hex digits or
	// null, enums by name, colors as sRGB arrays. Write it with WriteJSON for canonical bytes. Thread-safe for distinct
	// instances.
	JSON ToJSON(const TypeInfo& type, const void* instance);

	// Strict reading (Arch §8.2, Core.md §2.5): assigns the keys present in json and keeps the instance's value for
	// missing ones (Required fields fail); an unknown key fails with a did-you-mean suggestion from the field names and
	// Synonyms; wrong types, out-of-range values, non-finite numbers, bad enum names and broken constraints fail. The
	// first error is returned with options.Code and its JSON Pointer; the instance may then be partly updated, so
	// callers read into a temporary. Thread-safe for distinct instances.
	Result<void> FromJSON(const TypeInfo& type, const JSON& json, void* instance, const JSONReadOptions& options = {});

	// Every error FromJSON would report for json, at most 32, reading into a copy of the default instance (command
	// params: each error carries its pointer for error.data.Pointer). Empty when json is valid. Thread-safe.
	std::vector<Error> ValidateJSON(const TypeInfo& type, const JSON& json, const JSONReadOptions& options = {});

	// The type's JSON Schema in the Arch D39 subset (Core.md §2.6): object root, additionalProperties false, required
	// only when non-empty, default from the default instance; description adds units and what the subset cannot express
	// (cross-field rules, hex colors, reference forms). A schema accepts exactly what FromJSON accepts except those
	// rules. Canonical output keeps CommandsHash stable. Thread-safe.
	JSON GenerateJSONSchema(const TypeInfo& type);

	// The inspector label of a field: words split before a capital that follows a lowercase letter or digit and before
	// an acronym's last capital (UIText → "UI Text"), then the units in parentheses when not empty:
	// MakeDisplayName("VerticalFieldOfView", "deg") is "Vertical Field Of View (deg)". Thread-safe.
	std::string MakeDisplayName(std::string_view name, std::string_view units);

}
