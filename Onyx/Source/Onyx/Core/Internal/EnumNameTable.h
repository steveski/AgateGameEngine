#pragma once

#include "Onyx/Core/Base.h"

#include <array>
#include <cstddef>
#include <string_view>

// Compile-time tables of enumerator names behind the GetEnumNames specializations of Core's pure-data enums
// (Core/KeyCodes.h, Core/RenderTypes.h; Arch D30). OX_ENUM_NAME stringizes the enumerator, so every name equals its
// enumerator's spelling by construction: the JSON, Lua and docs names (Core.md §2.6, §3.4). Module-private (Arch D28);
// constexpr data, thread-safe.
namespace Onyx::Utils {

	// An enumerator and its name
	template<typename E>
	struct EnumName
	{
		E Value = {};
		std::string_view Name = {};
	};

	template<typename E>
	constexpr EnumName<E> MakeEnumName(E value, std::string_view name)
	{
		return EnumName<E>{ .Value = value, .Name = name };
	}

	// True when entry i names value i for every i, so the names are indexable by value (GetEnumNames, Core.md §2.6)
	template<typename E, size_t N>
	consteval bool IsInValueOrder(const std::array<EnumName<E>, N>& names)
	{
		for (size_t index = 0; index < N; ++index)
		{
			if (static_cast<size_t>(names[index].Value) != index)
				return false;
		}
		return true;
	}

	// The names of a table, index = enumerator value once IsInValueOrder holds
	template<typename E, size_t N>
	constexpr std::array<std::string_view, N> ExtractNames(const std::array<EnumName<E>, N>& names)
	{
		std::array<std::string_view, N> result = {};
		for (size_t index = 0; index < N; ++index)
			result[index] = names[index].Name;
		return result;
	}

}

// One table entry: OX_ENUM_NAME(KeyCode, Space) is the enumerator KeyCode::Space with the name "Space"
#define OX_ENUM_NAME(type, enumerator) ::Onyx::Utils::MakeEnumName(type::enumerator, #enumerator)
