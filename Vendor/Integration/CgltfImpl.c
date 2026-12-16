// cgltf's implementation (docs/Dependencies.md §5-§6), compiled once into OnyxCgltf: the parser for the glTF importer
// of OnyxTools, and the writer, which is compiled for OnyxVendorSmoke (the tests build their synthetic glTF files with
// GltfDocument, Assets.md §13). cgltf_write.h includes cgltf.h, whose implementation section has no include guard, so
// this one include compiles both implementations.
//
// cgltf parses integers with atoi and atoll and floats with atof, whose behaviour on overflow is undefined, and glibc's
// atoi truncates to 32 bits, so an index of 4294967296 would read as 0 and silently name element 0. This file defines
// cgltf's override points (cgltf.h:999-1007) before the include, with defined, saturating overflow: CGLTF_ATOI clamps
// strtoll's value to [INT_MIN, INT_MAX], CGLTF_ATOLL is strtoll, which saturates at LLONG_MIN and LLONG_MAX, and
// CGLTF_ATOF is strtod, which gives HUGE_VAL or -HUGE_VAL. Callers install sandboxed file callbacks and never call
// setlocale, because strtod, like atof, parses numbers in the process locale.
#include <limits.h>
#include <stdlib.h>

// atoi with defined overflow: the decimal value of text, clamped to [INT_MIN, INT_MAX]
static int OnyxCgltfParseInt(const char* text)
{
	const long long value = strtoll(text, NULL, 10);
	if (value < INT_MIN)
		return INT_MIN;
	if (value > INT_MAX)
		return INT_MAX;
	return (int)value;
}

#define CGLTF_ATOI(text) OnyxCgltfParseInt(text)
#define CGLTF_ATOLL(text) strtoll((text), NULL, 10)
#define CGLTF_ATOF(text) strtod((text), NULL)

#define CGLTF_IMPLEMENTATION
#define CGLTF_WRITE_IMPLEMENTATION
#include <cgltf_write.h>
