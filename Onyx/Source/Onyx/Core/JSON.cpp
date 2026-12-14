#include "oxpch.h"

#include "Onyx/Core/JSON.h"

#include "Onyx/Core/Internal/JSONTypeName.h"
#include "Onyx/Core/Internal/UTF8.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view ByteOrderMark = "\xEF\xBB\xBF";

		// The integers that nlohmann stores exactly, int64_t and uint64_t, as decimal text; it would read an integer
		// beyond them as a rounded double
		constexpr std::string_view LowestIntegerMagnitude = "9223372036854775808"; // -2^63 without its sign
		constexpr std::string_view HighestInteger = "18446744073709551615";        // 2^64 - 1

		// RFC 6901: "~" becomes "~0" and "/" becomes "~1"
		void AppendPointerToken(std::string& pointer, std::string_view token)
		{
			pointer += '/';
			for (const char character : token)
			{
				if (character == '~')
					pointer += "~0";
				else if (character == '/')
					pointer += "~1";
				else
					pointer += character;
			}
		}

		// 1-based line and column (in bytes) of a byte offset; a line ends at LF, as nlohmann counts
		struct TextPosition
		{
			size_t Line = 1;
			size_t Column = 1;
		};

		TextPosition GetTextPosition(std::string_view text, size_t offset)
		{
			offset = std::min(offset, text.size());
			TextPosition position;
			size_t lineStart = 0;
			for (size_t index = 0; index < offset; ++index)
			{
				if (text[index] == '\n')
				{
					++position.Line;
					lineStart = index + 1;
				}
			}
			position.Column = offset - lineStart + 1;
			return position;
		}

		Error MakeParseError(const JSONParseOptions& options, std::string_view text, size_t offset,
			std::string_view reason, std::string pointer = {})
		{
			const TextPosition position = GetTextPosition(text, offset);
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}:{}:{}: {}", options.SourceName, position.Line, position.Column, reason),
				.Pointer = std::move(pointer) };
		}

		// The pre-scan's finding: a depth or duplicate-key violation inside the well-formed start of the text
		struct PreScanViolation
		{
			size_t Offset = 0;       // The opening bracket of the too-deep container, or the repeated key's quote
			std::string Reason = {}; // Without the "<SourceName>:<line>:<column>: " prefix
			std::string Pointer = {};
		};

		// Step 2 of ParseJSON (Core.md C4): one iterative pass over the text that tracks strings, escapes and the
		// grammar of RFC 8259 (as nlohmann applies it, number overflow aside), the JSON Pointer of the current value,
		// the nesting depth and the unescaped keys of every open object. It reports the first depth, duplicate-key or
		// integer-range violation (an integer literal outside int64_t and uint64_t, which nlohmann would silently round
		// to a double); at the first syntax error it stops without a finding, so nlohmann's parse reports that error
		// and errors always come in document order.
		class JSONPreScanner
		{
		public:
			JSONPreScanner(std::string_view text, uint32_t maxDepth)
				: m_Text(text), m_MaxDepth(maxDepth)
			{}

			std::optional<PreScanViolation> Run();
			// Where Run stopped at a syntax error, or nullopt when it read the whole text
			std::optional<size_t> GetSyntaxErrorOffset() const
			{
				return m_IsComplete ? std::nullopt : std::optional<size_t>(m_Offset);
			}
		private:
			enum class State : uint8_t
			{
				Value,        // A value starts here
				FirstKey,     // After "{": a key or "}"
				Key,          // After "," in an object: a key
				Colon,        // After a key
				FirstElement, // After "[": a value or "]"
				CommaOrEnd,   // After a member or element: "," or the container's closing bracket
				End           // After the root value: only whitespace may follow
			};

			struct Container
			{
				bool IsObject = false;
				size_t PointerLength = 0;                  // Length of m_Pointer while it names the container itself
				size_t ElementIndex = 0;                   // Arrays: the index of the element being read
				std::unordered_set<std::string> Keys = {}; // Objects: the keys read so far, unescaped (lookups only)
			};

			bool IsAtEnd() const { return m_Offset >= m_Text.size(); }
			char Peek() const { return m_Text[m_Offset]; }

			void SkipWhitespace();
			// The state after a complete value: the parent's separator, or End after the root value
			State FinishValue();
			State CloseContainer();
			void SetElementPointer(const Container& array);
			bool ScanScalar();
			bool ScanLiteral(std::string_view literal);
			bool ScanNumber();
			// False when the number that starts at start and ends at m_Offset is an integer literal (no fraction or
			// exponent) outside -2^63 to 2^64 - 1
			bool IsIntegerInRange(size_t start) const;
			// A string at the opening quote; unescaped receives the decoded text when not null
			bool ScanString(std::string* unescaped);
			std::optional<char32_t> ScanHexEscape();
		private:
			std::string_view m_Text;
			uint32_t m_MaxDepth = 0;
			size_t m_Offset = 0;
			bool m_IsComplete = false; // Run reached the end of the text
			std::vector<Container> m_Containers;
			std::string m_Pointer; // The JSON Pointer of the value being read
		};

		std::optional<PreScanViolation> JSONPreScanner::Run()
		{
			if (m_Text.starts_with(ByteOrderMark))
				m_Offset = ByteOrderMark.size();

			State state = State::Value;
			while (true)
			{
				SkipWhitespace();
				if (IsAtEnd())
				{
					m_IsComplete = true; // A whole value, or a truncated one, which nlohmann reports
					return std::nullopt;
				}
				const char character = Peek();
				switch (state)
				{
					case State::Value:
						if (character == '{' || character == '[')
						{
							if (m_Containers.size() >= m_MaxDepth)
							{
								return PreScanViolation{ .Offset = m_Offset,
									.Reason = fmt::format("nesting is deeper than {} levels", m_MaxDepth),
									.Pointer = m_Pointer };
							}
							const bool isObject = character == '{';
							m_Containers.push_back(
								Container{ .IsObject = isObject, .PointerLength = m_Pointer.size() });
							++m_Offset;
							state = isObject ? State::FirstKey : State::FirstElement;
						}
						else
						{
							const size_t valueOffset = m_Offset;
							if (!ScanScalar())
								return std::nullopt;
							if (!IsIntegerInRange(valueOffset))
							{
								return PreScanViolation{ .Offset = valueOffset,
									.Reason = fmt::format("the integer is outside the range -{} to {}",
										LowestIntegerMagnitude, HighestInteger),
									.Pointer = m_Pointer };
							}
							state = FinishValue();
						}
						break;
					case State::FirstKey:
					case State::Key:
					{
						if (state == State::FirstKey && character == '}')
						{
							++m_Offset;
							state = CloseContainer();
							break;
						}
						if (character != '"')
							return std::nullopt;
						const size_t keyOffset = m_Offset;
						std::string key;
						if (!ScanString(&key))
							return std::nullopt;
						Container& object = m_Containers.back();
						m_Pointer.resize(object.PointerLength);
						AppendPointerToken(m_Pointer, key);
						if (!object.Keys.insert(key).second)
						{
							return PreScanViolation{ .Offset = keyOffset,
								.Reason = fmt::format("repeated key {}", Utils::QuoteText(key)),
								.Pointer = m_Pointer };
						}
						state = State::Colon;
						break;
					}
					case State::Colon:
						if (character != ':')
							return std::nullopt;
						++m_Offset;
						state = State::Value;
						break;
					case State::FirstElement:
						if (character == ']')
						{
							++m_Offset;
							state = CloseContainer();
							break;
						}
						SetElementPointer(m_Containers.back());
						state = State::Value; // The element starts here and is read on the next iteration
						break;
					case State::CommaOrEnd:
					{
						Container& container = m_Containers.back();
						if (character == ',')
						{
							++m_Offset;
							if (container.IsObject)
							{
								state = State::Key;
							}
							else
							{
								++container.ElementIndex;
								SetElementPointer(container);
								state = State::Value;
							}
						}
						else if (character == (container.IsObject ? '}' : ']'))
						{
							++m_Offset;
							state = CloseContainer();
						}
						else
						{
							return std::nullopt;
						}
						break;
					}
					case State::End:
						return std::nullopt; // Text after the root value, which nlohmann reports
				}
			}
		}

		void JSONPreScanner::SkipWhitespace()
		{
			while (!IsAtEnd())
			{
				const char character = Peek();
				if (character != ' ' && character != '\t' && character != '\n' && character != '\r')
					return;
				++m_Offset;
			}
		}

		JSONPreScanner::State JSONPreScanner::FinishValue()
		{
			if (m_Containers.empty())
				return State::End;
			m_Pointer.resize(m_Containers.back().PointerLength);
			return State::CommaOrEnd;
		}

		JSONPreScanner::State JSONPreScanner::CloseContainer()
		{
			m_Containers.pop_back();
			return FinishValue();
		}

		void JSONPreScanner::SetElementPointer(const Container& array)
		{
			m_Pointer.resize(array.PointerLength);
			m_Pointer += '/';
			m_Pointer += std::to_string(array.ElementIndex);
		}

		bool JSONPreScanner::ScanScalar()
		{
			const char character = Peek();
			if (character == '"')
				return ScanString(nullptr);
			if (character == '-' || (character >= '0' && character <= '9'))
				return ScanNumber();
			if (character == 't')
				return ScanLiteral("true");
			if (character == 'f')
				return ScanLiteral("false");
			if (character == 'n')
				return ScanLiteral("null");
			return false;
		}

		bool JSONPreScanner::ScanLiteral(std::string_view literal)
		{
			if (m_Text.substr(m_Offset, literal.size()) != literal)
				return false;
			m_Offset += literal.size();
			return true;
		}

		bool JSONPreScanner::ScanNumber()
		{
			// -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
			const auto isDigit = [this](size_t index) {
				return index < m_Text.size() && m_Text[index] >= '0' && m_Text[index] <= '9';
			};
			size_t index = m_Offset;
			if (m_Text[index] == '-')
				++index;
			if (!isDigit(index))
				return false;
			if (m_Text[index++] != '0')
			{
				while (isDigit(index))
					++index;
			}
			if (index < m_Text.size() && m_Text[index] == '.')
			{
				++index;
				if (!isDigit(index))
					return false;
				while (isDigit(index))
					++index;
			}
			if (index < m_Text.size() && (m_Text[index] == 'e' || m_Text[index] == 'E'))
			{
				++index;
				if (index < m_Text.size() && (m_Text[index] == '+' || m_Text[index] == '-'))
					++index;
				if (!isDigit(index))
					return false;
				while (isDigit(index))
					++index;
			}
			m_Offset = index;
			return true;
		}

		bool JSONPreScanner::IsIntegerInRange(size_t start) const
		{
			std::string_view literal = m_Text.substr(start, m_Offset - start);
			const bool isNumber = !literal.empty() && (literal[0] == '-' || (literal[0] >= '0' && literal[0] <= '9'));
			if (!isNumber || literal.find_first_of(".eE") != std::string_view::npos)
				return true;
			const bool isNegative = literal.starts_with('-');
			if (isNegative)
				literal.remove_prefix(1);
			// The grammar allows no leading zero, so a literal with more digits is the larger integer, and literals
			// with as many digits compare as text
			const std::string_view limit = isNegative ? LowestIntegerMagnitude : HighestInteger;
			return literal.size() < limit.size() || (literal.size() == limit.size() && literal <= limit);
		}

		bool JSONPreScanner::ScanString(std::string* unescaped)
		{
			++m_Offset; // The opening quote
			while (!IsAtEnd())
			{
				const auto byte = static_cast<uint8_t>(Peek());
				if (byte == '"')
				{
					++m_Offset;
					return true;
				}
				if (byte == '\\')
				{
					if (m_Offset + 1 >= m_Text.size())
						return false;
					const char escape = m_Text[m_Offset + 1];
					m_Offset += 2;
					char32_t codePoint = 0;
					switch (escape)
					{
						case '"':
						case '\\':
						case '/':
							codePoint = static_cast<char32_t>(escape);
							break;
						case 'b':
							codePoint = '\b';
							break;
						case 'f':
							codePoint = '\f';
							break;
						case 'n':
							codePoint = '\n';
							break;
						case 'r':
							codePoint = '\r';
							break;
						case 't':
							codePoint = '\t';
							break;
						case 'u':
						{
							const std::optional<char32_t> escaped = ScanHexEscape();
							if (!escaped)
								return false;
							codePoint = *escaped;
							break;
						}
						default:
							return false;
					}
					if (unescaped != nullptr)
						Utils::AppendUTF8(*unescaped, codePoint);
					continue;
				}
				if (byte < 0x20)
					return false; // Control characters must be escaped
				size_t length = 1;
				if (byte >= 0x80)
				{
					const std::optional<Utils::UTF8CodePoint> codePoint = Utils::DecodeUTF8(m_Text, m_Offset);
					if (!codePoint)
						return false;
					length = codePoint->Length;
				}
				if (unescaped != nullptr)
					unescaped->append(m_Text.substr(m_Offset, length));
				m_Offset += length;
			}
			return false; // Unterminated
		}

		std::optional<char32_t> JSONPreScanner::ScanHexEscape()
		{
			// The four hex digits after "\u"; a high surrogate must be followed by "\u" and a low one
			const auto readCodeUnit = [this]() -> std::optional<char32_t> {
				if (m_Text.size() - m_Offset < 4)
					return std::nullopt;
				char32_t unit = 0;
				for (size_t index = 0; index < 4; ++index)
				{
					const char digit = m_Text[m_Offset + index];
					char32_t value = 0;
					if (digit >= '0' && digit <= '9')
						value = static_cast<char32_t>(digit - '0');
					else if (digit >= 'a' && digit <= 'f')
						value = static_cast<char32_t>(digit - 'a' + 10);
					else if (digit >= 'A' && digit <= 'F')
						value = static_cast<char32_t>(digit - 'A' + 10);
					else
						return std::nullopt;
					unit = (unit << 4u) | value;
				}
				m_Offset += 4;
				return unit;
			};

			const std::optional<char32_t> unit = readCodeUnit();
			if (!unit || (*unit >= 0xDC00 && *unit <= 0xDFFF))
				return std::nullopt;
			if (*unit < 0xD800 || *unit > 0xDBFF)
				return unit;
			if (m_Text.substr(m_Offset, 2) != "\\u")
				return std::nullopt;
			m_Offset += 2;
			const std::optional<char32_t> low = readCodeUnit();
			if (!low || *low < 0xDC00 || *low > 0xDFFF)
				return std::nullopt;
			return 0x10000 + ((*unit - 0xD800) << 10u) + (*low - 0xDC00);
		}

		// Step 4 of ParseJSON: a SAX pass that ignores every event and keeps nlohmann's error position and message
		class ParseErrorRecorder final : public nlohmann::json_sax<JSON>
		{
		public:
			bool null() override { return true; }
			bool boolean(bool /*value*/) override { return true; }
			bool number_integer(number_integer_t /*value*/) override { return true; }
			bool number_unsigned(number_unsigned_t /*value*/) override { return true; }
			bool number_float(number_float_t /*value*/, const string_t& /*text*/) override { return true; }
			bool string(string_t& /*value*/) override { return true; }
			bool binary(binary_t& /*value*/) override { return true; }
			bool start_object(std::size_t /*elements*/) override { return true; }
			bool key(string_t& /*value*/) override { return true; }
			bool end_object() override { return true; }
			bool start_array(std::size_t /*elements*/) override { return true; }
			bool end_array() override { return true; }

			bool parse_error(
				std::size_t position, const std::string& lastToken, const JSON::exception& exception) override
			{
				m_Position = position;
				m_ErrorText = exception.what();
				m_LastToken = lastToken;
				return false;
			}

			// nlohmann counts the character it failed on, so the offset is one less (EOF counts as one past the end)
			size_t GetOffset() const { return m_Position > 0 ? m_Position - 1 : 0; }
			const std::string& GetErrorText() const { return m_ErrorText; }
			// The token nlohmann read last, as its message quotes it when it does ("last read: '<token>'")
			const std::string& GetLastToken() const { return m_LastToken; }
		private:
			size_t m_Position = 0;
			std::string m_ErrorText;
			std::string m_LastToken;
		};

		// The reason in nlohmann's message "[json.exception.parse_error.101] parse error at line 1, column 4:
		// <reason>", whose position ParseJSON replaces with its own prefix. The last read token that the reason may
		// quote ("last read: '<token>'", "number overflow parsing '<token>'") can be the rest of a malformed input,
		// megabytes long, so a token longer than MaxQuotedBytes keeps only its last bytes, where the error is, after
		// "...". Ill-formed UTF-8 that the reason quotes from the input becomes "<0xNN>", so the message stays valid
		// UTF-8 for logs and JSON.
		std::string GetParseErrorReason(std::string_view message, std::string_view lastToken)
		{
			std::string_view reason = message;
			if (const size_t start = reason.find("parse error"); start != std::string_view::npos)
			{
				if (const size_t colon = reason.find(": ", start); colon != std::string_view::npos)
					reason = reason.substr(colon + 2);
			}
			else if (reason.starts_with('['))
			{
				if (const size_t end = reason.find("] "); end != std::string_view::npos)
					reason = reason.substr(end + 2);
			}

			std::string shortened;
			if (lastToken.size() > Utils::MaxQuotedBytes)
			{
				if (const size_t token = reason.find(lastToken); token != std::string_view::npos)
				{
					// The excerpt starts at a sequence's first byte; a longer run of continuation bytes is ill-formed
					// anyway and becomes "<0xNN>" below
					size_t excerpt = lastToken.size() - Utils::MaxQuotedBytes;
					for (size_t step = 1; step < 4 && Utils::IsUTF8ContinuationByte(lastToken[excerpt]); ++step)
						++excerpt;
					shortened = fmt::format("{}...{}{}", reason.substr(0, token), lastToken.substr(excerpt),
						reason.substr(token + lastToken.size()));
					reason = shortened;
				}
			}

			std::string sanitized;
			sanitized.reserve(reason.size());
			while (!reason.empty())
			{
				const size_t invalid = Utils::FindInvalidUTF8(reason);
				if (invalid == std::string_view::npos)
				{
					sanitized.append(reason);
					break;
				}
				sanitized.append(reason.substr(0, invalid));
				sanitized += fmt::format("<0x{:02X}>", static_cast<uint8_t>(reason[invalid]));
				reason.remove_prefix(invalid + 1);
			}
			return sanitized;
		}

	}

	Result<JSON> ParseJSON(std::string_view text, const JSONParseOptions& options)
	{
		// (1) The size limit, before anything is allocated
		if (text.size() > options.MaxBytes)
		{
			return MakeParseError(
				options, text, 0, fmt::format("the text has {} bytes; the limit is {}", text.size(), options.MaxBytes));
		}

		// (2) Depth and duplicate keys, which nlohmann does not check (it keeps a repeated key's last value)
		JSONPreScanner scanner(text, options.MaxDepth);
		if (std::optional<PreScanViolation> violation = scanner.Run())
			return MakeParseError(options, text, violation->Offset, violation->Reason, std::move(violation->Pointer));

		// (3) The non-throwing parse
		JSON value = JSON::parse(text, nullptr, false);
		if (!value.is_discarded())
		{
			// nlohmann ends its input at a NUL byte, so it accepts "[1]\0" followed by anything, where the strict
			// grammar stopped
			if (const std::optional<size_t> stop = scanner.GetSyntaxErrorOffset())
			{
				const std::string reason = *stop < text.size()
					? fmt::format("unexpected byte 0x{:02X}", static_cast<uint8_t>(text[*stop]))
					: std::string("unexpected end of the text");
				return MakeParseError(options, text, *stop, reason);
			}
			return value;
		}

		// (4) The position and reason of nlohmann's failure; the same parser fails the same way without a DOM
		ParseErrorRecorder recorder;
		JSON::sax_parse(text, &recorder);
		const std::string reason = recorder.GetErrorText().empty()
			? "the text is not valid JSON"
			: GetParseErrorReason(recorder.GetErrorText(), recorder.GetLastToken());
		return MakeParseError(options, text, recorder.GetOffset(), reason);
	}

	std::string AppendJSONPointer(std::string_view pointer, std::string_view key)
	{
		std::string result(pointer);
		AppendPointerToken(result, key);
		return result;
	}

	std::string AppendJSONPointer(std::string_view pointer, size_t index)
	{
		std::string result(pointer);
		result += '/';
		result += std::to_string(index);
		return result;
	}

}
