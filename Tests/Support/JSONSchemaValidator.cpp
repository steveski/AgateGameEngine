#include "oxpch.h"

#include "Support/JSONSchemaValidator.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONOrder.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The keywords and forms of the subset follow Design/Core.md §2.6 and Design/Automation.md §2.2; what each keyword
// means follows JSON Schema 2020-12 (Validation §6, Core §10.3.2).
namespace Onyx::Testing {

	namespace {

		// The keywords of the Arch D39 subset, in the order of Design/Core.md §2.6
		constexpr std::array<std::string_view, 16> SubsetKeywords = { "type", "properties", "required",
			"additionalProperties", "enum", "minimum", "maximum", "exclusiveMinimum", "items", "minItems", "maxItems",
			"minLength", "maxLength", "uniqueItems", "description", "default" };

		// The type names of JSON Schema 2020-12 (Validation §6.1.1)
		constexpr std::array<std::string_view, 7> TypeNames = { "null", "boolean", "object", "array", "number",
			"string", "integer" };

		bool IsSubsetKeyword(std::string_view keyword)
		{
			return std::find(SubsetKeywords.begin(), SubsetKeywords.end(), keyword) != SubsetKeywords.end();
		}

		bool IsTypeName(std::string_view name)
		{
			return std::find(TypeNames.begin(), TypeNames.end(), name) != TypeNames.end();
		}

		// "a, b, c"
		std::string JoinNames(std::span<const std::string_view> names)
		{
			std::string text;
			for (const std::string_view name : names)
			{
				if (!text.empty())
					text += ", ";
				text += name;
			}
			return text;
		}

		// "a", "a or b", "a, b or c"
		std::string JoinAlternatives(const std::vector<std::string>& alternatives)
		{
			std::string text;
			for (size_t index = 0; index < alternatives.size(); ++index)
			{
				if (index > 0)
					text += index + 1 == alternatives.size() ? " or " : ", ";
				text += alternatives[index];
			}
			return text;
		}

		// "1 item", "2 items"
		std::string Pluralize(size_t count, std::string_view singular, std::string_view plural)
		{
			return fmt::format("{} {}", count, count == 1 ? singular : plural);
		}

		// A number with a zero fractional part, which JSON Schema 2020-12 calls an integer (2.0 included)
		bool IsIntegral(const JSON& value)
		{
			// nlohmann's integer test holds for its signed and its unsigned integers
			if (value.is_number_integer())
				return true;
			if (!value.is_number_float())
				return false;
			const auto number = value.get<double>();
			return std::isfinite(number) && std::trunc(number) == number;
		}

		bool IsFiniteNumber(const JSON& value)
		{
			return value.is_number() && (!value.is_number_float() || std::isfinite(value.get<double>()));
		}

		// The non-negative integer that minItems, maxItems, minLength and maxLength take (Validation §6.3, §6.4)
		bool IsNonNegativeInteger(const JSON& value)
		{
			return IsIntegral(value) && Utils::CompareJSON(value, JSON(0)) >= 0;
		}

		// JSON text holds well-formed UTF-8 only. Core's canonical writer (Onyx/Core/JSONWriter.h) judges that for all
		// of Onyx, so the validator asks it instead of decoding UTF-8 a second time.
		bool IsWellFormedUTF8(const std::string& text)
		{
			return WriteJSONCompact(JSON(text)).IsOk();
		}

		// False for the scalars that JSON text cannot hold: NaN, infinities, strings that are not well-formed UTF-8,
		// binary and discarded values
		bool HasJSONText(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::number_float:
					return std::isfinite(value.get<double>());
				case JSON::value_t::string:
					return IsWellFormedUTF8(value.get_ref<const std::string&>());
				case JSON::value_t::binary:
				case JSON::value_t::discarded:
					return false;
				default:
					return true;
			}
		}

