#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Log.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	// The macro family of a failed assertion
	enum class AssertSource : uint8_t
	{
		Core = 0, // OX_CORE_ASSERT, OX_CORE_VERIFY (engine code)
		App       // OX_ASSERT (client code)
	};

	// One failed assertion. The views stay valid only while the handler runs.
	struct AssertInfo
	{
		AssertSource Source = AssertSource::Core;
		std::string_view Condition = {}; // Source text of the checked expression
		std::string_view File = {};      // __FILE__ of the assertion
		uint32_t Line = 0;               // __LINE__ of the assertion
		std::string_view Message = {};   // The formatted message; empty when the assertion has none
	};

	// Receives every failed assertion on the failing thread. Returning continues after the assertion; a handler may
	// also throw (Tests/Support's TestMain throws Onyx::Testing::AssertionFailure on the doctest thread, Testing.md
	// §3).
	using AssertHandler = void (*)(const AssertInfo& info);

	// Installs handler (nullptr restores the default) and returns the previous one. Call it before other threads start:
	// failing threads read the handler without synchronization. The default handler logs "Assertion '<condition>'
	// failed at <file>:<line>: <message>" at Critical, flushes the log, then breaks into an attached debugger (resuming
	// continues after the assertion) or calls std::abort().
	AssertHandler SetAssertHandler(AssertHandler handler);

	namespace Detail {

		// Runs the installed handler; the target of every assert macro. Not noexcept, because a handler may throw.
		void ReportAssertFailure(const AssertInfo& info);

		// The message of an assertion without one
		inline std::string FormatAssertMessage()
		{
			return {};
		}

		// The message of an assertion: a fmt format string checked at compile time, and its arguments
		template<typename... Args>
		std::string FormatAssertMessage(fmt::format_string<Args...> format, Args&&... args)
		{
			return fmt::format(format, std::forward<Args>(args)...);
		}

	}

}

// Asserts guard programmer errors only (CodeStyle §4); data errors return a Result. They are on in Debug, Release and
// RelWithDebInfo and compiled out in Dist (Arch §3.4). The expansion is one void expression, used as a statement, that
// is valid inside constexpr functions: the failure branch calls a non-constexpr function only when it is taken, so an
// assertion that fails during constant evaluation is a compile error (EnTT's ENTT_ASSERT_CONSTEXPR maps to
// OX_CORE_ASSERT, Scene.md §2). Like the standard assert it puts no constant in an if condition, so
// OX_CORE_ASSERT(false, ...) raises no MSVC C4127 under /W4. The optional message is a fmt format string checked at
// compile time plus its arguments, evaluated only on failure:
// OX_CORE_ASSERT(index < count, "Index {} out of range {}", index, count).
#define OX_INTERNAL_ASSERT(source, condition, ...)                                                                     \
	static_cast<void>((condition)                                                                                      \
			? 0                                                                                                        \
			: (::Onyx::Detail::ReportAssertFailure(::Onyx::AssertInfo{ source, #condition, __FILE__,                   \
				   static_cast<uint32_t>(__LINE__), ::Onyx::Detail::FormatAssertMessage(__VA_ARGS__) }),               \
				  0))

#ifdef OX_ENABLE_ASSERTS
// Engine assertion
#define OX_CORE_ASSERT(condition, ...) OX_INTERNAL_ASSERT(::Onyx::AssertSource::Core, condition, __VA_ARGS__)
// Client-code assertion
#define OX_ASSERT(condition, ...) OX_INTERNAL_ASSERT(::Onyx::AssertSource::App, condition, __VA_ARGS__)
// Engine assertion whose condition is evaluated in every build, also when asserts are compiled out
#define OX_CORE_VERIFY(condition, ...) OX_CORE_ASSERT(condition, __VA_ARGS__)
#else
// Unevaluated: no code and no unused-variable warnings
#define OX_CORE_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition)))
#define OX_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition)))
// Evaluated, unchecked
#define OX_CORE_VERIFY(condition, ...) static_cast<void>(condition)
#endif
