#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>

// Completeness of reflected types (Core.md §2.6, C7): reflected types are aggregates, and TypeInfo compares their
// member count with the described fields. WP 2.2 completes this header (Arch D109).
namespace Onyx {

	namespace Detail {

		// False for every T; lets a template body fail to compile only when it is instantiated
		template<typename T>
		inline constexpr bool DependentFalse = false;

	}

	// The number of members of the base-less aggregate T, counted at compile time by probing which
	// brace-initializations T accepts with a value convertible to any type (Boost.PFR's technique, Onyx-written). A
	// type the probe cannot count fails to compile, never silently. Usable in constant expressions; thread-safe.
	template<typename T>
	constexpr size_t CountAggregateMembers()
	{
		// Stub until WP 2.2 (Arch D109): compiles only while it is not instantiated
		static_assert(Detail::DependentFalse<T>, "CountAggregateMembers is completed by WP 2.2 (Arch D109)");
		return 0;
	}

}