		// A value as messages show it: a number by its exact value, null, a boolean or a string by its JSON text, and
		// an array or object by its kind and size
		std::string DescribeValue(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::number_integer:
					return fmt::format("{}", value.get<int64_t>());
				case JSON::value_t::number_unsigned:
					return fmt::format("{}", value.get<uint64_t>());
				case JSON::value_t::number_float:
				{
					// fmt's shortest digits of the double itself: the canonical writer gives a value that float32
					// represents its shortest float32 digits, which may name another double
					const auto number = value.get<double>();
					if (std::isnan(number))
						return "NaN";
					if (std::isinf(number))
						return number > 0.0 ? "Infinity" : "-Infinity";
					return fmt::format("{}", number);
				}
				case JSON::value_t::array:
					return fmt::format("an array of {}", Pluralize(value.size(), "item", "items"));
				case JSON::value_t::object:
					return fmt::format("an object of {}", Pluralize(value.size(), "member", "members"));
				case JSON::value_t::binary:
					return "a binary value";
				case JSON::value_t::discarded:
					return "a discarded value";
				default:
					break;
			}
			// Null, a boolean or a string; the writer refuses only a string that is not well-formed UTF-8
			const Result<std::string> text = WriteJSONCompact(value);
			return text.IsOk() ? text.GetValue() : std::string("a string that is not well-formed UTF-8");
		}

		// How messages name a value of a JSON Schema type
		std::string_view DescribeTypeName(std::string_view name)
		{
			if (name == "null")
				return "null";
			if (name == "boolean")
				return "a boolean";
			if (name == "object")
				return "an object";
			if (name == "array")
				return "an array";
			if (name == "number")
				return "a number";
			if (name == "string")
				return "a string";
			return "an integer";
		}

		// Whether value has the type name (Validation §6.1.1): "number" takes every number and "integer" those with a
		// zero fractional part
		bool HasType(const JSON& value, std::string_view name)
		{
			if (name == "null")
				return value.is_null();
			if (name == "boolean")
				return value.is_boolean();
			if (name == "object")
				return value.is_object();
			if (name == "array")
				return value.is_array();
			if (name == "string")
				return value.is_string();
			if (name == "number")
				return value.is_number();
			return name == "integer" && IsIntegral(value);
		}

		// The keyword of a schema that CheckSchema accepted, or null when the schema does not have it
		const JSON* FindKeyword(const JSON& schema, std::string_view keyword)
		{
			const auto found = schema.find(keyword);
			return found != schema.end() ? &*found : nullptr;
		}

		// Schema checks: each problem is an Error at its pointer into the schema

		void AddProblem(std::vector<Error>& problems, ErrorCode code, std::string pointer, std::string message,
			std::string hint = {})
		{
			problems.push_back(Error{
				.Code = code, .Message = std::move(message), .Pointer = std::move(pointer), .Hint = std::move(hint) });
		}

		void CheckSchema(const JSON& schema, const std::string& pointer, std::vector<Error>& problems);

		// A type name, or a non-empty array of distinct ones
		void CheckTypeNames(const JSON& value, const std::string& pointer, std::vector<Error>& problems)
		{
			const std::string hint = fmt::format("The type names are {}.", JoinNames(TypeNames));
			const auto checkName = [&problems, &hint](const JSON& name, const std::string& namePointer) {
				if (!name.is_string())
				{
					AddProblem(problems, ErrorCode::InvalidArgument, namePointer,
						fmt::format("'type' names a type by a string, not by {}", DescribeValue(name)), hint);
				}
				else if (!IsTypeName(name.get_ref<const std::string&>()))
				{
					AddProblem(problems, ErrorCode::InvalidArgument, namePointer,
						fmt::format("'type' names {}, which is no type of JSON Schema", DescribeValue(name)), hint);
				}
			};

			if (value.is_string())
			{
				checkName(value, pointer);
				return;
			}
			if (!value.is_array() || value.empty())
			{
				AddProblem(problems, ErrorCode::InvalidArgument, pointer,
					fmt::format(
						"'type' must be a type name or a non-empty array of them, not {}", DescribeValue(value)),
					hint);
				return;
			}
			const JSON::array_t& names = value.get_ref<const JSON::array_t&>();
			for (size_t index = 0; index < names.size(); ++index)
			{
				const std::string namePointer = AppendJSONPointer(pointer, index);
				checkName(names[index], namePointer);
				// JSON Schema requires distinct names (Validation §6.1.1)
				const bool isRepeated = names[index].is_string()
					&& std::any_of(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(index),
						[&names, index](
							const JSON& earlier) { return Utils::CompareJSON(earlier, names[index]) == 0; });
				if (isRepeated)
				{
					AddProblem(problems, ErrorCode::InvalidArgument, namePointer,
						fmt::format("'type' repeats {}", DescribeValue(names[index])));
				}
			}
		}

		// An array of distinct strings (Validation §6.5.3)
		void CheckRequiredNames(const JSON& value, const std::string& pointer, std::vector<Error>& problems)
		{
			if (!value.is_array())
			{
				AddProblem(problems, ErrorCode::InvalidArgument, pointer,
					fmt::format("'required' must be an array of property names, not {}", DescribeValue(value)));
				return;
			}
			const JSON::array_t& names = value.get_ref<const JSON::array_t&>();
			for (size_t index = 0; index < names.size(); ++index)
			{
				const std::string namePointer = AppendJSONPointer(pointer, index);
				if (!names[index].is_string())
				{
					AddProblem(problems, ErrorCode::InvalidArgument, namePointer,
						fmt::format("'required' names a property by a string, not by {}", DescribeValue(names[index])));
					continue;
				}
				const bool isRepeated = std::any_of(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(index),
					[&names, index](const JSON& earlier) { return Utils::CompareJSON(earlier, names[index]) == 0; });
				if (isRepeated)
				{
					AddProblem(problems, ErrorCode::InvalidArgument, namePointer,
						fmt::format("'required' repeats {}", DescribeValue(names[index])));
				}
			}
		}

		// The value of one keyword of the subset
		void CheckKeyword(
			std::string_view keyword, const JSON& value, const std::string& pointer, std::vector<Error>& problems)
		{
			const auto addWrongForm = [&problems, &pointer, keyword, &value](std::string_view form) {
				AddProblem(problems, ErrorCode::InvalidArgument, pointer,
					fmt::format("'{}' must be {}, not {}", keyword, form, DescribeValue(value)));
			};

			if (keyword == "type")
				CheckTypeNames(value, pointer, problems);
			else if (keyword == "properties")
			{
				if (!value.is_object())
				{
					addWrongForm("an object of schemas");
					return;
				}
				for (const auto& [name, schema] : value.get_ref<const JSON::object_t&>())
					CheckSchema(schema, AppendJSONPointer(pointer, name), problems);
			}
			else if (keyword == "required")
				CheckRequiredNames(value, pointer, problems);
			else if (keyword == "additionalProperties")
			{
				if (value.is_object())
				{
					AddProblem(problems, ErrorCode::Unsupported, pointer,
						"A schema as additionalProperties is outside the Arch D39 subset, which takes true or false");
				}
				else if (!value.is_boolean())
					addWrongForm("true or false");
			}
			else if (keyword == "enum")
			{
				if (!value.is_array() || value.empty())
					addWrongForm("a non-empty array");
			}
			else if (keyword == "minimum" || keyword == "maximum" || keyword == "exclusiveMinimum")
			{
				if (!IsFiniteNumber(value))
					addWrongForm("a finite number");
			}
			else if (keyword == "items")
				CheckSchema(value, pointer, problems);
			else if (keyword == "minItems" || keyword == "maxItems" || keyword == "minLength" || keyword == "maxLength")
			{
				if (!IsNonNegativeInteger(value))
					addWrongForm("a non-negative integer");
			}
			else if (keyword == "uniqueItems")
			{
				if (!value.is_boolean())
					addWrongForm("true or false");
			}
			else if (keyword == "description")
			{
				if (!value.is_string())
					addWrongForm("a string");
			}
			// default takes any value
		}

		void CheckSchema(const JSON& schema, const std::string& pointer, std::vector<Error>& problems)
		{
			if (schema.is_boolean())
			{
				AddProblem(problems, ErrorCode::Unsupported, pointer,
					"A boolean schema is outside the Arch D39 subset, whose schemas are objects");
				return;
			}
			if (!schema.is_object())
			{
				AddProblem(problems, ErrorCode::InvalidArgument, pointer,
					fmt::format("A schema must be an object, not {}", DescribeValue(schema)));
				return;
			}
			for (const auto& [keyword, value] : schema.get_ref<const JSON::object_t&>())
			{
				const std::string keywordPointer = AppendJSONPointer(pointer, keyword);
				if (IsSubsetKeyword(keyword))
					CheckKeyword(keyword, value, keywordPointer, problems);
				else
				{
					AddProblem(problems, ErrorCode::Unsupported, keywordPointer,
						fmt::format("The keyword '{}' is outside the Arch D39 subset", keyword),
						fmt::format("The subset has the keywords {}.", JoinNames(SubsetKeywords)));
				}
			}
		}

		// Instance checks: each violation names its value and the keyword it breaks

		void AddViolation(std::vector<JSONSchemaViolation>& violations, const std::string& pointer,
			std::string schemaPointer, std::string message)
		{
			violations.push_back(JSONSchemaViolation{
				.InstancePointer = pointer, .SchemaPointer = std::move(schemaPointer), .Message = std::move(message) });
		}

		// Every value in value, at pointer, that JSON text cannot hold
		void CollectUnwritableValues(
			const JSON& value, const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			switch (value.type())
			{
				case JSON::value_t::number_float:
					if (!HasJSONText(value))
					{
						AddViolation(violations, pointer, {},
							fmt::format(
								"{} is not a JSON number, since JSON numbers are finite", DescribeValue(value)));
					}
					return;
				case JSON::value_t::string:
					if (!HasJSONText(value))
						AddViolation(
							violations, pointer, {}, "The string is not well-formed UTF-8, as JSON text must be");
					return;
				case JSON::value_t::binary:
					AddViolation(violations, pointer, {}, "A binary value has no JSON text");
					return;
				case JSON::value_t::discarded:
					AddViolation(violations, pointer, {}, "A discarded value has no JSON text");
					return;
				case JSON::value_t::array:
				{
					const JSON::array_t& elements = value.get_ref<const JSON::array_t&>();
					for (size_t index = 0; index < elements.size(); ++index)
						CollectUnwritableValues(elements[index], AppendJSONPointer(pointer, index), violations);
					return;
				}
				case JSON::value_t::object:
					for (const auto& [key, member] : value.get_ref<const JSON::object_t&>())
					{
						if (IsWellFormedUTF8(key))
							CollectUnwritableValues(member, AppendJSONPointer(pointer, key), violations);
						else
						{
							AddViolation(violations, pointer, {},
								"A key of the object is not well-formed UTF-8, as JSON text must be");
						}
					}
					return;
				default:
					return;
			}
		}

		void ValidateValue(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations);

		void ValidateType(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			const JSON* type = FindKeyword(schema, "type");
			if (type == nullptr)
				return;
			// CheckTypeNames accepted a type name or a non-empty array of them
			std::vector<std::string_view> names;
			if (type->is_string())
				names.emplace_back(type->get_ref<const std::string&>());
			else
			{
				for (const JSON& name : type->get_ref<const JSON::array_t&>())
					names.emplace_back(name.get_ref<const std::string&>());
			}
			if (std::any_of(
					names.begin(), names.end(), [&value](std::string_view name) { return HasType(value, name); }))
				return;

			std::vector<std::string> expected;
			expected.reserve(names.size());
			for (const std::string_view name : names)
				expected.emplace_back(DescribeTypeName(name));
			AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "type"),
				fmt::format("{} is not {}", DescribeValue(value), JoinAlternatives(expected)));
		}

		void ValidateEnum(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			const JSON* allowed = FindKeyword(schema, "enum");
			if (allowed == nullptr)
				return;
			const JSON::array_t& candidates = allowed->get_ref<const JSON::array_t&>();
			const bool isListed = std::any_of(candidates.begin(), candidates.end(),
				[&value](const JSON& candidate) { return Utils::CompareJSON(value, candidate) == 0; });
			if (isListed)
				return;

			std::vector<std::string> listed;
			listed.reserve(candidates.size());
			for (const JSON& candidate : candidates)
				listed.push_back(DescribeValue(candidate));
			AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "enum"),
				fmt::format("{} is not one of the enum values {}", DescribeValue(value), JoinAlternatives(listed)));
		}

		void ValidateNumber(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			if (const JSON* minimum = FindKeyword(schema, "minimum");
				minimum != nullptr && Utils::CompareJSON(value, *minimum) < 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "minimum"),
					fmt::format("{} is below the minimum {}", DescribeValue(value), DescribeValue(*minimum)));
			}
			if (const JSON* minimum = FindKeyword(schema, "exclusiveMinimum");
				minimum != nullptr && Utils::CompareJSON(value, *minimum) <= 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "exclusiveMinimum"),
					fmt::format(
						"{} is not above the exclusive minimum {}", DescribeValue(value), DescribeValue(*minimum)));
			}
			if (const JSON* maximum = FindKeyword(schema, "maximum");
				maximum != nullptr && Utils::CompareJSON(value, *maximum) > 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "maximum"),
					fmt::format("{} is above the maximum {}", DescribeValue(value), DescribeValue(*maximum)));
			}
		}

		void ValidateString(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			const std::string& text = value.get_ref<const std::string&>();
			// HasJSONText accepted the text as well-formed UTF-8, in which each code point has exactly one byte that is
			// no continuation byte (10xxxxxx)
			const auto codePoints = static_cast<size_t>(std::count_if(
				text.begin(), text.end(), [](char byte) { return (static_cast<uint8_t>(byte) & 0xC0U) != 0x80U; }));
			const JSON length(static_cast<uint64_t>(codePoints));
			if (const JSON* minimum = FindKeyword(schema, "minLength");
				minimum != nullptr && Utils::CompareJSON(length, *minimum) < 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "minLength"),
					fmt::format("{} has {}, fewer than the minLength {}", DescribeValue(value),
						Pluralize(codePoints, "code point", "code points"), DescribeValue(*minimum)));
			}
			if (const JSON* maximum = FindKeyword(schema, "maxLength");
				maximum != nullptr && Utils::CompareJSON(length, *maximum) > 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "maxLength"),
					fmt::format("{} has {}, more than the maxLength {}", DescribeValue(value),
						Pluralize(codePoints, "code point", "code points"), DescribeValue(*maximum)));
			}
		}

		// The order of uniqueItems: two values are equivalent exactly when CompareJSON calls them equal (Q-u)
		struct ExactJSONLess
		{
			bool operator()(const JSON* left, const JSON* right) const { return Utils::CompareJSON(*left, *right) < 0; }
		};

		void ValidateArray(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			const JSON::array_t& elements = value.get_ref<const JSON::array_t&>();
			const JSON count(static_cast<uint64_t>(elements.size()));
			if (const JSON* minimum = FindKeyword(schema, "minItems");
				minimum != nullptr && Utils::CompareJSON(count, *minimum) < 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "minItems"),
					fmt::format("The array has {}, fewer than the minItems {}",
						Pluralize(elements.size(), "item", "items"), DescribeValue(*minimum)));
			}
			if (const JSON* maximum = FindKeyword(schema, "maxItems");
				maximum != nullptr && Utils::CompareJSON(count, *maximum) > 0)
			{
				AddViolation(violations, pointer, AppendJSONPointer(schemaPointer, "maxItems"),
					fmt::format("The array has {}, more than the maxItems {}",
						Pluralize(elements.size(), "item", "items"), DescribeValue(*maximum)));
			}
			if (const JSON* unique = FindKeyword(schema, "uniqueItems"); unique != nullptr && unique->get<bool>())
			{
				std::map<const JSON*, size_t, ExactJSONLess> firstIndices;
				for (size_t index = 0; index < elements.size(); ++index)
				{
					const auto [first, isFirst] = firstIndices.emplace(&elements[index], index);
					if (!isFirst)
					{
						AddViolation(violations, AppendJSONPointer(pointer, index),
							AppendJSONPointer(schemaPointer, "uniqueItems"),
							fmt::format("Item {} equals item {}, and uniqueItems is true", index, first->second));
					}
				}
			}
			if (const JSON* items = FindKeyword(schema, "items"); items != nullptr)
			{
				const std::string itemsPointer = AppendJSONPointer(schemaPointer, "items");
				for (size_t index = 0; index < elements.size(); ++index)
					ValidateValue(*items, itemsPointer, elements[index], AppendJSONPointer(pointer, index), violations);
			}
		}

		void ValidateObject(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			const JSON::object_t& members = value.get_ref<const JSON::object_t&>();
			if (const JSON* required = FindKeyword(schema, "required"); required != nullptr)
			{
				const JSON::array_t& names = required->get_ref<const JSON::array_t&>();
				const std::string requiredPointer = AppendJSONPointer(schemaPointer, "required");
				for (size_t index = 0; index < names.size(); ++index)
				{
					const std::string& name = names[index].get_ref<const std::string&>();
					if (!members.contains(name))
					{
						AddViolation(violations, pointer, AppendJSONPointer(requiredPointer, index),
							fmt::format("The object lacks the required property '{}'", name));
					}
				}
			}

			const JSON* properties = FindKeyword(schema, "properties");
			const JSON* additional = FindKeyword(schema, "additionalProperties");
			const bool allowsOthers = additional == nullptr || additional->get<bool>();
			const std::string propertiesPointer = AppendJSONPointer(schemaPointer, "properties");
			for (const auto& [key, member] : members)
			{
				// CollectUnwritableValues reported a key that JSON text cannot hold
				if (!IsWellFormedUTF8(key))
					continue;
				const std::string memberPointer = AppendJSONPointer(pointer, key);
				if (properties != nullptr)
				{
					if (const auto found = properties->find(key); found != properties->end())
					{
						ValidateValue(
							*found, AppendJSONPointer(propertiesPointer, key), member, memberPointer, violations);
						continue;
					}
				}
				if (!allowsOthers)
				{
					AddViolation(violations, memberPointer, AppendJSONPointer(schemaPointer, "additionalProperties"),
						fmt::format("The property '{}' is not in properties, and additionalProperties is false", key));
				}
			}
		}

		void ValidateValue(const JSON& schema, const std::string& schemaPointer, const JSON& value,
			const std::string& pointer, std::vector<JSONSchemaViolation>& violations)
		{
			// CollectUnwritableValues reported each value that JSON text cannot hold, and no keyword judges it
			if (!HasJSONText(value))
				return;
			ValidateType(schema, schemaPointer, value, pointer, violations);
			ValidateEnum(schema, schemaPointer, value, pointer, violations);
			if (value.is_number())
				ValidateNumber(schema, schemaPointer, value, pointer, violations);
			else if (value.is_string())
				ValidateString(schema, schemaPointer, value, pointer, violations);
			else if (value.is_array())
				ValidateArray(schema, schemaPointer, value, pointer, violations);
			else if (value.is_object())
				ValidateObject(schema, schemaPointer, value, pointer, violations);
		}

	}

	std::string JSONSchemaViolation::ToString() const
	{
		const std::string_view at =
			InstancePointer.empty() ? std::string_view("the root") : std::string_view(InstancePointer);
		if (SchemaPointer.empty())
			return fmt::format("{} (at {})", Message, at);
		return fmt::format("{} (at {}, keyword {})", Message, at, SchemaPointer);
	}

	Result<JSONSchemaValidator> JSONSchemaValidator::Create(JSON schema)
	{
		std::vector<Error> problems;
		CheckSchema(schema, {}, problems);
		if (problems.empty())
			return JSONSchemaValidator(std::move(schema));
		Error first = std::move(problems.front());
		if (problems.size() > 1)
			first.Message += fmt::format(" (and {} more)", problems.size() - 1);
		return first;
	}

	std::vector<JSONSchemaViolation> JSONSchemaValidator::Validate(const JSON& instance) const
	{
		std::vector<JSONSchemaViolation> violations;
		CollectUnwritableValues(instance, {}, violations);
		ValidateValue(m_Schema, {}, instance, {}, violations);
		return violations;
	}

	JSONSchemaValidator::JSONSchemaValidator(JSON schema)
		: m_Schema(std::move(schema))
	{}

}
