#include "OnyxCooker/CookerOutput.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace Onyx::Cooker {

	bool WriteToStream(std::FILE* stream, std::string_view text)
	{
		const size_t written = std::fwrite(text.data(), 1, text.size(), stream);
		const bool isFlushed = std::fflush(stream) == 0;
		return written == text.size() && isFlushed;
	}

	void LogDiagnostic(const AssetDiagnostic& diagnostic, std::string_view file)
	{
		// The form of AssetManager's log lines, "<file> at <Pointer>: <Message>"
		const std::string location =
			diagnostic.Pointer.empty() ? std::string(file) : fmt::format("{} at {}", file, diagnostic.Pointer);
		switch (diagnostic.Severity)
		{
			case DiagnosticSeverity::Info:
				OX_INFO("{}: {}", location, diagnostic.Message);
				return;
			case DiagnosticSeverity::Warning:
				OX_WARN("{}: {}", location, diagnostic.Message);
				return;
			case DiagnosticSeverity::Error:
				OX_ERROR("{}: {}", location, diagnostic.Message);
				return;
		}
		OX_ASSERT(false, "The diagnostic of {} has the undeclared severity {}", file,
			static_cast<uint32_t>(diagnostic.Severity));
	}

}
