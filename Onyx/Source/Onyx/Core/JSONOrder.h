#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"

#include <compare>

// The order of JSON values behind Core's uniqueness checks (Unique struct lists, JSON Schema's uniqueItems).
// A public Core API since 3.amend-5, for every module and the test support (docs/Decisions.md, Q-u). A pure function;
// thread-safe.
namespace Onyx::Utils {

	// Orders left against right. Two values are equivalent exactly when JSON Schema 2020-12 calls the instances equal
	// (JSON Schema Core §4.2.2, which uniqueItems uses): the same type and value, numbers by their exact mathematical
	// value whatever their representation (1, 1u and 1.0 are equivalent, while 2^53 + 1 follows the double 2^53 and
	// 2^64 - 1 is not -1), strings by their bytes, arrays element by element and then by length, objects member by
	// member in ascending key order and then by size. Types order null < boolean < number < string < array < object <
	// binary < discarded. NaN, which no parsed document holds, is equivalent to NaN and follows every other number, so
	// the order is total and "CompareJSON(a, b) < 0" is a strict weak order for std::map, std::set and std::sort.
	// Recursive, as deep as the values nest (ParseJSON bounds that by its MaxDepth).
	//
	// Order JSON values only through it, never with nlohmann's <, <=, >, >= or <=> (Arch §1): in a C++20 build whose
	// standard library lacks __cpp_lib_three_way_comparison (libc++ before 19, so Xcode 16.0 to 16.2) nlohmann sets
	// JSON_HAS_THREE_WAY_COMPARISON to 0, and its < then compares the elements of arrays and objects through the
	// built-in <=> of their implicit conversion to value_t, by type alone ([0] and [1] compare equivalent); in every
	// build its comparisons of mixed number types convert unsigned to signed and integers to double, with a loss.
	std::weak_ordering CompareJSON(const JSON& left, const JSON& right);

}
