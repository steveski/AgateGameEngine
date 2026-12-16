#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cgltf.h>

#include <string_view>

// The range checks that make a loaded glTF document safe for cgltf_validate and cgltf's accessor readers (Design/
// Assets.md §3.2 step 4): cgltf v1.15 adds and multiplies offsets, strides and counts without overflow checks and reads
// components through typed pointers, so a hostile document could wrap a span back into range or read misaligned data.
// Private to OnyxTools' Import area (Arch D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// Checks data after cgltf_load_buffers, with checked 64-bit arithmetic (CheckedMath.h): every buffer view lies
	// inside its buffer, whose data is loaded; every accessor has a known componentType and type and a count of at
	// least 1; an accessor with a buffer view reads offset + stride × (count - 1) + element size bytes at most from it,
	// starting at an address and with a stride that are multiples of its component size, while one without a buffer
	// view has a count of at most 2^32 - 1 (the mesh product's counts are u32, "/accessors/<i>/count"); a sparse
	// accessor has 1 to count substitutions, UNSIGNED_BYTE, UNSIGNED_SHORT or UNSIGNED_INT indices, and tightly packed,
	// aligned index and value ranges inside their buffer views. The first failure is a ParseError naming sourcePath at
	// the JSON Pointer of the offending value.
	Result<void> CheckGltfRanges(const cgltf_data& data, std::string_view sourcePath);

}
