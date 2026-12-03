#include "oxpch.h"

#include "Onyx/Core/KeyCodes.h"

#include "Onyx/Core/Internal/EnumNameTable.h"

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace Onyx {

	namespace {

		// The names of the input enums (Core.md §3.4), built with Internal/EnumNameTable.h
		constexpr std::array KeyCodeNames = {
			OX_ENUM_NAME(KeyCode, Unknown),
			OX_ENUM_NAME(KeyCode, Space),
			OX_ENUM_NAME(KeyCode, Apostrophe),
			OX_ENUM_NAME(KeyCode, Comma),
			OX_ENUM_NAME(KeyCode, Minus),
			OX_ENUM_NAME(KeyCode, Period),
			OX_ENUM_NAME(KeyCode, Slash),
			OX_ENUM_NAME(KeyCode, D0),
			OX_ENUM_NAME(KeyCode, D1),
			OX_ENUM_NAME(KeyCode, D2),
			OX_ENUM_NAME(KeyCode, D3),
			OX_ENUM_NAME(KeyCode, D4),
			OX_ENUM_NAME(KeyCode, D5),
			OX_ENUM_NAME(KeyCode, D6),
			OX_ENUM_NAME(KeyCode, D7),
			OX_ENUM_NAME(KeyCode, D8),
			OX_ENUM_NAME(KeyCode, D9),
			OX_ENUM_NAME(KeyCode, Semicolon),
			OX_ENUM_NAME(KeyCode, Equal),
			OX_ENUM_NAME(KeyCode, A),
			OX_ENUM_NAME(KeyCode, B),
			OX_ENUM_NAME(KeyCode, C),
			OX_ENUM_NAME(KeyCode, D),
			OX_ENUM_NAME(KeyCode, E),
			OX_ENUM_NAME(KeyCode, F),
			OX_ENUM_NAME(KeyCode, G),
			OX_ENUM_NAME(KeyCode, H),
			OX_ENUM_NAME(KeyCode, I),
			OX_ENUM_NAME(KeyCode, J),
			OX_ENUM_NAME(KeyCode, K),
			OX_ENUM_NAME(KeyCode, L),
			OX_ENUM_NAME(KeyCode, M),
			OX_ENUM_NAME(KeyCode, N),
			OX_ENUM_NAME(KeyCode, O),
			OX_ENUM_NAME(KeyCode, P),
			OX_ENUM_NAME(KeyCode, Q),
			OX_ENUM_NAME(KeyCode, R),
			OX_ENUM_NAME(KeyCode, S),
			OX_ENUM_NAME(KeyCode, T),
			OX_ENUM_NAME(KeyCode, U),
			OX_ENUM_NAME(KeyCode, V),
			OX_ENUM_NAME(KeyCode, W),
			OX_ENUM_NAME(KeyCode, X),
			OX_ENUM_NAME(KeyCode, Y),
			OX_ENUM_NAME(KeyCode, Z),
			OX_ENUM_NAME(KeyCode, LeftBracket),
			OX_ENUM_NAME(KeyCode, Backslash),
			OX_ENUM_NAME(KeyCode, RightBracket),
			OX_ENUM_NAME(KeyCode, GraveAccent),
			OX_ENUM_NAME(KeyCode, Escape),
			OX_ENUM_NAME(KeyCode, Enter),
			OX_ENUM_NAME(KeyCode, Tab),
			OX_ENUM_NAME(KeyCode, Backspace),
			OX_ENUM_NAME(KeyCode, Insert),
			OX_ENUM_NAME(KeyCode, Delete),
			OX_ENUM_NAME(KeyCode, Right),
			OX_ENUM_NAME(KeyCode, Left),
			OX_ENUM_NAME(KeyCode, Down),
			OX_ENUM_NAME(KeyCode, Up),
			OX_ENUM_NAME(KeyCode, PageUp),
			OX_ENUM_NAME(KeyCode, PageDown),
			OX_ENUM_NAME(KeyCode, Home),
			OX_ENUM_NAME(KeyCode, End),
			OX_ENUM_NAME(KeyCode, CapsLock),
			OX_ENUM_NAME(KeyCode, ScrollLock),
			OX_ENUM_NAME(KeyCode, NumLock),
			OX_ENUM_NAME(KeyCode, PrintScreen),
			OX_ENUM_NAME(KeyCode, Pause),
			OX_ENUM_NAME(KeyCode, F1),
			OX_ENUM_NAME(KeyCode, F2),
			OX_ENUM_NAME(KeyCode, F3),
			OX_ENUM_NAME(KeyCode, F4),
			OX_ENUM_NAME(KeyCode, F5),
			OX_ENUM_NAME(KeyCode, F6),
			OX_ENUM_NAME(KeyCode, F7),
			OX_ENUM_NAME(KeyCode, F8),
			OX_ENUM_NAME(KeyCode, F9),
			OX_ENUM_NAME(KeyCode, F10),
			OX_ENUM_NAME(KeyCode, F11),
			OX_ENUM_NAME(KeyCode, F12),
			OX_ENUM_NAME(KeyCode, KP0),
			OX_ENUM_NAME(KeyCode, KP1),
			OX_ENUM_NAME(KeyCode, KP2),
			OX_ENUM_NAME(KeyCode, KP3),
			OX_ENUM_NAME(KeyCode, KP4),
			OX_ENUM_NAME(KeyCode, KP5),
			OX_ENUM_NAME(KeyCode, KP6),
			OX_ENUM_NAME(KeyCode, KP7),
			OX_ENUM_NAME(KeyCode, KP8),
			OX_ENUM_NAME(KeyCode, KP9),
			OX_ENUM_NAME(KeyCode, KPDecimal),
			OX_ENUM_NAME(KeyCode, KPDivide),
			OX_ENUM_NAME(KeyCode, KPMultiply),
			OX_ENUM_NAME(KeyCode, KPSubtract),
			OX_ENUM_NAME(KeyCode, KPAdd),
			OX_ENUM_NAME(KeyCode, KPEnter),
			OX_ENUM_NAME(KeyCode, KPEqual),
			OX_ENUM_NAME(KeyCode, LeftShift),
			OX_ENUM_NAME(KeyCode, LeftControl),
			OX_ENUM_NAME(KeyCode, LeftAlt),
			OX_ENUM_NAME(KeyCode, LeftSuper),
			OX_ENUM_NAME(KeyCode, RightShift),
			OX_ENUM_NAME(KeyCode, RightControl),
			OX_ENUM_NAME(KeyCode, RightAlt),
			OX_ENUM_NAME(KeyCode, RightSuper),
			OX_ENUM_NAME(KeyCode, Menu),
		};

		constexpr std::array MouseButtonNames = {
			OX_ENUM_NAME(MouseButton, Left),
			OX_ENUM_NAME(MouseButton, Right),
			OX_ENUM_NAME(MouseButton, Middle),
			OX_ENUM_NAME(MouseButton, Button3),
			OX_ENUM_NAME(MouseButton, Button4),
			OX_ENUM_NAME(MouseButton, Button5),
			OX_ENUM_NAME(MouseButton, Button6),
			OX_ENUM_NAME(MouseButton, Button7),
		};

		// Value order and an end at Count make the names complete and indexable by value
		static_assert(Utils::IsInValueOrder(KeyCodeNames) && KeyCodeNames.size() == static_cast<size_t>(KeyCode::Count),
			"KeyCodeNames lists every KeyCode below Count in value order");
		static_assert(Utils::IsInValueOrder(MouseButtonNames)
				&& MouseButtonNames.size() == static_cast<size_t>(MouseButton::Count),
			"MouseButtonNames lists every MouseButton below Count in value order");

	}

	template<>
	std::span<const std::string_view> GetEnumNames<KeyCode>()
	{
		static constexpr std::array Names = Utils::ExtractNames(KeyCodeNames);
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<MouseButton>()
	{
		static constexpr std::array Names = Utils::ExtractNames(MouseButtonNames);
		return Names;
	}

}
