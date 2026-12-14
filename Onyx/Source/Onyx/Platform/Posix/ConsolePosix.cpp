#include "oxpch.h"

#include "Onyx/Platform/Console.h"

// Console.h on Linux and macOS (Design/Core.md §3.3): a process inherits its terminal's streams and never owns a
// console window, so both functions do nothing, and callers need no platform #if.
namespace Onyx::Console {

	void DetachIfSoleOwner()
	{}

	void AttachToParent()
	{}

}
