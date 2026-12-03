#include "oxpch.h"

#include "Onyx/Core/Events/Event.h"

#include <doctest/doctest.h>

#include <string>

namespace Onyx {

	namespace {

		// A keyboard event of this file, shaped like WP 5.0's KeyPressedEvent
		class TestKeyEvent final : public Event
		{
		public:
			explicit TestKeyEvent(int keyCode)
				: m_KeyCode(keyCode)
			{}

			std::string ToString() const override { return fmt::format("KeyPressed: {}", m_KeyCode); }

			OX_EVENT_CLASS_TYPE(KeyPressed)
			OX_EVENT_CLASS_CATEGORY(EventCategory::Keyboard | EventCategory::Input)
		private:
			int m_KeyCode = 0;
		};

		// An event that keeps the default ToString
		class TestWindowCloseEvent final : public Event
		{
		public:
			OX_EVENT_CLASS_TYPE(WindowClose)
			OX_EVENT_CLASS_CATEGORY(EventCategory::Application)
		};

	}

	// The flags combine at compile time
	static_assert((EventCategory::Keyboard | EventCategory::Input) != EventCategory::None);
	static_assert(((EventCategory::Keyboard | EventCategory::Input) & EventCategory::Input) == EventCategory::Input);
	static_assert((EventCategory::Mouse & EventCategory::MouseButton) == EventCategory::None);

	TEST_SUITE("Core")
	{
		TEST_CASE("Event: the class macros name the type and its categories")
		{
			TestKeyEvent keyEvent(65);
			const Event& event = keyEvent;
			CHECK(event.GetEventType() == EventType::KeyPressed);
			CHECK(TestKeyEvent::GetStaticType() == EventType::KeyPressed);
			CHECK(std::string(event.GetName()) == "KeyPressed");
			CHECK(event.ToString() == "KeyPressed: 65");
			CHECK(event.GetCategoryFlags() == (EventCategory::Keyboard | EventCategory::Input));
			CHECK(event.IsInCategory(EventCategory::Keyboard));
			CHECK(event.IsInCategory(EventCategory::Input));
			CHECK_FALSE(event.IsInCategory(EventCategory::Mouse));
			CHECK_FALSE(event.IsInCategory(EventCategory::None));
			CHECK_FALSE(event.Handled);

			const TestWindowCloseEvent closeEvent;
			CHECK(closeEvent.ToString() == "WindowClose");
			CHECK(closeEvent.IsInCategory(EventCategory::Application));
			CHECK_FALSE(closeEvent.IsInCategory(EventCategory::Input));
		}
	}

}
