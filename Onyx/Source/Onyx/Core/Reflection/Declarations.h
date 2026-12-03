#pragma once

#include <span>
#include <string_view>

// The reflection declarations that a reflected type's own header needs (Arch §10.1): it declares its DescribeType or
// GetEnumNames specialization next to the type, without including the reflection machinery (Core/Reflection.h).
namespace Onyx {

	// Builds the TypeInfo of T (Core/Reflection.h)
	template<typename T>
	class TypeBuilder;

	// Describes the reflected aggregate T: one explicit specialization per type, declared next to T and defined in its
	// .cpp (Arch §10.1). The primary template is never defined, so a type without one fails to link.
	template<typename T>
	void DescribeType(TypeBuilder<T>& type);

	// The enumerator names of the enum class E, dense from 0: index = enumerator value, every name a JSON, Lua and
	// docs name. One explicit specialization per reflected enum, declared next to E; the primary template is never
	// defined. The views refer to static storage and stay valid for the whole process.
	template<typename E>
	std::span<const std::string_view> GetEnumNames();

}
