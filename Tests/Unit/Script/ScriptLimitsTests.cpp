#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Script/ScriptLimits.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		// One field of the Scripting section (Design/Scene.md §9)
		struct LimitField
		{
			std::string_view Name;
			FieldKind Kind;
			size_t ValueSize;
			std::optional<double> Maximum;
			JSON Default;
		};

		// One value outside a field's range: the reader fails at Pointer
		struct OutOfRange
		{
			std::string_view Field;
			JSON Value;
		};

	}

	TEST_SUITE("Script")
	{
		TEST_CASE(
			"ScriptLimits: the TypeInfo describes every field with its range and default" * OX_TEST_PENDING("3.4"))
		{
			const std::array<LimitField, 4> expected = { {
				{ "MemoryLimitMiB", FieldKind::UInt, sizeof(uint32_t), 65536.0, 256 },
				{ "InstructionBudget", FieldKind::UInt, sizeof(uint64_t), 1e12, 100'000'000 },
				{ "TimeBudgetMilliseconds", FieldKind::UInt, sizeof(uint32_t), 600'000.0, 1000 },
				{ "PlayerInstructionHook", FieldKind::Bool, sizeof(bool), std::nullopt, true },
			} };

			const TypeInfo& type = GetTypeInfo<ScriptLimits>();
			CHECK(type.GetName() == "ScriptLimits");
			REQUIRE(type.GetFields().size() == expected.size());
			const ScriptLimits defaults;
			const JSON defaultJSON = ToJSON(type, &defaults);
			CHECK(defaultJSON.size() == expected.size());
			for (size_t index = 0; index < expected.size(); index++)
			{
				const LimitField& field = expected[index];
				const FieldInfo& info = type.GetFields()[index];
				CAPTURE(field.Name);
				CHECK(info.Name == field.Name);
				CHECK(info.Kind == field.Kind);
				CHECK(info.ValueSize == field.ValueSize);
				CHECK_FALSE(info.Documentation.empty());
				CHECK(defaultJSON.value(info.Name, JSON()) == field.Default);
				if (field.Maximum.has_value())
				{
					// 0 turns the budget off, so every range starts at 0
					CHECK(info.Minimum == std::optional<double>(0.0));
					CHECK_FALSE(info.MinimumExclusive);
					CHECK(info.Maximum == field.Maximum);
				}
				else
				{
					CHECK_FALSE(info.Minimum.has_value());
					CHECK_FALSE(info.Maximum.has_value());
				}
			}

			// The default instance is the reflected default, and the boundaries are accepted
			CHECK(ToJSON(type, type.GetDefaultInstance()) == defaultJSON);
			const JSON boundaries = { { "InstructionBudget", 1'000'000'000'000 }, { "MemoryLimitMiB", 0 },
				{ "PlayerInstructionHook", false }, { "TimeBudgetMilliseconds", 600'000 } };
			CHECK(ValidateJSON(type, boundaries).empty());

			// One past each boundary fails at the field's pointer
			const std::array<OutOfRange, 5> outOfRange = { {
				{ "MemoryLimitMiB", 65537 },
				{ "MemoryLimitMiB", -1 },
				{ "InstructionBudget", 1'000'000'000'001 },
				{ "TimeBudgetMilliseconds", 600'001 },
				{ "PlayerInstructionHook", 1 },
			} };
			for (const OutOfRange& value : outOfRange)
			{
				CAPTURE(value.Field);
				JSON document = defaultJSON;
				document[std::string(value.Field)] = value.Value;
				const std::vector<Error> errors = ValidateJSON(type, document);
				REQUIRE(errors.size() == 1);
				CHECK(errors[0].Pointer == "/" + std::string(value.Field));
			}
		}
	}

}
