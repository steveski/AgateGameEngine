#pragma once

#include "Onyx/Core/Base.h"

#include <string_view>

// The native error dialog (Core.md §3.3, Arch §15).
namespace Onyx {

	// Shows a modal native message box with title and message (UTF-8) for startup failures before a device exists
	// (Arch §15, Runtime.md §11): MessageBoxW on Windows, CFUserNotificationDisplayAlert on macOS and nothing on Linux,
	// where stderr and the log carry the message. Returns when the user dismisses it. Main thread; interactive runs
	// only (headless and automation runs never call it).
	void ShowErrorDialog(std::string_view title, std::string_view message);

}
