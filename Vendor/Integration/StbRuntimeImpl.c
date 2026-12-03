// The stb implementations that Onyx itself links (docs/Dependencies.md §5-§6): stb_image_write for Core's PNG encoder
// and stb_truetype for the SDF glyph atlas. OnyxStbRuntime defines the STBI_* configuration for this file and for
// every file that includes these headers.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>
