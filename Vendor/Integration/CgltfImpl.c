// cgltf's implementation (docs/Dependencies.md §5-§6), compiled once into OnyxCgltf: the parser for the glTF importer
// of OnyxTools and the writer for the tests' synthetic glTF files. Callers install sandboxed file callbacks and never
// call setlocale, because CGLTF_ATOF parses numbers in the process locale. cgltf_write.h includes cgltf.h, whose
// implementation section has no include guard, so this one include compiles both implementations.
#define CGLTF_IMPLEMENTATION
#define CGLTF_WRITE_IMPLEMENTATION
#include <cgltf_write.h>
