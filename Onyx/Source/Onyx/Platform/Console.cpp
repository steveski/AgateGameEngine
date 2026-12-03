#include "oxpch.h"

#include "Onyx/Platform/Console.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the Windows console handling. Both functions do nothing on every OS, which is their final behaviour on Linux and
// macOS.
namespace Onyx::Console {

	void DetachIfSoleOwner()
	{}

	void AttachToParent()
	{}

}
