#include "oxpch.h"

#include "Onyx/Core/KeyCodes.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <set>
#include <span>
#include <string_view>

namespace Onyx {

	namespace {

		// ^[A-Z][A-Za-z0-9]*$: the enumerator names are PascalCase JSON, Lua and docs names
		bool IsPascalCaseName(std::string_view name)
		{
			const auto isAlphanumeric = [](char character) {
				return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
					|| (character >= '0' && character <= '9');
			};
			return !name.empty() && name.front() >= 'A' && name.front() <= 'Z'
				&& std::all_of(name.begin(), name.end(), isAlphanumeric);
		}

		// Every name is unique and well-formed, and looking a name up gives back its value
		template<typename E>
		void CheckNames(std::span<const std::string_view> names)
		{
			REQUIRE(names.size() == static_cast<size_t>(E::Count));
			const std::set<std::string_view> unique(names.begin(), names.end());
			CHECK(unique.size() == names.size());
			for (size_t value = 0; value < names.size(); ++value)
			{
				CAPTURE(names[value]);
				CHECK(IsPascalCaseName(names[value]));
				const auto found = std::find(names.begin(), names.end(), names[value]);
				CHECK(static_cast<size_t>(found - names.begin()) == value);
			}
		}

		template<typename E>
		std::string_view GetName(E value)
		{
			return GetEnumNames<E>()[static_cast<size_t>(value)];
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("KeyCodes: every name is unique and round-trips")
		{
			CheckNames<KeyCode>(GetEnumNames<KeyCode>());
			CheckNames<MouseButton>(GetEnumNames<MouseButton>());

			// The names are the enumerators' (Key.Left in Lua, "Left" in JSON)
			CHECK(GetName(KeyCode::Unknown) == "Unknown");
			CHECK(GetName(KeyCode::Space) == "Space");
			CHECK(GetName(KeyCode::Apostrophe) == "Apostrophe");
			CHECK(GetName(KeyCode::D0) == "D0");
			CHECK(GetName(KeyCode::D9) == "D9");
			CHECK(GetName(KeyCode::A) == "A");
			CHECK(GetName(KeyCode::Z) == "Z");
			CHECK(GetName(KeyCode::GraveAccent) == "GraveAccent");
			CHECK(GetName(KeyCode::Right) == "Right");
			CHECK(GetName(KeyCode::Left) == "Left");
			CHECK(GetName(KeyCode::F1) == "F1");
			CHECK(GetName(KeyCode::F12) == "F12");
			CHECK(GetName(KeyCode::KP0) == "KP0");
			CHECK(GetName(KeyCode::KPEqual) == "KPEqual");
			CHECK(GetName(KeyCode::RightSuper) == "RightSuper");
			CHECK(GetName(KeyCode::Menu) == "Menu");
			CHECK(GetName(MouseButton::Left) == "Left");
			CHECK(GetName(MouseButton::Middle) == "Middle");
			CHECK(GetName(MouseButton::Button7) == "Button7");
		}
	}

}
