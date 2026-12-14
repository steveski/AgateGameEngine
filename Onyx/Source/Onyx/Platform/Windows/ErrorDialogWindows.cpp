#include "oxpch.h"

#include "Onyx/Platform/ErrorDialog.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>

// ShowErrorDialog on Windows (Design/Core.md §3.3, Runtime.md §13): MessageBoxW without an owner window, task-modal and
// in the foreground, so a player that fails before its window exists still shows why. Main thread.
namespace Onyx {

	void ShowErrorDialog(std::string_view title, std::string_view message)
	{
		// Onyx's messages are UTF-8; text that is not (a programmer error) still raises the dialog with a notice
		const std::wstring wideTitle = Utils::ToUTF16(title).value_or(L"Onyx");
		const std::wstring wideMessage =
			Utils::ToUTF16(message).value_or(L"The error message is not valid UTF-8; stderr and the log carry it.");
		::MessageBoxW(
			nullptr, wideMessage.c_str(), wideTitle.c_str(), MB_OK | MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
	}

}
