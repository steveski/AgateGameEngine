#include "oxpch.h"

#include "Onyx/Core/JSONReader.h"

#include "Onyx/Core/Internal/JSONNumber.h"
#include "Onyx/Core/Internal/JSONTypeName.h"
#include "Onyx/Core/Internal/UTF8.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The code points of text with ASCII letters lowercased (did-you-mean ignores ASCII case); an ill-formed byte
		// is one unit of its own, outside the Unicode range
		std::vector<char32_t> GetFoldedCodePoints(std::string_view text)
		{
			std::vector<char32_t> codePoints;
			codePoints.reserve(text.size());
			size_t offset = 0;
			while (offset < text.size())
			{
				const std::optional<Utils::UTF8CodePoint> decoded = Utils::DecodeUTF8(text, offset);
				char32_t codePoint = decoded ? decoded->Value : 0x110000 + static_cast<uint8_t>(text[offset]);
				if (codePoint >= U'A' && codePoint <= U'Z')
					codePoint += U'a' - U'A';
				codePoints.push_back(codePoint);
				offset += decoded ? decoded->Length : 1;
			}
			return codePoints;
		}

		// Optimal string alignment distance: insertions, deletions, substitutions and transpositions of adjacent
		// characters, no substring edited twice (Scripts/OnyxJSON.py's _osa_distance)
		size_t GetOptimalStringAlignmentDistance(std::span<const char32_t> left, std::span<const char32_t> right)
		{
			std::vector<size_t> beforePrevious(right.size() + 1, 0); // The row of left[:row - 2]
			std::vector<size_t> previous(right.size() + 1, 0);       // The row of left[:row - 1]
			std::vector<size_t> current(right.size() + 1, 0);
			for (size_t column = 0; column <= right.size(); ++column)
				previous[column] = column;
			for (size_t row = 1; row <= left.size(); ++row)
			{
				current[0] = row;
				for (size_t column = 1; column <= right.size(); ++column)
				{
					const size_t cost = left[row - 1] == right[column - 1] ? 0 : 1;
					current[column] =
						std::min({ previous[column] + 1, current[column - 1] + 1, previous[column - 1] + cost });
					const bool isTransposed = row > 1 && column > 1 && left[row - 1] == right[column - 2]
						&& left[row - 2] == right[column - 1];
					if (isTransposed)
						current[column] = std::min(current[column], beforePrevious[column - 2] + 1);
				}
				std::swap(beforePrevious, previous);
				std::swap(previous, current);
			}
			return previous[right.size()];
		}

		// What the reader reads into, for messages and pointers: "<OwnerName>.<key>" at "<pointer>/<key>"
		struct MemberLocation
		{
			ErrorCode Code = ErrorCode::ParseError;
			std::string Name = {};
			std::string Pointer = {};
		};

		MemberLocation GetMemberLocation(
			ErrorCode code, std::string_view ownerName, std::string_view pointer, std::string_view key)
		{
			return MemberLocation{
				.Code = code, .Name = fmt::format("{}.{}", ownerName, key), .Pointer = AppendJSONPointer(pointer, key)
			};
		}

		Error MakeMemberError(const MemberLocation& location, std::string_view problem)
		{
			return Error{ .Code = location.Code,
				.Message = fmt::format("{} {}", location.Name, problem),
				.Pointer = location.Pointer };
		}

		// The "<ownerName> must be an object" failure of every read on a value that is not an object
		Error MakeNotObjectError(ErrorCode code, std::string_view ownerName, std::string_view pointer)
		{
			return Error{
				.Code = code, .Message = fmt::format("{} must be an object", ownerName), .Pointer = std::string(pointer)
			};
		}

		// Marks key as known and returns its value, nullptr when it is absent
		Result<const JSON*> FindMember(const JSON& object, std::vector<std::string>& knownKeys, ErrorCode code,
			std::string_view ownerName, std::string_view pointer, std::string_view key)
		{
			if (std::find(knownKeys.begin(), knownKeys.end(), key) == knownKeys.end())
				knownKeys.emplace_back(key);
			if (!object.is_object())
				return MakeNotObjectError(code, ownerName, pointer);
			const auto member = object.find(key);
			if (member == object.end())
				return static_cast<const JSON*>(nullptr);
			return &*member;
		}

		// A finite number within ±Utils::FloatRangeLimit (so the canonical text of ±FLT_MAX, 3.4028235e+38, reads back)
		// and within [minimum, maximum], rounded to float32. The bounds are judged after the rounding, as the reflected
		// reader judges a Range (Utils::IsWithinFloatBounds), so the canonical text of every float within them reads
		// back: the text 0.1 of the float 0.1f meets the bound 0.1f. A bound at or beyond ±FloatRangeLimit leaves its
		// side open; a range that lies wholly beyond it accepts nothing.
		Result<float> ReadFloat(const JSON& value, const MemberLocation& location, double minimum, double maximum)
		{
			if (!value.is_number())
			{
				return MakeMemberError(
					location, fmt::format("must be a number, not {}", Utils::DescribeJSONType(value)));
			}
			const double number = value.get<double>();
			if (!std::isfinite(number))
				return MakeMemberError(location, "must be a finite number");
			if (std::fabs(number) > Utils::FloatRangeLimit)
			{
				return MakeMemberError(
					location, fmt::format("must be within the float range, not {}", Utils::FormatJSONNumber(value)));
			}

			const bool hasMinimum = minimum > -Utils::FloatRangeLimit;
			const bool hasMaximum = maximum < Utils::FloatRangeLimit;
			const bool isEmpty = minimum > Utils::FloatRangeLimit || maximum < -Utils::FloatRangeLimit;
			const Utils::FloatBounds bounds = {
				.Minimum = std::clamp(minimum, -Utils::FloatRangeLimit, Utils::FloatRangeLimit),
				.Maximum = std::clamp(maximum, -Utils::FloatRangeLimit, Utils::FloatRangeLimit),
			};
			if (isEmpty || !Utils::IsWithinFloatBounds(number, bounds))
			{
				std::string requirement;
				if (hasMinimum && hasMaximum)
					requirement = fmt::format("in {}–{}", minimum, maximum);
				else if (hasMinimum)
					requirement = fmt::format("at least {}", minimum);
				else
					requirement = fmt::format("at most {}", maximum);
				return MakeMemberError(
					location, fmt::format("must be {}, not {}", requirement, Utils::FormatJSONNumber(value)));
			}
			return static_cast<float>(number);
		}

		// Two hex digits of "#RRGGBB[AA]" as a 0-1 component
		std::optional<float> ParseHexComponent(std::string_view digits)
		{
			uint32_t value = 0;
			for (const char digit : digits)
			{
				uint32_t nibble = 0;
				if (digit >= '0' && digit <= '9')
					nibble = static_cast<uint32_t>(digit - '0');
				else if (digit >= 'a' && digit <= 'f')
					nibble = static_cast<uint32_t>(digit - 'a' + 10);
				else if (digit >= 'A' && digit <= 'F')
					nibble = static_cast<uint32_t>(digit - 'A' + 10);
				else
					return std::nullopt;
				value = (value << 4u) | nibble;
			}
			return static_cast<float>(value) / 255.0f;
		}

		// An sRGB color (D15) with componentCount (3 or 4) components: an array of numbers in 0-1, "#RRGGBB" (alpha 1)
		// or, with 4 components, "#RRGGBBAA", any hex case. Only the first componentCount components of the result are
		// meaningful.
		Result<glm::vec4> ReadColorValue(const JSON& value, const MemberLocation& location, size_t componentCount)
		{
			glm::vec4 color = { 0.0f, 0.0f, 0.0f, 1.0f };
			if (value.is_array())
			{
				if (value.size() != componentCount)
				{
					return MakeMemberError(
						location, fmt::format("must have {} elements, not {}", componentCount, value.size()));
				}
				for (size_t index = 0; index < componentCount; ++index)
				{
					const MemberLocation element = { .Code = location.Code,
						.Name = fmt::format("{}[{}]", location.Name, index),
						.Pointer = AppendJSONPointer(location.Pointer, index) };
					Result<float> component = ReadFloat(value[index], element, 0.0, 1.0);
					if (!component.IsOk())
						return component.GetError();
					color[static_cast<glm::length_t>(index)] = component.GetValue();
				}
				return color;
			}

			const std::string_view expected = componentCount == 3
				? "an array of 3 numbers in 0–1 or \"#RRGGBB\""
				: "an array of 4 numbers in 0–1, \"#RRGGBB\" or \"#RRGGBBAA\"";
			if (!value.is_string())
			{
				return MakeMemberError(
					location, fmt::format("must be {}, not {}", expected, Utils::DescribeJSONType(value)));
			}
			const std::string_view text = value.get_ref<const JSON::string_t&>();
			const bool hasValidLength = text.size() == 7 || (componentCount == 4 && text.size() == 9);
			if (!hasValidLength || text[0] != '#')
				return MakeMemberError(location, fmt::format("must be {}, not {}", expected, Utils::QuoteText(text)));
			for (size_t index = 0; 1 + index * 2 < text.size(); ++index)
			{
				const std::optional<float> component = ParseHexComponent(text.substr(1 + index * 2, 2));
				if (!component)
				{
					return MakeMemberError(
						location, fmt::format("must be {}, not {}", expected, Utils::QuoteText(text)));
				}
				color[static_cast<glm::length_t>(index)] = *component;
			}
			return color;
		}

	}

	std::optional<std::string_view> FindClosestName(std::string_view name, std::span<const std::string_view> candidates)
	{
		constexpr size_t MaxDistance = 2;
		const std::vector<char32_t> folded = GetFoldedCodePoints(name);
		std::optional<std::string_view> closest;
		size_t closestDistance = MaxDistance + 1;
		for (const std::string_view candidate : candidates)
		{
			const size_t distance = GetOptimalStringAlignmentDistance(folded, GetFoldedCodePoints(candidate));
			if (distance < closestDistance)
			{
				closest = candidate;
				closestDistance = distance;
			}
		}
		return closest;
	}

	JSONObjectReader::JSONObjectReader(const JSON& object, std::string pointer, std::string ownerName, ErrorCode code)
		: m_Object(object), m_Pointer(std::move(pointer)), m_OwnerName(std::move(ownerName)), m_Code(code)
	{}

	Result<void> JSONObjectReader::Read(std::string_view key, bool& value)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		const JSON& found = *member.GetValue();
		if (!found.is_boolean())
		{
			return MakeMemberError(GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key),
				fmt::format("must be true or false, not {}", Utils::DescribeJSONType(found)));
		}
		value = found.get<bool>();
		return {};
	}

	Result<void> JSONObjectReader::Read(std::string_view key, int64_t& value)
	{
		return Read(key, value, -Utils::MaxSafeInteger, Utils::MaxSafeInteger);
	}

	Result<void> JSONObjectReader::Read(std::string_view key, int64_t& value, int64_t minimum, int64_t maximum)
	{
		OX_CORE_ASSERT(
			minimum <= maximum, "JSONObjectReader::Read('{}') has the empty range {}-{}", key, minimum, maximum);
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		const JSON& found = *member.GetValue();
		const MemberLocation location = GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key);
		const std::optional<double> integral = Utils::GetIntegralJSONNumber(found);
		if (!integral)
		{
			const std::string actual =
				found.is_number() ? Utils::FormatJSONNumber(found) : std::string(Utils::DescribeJSONType(found));
			return MakeMemberError(location, fmt::format("must be an integer, not {}", actual));
		}
		// Both bounds are within ±(2^53 - 1), where every integer is exact in a double
		const int64_t lowest = std::max(minimum, -Utils::MaxSafeInteger);
		const int64_t highest = std::min(maximum, Utils::MaxSafeInteger);
		if (*integral < static_cast<double>(lowest) || *integral > static_cast<double>(highest))
		{
			return MakeMemberError(
				location, fmt::format("must be in {}–{}, not {}", lowest, highest, Utils::FormatJSONNumber(found)));
		}
		value = static_cast<int64_t>(*integral);
		return {};
	}

	Result<void> JSONObjectReader::Read(std::string_view key, float& value)
	{
		return Read(key, value, -Utils::FloatRangeLimit, Utils::FloatRangeLimit);
	}

	Result<void> JSONObjectReader::Read(std::string_view key, float& value, double minimum, double maximum)
	{
		OX_CORE_ASSERT(
			minimum <= maximum, "JSONObjectReader::Read('{}') has the empty range {}-{}", key, minimum, maximum);
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		Result<float> number =
			ReadFloat(*member.GetValue(), GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key), minimum, maximum);
		if (!number.IsOk())
			return number.GetError();
		value = number.GetValue();
		return {};
	}

	Result<void> JSONObjectReader::Read(std::string_view key, std::string& value)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		const JSON& found = *member.GetValue();
		if (!found.is_string())
		{
			return MakeMemberError(GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key),
				fmt::format("must be a string, not {}", Utils::DescribeJSONType(found)));
		}
		value = found.get_ref<const JSON::string_t&>();
		return {};
	}

	Result<void> JSONObjectReader::Read(std::string_view key, UUID& value)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		const JSON& found = *member.GetValue();
		if (found.is_null())
		{
			value = UUID();
			return {};
		}
		std::string actual(Utils::DescribeJSONType(found));
		if (found.is_string())
		{
			const std::string& text = found.get_ref<const JSON::string_t&>();
			if (const std::optional<UUID> parsed = UUID::Parse(text))
			{
				value = *parsed;
				return {};
			}
			actual = Utils::QuoteText(text);
		}
		return MakeMemberError(GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key),
			fmt::format("must be null or 16 lowercase hex digits, not {}", actual));
	}

	Result<void> JSONObjectReader::ReadColor(std::string_view key, glm::vec3& value)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		Result<glm::vec4> color =
			ReadColorValue(*member.GetValue(), GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key), 3);
		if (!color.IsOk())
			return color.GetError();
		value = glm::vec3(color.GetValue());
		return {};
	}

	Result<void> JSONObjectReader::ReadColor(std::string_view key, glm::vec4& value)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
			return {};
		Result<glm::vec4> color =
			ReadColorValue(*member.GetValue(), GetMemberLocation(m_Code, m_OwnerName, m_Pointer, key), 4);
		if (!color.IsOk())
			return color.GetError();
		value = color.GetValue();
		return {};
	}

	Result<void> JSONObjectReader::Require(std::string_view key)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		if (!member.IsOk())
			return member.GetError();
		if (member.GetValue() == nullptr)
		{
			return Error{ .Code = m_Code,
				.Message = fmt::format("{} needs '{}'", m_OwnerName, key),
				.Pointer = AppendJSONPointer(m_Pointer, key) };
		}
		return {};
	}

	const JSON* JSONObjectReader::Take(std::string_view key)
	{
		Result<const JSON*> member = FindMember(m_Object, m_KnownKeys, m_Code, m_OwnerName, m_Pointer, key);
		return member.IsOk() ? member.GetValue() : nullptr;
	}

	Result<void> JSONObjectReader::Finish() const
	{
		if (!m_Object.is_object())
			return MakeNotObjectError(m_Code, m_OwnerName, m_Pointer);
		// nlohmann's objects are std::map, so the first unknown key in key order comes first
		for (auto member = m_Object.cbegin(); member != m_Object.cend(); ++member)
		{
			const std::string& key = member.key();
			if (std::find(m_KnownKeys.begin(), m_KnownKeys.end(), key) != m_KnownKeys.end())
				continue;
			const std::vector<std::string_view> candidates(m_KnownKeys.begin(), m_KnownKeys.end());
			std::string message = fmt::format("{} has no field {}", m_OwnerName, Utils::QuoteText(key));
			if (const std::optional<std::string_view> suggestion = FindClosestName(key, candidates))
				message += fmt::format("; did you mean '{}'?", *suggestion);
			return Error{ .Code = m_Code, .Message = std::move(message), .Pointer = AppendJSONPointer(m_Pointer, key) };
		}
		return {};
	}

}
