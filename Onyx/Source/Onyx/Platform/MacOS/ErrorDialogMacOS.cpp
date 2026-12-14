#include "oxpch.h"

#include "Onyx/Platform/ErrorDialog.h"

#include <CoreFoundation/CoreFoundation.h>

#include <string_view>

// ShowErrorDialog on macOS (Design/Core.md §3.3, Runtime.md §13): CFUserNotificationDisplayAlert, a modal alert that
// needs no AppKit application object, so it works before a window exists. Main thread.
namespace Onyx {

	namespace {

		// An owned CFStringRef, released by the destructor
		class OwnedString
		{
		public:
			explicit OwnedString(std::string_view text)
				: m_String(Create(text))
			{}
			~OwnedString()
			{
				if (m_String != nullptr)
					::CFRelease(m_String);
			}

			OwnedString(const OwnedString&) = delete;
			OwnedString& operator=(const OwnedString&) = delete;

			CFStringRef Get() const { return m_String; }
		private:
			// UTF-8, or Latin-1 when text is not valid UTF-8, so the message is shown with replaced characters rather
			// than not at all (Latin-1 accepts every byte)
			static CFStringRef Create(std::string_view text)
			{
				const auto* bytes = reinterpret_cast<const UInt8*>(text.data());
				const auto length = static_cast<CFIndex>(text.size());
				CFStringRef string =
					::CFStringCreateWithBytes(kCFAllocatorDefault, bytes, length, kCFStringEncodingUTF8, false);
				if (string == nullptr)
					string = ::CFStringCreateWithBytes(
						kCFAllocatorDefault, bytes, length, kCFStringEncodingISOLatin1, false);
				return string;
			}
		private:
			CFStringRef m_String = nullptr;
		};

	}

	void ShowErrorDialog(std::string_view title, std::string_view message)
	{
		const OwnedString titleString(title);
		const OwnedString messageString(message);
		CFOptionFlags response = 0;
		// Timeout 0 waits until the user dismisses the alert; the default button is "OK"
		::CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr, nullptr,
			titleString.Get(), messageString.Get(), nullptr, nullptr, nullptr, &response);
	}

}
