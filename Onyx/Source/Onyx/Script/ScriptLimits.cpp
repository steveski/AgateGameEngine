#include "oxpch.h"

#include "Onyx/Script/ScriptLimits.h"

#include "Onyx/Core/Reflection.h"

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.4 replaces this file with
// the reflection of the script budgets (Design/Scripting.md §4.1, §18). DescribeType describes nothing, so
// GetTypeInfo<ScriptLimits>() asserts until then.
namespace Onyx {

	template<>
	void DescribeType(TypeBuilder<ScriptLimits>&)
	{}

}
