#pragma once

#include "Onyx/Core/Base.h"

#include <cstdint>
#include <string>
#include <string_view>

// The URI rules of FindGltfDependencies (Design/Assets.md §5, A5): they match how cgltf v1.15 treats a buffer URI
// (cgltf_load_buffers, cgltf_decode_uri), so the dependency list names exactly the files that the importer reads, and
// they classify the URIs that could reach outside the model's folder tree. Module-private (Arch D28); pure;
// thread-safe.
namespace Onyx::Utils {

	// How a decoded URI could leave the folder tree of the file that names it
	enum class UriEscape : uint8_t
	{
		None = 0,
		URL,          // It contains "://" (https://, file://)
		AbsolutePath, // It starts with '/' or '\' ("//server" included) or with an ASCII letter and ':' ("C:")
		ParentSegment // A segment, split at '/' and '\', is ".."
	};

	// cgltf's test for an embedded buffer: uri starts with "data:", compared byte for byte (case-sensitive)
	bool IsDataUri(std::string_view uri);

	// uri percent-decoded like cgltf_decode_uri: '%' followed by two hex digits (either case) becomes that byte, and
	// every other byte stays as it is, so "bad%zz", "trailing%2" and "trailing%" are unchanged and "%2F" becomes '/'.
	// Unlike cgltf, which decodes a NUL-terminated C string, a NUL byte (decoded or embedded) stays in the result, so a
	// path that holds one fails validation instead of being cut short.
	std::string DecodeUri(std::string_view uri);

	// The first of the escapes, in declaration order, that decodedUri has; None when it has none
	UriEscape GetUriEscape(std::string_view decodedUri);

	// uri for a one-line message: in double quotes, its well-formed UTF-8 as it is, control characters (U+0000-U+001F,
	// U+007F) and bytes of ill-formed UTF-8 as \xNN, cut with "..." after 256 bytes at a code point boundary
	std::string QuoteUri(std::string_view uri);

}
