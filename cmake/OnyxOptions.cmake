# Build options of docs/Architecture.md §3.2 and their validation. Included by the root CMakeLists.txt right after
# project(), before any global setting or target, so an invalid combination fails configure with a clear message
# instead of producing a build the design does not support.
include_guard(GLOBAL)

# A single-configuration generator keeps <bin>/Resources/ next to every executable (Arch §3.4).
get_property(oxIsMultiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(oxIsMultiConfig)
	message(FATAL_ERROR "Onyx supports single-configuration generators only (Arch §3.4): configure with a preset, "
		"for example \"cmake --preset linux-clang-debug\" (generator Ninja).")
endif()

option(OX_DIST "Shipping build: Release without asserts, editor, tests, profiling or NVRHI validation; LTO on" OFF)

if(OX_DIST)
	set(oxPartsDefault OFF)
else()
	set(oxPartsDefault ON)
endif()
option(OX_BUILD_EDITOR "Build OnyxEditorLib and OnyxEditor" ${oxPartsDefault})
option(OX_BUILD_TESTS "Build the test executables and register the CTest tests (requires OX_BUILD_EDITOR)"
	${oxPartsDefault})
option(OX_ENABLE_PROFILING "Compile the profiler scopes OX_PROFILE_SCOPE and OX_PROFILE_FUNCTION into the engine"
	${oxPartsDefault})

set(OX_SANITIZE "" CACHE STRING "Sanitizers for every target, vendor code included: empty, Address;Undefined or Thread")
set_property(CACHE OX_SANITIZE PROPERTY STRINGS "" "Address;Undefined" "Thread")

set(OX_BUILD_ID "" CACHE STRING
	"Overrides the build ID computed at build time (Arch D40): <12 hexadecimal digits>, optionally -dirty, or unknown")

option(OX_USE_CCACHE "Launch compilers through ccache with the repository's cache and Scripts/Ccache.conf" OFF)

set(OX_USE_LLD "AUTO" CACHE STRING "Link with lld: AUTO (Clang only, when lld is found), ON or OFF")
set_property(CACHE OX_USE_LLD PROPERTY STRINGS AUTO ON OFF)

set(OX_GLFW_WAYLAND "AUTO" CACHE STRING
	"GLFW's Wayland backend on Linux: AUTO (when its development packages are found), ON or OFF")
set_property(CACHE OX_GLFW_WAYLAND PROPERTY STRINGS AUTO ON OFF)

option(OX_BUILD_FUZZERS "Build the libFuzzer targets (Clang only) and instrument every target for fuzzing" OFF)

# Configuration: Debug, Release or RelWithDebInfo; Dist is Release with OX_DIST (Arch §3.4, D21).
set(oxConfigurations Debug Release RelWithDebInfo)
if(NOT CMAKE_BUILD_TYPE IN_LIST oxConfigurations)
	message(FATAL_ERROR "CMAKE_BUILD_TYPE is \"${CMAKE_BUILD_TYPE}\"; Onyx builds Debug, Release or RelWithDebInfo "
		"(Dist = Release with OX_DIST=ON). Configure with a preset, for example \"cmake --preset linux-clang-debug\".")
endif()
if(OX_DIST AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
	message(FATAL_ERROR "OX_DIST requires CMAKE_BUILD_TYPE Release (Dist = Release + OX_DIST, Arch D21); it is "
		"\"${CMAKE_BUILD_TYPE}\".")
endif()

# Dist ships no editor, tests or profiling (Arch §3.1, §3.2).
if(OX_DIST)
	foreach(oxPart IN ITEMS OX_BUILD_EDITOR OX_BUILD_TESTS OX_ENABLE_PROFILING)
		if(${oxPart})
			message(FATAL_ERROR "${oxPart} must be OFF with OX_DIST=ON: Dist builds ship no editor, tests or "
				"profiling (Arch §3.2).")
		endif()
	endforeach()
endif()
if(OX_BUILD_TESTS AND NOT OX_BUILD_EDITOR)
	message(FATAL_ERROR "OX_BUILD_TESTS requires OX_BUILD_EDITOR: OnyxTestSupport links OnyxEditorLib (Arch §3.2).")
endif()

if(NOT OX_SANITIZE STREQUAL "" AND NOT OX_SANITIZE STREQUAL "Address;Undefined"
		AND NOT OX_SANITIZE STREQUAL "Thread")
	message(FATAL_ERROR "OX_SANITIZE is \"${OX_SANITIZE}\"; use empty, \"Address;Undefined\" or \"Thread\" "
		"(Arch §3.2).")
endif()
if(NOT OX_SANITIZE STREQUAL "")
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|AppleClang)$" OR MSVC)
		message(FATAL_ERROR "OX_SANITIZE requires Clang (the sanitizer presets are linux-clang-asan and "
			"linux-clang-tsan): the preset-wide -fsanitize-ignorelist of Arch D98 is a Clang option. The compiler is "
			"${CMAKE_CXX_COMPILER_ID}.")
	endif()
	if(OX_DIST)
		message(FATAL_ERROR "OX_SANITIZE and OX_DIST exclude each other: sanitizer presets are RelWithDebInfo builds.")
	endif()
endif()

if(OX_BUILD_FUZZERS)
	if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR MSVC)
		message(FATAL_ERROR "OX_BUILD_FUZZERS requires Clang, which provides libFuzzer (Arch §3.2); the compiler is "
			"${CMAKE_CXX_COMPILER_ID}.")
	endif()
	if(NOT OX_SANITIZE STREQUAL "Address;Undefined")
		message(FATAL_ERROR "OX_BUILD_FUZZERS requires OX_SANITIZE=Address;Undefined: the fuzz targets run with ASan "
			"and UBSan (Design/Testing.md §8.2, preset linux-clang-fuzz).")
	endif()
endif()

# The override must follow the computed ID's grammar, so every report and manifest reads one format.
if(NOT OX_BUILD_ID STREQUAL "" AND NOT OX_BUILD_ID STREQUAL "unknown")
	string(REGEX REPLACE "-dirty$" "" oxBuildIdCommit "${OX_BUILD_ID}")
	string(LENGTH "${oxBuildIdCommit}" oxBuildIdLength)
	if(NOT oxBuildIdCommit MATCHES "^[0-9a-f]+$" OR NOT oxBuildIdLength EQUAL 12)
		message(FATAL_ERROR "OX_BUILD_ID is \"${OX_BUILD_ID}\"; a build ID is 12 lowercase hexadecimal digits of a "
			"commit, optionally followed by -dirty, or unknown (Arch D40).")
	endif()
	unset(oxBuildIdCommit)
	unset(oxBuildIdLength)
endif()

foreach(oxAutoOption IN ITEMS OX_USE_LLD OX_GLFW_WAYLAND)
	if(NOT ${oxAutoOption} MATCHES "^(AUTO|ON|OFF)$")
		message(FATAL_ERROR "${oxAutoOption} is \"${${oxAutoOption}}\"; use AUTO, ON or OFF.")
	endif()
endforeach()

unset(oxIsMultiConfig)
unset(oxPartsDefault)
unset(oxConfigurations)
