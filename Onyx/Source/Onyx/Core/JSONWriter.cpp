#include "oxpch.h"

#include "Onyx/Core/JSONWriter.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Internal/JSONNumber.h"
#include "Onyx/Core/Internal/UTF8.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		std::string_view DescribePointer(const std::string& pointer)
		{
			return pointer.empty() ? std::string_view("the root") : std::string_view(pointer);
		}

		bool IsScalar(const JSON& value)
		{
			return value.is_null() || value.is_boolean() || value.is_number() || value.is_string();
		}

		// Writes one JSON value in the canonical layout (Arch §8.2, Core.md §2.5) or its compact form. Iterative, with
		// one frame per open multi-line container, so no input depth can exhaust the stack. JSON Pointers are built
		// only for errors, from the frames.
		class CanonicalJSONWriter
		{
		public:
			explicit CanonicalJSONWriter(bool compact)
				: m_Compact(compact)
			{}

			Result<std::string> Write(const JSON& root);
		private:
			// An open object or array and the member or element being written
			struct Frame
			{
				const JSON* Container = nullptr;
				JSON::const_iterator Current = {}; // Valid from the first member on
				size_t Index = 0;                  // Members or elements started so far
				size_t Depth = 0;                  // Indentation of the container's brackets
			};

			Result<void> WriteValue(const JSON& value, size_t depth);
			Result<void> WriteScalar(const JSON& value);
			Result<void> WriteString(std::string_view text, bool isKey);
			void WriteIndent(size_t depth);
			// The JSON Pointer of the value being written: every frame's current member or element. For a key, the
			// pointer of its object, so a key with ill-formed UTF-8 never ends up in the pointer.
			std::string BuildPointer(bool isKey = false) const;
		private:
			bool m_Compact = false;
			std::string m_Text;
			std::vector<Frame> m_Frames;
			// Index of the element of an inline scalar array being written (canonical form), else npos
			size_t m_InlineIndex = std::string::npos;
		};

		Result<std::string> CanonicalJSONWriter::Write(const JSON& root)
		{
			OX_TRY(WriteValue(root, 0));
			while (!m_Frames.empty())
			{
				Frame& frame = m_Frames.back();
				if (frame.Index > 0)
					++frame.Current;
				const bool isObject = frame.Container->is_object();
				if (frame.Current == frame.Container->cend())
				{
					if (!m_Compact)
					{
						m_Text += '\n';
						WriteIndent(frame.Depth);
					}
					m_Text += isObject ? '}' : ']';
					m_Frames.pop_back();
					continue;
				}

				if (frame.Index > 0)
					m_Text += m_Compact ? "," : ",\n";
				const size_t memberDepth = frame.Depth + 1;
				if (!m_Compact)
					WriteIndent(memberDepth);
				++frame.Index;
				const JSON& member = *frame.Current;
				if (isObject)
				{
					OX_TRY(WriteString(frame.Current.key(), true));
					m_Text += m_Compact ? ":" : ": ";
				}
				// WriteValue may push a frame, which invalidates frame
				OX_TRY(WriteValue(member, memberDepth));
			}
			if (!m_Compact)
				m_Text += '\n';
			return std::move(m_Text);
		}

		Result<void> CanonicalJSONWriter::WriteValue(const JSON& value, size_t depth)
		{
			if (value.is_object() || value.is_array())
			{
				const bool isObject = value.is_object();
				if (value.empty())
				{
					m_Text += isObject ? "{}" : "[]";
					return {};
				}
				if (!isObject && !m_Compact && std::all_of(value.cbegin(), value.cend(), IsScalar))
				{
					// A scalar array stays on one line however long it gets: [1, 0.5, "a"]
					m_Text += '[';
					for (m_InlineIndex = 0; m_InlineIndex < value.size(); ++m_InlineIndex)
					{
						if (m_InlineIndex > 0)
							m_Text += ", ";
						OX_TRY(WriteScalar(value[m_InlineIndex]));
					}
					m_InlineIndex = std::string::npos;
					m_Text += ']';
					return {};
				}
				m_Frames.push_back(Frame{ .Container = &value, .Current = value.cbegin(), .Index = 0, .Depth = depth });
				m_Text += isObject ? '{' : '[';
				if (!m_Compact)
					m_Text += '\n';
				return {};
			}
			return WriteScalar(value);
		}

		Result<void> CanonicalJSONWriter::WriteScalar(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::null:
					m_Text += "null";
					return {};
				case JSON::value_t::boolean:
					m_Text += value.get<bool>() ? "true" : "false";
					return {};
				case JSON::value_t::number_integer:
					fmt::format_to(std::back_inserter(m_Text), "{}", value.get<int64_t>());
					return {};
				case JSON::value_t::number_unsigned:
					fmt::format_to(std::back_inserter(m_Text), "{}", value.get<uint64_t>());
					return {};
				case JSON::value_t::number_float:
				{
					const double number = value.get<double>();
					if (Utils::AppendJSONNumber(m_Text, number))
						return {};
					const std::string pointer = BuildPointer();
					const std::string_view name = std::isnan(number) ? "NaN" : (number > 0 ? "Infinity" : "-Infinity");
					return Error{ .Code = ErrorCode::InvalidArgument,
						.Message = fmt::format(
							"Cannot write {} at {}: JSON numbers are finite", name, DescribePointer(pointer)),
						.Pointer = pointer };
				}
				case JSON::value_t::string:
					return WriteString(value.get_ref<const JSON::string_t&>(), false);
				case JSON::value_t::binary:
				case JSON::value_t::discarded:
				case JSON::value_t::object:
				case JSON::value_t::array:
				default:
				{
					// Objects and arrays never get here; binary and discarded values have no JSON text
					const std::string pointer = BuildPointer();
					return Error{ .Code = ErrorCode::InvalidArgument,
						.Message = fmt::format("Cannot write the {} value at {}: it has no JSON text",
							value.type_name(), DescribePointer(pointer)),
						.Pointer = pointer };
				}
			}
		}

		Result<void> CanonicalJSONWriter::WriteString(std::string_view text, bool isKey)
		{
			if (const size_t invalid = Utils::FindInvalidUTF8(text); invalid != std::string_view::npos)
			{
				const std::string pointer = BuildPointer(isKey);
				const std::string what = isKey ? fmt::format("a key of the object at {}", DescribePointer(pointer))
											   : fmt::format("the string at {}", DescribePointer(pointer));
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("Cannot write {}: byte {} (0x{:02X}) is not valid UTF-8", what, invalid,
						static_cast<uint8_t>(text[invalid])),
					.Pointer = pointer };
			}

			// UTF-8 verbatim, "/" and U+007F included; the two-character escapes, else \u00xx below U+0020
			m_Text += '"';
			size_t runStart = 0;
			for (size_t index = 0; index < text.size(); ++index)
			{
				const auto byte = static_cast<uint8_t>(text[index]);
				if (byte >= 0x20 && byte != '"' && byte != '\\')
					continue;
				m_Text.append(text.substr(runStart, index - runStart));
				runStart = index + 1;
				switch (byte)
				{
					case '"':
						m_Text += "\\\"";
						break;
					case '\\':
						m_Text += "\\\\";
						break;
					case '\b':
						m_Text += "\\b";
						break;
					case '\f':
						m_Text += "\\f";
						break;
					case '\n':
						m_Text += "\\n";
						break;
					case '\r':
						m_Text += "\\r";
						break;
					case '\t':
						m_Text += "\\t";
						break;
					default:
						fmt::format_to(std::back_inserter(m_Text), "\\u{:04x}", byte);
						break;
				}
			}
			m_Text.append(text.substr(runStart));
			m_Text += '"';
			return {};
		}

		void CanonicalJSONWriter::WriteIndent(size_t depth)
		{
			m_Text.append(depth, '\t');
		}

		std::string CanonicalJSONWriter::BuildPointer(bool isKey) const
		{
			OX_CORE_ASSERT(!isKey || !m_Frames.empty(), "A key is written outside an object");
			std::string pointer;
			const size_t frameCount = isKey ? m_Frames.size() - 1 : m_Frames.size();
			for (size_t index = 0; index < frameCount; ++index)
			{
				const Frame& frame = m_Frames[index];
				if (frame.Index == 0)
					continue; // Opened, nothing written yet
				if (frame.Container->is_object())
					pointer = AppendJSONPointer(pointer, frame.Current.key());
				else
					pointer = AppendJSONPointer(pointer, frame.Index - 1);
			}
			if (!isKey && m_InlineIndex != std::string::npos)
				pointer = AppendJSONPointer(pointer, m_InlineIndex);
			return pointer;
		}

	}

	Result<std::string> WriteJSON(const JSON& value)
	{
		CanonicalJSONWriter writer(false);
		return writer.Write(value);
	}

	Result<std::string> WriteJSONCompact(const JSON& value)
	{
		CanonicalJSONWriter writer(true);
		return writer.Write(value);
	}

}
