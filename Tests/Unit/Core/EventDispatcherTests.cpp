#include "oxpch.h"

#include "Onyx/Core/Events/Event.h"

#include <doctest/doctest.h>

#include <cstdint>

namespace Onyx {

	namespace {

		// A key press of this file, shaped like WP 5.0's KeyPressedEvent
		class TestKeyEvent final : public Event
		{
		public:
			explicit TestKeyEvent(int keyCode)
				: m_KeyCode(keyCode)
			{}

			int GetKeyCode() const { return m_KeyCode; }

			OX_EVENT_CLASS_TYPE(KeyPressed)
			OX_EVENT_CLASS_CATEGORY(EventCategory::Keyboard | EventCategory::Input)
		private:
			int m_KeyCode = 0;
		};

		// A mouse move of this file
		class TestMouseMovedEvent final : public Event
		{
		public:
			OX_EVENT_CLASS_TYPE(MouseMoved)
			OX_EVENT_CLASS_CATEGORY(EventCategory::Mouse | EventCategory::Input)
		};

		constexpr int EscapeKeyCode = 256;

		// Hazel-style handlers bound with OX_BIND_EVENT_FN: Escape is consumed, other keys and moves are not
		class TestLayer
		{
		public:
			void OnEvent(Event& event)
			{
				EventDispatcher dispatcher(event);
				m_KeyMatched = dispatcher.Dispatch<TestKeyEvent>(OX_BIND_EVENT_FN(TestLayer::OnKeyPressed));
				m_MouseMatched = dispatcher.Dispatch<TestMouseMovedEvent>(OX_BIND_EVENT_FN(TestLayer::OnMouseMoved));
			}

			uint32_t GetKeyCalls() const { return m_KeyCalls; }
			uint32_t GetMouseCalls() const { return m_MouseCalls; }
			bool HasKeyMatched() const { return m_KeyMatched; }
			bool HasMouseMatched() const { return m_MouseMatched; }
		private:
			bool OnKeyPressed(TestKeyEvent& event)
			{
				++m_KeyCalls;
				return event.GetKeyCode() == EscapeKeyCode;
			}

			bool OnMouseMoved(TestMouseMovedEvent&)
			{
				++m_MouseCalls;
				return false;
			}
		private:
			uint32_t m_KeyCalls = 0;
			uint32_t m_MouseCalls = 0;
			bool m_KeyMatched = false;
			bool m_MouseMatched = false;
		};

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("EventDispatcher: the matching handler runs and sets Handled")
		{
			TestLayer layer;
			TestKeyEvent escape(EscapeKeyCode);
			layer.OnEvent(escape);
			CHECK(layer.HasKeyMatched());
			CHECK_FALSE(layer.HasMouseMatched());
			CHECK(layer.GetKeyCalls() == 1);
			CHECK(layer.GetMouseCalls() == 0);
			CHECK(escape.Handled);

			// A handler that returns false leaves Handled unset
			TestKeyEvent letter(65);
			layer.OnEvent(letter);
			CHECK(layer.GetKeyCalls() == 2);
			CHECK_FALSE(letter.Handled);

			TestMouseMovedEvent move;
			layer.OnEvent(move);
			CHECK_FALSE(layer.HasKeyMatched());
			CHECK(layer.HasMouseMatched());
			CHECK(layer.GetMouseCalls() == 1);
			CHECK_FALSE(move.Handled);

			// An event that is already handled is still dispatched, and a false result never clears Handled
			move.Handled = true;
			layer.OnEvent(move);
			CHECK(layer.GetMouseCalls() == 2);
			CHECK(move.Handled);

			// Any bool(T&) callable is a handler
			TestKeyEvent other(66);
			EventDispatcher dispatcher(other);
			int seenKeyCode = 0;
			CHECK(dispatcher.Dispatch<TestKeyEvent>([&seenKeyCode](TestKeyEvent& event) {
				seenKeyCode = event.GetKeyCode();
				return true;
			}));
			CHECK(seenKeyCode == 66);
			CHECK(other.Handled);
			CHECK_FALSE(dispatcher.Dispatch<TestMouseMovedEvent>([](TestMouseMovedEvent&) { return true; }));
		}
	}

}
