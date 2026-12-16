#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <span>
#include <string_view>

// The glTF container rules of FindGltfDependencies (Design/Assets.md §5, A5): a glTF source is read as cgltf v1.15's
// cgltf_parse reads it with cgltf_file_type_invalid, which WP 3.2's importer passes too, so a source is accepted
// exactly when cgltf accepts its container. Module-private (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// The JSON text of the glTF source source. A source shorter than 12 bytes (a .glb header) is refused whatever it
	// holds. A source that starts with the magic "glTF" is a .glb, whatever its extension: it needs version 2, a header
	// length no greater than the source's size (a smaller one is accepted), a first chunk of type JSON inside the
	// source (its end computed in 64 bits) and, when at least 8 bytes follow that chunk, a second chunk of type BIN
	// inside the source; bytes after those chunks are ignored, and the text is the first chunk's data. Any other source
	// is the text itself. ParseError naming sourcePath and the failed rule otherwise. The text views source.
	Result<std::string_view> GetGltfJSONText(std::span<const std::byte> source, std::string_view sourcePath);

}
