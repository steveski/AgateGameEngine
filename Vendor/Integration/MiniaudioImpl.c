// miniaudio's implementation with the pinned stb_vorbis as its OGG Vorbis decoder (docs/Dependencies.md §5-§6),
// compiled once into OnyxMiniaudio; miniaudio's own CMake is never used, because it probes the host. miniaudio
// decodes Vorbis only when stb_vorbis's declarations precede its implementation (STB_VORBIS_INCLUDE_STB_VORBIS_H), and
// stb_vorbis's implementation follows it, as miniaudio's own tools include them. OnyxMiniaudio defines MA_NO_MP3
// (docs/Architecture.md D42) for this file and for every file that includes miniaudio.h.
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
