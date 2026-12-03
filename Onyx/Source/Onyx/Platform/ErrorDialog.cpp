#include "oxpch.h"

#include "Onyx/Platform/ErrorDialog.h"

// WP 2.0's stub definition (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the native dialogs. ShowErrorDialog does nothing on every OS, which is its final behaviour on Linux; callers log the
// message and write it to stderr themselves (Arch §15).
namespace Onyx {

	void ShowErrorDialog(std::string_view, std::string_view)
	{}

}
