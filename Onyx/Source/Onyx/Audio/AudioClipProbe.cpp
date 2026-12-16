#include "oxpch.h"

#include "Onyx/Audio/AudioClipProbe.h"

#include "Onyx/Core/Log.h"

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.2 replaces this file.
// The probe reports Unsupported, so no clip validates yet.
namespace Onyx {

	Result<CookedClipInfo> ProbeAudioClip(std::span<const std::byte> bytes)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message =
				fmt::format("ProbeAudioClip({} bytes) is unsupported: the audio clip probe is a stub", bytes.size()),
			.Hint = "WP 3.2 implements the probe (Arch D109)" };
	}

}
