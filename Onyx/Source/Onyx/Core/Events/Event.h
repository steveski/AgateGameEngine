#pragma once

#include "Onyx/Core/Base.h"

#include <cstdint>
#include <string>

// Hazel-style events (Core.md §2.7): synchronous, on the main thread. The concrete events (WindowEvents.h, KeyEvents.h,
// MouseEvents.h) arrive with WP 5.0; WP 2.2 completes this header (Arch D109).
namespace Onyx {

	// One value per concrete event class (each <Name>Event of Core.md §2.7)
	enum class EventType : uint8_t
	{
		None = 0,
		WindowClose,         // Vetoable: a handled close keeps the window open
		WindowFocus,         // Focus gained or lost
		WindowResize,        // Window coordinates
		FramebufferResize,   // Pixels: the swapchain extent
		WindowContentScale,  // Content scale x and y
		FileDrop,            // UTF-8 absolute paths
		KeyPressed,          // KeyCode and IsRepeat
		KeyReleased,         // KeyCode
		KeyTyped,            // A Unicode code point
		MouseButtonPressed,  // MouseButton
		MouseButtonReleased, // MouseButton
		MouseMoved,          // Framebuffer pixels
		MouseScrolled        // Wheel steps
	};

	// Category flags of an event; combine them with | and test them with IsInCategory
	enum class EventCategory : uint32_t
	{
		None = 0,
		Application = OX_BIT(0),
		Input = OX_BIT(1),
		Keyboard = OX_BIT(2),
		Mouse = OX_BIT(3),
		MouseButton = OX_BIT(4)
	};

	constexpr EventCategory operator|(EventCategory left, EventCategory right)
	{
		return static_cast<EventCategory>(static_cast<uint32_t>(left) | static_cast<uint32_t>(right));
	}

	constexpr EventCategory operator&(EventCategory left, EventCategory right)
	{
		return static_cast<EventCategory>(static_cast<uint32_t>(left) & static_cast<uint32_t>(right));
	}

	// Base of every event. Created on the stack and passed by reference to synchronous handlers on the main thread; a
	// handler that consumes it sets Handled (through EventDispatcher).
	class Event
	{
	public:
		virtual ~Event() = default;

		// The concrete type, for EventDispatcher; OX_EVENT_CLASS_TYPE implements it
		virtual EventType GetEventType() const = 0;
		// The type's name ("KeyPressed"), static storage; OX_EVENT_CLASS_TYPE implements it
		virtual const char* GetName() const = 0;
		// The categories of the type; OX_EVENT_CLASS_CATEGORY implements it
		virtual EventCategory GetCategoryFlags() const = 0;
		// For logs: the name, plus the payload in concrete events
		virtual std::string ToString() const { return GetName(); }

		bool IsInCategory(EventCategory category) const
		{
			return (GetCategoryFlags() & category) != EventCategory::None;
		}
	public:
		bool Handled = false; // Set when a handler consumed the event
	};

	// Routes one event to the handler of its concrete type:
	//     EventDispatcher dispatcher(event);
	//     dispatcher.Dispatch<KeyPressedEvent>(OX_BIND_EVENT_FN(Application::OnKeyPressed));
	class EventDispatcher
	{
	public:
		explicit EventDispatcher(Event& event)
			: m_Event(event)
		{}

		// Runs handler, a bool(T&) callable such as bool OnKeyPressed(KeyPressedEvent& e), when the event is a T, and
		// ORs its result into Handled. Returns whether the type matched; an already handled event is still dispatched.
		template<typename T, typename F>
		bool Dispatch(const F& handler)
		{
			if (m_Event.GetEventType() != T::GetStaticType())
				return false;

			const bool handled = handler(static_cast<T&>(m_Event));
			m_Event.Handled = m_Event.Handled || handled;
			return true;
		}
	private:
		Event& m_Event;
	};

}

// Implements the type queries of a concrete event class: OX_EVENT_CLASS_TYPE(KeyPressed) inside KeyPressedEvent
#define OX_EVENT_CLASS_TYPE(type)                                                                                      \
	static constexpr ::Onyx::EventType GetStaticType()                                                                 \
	{                                                                                                                  \
		return ::Onyx::EventType::type;                                                                                \
	}                                                                                                                  \
	::Onyx::EventType GetEventType() const override                                                                    \
	{                                                                                                                  \
		return GetStaticType();                                                                                        \
	}                                                                                                                  \
	const char* GetName() const override                                                                               \
	{                                                                                                                  \
		return #type;                                                                                                  \
	}

// Implements the category query of a concrete event class:
// OX_EVENT_CLASS_CATEGORY(::Onyx::EventCategory::Keyboard | ::Onyx::EventCategory::Input)
#define OX_EVENT_CLASS_CATEGORY(category)                                                                              \
	::Onyx::EventCategory GetCategoryFlags() const override                                                            \
	{                                                                                                                  \
		return category;                                                                                               \
	}
