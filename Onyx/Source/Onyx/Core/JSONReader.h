#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Strict reading (Arch §8.2): strict about names, lenient about presence. Reflected types read through FromJSON
// (Core/Reflection.h); these helpers serve document envelopes, hand-written readers and did-you-mean messages.
namespace Onyx {

	// Did-you-mean (Core.md C8): the candidate with the smallest optimal-string-alignment distance to name, at most 2,
	// compared on ASCII-lowercased text; ties go to the earlier candidate; nullopt when none is that close. The result
	// views the chosen candidate. Thread-safe.
	std::optional<std::string_view> FindClosestName(
		std::string_view name, std::span<const std::string_view> candidates);

	// Strict reader of one JSON object for document envelopes (a scene's root and entities, .meta files). Every key the
	// caller expects goes through Read, ReadColor, Require or Take, which mark it known; Finish then rejects the first
	// unknown key (in key order) with its pointer and a suggestion drawn from the known keys. A missing key keeps the
	// caller's value (callers start from defaults); a present key of the wrong type or out of range fails with its
	// pointer and leaves the value unchanged. When the value is not an object, every Read, ReadColor and Require and
	// Finish fail with "<ownerName> must be an object" and Take returns nullptr. Errors carry the caller's code (Arch
	// D33: ParseError for documents, InvalidArgument for params). One owner thread; object must outlive the reader.
	class JSONObjectReader
	{
	public:
		// pointer: the object's JSON Pointer ("" for a document root); ownerName: its name in messages ("Scene",
		// "Entity")
		JSONObjectReader(const JSON& object, std::string pointer, std::string ownerName, ErrorCode code);

		// true or false
		Result<void> Read(std::string_view key, bool& value);
		// Integers and integral numbers (2.0) within ±(2^53 - 1) (JSON Schema 2020-12)
		Result<void> Read(std::string_view key, int64_t& value);
		// As Read(key, value), within [minimum, maximum]
		Result<void> Read(std::string_view key, int64_t& value, int64_t minimum, int64_t maximum);
		// Any finite number in float range, rounded to float32
		Result<void> Read(std::string_view key, float& value);
		// As Read(key, value), within [minimum, maximum]
		Result<void> Read(std::string_view key, float& value, double minimum, double maximum);
		// A string; nlohmann has already rejected ill-formed UTF-8
		Result<void> Read(std::string_view key, std::string& value);
		// 16 lowercase hex digits, or null for the null UUID
		Result<void> Read(std::string_view key, UUID& value);
		// An sRGB color (D15): an array of 3 numbers in 0-1, or "#RRGGBB" in any hex case
		Result<void> ReadColor(std::string_view key, glm::vec3& value);
		// An sRGB color with linear alpha: an array of 4 numbers in 0-1, "#RRGGBB" (alpha 1) or "#RRGGBBAA"
		Result<void> ReadColor(std::string_view key, glm::vec4& value);
		// Fails when key is absent: "<ownerName> needs '<key>'" with the key's pointer (identity keys such as ID)
		Result<void> Require(std::string_view key);
		// The value of key for the caller to read itself (nested objects and arrays), or nullptr when absent
		const JSON* Take(std::string_view key);
		// Fails on the first key (in key order) that no call named: "<ownerName> has no field '<key>'; did you mean
		// '<suggestion>'?" with the key's pointer
		Result<void> Finish() const;
	private:
		const JSON& m_Object;
		std::string m_Pointer;
		std::string m_OwnerName;
		ErrorCode m_Code = ErrorCode::ParseError;
		std::vector<std::string> m_KnownKeys; // Every key named so far, present or not
	};

}
