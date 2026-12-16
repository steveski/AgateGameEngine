#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <vector>

// A JSON Schema validator for tests (Design/Testing.md §3; docs/Decisions.md L-x and Q-u). It checks JSON values
// against schemas of the Arch D39 subset of JSON Schema 2020-12, the keywords that Core's GenerateJSONSchema and
// GenerateDocumentSchema emit (Design/Core.md §2.6, Design/Automation.md §2.2), and shares no code with Core's
// reflected reader, so a test can hold the reader and a generated schema against each other: the component law
// (Design/Scene.md §15), the command registry's examples (Design/Automation.md §22) and the editor's action exemplars.
namespace Onyx::Testing {

	// One way in which a value breaks a schema
	struct JSONSchemaViolation
	{
		// RFC 6901 pointer to the value that breaks the schema, within the instance ("" is the instance itself)
		std::string InstancePointer = {};
		// RFC 6901 pointer to the keyword that the value breaks, within the schema ("/properties/Mass/minimum"; for
		// required, the missing name: "/required/1"). Empty for a value that JSON text cannot hold, which no keyword
		// judges.
		std::string SchemaPointer = {};
		// One sentence that names the value and the rule: "-1 is below the minimum 0"
		std::string Message = {};

		// "<Message> (at <InstancePointer>, keyword <SchemaPointer>)" for test messages: the empty instance pointer
		// reads "the root", and a violation without a keyword leaves out its part
		std::string ToString() const;
	};

	// A schema of the subset, checked once, that validates any number of JSON values. It holds its own copy of the
	// schema and logs nothing. Create and Validate are pure functions: thread-safe, also for one validator that several
	// threads share.
	class JSONSchemaValidator
	{
	public:
		// Checks that schema stays inside the subset. Every schema (the root and each one under properties or items) is
		// an object whose keywords are among these: type (one of the seven type names of JSON Schema, or a non-empty
		// array of distinct ones), properties (an object of schemas), required (an array of distinct strings),
		// additionalProperties (true or false), enum (a non-empty array), minimum, maximum and exclusiveMinimum
		// (finite numbers), items (one schema), minItems, maxItems, minLength and maxLength (non-negative integers,
		// 2.0 included), uniqueItems (true or false), description (a string) and default (any value). Otherwise it
		// fails with the first problem, in the schema's key order and depth first, at its RFC 6901 pointer into the
		// schema, with "(and N more)" appended when there are others. The code is Unsupported for what JSON Schema has
		// but the subset leaves out: any other keyword ($ref, allOf, pattern, ...), a boolean schema and a schema as
		// additionalProperties. Any other value of the wrong form is InvalidArgument.
		static Result<JSONSchemaValidator> Create(JSON schema);

		// Every violation of the schema by instance, any JSON value; empty when instance is valid.
		// - Values that JSON text cannot hold come first, in document order: NaN, an infinity, a string or key that is
		//   not well-formed UTF-8 (as Core's WriteJSON judges it), a binary or a discarded value. Each is reported
		//   once, and no keyword judges it; a member under such a key is not inspected further.
		// - Then each broken keyword, depth first. At each value the order is type, enum, minimum, exclusiveMinimum,
		//   maximum, minLength, maxLength, minItems, maxItems, uniqueItems, items (each element in order) and
		//   required. Then each member, in key order, is checked against its properties schema or against
		//   additionalProperties.
		// - Keywords judge as JSON Schema 2020-12 defines them: each applies only to its instance type, and "integer"
		//   is any number with a zero fractional part (2.0).
		// - Values and numbers compare exactly, through Utils::CompareJSON (Onyx/Core/JSONOrder.h, Q-u), never
		//   through nlohmann's ==. So enum and uniqueItems find 1, 1u and 1.0 equal but 9007199254740993 and
		//   9007199254740992.0 different, and 9007199254740993 is above the maximum 9007199254740992.0.
		// - minLength and maxLength count Unicode code points (Arch D39).
		// - Each violation is reported at its value: required at the object, additionalProperties at the member,
		//   uniqueItems at each element that repeats an earlier one.
		// Recursive, as deep as instance nests (ParseJSON bounds that by its MaxDepth).
		std::vector<JSONSchemaViolation> Validate(const JSON& instance) const;
	private:
		explicit JSONSchemaValidator(JSON schema);

		JSON m_Schema;
	};

}
