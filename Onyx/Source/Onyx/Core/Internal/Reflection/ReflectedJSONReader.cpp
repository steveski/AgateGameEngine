#include "oxpch.h"

#include "Onyx/Core/Internal/Reflection/ReflectedJSONReader.h"

#include "Onyx/Core/Internal/JSONOrder.h"
#include "Onyx/Core/Internal/JSONTypeName.h"
#include "Onyx/Core/Internal/Reflection/FieldValues.h"
#include "Onyx/Core/Internal/UTF8.h"
#include "Onyx/Core/JSONReader.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The number of code points of text, or nullopt when text is not well-formed UTF-8
		std::optional<size_t> CountCodePoints(std::string_view text)
		{
			if (FindInvalidUTF8(text) != std::string_view::npos)
				return std::nullopt;
			// In well-formed UTF-8 every code point has exactly one byte that is no continuation byte
			return static_cast<size_t>(
				std::count_if(text.begin(), text.end(), [](char byte) { return !IsUTF8ContinuationByte(byte); }));
		}

		// What a message calls a value that has the wrong type or form: a string by its quoted text, anything else by
		// its JSON type ("an integer"), as JSONObjectReader and Scripts/OnyxJSON.py name it
		std::string DescribeActualValue(const JSON& value)
		{
			if (value.is_string())
				return QuoteText(value.get_ref<const std::string&>());
			return std::string(DescribeJSONType(value));
		}

		// What a value of kind must be, for "<subject> must be <expected>, not <value>"
		std::string_view DescribeExpectedValue(FieldKind kind)
		{
			switch (kind)
			{
				case FieldKind::Bool:
					return "true or false";
				case FieldKind::Float:
					return "a number";
				case FieldKind::Int:
				case FieldKind::UInt:
					return "an integer";
				case FieldKind::Vec2:
					return "an array of 2 numbers";
				case FieldKind::Vec3:
					return "an array of 3 numbers";
				case FieldKind::Vec4:
					return "an array of 4 numbers";
				case FieldKind::BVec3:
					return "an array of 3 booleans";
				case FieldKind::Color3:
					return "an array of 3 numbers or a \"#RRGGBB\" string";
				case FieldKind::Color4:
					return "an array of 4 numbers or a \"#RRGGBB\" or \"#RRGGBBAA\" string";
				case FieldKind::String:
				case FieldKind::Enum:
					return "a string";
				case FieldKind::StringList:
					return "an array of strings";
				case FieldKind::AssetRef:
					return "null, a 16-digit lowercase hex asset handle or an asset path";
				case FieldKind::AssetRefList:
					return "an array of asset handles or asset paths";
				case FieldKind::EntityRef:
					return "null, a 16-digit lowercase hex entity UUID or a \"$name\" reference";
				case FieldKind::EntityRefList:
					return "an array of entity UUIDs or \"$name\" references";
				case FieldKind::Struct:
				case FieldKind::JSONObject:
					return "an object";
				case FieldKind::StructList:
					return "an array of objects";
				case FieldKind::JSONValue:
				case FieldKind::Optional:
					return "a value";
			}
			return "a value";
		}

		// "A, B, C" for a hint
		std::string JoinNames(std::span<const std::string_view> names)
		{
			std::string joined;
			for (const std::string_view name : names)
			{
				if (!joined.empty())
					joined += ", ";
				joined += name;
			}
			return joined;
		}

		std::string_view Pluralize(size_t count, std::string_view singular, std::string_view plural)
		{
			return count == 1 ? singular : plural;
		}

		// "Subject[index]" for an element of a list or a component of a vector
		std::string GetElementSubject(std::string_view subject, size_t index)
		{
			return fmt::format("{}[{}]", subject, index);
		}

		// 16 hex digits in any case: the form of a handle, so an invalid one (upper case, all zeros) is reported as a
		// malformed handle rather than as an asset path
		bool HasHandleShape(std::string_view text)
		{
			return text.size() == 16 && std::all_of(text.begin(), text.end(), [](char character) {
				return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')
					|| (character >= 'A' && character <= 'F');
			});
		}

		std::optional<uint32_t> ParseHexDigit(char character)
		{
			if (character >= '0' && character <= '9')
				return static_cast<uint32_t>(character - '0');
			if (character >= 'a' && character <= 'f')
				return static_cast<uint32_t>(character - 'a' + 10);
			if (character >= 'A' && character <= 'F')
				return static_cast<uint32_t>(character - 'A' + 10);
			return std::nullopt;
		}

		size_t GetComponentCount(FieldKind kind)
		{
			switch (kind)
			{
				case FieldKind::Vec2:
					return 2;
				case FieldKind::Vec3:
				case FieldKind::Color3:
				case FieldKind::BVec3:
					return 3;
				default:
					return 4;
			}
		}

		// "in 0.001–1000000 kg" when Range declared both bounds, else the side that failed: "at least 0",
		// "greater than 0", "at most 10" (the effective bound: the declared one, else the value type's limit)
		std::string FormatRequirement(bool hasDeclaredMinimum, bool hasDeclaredMaximum, bool minimumExclusive,
			std::string_view minimum, std::string_view maximum, bool isBelowMinimum, std::string_view units)
		{
			std::string requirement;
			if (hasDeclaredMinimum && hasDeclaredMaximum)
			{
				requirement = minimumExclusive ? fmt::format("greater than {} and at most {}", minimum, maximum)
											   : fmt::format("in {}–{}", minimum, maximum);
			}
			else if (isBelowMinimum)
				requirement = fmt::format("{} {}", minimumExclusive ? "greater than" : "at least", minimum);
			else
				requirement = fmt::format("at most {}", maximum);
			if (!units.empty())
				requirement += fmt::format(" {}", units);
			return requirement;
		}

		// Which side of bounds a finite number outside them failed, judged as IsWithinFloatBounds judges it
		bool IsBelowFloatMinimum(double number, const FloatBounds& bounds)
		{
			if (number < -FloatRangeLimit || number > FloatRangeLimit)
				return number < 0.0;
			const auto value = static_cast<float>(number);
			const auto minimum = static_cast<float>(bounds.Minimum);
			return bounds.MinimumExclusive ? value <= minimum : value < minimum;
		}

		// For each element of values that is equivalent to an earlier one under isLess, a strict weak order of Value,
		// the pair (index of the first equivalent element, its own index), in index order. O(n log n), so a long list
		// from untrusted input stays cheap.
		template<typename Value, typename IsLess>
		std::vector<std::pair<size_t, size_t>> FindRepeatedElements(std::span<const Value> values, IsLess isLess)
		{
			std::vector<std::pair<size_t, size_t>> repeated;
			const auto compare = [&isLess](const Value* left, const Value* right) { return isLess(*left, *right); };
			std::map<const Value*, size_t, decltype(compare)> firstIndices(compare);
			for (size_t index = 0; index < values.size(); ++index)
			{
				const auto [found, isNew] = firstIndices.emplace(&values[index], index);
				if (!isNew)
					repeated.emplace_back(found->second, index);
			}
			return repeated;
		}

	}

	ReflectedJSONReader::ReflectedJSONReader(const JSONReadOptions& options, size_t maxErrors)
		: m_Options(options), m_MaxErrors(maxErrors)
	{
		OX_CORE_ASSERT(maxErrors > 0, "A JSON reader records at least one error");
	}

	std::vector<Error> ReflectedJSONReader::TakeErrors()
	{
		return std::exchange(m_Errors, {});
	}

	void ReflectedJSONReader::ReadObject(
		const TypeInfo& type, const JSON& object, void* instance, const std::string& pointer)
	{
		if (IsFull())
			return;
		if (!object.is_object())
		{
			AddTypeError(type.GetName(), "an object", object, pointer);
			return;
		}

		// Unknown keys first: a misspelled key is the likeliest mistake, and its suggestion names the field meant
		for (const auto& [key, value] : object.items())
		{
			if (type.FindField(key) == nullptr)
				AddUnknownKeyError(type, key, pointer);
			if (IsFull())
				return;
		}

		// Counted after the unknown keys, which are no fields: only an error of a field holds the constraints back
		const size_t errorCount = m_Errors.size();
		for (const FieldInfo& field : type.GetFields())
		{
			const std::string fieldPointer = AppendJSONPointer(pointer, field.Name);
			const auto found = object.find(field.Name);
			if (found != object.end())
				ReadField(type, field, *found, GetMemberAddress(instance, field), fieldPointer);
			else if (field.Required)
				AddError(fmt::format("{} needs '{}'", type.GetName(), field.Name), fieldPointer);
			if (IsFull())
				return;
		}

		// A rule reads several fields, so it is judged only on an object whose fields all read
		if (m_Errors.size() != errorCount)
			return;
		for (const ConstraintInfo& constraint : type.GetConstraints())
		{
			if (!constraint.IsValid(instance))
			{
				AddError(fmt::format("{}: {}", type.GetName(), constraint.Rule),
					AppendJSONPointer(pointer, constraint.Fields.front()));
			}
			if (IsFull())
				return;
		}
	}

	void ReflectedJSONReader::AddError(std::string message, std::string pointer, std::string hint)
	{
		if (IsFull())
			return;
		m_Errors.push_back(Error{ .Code = m_Options.Code,
			.Message = std::move(message),
			.Pointer = std::move(pointer),
			.Hint = std::move(hint) });
	}

	void ReflectedJSONReader::AddResolverError(Error error, std::string pointer)
	{
		if (IsFull())
			return;
		error.Pointer = std::move(pointer);
		m_Errors.push_back(std::move(error));
	}

	void ReflectedJSONReader::AddTypeError(
		std::string_view subject, std::string_view expected, const JSON& value, std::string pointer)
	{
		AddError(
			fmt::format("{} must be {}, not {}", subject, expected, DescribeActualValue(value)), std::move(pointer));
	}

	void ReflectedJSONReader::AddFloatRangeError(
		const FieldInfo& field, std::string_view subject, double number, std::string_view value, std::string pointer)
	{
		const FloatBounds bounds = GetFloatBounds(field);
		const std::string requirement = FormatRequirement(field.Minimum.has_value(), field.Maximum.has_value(),
			bounds.MinimumExclusive, fmt::format("{}", bounds.Minimum), fmt::format("{}", bounds.Maximum),
			IsBelowFloatMinimum(number, bounds), field.Units);
		AddError(fmt::format("{} must be {}, not {}", subject, requirement, value), std::move(pointer));
	}

	void ReflectedJSONReader::AddUnknownKeyError(
		const TypeInfo& type, const std::string& key, const std::string& pointer)
	{
		// Field names come first, so a tie between a field name and another field's synonym suggests the field name
		std::vector<std::string_view> candidates;
		std::vector<const FieldInfo*> candidateFields;
		std::vector<std::string_view> fieldNames;
		for (const FieldInfo& field : type.GetFields())
		{
			candidates.push_back(field.Name);
			candidateFields.push_back(&field);
			fieldNames.push_back(field.Name);
		}
		for (const FieldInfo& field : type.GetFields())
		{
			for (const std::string& synonym : field.Synonyms)
			{
				candidates.push_back(synonym);
				candidateFields.push_back(&field);
			}
		}

		std::string message = fmt::format("{} has no field {}", type.GetName(), QuoteText(key));
		if (const std::optional<std::string_view> closest = FindClosestName(key, candidates); closest.has_value())
		{
			// FindClosestName returns a view of the chosen candidate itself, so its address identifies the candidate
			for (size_t index = 0; index < candidates.size(); ++index)
			{
				if (candidates[index].data() == closest->data() && candidates[index].size() == closest->size())
				{
					message += fmt::format("; did you mean '{}'?", candidateFields[index]->Name);
					break;
				}
			}
		}
		const std::string hint = fieldNames.empty()
			? fmt::format("{} has no fields.", type.GetName())
			: fmt::format("The fields of {} are {}.", type.GetName(), JoinNames(fieldNames));
		AddError(std::move(message), AppendJSONPointer(pointer, key), hint);
	}

	void ReflectedJSONReader::ReadField(
		const TypeInfo& type, const FieldInfo& field, const JSON& value, void* member, const std::string& pointer)
	{
		const std::string subject = fmt::format("{}.{}", type.GetName(), field.Name);
		switch (field.Kind)
		{
			case FieldKind::Optional:
			{
				if (value.is_null())
				{
					field.Optional->Reset(member);
					return;
				}
				std::optional<ParsedValue> parsed = ParseValue(field.OptionalKind, field, value, subject, pointer);
				if (parsed.has_value())
					StoreValue(field.OptionalKind, field, *parsed, field.Optional->Emplace(member));
				return;
			}
			case FieldKind::Struct:
				if (value.is_object())
					ReadObject(*field.StructType, value, member, pointer);
				else
					AddTypeError(subject, DescribeExpectedValue(field.Kind), value, pointer);
				return;
			case FieldKind::StringList:
			case FieldKind::AssetRefList:
			case FieldKind::EntityRefList:
				ReadList(field, value, member, subject, pointer);
				return;
			case FieldKind::StructList:
				ReadStructList(field, value, member, subject, pointer);
				return;
			case FieldKind::JSONObject:
				if (value.is_object())
					*static_cast<JSON*>(member) = value;
				else
					AddTypeError(subject, DescribeExpectedValue(field.Kind), value, pointer);
				return;
			case FieldKind::JSONValue:
				*static_cast<JSON*>(member) = value;
				return;
			default:
			{
				std::optional<ParsedValue> parsed = ParseValue(field.Kind, field, value, subject, pointer);
				if (parsed.has_value())
					StoreValue(field.Kind, field, *parsed, member);
				return;
			}
		}
	}

	bool ReflectedJSONReader::CheckCount(
		const FieldInfo& field, size_t count, std::string_view subject, const std::string& pointer)
	{
		if (field.MinimumCount.has_value() && count < *field.MinimumCount)
		{
			AddError(fmt::format("{} has {} {}; at least {}", subject, count, Pluralize(count, "element", "elements"),
						 *field.MinimumCount),
				pointer);
			return false;
		}
		if (field.MaximumCount.has_value() && count > *field.MaximumCount)
		{
			AddError(fmt::format("{} has {} {}; at most {}", subject, count, Pluralize(count, "element", "elements"),
						 *field.MaximumCount),
				pointer);
			return false;
		}
		return true;
	}

	void ReflectedJSONReader::ReadList(
		const FieldInfo& field, const JSON& value, void* member, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_array())
		{
			AddTypeError(subject, DescribeExpectedValue(field.Kind), value, pointer);
			return;
		}
		if (!CheckCount(field, value.size(), subject, pointer))
			return;

		switch (field.Kind)
		{
			case FieldKind::StringList:
				ReadElements<std::string>(
					field, value, member, subject, pointer,
					[this, &field](
						const JSON& element, const std::string& elementSubject, const std::string& elementPointer) {
						return ParseString(field, element, elementSubject, elementPointer);
					},
					[](const std::string& text) { return QuoteText(text); });
				return;
			case FieldKind::AssetRefList:
				ReadElements<AssetHandle>(
					field, value, member, subject, pointer,
					[this, &field](
						const JSON& element, const std::string& elementSubject, const std::string& elementPointer) {
						return ParseAssetReference(field, element, true, elementSubject, elementPointer);
					},
					[](AssetHandle handle) { return handle.ToString(); });
				return;
			case FieldKind::EntityRefList:
				ReadElements<UUID>(
					field, value, member, subject, pointer,
					[this](const JSON& element, const std::string& elementSubject, const std::string& elementPointer) {
						return ParseEntityReference(element, true, elementSubject, elementPointer);
					},
					[](UUID entity) { return entity.ToString(); });
				return;
			default:
				OX_CORE_ASSERT(
					false, "ReadList reads StringList, AssetRefList and EntityRefList fields, not {}", field.Name);
				return;
		}
	}

	template<typename Element, typename Parse, typename Describe>
	void ReflectedJSONReader::ReadElements(const FieldInfo& field, const JSON& value, void* member,
		const std::string& subject, const std::string& pointer, Parse parse, Describe describe)
	{
		const size_t errorCount = m_Errors.size();
		std::vector<Element> elements;
		elements.reserve(value.size());
		for (size_t index = 0; index < value.size() && !IsFull(); ++index)
		{
			std::optional<Element> element =
				parse(value[index], GetElementSubject(subject, index), AppendJSONPointer(pointer, index));
			if (element.has_value())
				elements.push_back(std::move(*element));
		}
		if (m_Errors.size() != errorCount)
			return;

		if (field.Unique)
		{
			for (const auto& [first, repeated] : FindRepeatedElements<Element>(elements, std::less<Element>()))
			{
				AddError(fmt::format("{} repeats element {} ({})", GetElementSubject(subject, repeated), first,
							 describe(elements[repeated])),
					AppendJSONPointer(pointer, repeated));
			}
			if (m_Errors.size() != errorCount)
				return;
		}
		*static_cast<std::vector<Element>*>(member) = std::move(elements);
	}

	void ReflectedJSONReader::ReadStructList(
		const FieldInfo& field, const JSON& value, void* member, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_array())
		{
			AddTypeError(subject, DescribeExpectedValue(field.Kind), value, pointer);
			return;
		}
		if (!CheckCount(field, value.size(), subject, pointer))
			return;

		const size_t errorCount = m_Errors.size();
		for (size_t index = 0; index < value.size() && !IsFull(); ++index)
		{
			if (!value[index].is_object())
			{
				AddTypeError(
					GetElementSubject(subject, index), "an object", value[index], AppendJSONPointer(pointer, index));
			}
		}
		if (m_Errors.size() != errorCount)
			return;

		// A new element has no earlier value to keep, so each one starts from the element type's defaults
		field.List->Resize(member, 0);
		field.List->Resize(member, value.size());
		for (size_t index = 0; index < value.size() && !IsFull(); ++index)
		{
			ReadObject(*field.StructType, value[index], field.List->GetElement(member, index),
				AppendJSONPointer(pointer, index));
		}
		if (m_Errors.size() != errorCount || !field.Unique)
			return;

		// Elements are compared as the JSON values they were read from, which is what uniqueItems compares, and through
		// CompareJSON: nlohmann's own < orders arrays and objects by their elements' types alone where the standard
		// library lacks __cpp_lib_three_way_comparison (Xcode 16.0's libc++), and it converts mixed number types with a
		// loss
		const auto isLess = [](const JSON& left, const JSON& right) { return CompareJSON(left, right) < 0; };
		for (const auto& [first, repeated] : FindRepeatedElements<JSON>(value.get_ref<const JSON::array_t&>(), isLess))
		{
			AddError(fmt::format("{} repeats element {}", GetElementSubject(subject, repeated), first),
				AppendJSONPointer(pointer, repeated));
		}
	}

	std::optional<ReflectedJSONReader::ParsedValue> ReflectedJSONReader::ParseValue(FieldKind kind,
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		switch (kind)
		{
			case FieldKind::Bool:
				if (!value.is_boolean())
				{
					AddTypeError(subject, DescribeExpectedValue(kind), value, pointer);
					return std::nullopt;
				}
				return ParsedValue(std::in_place_type<bool>, value.get<bool>());
			case FieldKind::Float:
				if (const std::optional<float> number = ParseFloat(field, value, subject, pointer); number.has_value())
					return ParsedValue(std::in_place_type<float>, *number);
				return std::nullopt;
			case FieldKind::Int:
			case FieldKind::UInt:
				if (const std::optional<int64_t> integer = ParseInteger(field, value, subject, pointer);
					integer.has_value())
					return ParsedValue(std::in_place_type<int64_t>, *integer);
				return std::nullopt;
			case FieldKind::Vec2:
			case FieldKind::Vec3:
			case FieldKind::Vec4:
			case FieldKind::Color3:
			case FieldKind::Color4:
				return ParseFloatVector(kind, field, value, subject, pointer);
			case FieldKind::BVec3:
			{
				if (!value.is_array())
				{
					AddTypeError(subject, DescribeExpectedValue(kind), value, pointer);
					return std::nullopt;
				}
				if (value.size() != 3)
				{
					AddError(fmt::format("{} must have 3 elements, not {}", subject, value.size()), pointer);
					return std::nullopt;
				}
				glm::bvec3 components(false);
				bool isValid = true;
				for (glm::length_t index = 0; index < 3; ++index)
				{
					const auto element = static_cast<size_t>(index);
					if (value[element].is_boolean())
						components[index] = value[element].get<bool>();
					else
					{
						AddTypeError(GetElementSubject(subject, element), "true or false", value[element],
							AppendJSONPointer(pointer, element));
						isValid = false;
					}
				}
				if (!isValid)
					return std::nullopt;
				return ParsedValue(std::in_place_type<glm::bvec3>, components);
			}
			case FieldKind::String:
				if (std::optional<std::string> text = ParseString(field, value, subject, pointer); text.has_value())
					return ParsedValue(std::in_place_type<std::string>, std::move(*text));
				return std::nullopt;
			case FieldKind::Enum:
				if (const std::optional<EnumValue> enumerator = ParseEnum(field, value, subject, pointer);
					enumerator.has_value())
					return ParsedValue(std::in_place_type<EnumValue>, *enumerator);
				return std::nullopt;
			case FieldKind::AssetRef:
				if (const std::optional<AssetHandle> handle =
						ParseAssetReference(field, value, false, subject, pointer);
					handle.has_value())
					return ParsedValue(std::in_place_type<AssetHandle>, *handle);
				return std::nullopt;
			case FieldKind::EntityRef:
				if (const std::optional<UUID> entity = ParseEntityReference(value, false, subject, pointer);
					entity.has_value())
					return ParsedValue(std::in_place_type<UUID>, *entity);
				return std::nullopt;
			default:
				OX_CORE_ASSERT(false, "ParseValue does not read the field kind of {}", subject);
				return std::nullopt;
		}
	}

	std::optional<float> ReflectedJSONReader::ParseFloat(
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_number())
		{
			AddTypeError(subject, "a number", value, pointer);
			return std::nullopt;
		}
		const auto number = value.get<double>();
		if (!std::isfinite(number))
		{
			AddError(fmt::format("{} must be a finite number, not {}", subject, FormatJSONNumber(value)), pointer);
			return std::nullopt;
		}
		if (!IsWithinFloatBounds(number, GetFloatBounds(field)))
		{
			AddFloatRangeError(field, subject, number, FormatJSONNumber(value), pointer);
			return std::nullopt;
		}
		return static_cast<float>(number);
	}

	std::optional<int64_t> ReflectedJSONReader::ParseInteger(
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_number())
		{
			AddTypeError(subject, "an integer", value, pointer);
			return std::nullopt;
		}

		// JSON Schema 2020-12 integers include numbers with a zero fractional part (2.0)
		const IntegerBounds bounds = GetIntegerBounds(field);
		bool isBelowMinimum = false;
		bool isAboveMaximum = false;
		int64_t integer = 0;
		if (value.is_number_unsigned())
		{
			const auto number = value.get<uint64_t>();
			if (number > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
				isAboveMaximum = true;
			else
				integer = static_cast<int64_t>(number);
		}
		else if (value.is_number_integer())
			integer = value.get<int64_t>();
		else
		{
			const auto number = value.get<double>();
			if (!std::isfinite(number) || std::trunc(number) != number)
			{
				AddError(fmt::format("{} must be an integer, not {}", subject, FormatJSONNumber(value)), pointer);
				return std::nullopt;
			}
			// Every bound lies within ±2^53 and converts to a double exactly
			if (number < static_cast<double>(bounds.Minimum))
				isBelowMinimum = true;
			else if (number > static_cast<double>(bounds.Maximum))
				isAboveMaximum = true;
			else
				integer = static_cast<int64_t>(number);
		}

		if (!isBelowMinimum && !isAboveMaximum)
		{
			isBelowMinimum = bounds.MinimumExclusive ? integer <= bounds.Minimum : integer < bounds.Minimum;
			isAboveMaximum = integer > bounds.Maximum;
		}
		if (isBelowMinimum || isAboveMaximum)
		{
			const std::string requirement =
				FormatRequirement(field.Minimum.has_value(), field.Maximum.has_value(), bounds.MinimumExclusive,
					fmt::format("{}", bounds.Minimum), fmt::format("{}", bounds.Maximum), isBelowMinimum, field.Units);
			AddError(fmt::format("{} must be {}, not {}", subject, requirement, FormatJSONNumber(value)), pointer);
			return std::nullopt;
		}
		return integer;
	}

	std::optional<ReflectedJSONReader::ParsedValue> ReflectedJSONReader::ParseFloatVector(FieldKind kind,
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		if ((kind == FieldKind::Color3 || kind == FieldKind::Color4) && value.is_string())
			return ParseHexColor(kind, field, value, subject, pointer);
		if (!value.is_array())
		{
			AddTypeError(subject, DescribeExpectedValue(kind), value, pointer);
			return std::nullopt;
		}
		const size_t count = GetComponentCount(kind);
		if (value.size() != count)
		{
			AddError(fmt::format("{} must have {} elements, not {}", subject, count, value.size()), pointer);
			return std::nullopt;
		}

		std::array<float, 4> components = {};
		bool isValid = true;
		for (size_t index = 0; index < count; ++index)
		{
			const std::optional<float> component =
				ParseFloat(field, value[index], GetElementSubject(subject, index), AppendJSONPointer(pointer, index));
			if (component.has_value())
				components[index] = *component;
			else
				isValid = false;
		}
		if (!isValid)
			return std::nullopt;
		switch (count)
		{
			case 2:
				return ParsedValue(std::in_place_type<glm::vec2>, components[0], components[1]);
			case 3:
				return ParsedValue(std::in_place_type<glm::vec3>, components[0], components[1], components[2]);
			default:
				return ParsedValue(
					std::in_place_type<glm::vec4>, components[0], components[1], components[2], components[3]);
		}
	}

	std::optional<ReflectedJSONReader::ParsedValue> ReflectedJSONReader::ParseHexColor(FieldKind kind,
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		// "#RRGGBB", and for Color4 also "#RRGGBBAA", in any hex case; RRGGBB alone means alpha 1
		const std::string& text = value.get_ref<const std::string&>();
		const bool hasValidLength = text.size() == 7 || (kind == FieldKind::Color4 && text.size() == 9);
		std::array<float, 4> components = { 0.0f, 0.0f, 0.0f, 1.0f };
		bool isValid = hasValidLength && text[0] == '#';
		for (size_t index = 0; isValid && 1 + 2 * index < text.size(); ++index)
		{
			const std::optional<uint32_t> high = ParseHexDigit(text[1 + 2 * index]);
			const std::optional<uint32_t> low = ParseHexDigit(text[2 + 2 * index]);
			if (high.has_value() && low.has_value())
				components[index] = static_cast<float>(*high * 16 + *low) / 255.0f;
			else
				isValid = false;
		}
		if (!isValid)
		{
			AddTypeError(subject, DescribeExpectedValue(kind), value, pointer);
			return std::nullopt;
		}

		// Bytes always lie in 0-1; a Range narrower than that can still reject them
		const FloatBounds bounds = GetFloatBounds(field);
		const size_t count = GetComponentCount(kind);
		for (size_t index = 0; index < count; ++index)
		{
			if (!IsWithinFloatBounds(components[index], bounds))
			{
				AddFloatRangeError(field, GetElementSubject(subject, index), components[index],
					fmt::format("{}", components[index]), pointer);
				isValid = false;
			}
		}
		if (!isValid)
			return std::nullopt;
		if (kind == FieldKind::Color3)
			return ParsedValue(std::in_place_type<glm::vec3>, components[0], components[1], components[2]);
		return ParsedValue(std::in_place_type<glm::vec4>, components[0], components[1], components[2], components[3]);
	}

	std::optional<std::string> ReflectedJSONReader::ParseString(
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_string())
		{
			AddTypeError(subject, "a string", value, pointer);
			return std::nullopt;
		}
		const std::string& text = value.get_ref<const std::string&>();
		// Lengths count code points, as JSON Schema's minLength and maxLength do (Arch D39)
		const std::optional<size_t> length = CountCodePoints(text);
		if (!length.has_value())
		{
			AddError(fmt::format("{} is not valid UTF-8", subject), pointer);
			return std::nullopt;
		}
		if (field.MinimumLength.has_value() && *length < *field.MinimumLength)
		{
			AddError(fmt::format("{} has {} {}; at least {}", subject, *length,
						 Pluralize(*length, "character", "characters"), *field.MinimumLength),
				pointer);
			return std::nullopt;
		}
		if (field.MaximumLength.has_value() && *length > *field.MaximumLength)
		{
			AddError(fmt::format("{} has {} {}; at most {}", subject, *length,
						 Pluralize(*length, "character", "characters"), *field.MaximumLength),
				pointer);
			return std::nullopt;
		}
		return text;
	}

	std::optional<ReflectedJSONReader::EnumValue> ReflectedJSONReader::ParseEnum(
		const FieldInfo& field, const JSON& value, const std::string& subject, const std::string& pointer)
	{
		if (!value.is_string())
		{
			AddTypeError(subject, "a string", value, pointer);
			return std::nullopt;
		}
		const std::string& name = value.get_ref<const std::string&>();
		for (size_t index = 0; index < field.EnumNames.size(); ++index)
		{
			if (field.EnumNames[index] == name)
				return EnumValue{ .Index = index };
		}

		const std::vector<std::string_view> names(field.EnumNames.begin(), field.EnumNames.end());
		std::string message = fmt::format("{} has no value {}", subject, QuoteText(name));
		if (const std::optional<std::string_view> closest = FindClosestName(name, names); closest.has_value())
			message += fmt::format("; did you mean '{}'?", *closest);
		AddError(std::move(message), pointer, fmt::format("The values of {} are {}.", subject, JoinNames(names)));
		return std::nullopt;
	}

	std::optional<AssetHandle> ReflectedJSONReader::ParseAssetReference(const FieldInfo& field, const JSON& value,
		bool isElement, const std::string& subject, const std::string& pointer)
	{
		if (value.is_null() && !isElement)
			return AssetHandle();
		const std::string_view expected = isElement ? "a 16-digit lowercase hex asset handle or an asset path"
													: DescribeExpectedValue(FieldKind::AssetRef);
		if (!value.is_string())
		{
			AddTypeError(subject, expected, value, pointer);
			return std::nullopt;
		}
		const std::string& text = value.get_ref<const std::string&>();
		if (std::optional<AssetHandle> handle = AssetHandle::Parse(text); handle.has_value())
			return handle;
		if (HasHandleShape(text))
		{
			AddError(fmt::format("{} has the malformed handle {}; a handle is 16 lowercase hex digits, not all zeros{}",
						 subject, QuoteText(text), isElement ? "" : " (null for none)"),
				pointer);
			return std::nullopt;
		}
		if (text.empty() || !CountCodePoints(text).has_value())
		{
			AddTypeError(subject, expected, value, pointer);
			return std::nullopt;
		}
		if (!m_Options.ResolveAssetPath)
		{
			AddError(fmt::format("{} names the asset path {}, which cannot be resolved here; use the asset's "
								 "16-digit lowercase hex handle",
						 subject, QuoteText(text)),
				pointer);
			return std::nullopt;
		}
		Result<AssetHandle> resolved = m_Options.ResolveAssetPath(text, field.AssetType);
		if (!resolved.IsOk())
		{
			AddResolverError(resolved.GetError(), pointer);
			return std::nullopt;
		}
		return resolved.GetValue();
	}

	std::optional<UUID> ReflectedJSONReader::ParseEntityReference(
		const JSON& value, bool isElement, const std::string& subject, const std::string& pointer)
	{
		if (value.is_null() && !isElement)
			return UUID();
		const std::string_view expected = isElement ? "a 16-digit lowercase hex entity UUID or a \"$name\" reference"
													: DescribeExpectedValue(FieldKind::EntityRef);
		if (!value.is_string())
		{
			AddTypeError(subject, expected, value, pointer);
			return std::nullopt;
		}
		const std::string& text = value.get_ref<const std::string&>();
		if (std::optional<UUID> entity = UUID::Parse(text); entity.has_value())
			return entity;
		if (HasHandleShape(text))
		{
			AddError(fmt::format("{} has the malformed UUID {}; a UUID is 16 lowercase hex digits, not all zeros{}",
						 subject, QuoteText(text), isElement ? "" : " (null for none)"),
				pointer);
			return std::nullopt;
		}
		if (text.size() < 2 || text.front() != '$' || !CountCodePoints(text).has_value())
		{
			AddTypeError(subject, expected, value, pointer);
			return std::nullopt;
		}
		if (!m_Options.ResolveEntityReference)
		{
			AddError(
				fmt::format("{} uses the batch reference {}, which cannot be resolved here", subject, QuoteText(text)),
				pointer);
			return std::nullopt;
		}
		Result<UUID> resolved = m_Options.ResolveEntityReference(text);
		if (!resolved.IsOk())
		{
			AddResolverError(resolved.GetError(), pointer);
			return std::nullopt;
		}
		return resolved.GetValue();
	}

	void ReflectedJSONReader::StoreValue(FieldKind kind, const FieldInfo& field, ParsedValue& value, void* address)
	{
		// The parsed alternative is the stored type, except that integers also need the field's kind and width
		std::visit(
			[kind, &field, address]<typename T>(T& parsed) {
				if constexpr (std::is_same_v<T, int64_t>)
				{
					// ParseInteger checked the value against the type's range
					if (kind == FieldKind::Int && field.ValueSize == 4)
						*static_cast<int32_t*>(address) = static_cast<int32_t>(parsed);
					else if (kind == FieldKind::Int)
						*static_cast<int64_t*>(address) = parsed;
					else if (field.ValueSize == 4)
						*static_cast<uint32_t*>(address) = static_cast<uint32_t>(parsed);
					else
						*static_cast<uint64_t*>(address) = static_cast<uint64_t>(parsed);
				}
				else if constexpr (std::is_same_v<T, EnumValue>)
					WriteEnumValue(address, field.ValueSize, parsed.Index);
				else
					*static_cast<T*>(address) = std::move(parsed);
			},
			value);
	}

}
