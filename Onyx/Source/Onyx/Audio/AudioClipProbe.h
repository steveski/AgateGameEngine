#pragma once

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <span>

// Import-time validation of audio clips (Design/Assets.md §3.3, A14; Audio.md §3, §6.4; Arch D42, D59). It lives in
// Audio because miniaudio stays inside Audio (Arch §4); OnyxTools' AudioClipImporter calls it and records its result as
// the clip's .oxclip product, whose length Audio's clock uses for every clip, because push-mode Vorbis streams report
// none.
namespace Onyx {

	// Decodes every frame of the WAV, FLAC or Ogg Vorbis file held in bytes with miniaudio, from memory and in pull
	// mode, so Vorbis lengths are exact (MP3 is not compiled in, Arch D42). Returns its clip info: Channels and
	// SourceRate (Hz) as the file stores them, SourceFrames counted by decoding to the end (never the decoder's
	// reported length) and LengthFrames = ceil(SourceFrames × 48000 / SourceRate), computed without overflow. Decodes
	// in bounded chunks, so memory does not grow with the clip's length. The result always passes ReadCookedClipInfo's
	// checks. ParseError, with the decoder's reason, when no decoder accepts the bytes and for every clip that is not
	// complete (Audio.md §6.4, the rule that WP 3.2 and WP 8.3 share): a WAV whose data chunk declares more bytes than
	// the file holds, or that decodes to fewer frames than declared; a FLAC whose non-zero STREAMINFO total exceeds the
	// decoded frames, or, with a total of 0, that fails to decode before its end; an Ogg Vorbis stream whose last page
	// lacks the end-of-stream flag, or that fails to decode before it; and a clip without frames. miniaudio's FLAC
	// decoder ends a stream at a cut or damaged frame without an error (it skips a frame whose CRC fails), so for a
	// total of 0 the probe checks the file's last frame itself, found by its sync code and header CRC-8: its CRC-16
	// footer has to match at the file's end, and the decoded frames have to reach the frame's last sample. ParseError
	// too when a field would be 0 or LengthFrames would not fit 64 bits. Logs nothing: the importer turns the error
	// into a diagnostic naming the file. Pure; any thread, each call owning its decoder.
	Result<CookedClipInfo> ProbeAudioClip(std::span<const std::byte> bytes);

}
