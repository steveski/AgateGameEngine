#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>

// The script budgets (Design/Scripting.md §4.1, Arch §11.1), owned by the Script module and stored as the "Scripting"
// section of Project.oxproj (Design/Scene.md §9).
namespace Onyx {

	// The "Scripting" section of Project.oxproj (reflected, Arch §8.3; rows in Scene.md §9), frozen with
	// ProjectSettings.h in WP 3.0. 0 = no limit. Plain data; the ProjectSettings reader validates the ranges.
	struct ScriptLimits
	{
		uint32_t MemoryLimitMiB = 256;            // Per Lua state (allocator); 0–65,536
		uint64_t InstructionBudget = 100'000'000; // Per top-level call; 0–10^12
		uint32_t TimeBudgetMilliseconds = 1000;   // Per top-level call, clock-timed frames only; 0–600,000
		bool PlayerInstructionHook = true;        // false: windowed OnyxPlayer runs without the hook (§4.2)
	};

	// Reflection (Core.md §2.6): ranges, units and the documentation of Design/Scene.md §9; ScriptLimits.cpp
	template<>
	void DescribeType(TypeBuilder<ScriptLimits>& type);

}
