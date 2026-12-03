#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Strict reading of JSON into reflected instances (Arch §8.2; Core.md §2.5, §2.6), behind FromJSON and ValidateJSON.
// Module-private (Arch D28).
namespace Onyx::Utils {

	// Reads JSON objects into reflected instances and records what is wrong, for FromJSON (which keeps the first error)
	// and ValidateJSON (which keeps up to 32). Reading goes on after an error until maxErrors are recorded, in a fixed
	// order: in each object the unknown keys in key order, then the fields in declaration order (a missing Required key
	// or an invalid value; nested objects and list elements depth-first), then the constraints of an object whose
	// fields all read without error. Every error carries the options' code and the JSON Pointer of the offending value
	// (below the pointer passed to ReadObject), except a resolver's error, which keeps its own code. A value is stored
	// only when it is valid, but an object may be left partly updated. One reader per call, on one thread.
	class ReflectedJSONReader
	{
	public:
		ReflectedJSONReader(const JSONReadOptions& options, size_t maxErrors);

		// Reads object, which must be a JSON object, into instance, an instance of type; pointer is the JSON Pointer of
		// object
		void ReadObject(const TypeInfo& type, const JSON& object, void* instance, const std::string& pointer);
		// The recorded errors, in reading order; the reader keeps none
		std::vector<Error> TakeErrors();
	private:
		// An enumerator, by its value (index in FieldInfo::EnumNames)
		struct EnumValue
		{
			uint64_t Index = 0;
		};

		// One parsed value of a kind that ParseValue reads (Int and UInt as int64_t, Color3 and Color4 as vectors)
		using ParsedValue = std::variant<bool, float, int64_t, glm::vec2, glm::vec3, glm::vec4, glm::bvec3, std::string,
			EnumValue, AssetHandle, UUID>;

		bool IsFull() const { return m_Errors.size() >= m_MaxErrors; }

		// Records a data error with the options' code
		void AddError(std::string message, std::string pointer, std::string hint = {});
		// Records an error of a reference resolver: its code and text, at pointer
		void AddResolverError(Error error, std::string pointer);
		// "<subject> must be <expected>, not <value>"
		void AddTypeError(std::string_view subject, std::string_view expected, const JSON& value, std::string pointer);
		// "<subject> must be in <range>, not <value>" for a number outside a Float component's bounds
		void AddFloatRangeError(const FieldInfo& field, std::string_view subject, double number, std::string_view value,
			std::string pointer);
		void AddUnknownKeyError(const TypeInfo& type, const std::string& key, const std::string& pointer);

		void ReadField(
			const TypeInfo& type, const FieldInfo& field, const JSON& value, void* member, const std::string& pointer);
		// StringList, AssetRefList and EntityRefList
		void ReadList(const FieldInfo& field, const JSON& value, void* member, const std::string& subject,
			const std::string& pointer);
		// The elements of a ReadList array: each one parsed by parse(element, subject, pointer), which returns an
		// optional Element, then Unique checked (describe(element) names a repeated one); the member, a
		// std::vector<Element>, is assigned only when every element is valid
		template<typename Element, typename Parse, typename Describe>
		void ReadElements(const FieldInfo& field, const JSON& value, void* member, const std::string& subject,
			const std::string& pointer, Parse parse, Describe describe);
		void ReadStructList(const FieldInfo& field, const JSON& value, void* member, const std::string& subject,
			const std::string& pointer);
		// Checks the element count of a list against Count; records the error and returns false when it is outside
		bool CheckCount(const FieldInfo& field, size_t count, std::string_view subject, const std::string& pointer);

		// Parses value as a value of kind (a kind that is no list, struct, JSON or Optional); records the errors and
		// returns nullopt when it is invalid
		std::optional<ParsedValue> ParseValue(FieldKind kind, const FieldInfo& field, const JSON& value,
			const std::string& subject, const std::string& pointer);
		// A Float field or one component of a vector or color
		std::optional<float> ParseFloat(
			const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer);
		std::optional<int64_t> ParseInteger(
			const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer);
		std::optional<ParsedValue> ParseFloatVector(FieldKind kind, const FieldInfo& field, const JSON& value,
			const std::string& subject, const std::string& pointer);
		std::optional<ParsedValue> ParseHexColor(FieldKind kind, const FieldInfo& field, const JSON& value,
			const std::string& subject, const std::string& pointer);
		// A String field or one element of a StringList
		std::optional<std::string> ParseString(
			const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer);
		std::optional<EnumValue> ParseEnum(
			const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer);
		// isElement: an element of a list, which is never null
		std::optional<AssetHandle> ParseAssetReference(const FieldInfo& field, const JSON& value, bool isElement,
			const std::string& subject, const std::string& pointer);
		std::optional<UUID> ParseEntityReference(
			const JSON& value, bool isElement, const std::string& subject, const std::string& pointer);

		// Stores a value that ParseValue returned for kind into the object of that kind at address
		static void StoreValue(FieldKind kind, const FieldInfo& field, ParsedValue& value, void* address);
	private:
		const JSONReadOptions& m_Options;
		size_t m_MaxErrors = 1;
		std::vector<Error> m_Errors;
	};

}
