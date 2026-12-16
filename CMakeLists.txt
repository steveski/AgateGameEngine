# Onyx game engine (docs/Architecture.md §3). Configure, build and test through the presets of CMakePresets.json:
#   cmake --preset linux-clang-debug && cmake --build --preset linux-clang-debug
#   cmake --workflow --preset ci-linux-clang
# Every third-party dependency is vendored under Vendor/ and built offline (Arch D19); builds never need Python.
cmake_minimum_required(VERSION 3.28)

project(Onyx
	VERSION 0.1.0
	DESCRIPTION "Onyx game engine"
	LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(OnyxOptions)
include(OnyxCompilerSettings)
include(OnyxWarnings)

# Third-party code after the global settings, so it is compiled with them (Arch §3.3).
add_subdirectory(Vendor)

enable_testing()
if(OX_BUILD_TESTS)
	include(OnyxTesting)
endif()

# The engine, its tools and applications (Arch §3.1). The build tools are part of every configuration, Dist included,
# because the build itself compiles shaders and cooks the engine resources with them.
add_subdirectory(Onyx)
add_subdirectory(OnyxShaderTools)
add_subdirectory(Tools/OnyxShaderCompiler)
add_subdirectory(OnyxTools)
add_subdirectory(Tools/OnyxCooker)
include(OnyxResources)
if(OX_BUILD_EDITOR)
	add_subdirectory(OnyxEditor)
endif()
add_subdirectory(OnyxPlayer)
if(OX_BUILD_TESTS)
	add_subdirectory(Tests)
endif()
