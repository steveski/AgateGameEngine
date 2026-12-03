#pragma once

#include <memory>
#include <utility>

// Build configuration (Arch §3.2). CMake defines exactly one of OX_DEBUG (Debug), OX_RELEASE (Release and
// RelWithDebInfo) and OX_DIST (shipping builds), one OX_PLATFORM_* (tested only in Platform/), OX_ENABLE_ASSERTS unless
// OX_DIST and OX_ENABLE_PROFILING when profiling is on. Base.h detects nothing; it only checks the configuration.
#if defined(OX_DEBUG) + defined(OX_RELEASE) + defined(OX_DIST) != 1
#error "Exactly one of OX_DEBUG, OX_RELEASE and OX_DIST must be defined"
#endif

// Bit x of an unsigned mask; the cast keeps literal arguments (OX_BIT(3)) free of signed bitwise operands
#define OX_BIT(x) (1u << static_cast<unsigned int>(x))

// Pastes a and b after expanding them: OX_CONCAT(oxProfileScope, __LINE__) is oxProfileScope42 on line 42
#define OX_CONCAT_IMPL(a, b) a##b
#define OX_CONCAT(a, b) OX_CONCAT_IMPL(a, b)

// Binds a member function of this as an event handler: OX_BIND_EVENT_FN(Application::OnWindowClose)
#define OX_BIND_EVENT_FN(fn)                                                                                           \
	[this](auto&&... args) -> decltype(auto) { return this->fn(std::forward<decltype(args)>(args)...); }

// The only control-flow macro (Arch §7): evaluates expression (a Result) once and, when it holds an Error, returns that
// Error from the enclosing function, which must itself return a Result. A successful value is discarded.
#define OX_TRY(expression)                                                                                             \
	do                                                                                                                 \
	{                                                                                                                  \
		if (auto&& oxTryResult = (expression); !oxTryResult.IsOk())                                                    \
			return oxTryResult.GetError();                                                                             \
	} while (false)

namespace Onyx {

	// Unique ownership (CodeStyle §4): Scope and Ref own; raw pointers and references never do
	template<typename T>
	using Scope = std::unique_ptr<T>;

	// std::make_unique for Scope
	template<typename T, typename... Args>
	Scope<T> CreateScope(Args&&... args)
	{
		return std::make_unique<T>(std::forward<Args>(args)...);
	}

	// Shared ownership
	template<typename T>
	using Ref = std::shared_ptr<T>;

	// std::make_shared for Ref
	template<typename T, typename... Args>
	Ref<T> CreateRef(Args&&... args)
	{
		return std::make_shared<T>(std::forward<Args>(args)...);
	}

}
