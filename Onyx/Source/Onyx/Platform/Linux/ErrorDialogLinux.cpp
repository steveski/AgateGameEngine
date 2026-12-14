#include "oxpch.h"

#include "Onyx/Platform/ErrorDialog.h"

#include <string_view>

// ShowErrorDialog on Linux (Design/Core.md §3.3, Runtime.md §13): no native dialog, since a desktop toolkit would be a
// dependency of every player; the callers' stderr line and log entry carry the message (Arch §15).
namespace Onyx {

	void ShowErrorDialog(std::string_view, std::string_view)
	{}

}
