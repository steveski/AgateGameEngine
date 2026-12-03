#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>
#include <span>
#include <string_view>

// Input codes (Arch D30, Core.md C10, §3.4): pure data shared by events, InputState, InputEvent, reflection and Lua
// without a back-edge to Platform, which keeps only the GLFW mapping (Platform/Window.cpp). Both enums are dense from 0
// and their enumerator names are the JSON, Lua (Key.Left, MouseButton.Right) and docs names; Count is the number of
// values, never a value.
namespace Onyx {

	// A physical key, named for the US layout as GLFW names it; text input comes from KeyTypedEvent instead
	enum class KeyCode : uint16_t
	{
		Unknown = 0,
		Space,
		Apostrophe, // '
		Comma,      // ,
		Minus,      // -
		Period,     // .
		Slash,      // /
		D0,
		D1,
		D2,
		D3,
		D4,
		D5,
		D6,
		D7,
		D8,
		D9,
		Semicolon, // ;
		Equal,     // =
		A,
		B,
		C,
		D,
		E,
		F,
		G,
		H,
		I,
		J,
		K,
		L,
		M,
		N,
		O,
		P,
		Q,
		R,
		S,
		T,
		U,
		V,
		W,
		X,
		Y,
		Z,
		LeftBracket,  // [
		Backslash,    // \ (backslash)
		RightBracket, // ]
		GraveAccent,  // `
		Escape,
		Enter,
		Tab,
		Backspace,
		Insert,
		Delete,
		Right,
		Left,
		Down,
		Up,
		PageUp,
		PageDown,
		Home,
		End,
		CapsLock,
		ScrollLock,
		NumLock,
		PrintScreen,
		Pause,
		F1,
		F2,
		F3,
		F4,
		F5,
		F6,
		F7,
		F8,
		F9,
		F10,
		F11,
		F12,
		KP0,
		KP1,
		KP2,
		KP3,
		KP4,
		KP5,
		KP6,
		KP7,
		KP8,
		KP9,
		KPDecimal,
		KPDivide,
		KPMultiply,
		KPSubtract,
		KPAdd,
		KPEnter,
		KPEqual,
		LeftShift,
		LeftControl,
		LeftAlt,
		LeftSuper,
		RightShift,
		RightControl,
		RightAlt,
		RightSuper,
		Menu,
		Count
	};

	// A mouse button, as GLFW numbers them (Button3-Button7 are the extra buttons)
	enum class MouseButton : uint8_t
	{
		Left = 0,
		Right,
		Middle,
		Button3,
		Button4,
		Button5,
		Button6,
		Button7,
		Count
	};

	// The names of every enumerator below Count, index = value (Core.md §2.6)
	template<>
	std::span<const std::string_view> GetEnumNames<KeyCode>();
	template<>
	std::span<const std::string_view> GetEnumNames<MouseButton>();

}
