#include "oxpch.h"

#include "Onyx/Script/ScriptLimits.h"

#include "Onyx/Core/Reflection.h"

// The reflection of the script budgets (Design/Scripting.md §4.1): the "Scripting" section of Project.oxproj with the
// ranges and documentation of Design/Scene.md §9. A budget of 0 turns it off, which each sentence states, since a
// schema minimum of 0 cannot; the names carry the units (MiB, milliseconds), so the fields declare none.
namespace Onyx {

	template<>
	void DescribeType(TypeBuilder<ScriptLimits>& type)
	{
		type.Name("ScriptLimits").Documentation("Budgets of every Lua runtime state; 0 turns a budget off.");
		type.Field("MemoryLimitMiB", &ScriptLimits::MemoryLimitMiB,
				"Lua memory per runtime state, in MiB; 0 turns the limit off.")
			.Range(0.0, 65536.0);
		type.Field("InstructionBudget", &ScriptLimits::InstructionBudget,
				"Instructions per top-level script call; 0 turns the budget off.")
			.Range(0.0, 1.0e12);
		type.Field("TimeBudgetMilliseconds", &ScriptLimits::TimeBudgetMilliseconds,
				"Wall time per top-level script call, in milliseconds; 0 turns the budget off.")
			.Range(0.0, 600000.0);
		type.Field("PlayerInstructionHook", &ScriptLimits::PlayerInstructionHook,
			"OnyxPlayer installs the count hook; false turns both budgets off there.");
	}

}
