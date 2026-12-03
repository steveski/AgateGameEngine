# Third-party code (docs/Dependencies.md §1, §5-§6; docs/Architecture.md §3.5, D19): every dependency is vendored
# under Vendor/<Name>/ at its locked pin by Scripts/Vendor.py and built from source offline; nothing here downloads.
# The root CMakeLists.txt adds this directory after the global settings of cmake/OnyxCompilerSettings.cmake, so the
# language level, the MSVC runtime, the floating-point mode, the sanitizer flags and the ignorelist apply here too.
#
# Rules for every entry, in the order of Dependencies §5 (VulkanHeaders before NVRHI):
# - an upstream CMake project is added with add_subdirectory(... SYSTEM EXCLUDE_FROM_ALL) after its option overrides,
#   which plain variables set thanks to CMAKE_POLICY_DEFAULT_CMP0077;
# - an Onyx-written target uses SYSTEM include directories and, when it compiles, EXCLUDE_FROM_ALL, so only what an
#   Onyx target links is built;
# - every vendor target that compiles is silenced with ox_vendor_silence and never treats warnings as errors.

# Warnings off (-w, /w), SYSTEM includes for consumers and never warnings-as-errors, for vendor targets only.
function(ox_vendor_silence)
	foreach(target IN LISTS ARGN)
		get_target_property(type ${target} TYPE)
		if(NOT type STREQUAL "INTERFACE_LIBRARY")
			if(MSVC)
				target_compile_options(${target} PRIVATE /w)
			else()
				target_compile_options(${target} PRIVATE -w)
			endif()
			set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
		endif()
		set_target_properties(${target} PROPERTIES SYSTEM ON FOLDER Vendor)
	endforeach()
endfunction()

# A vendored tree is complete once Scripts/Vendor.py has written its VERSION file.
function(ox_require_vendored name)
	if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${name}/VERSION")
		message(FATAL_ERROR "Vendor/${name} is missing or incomplete. Restore it with "
			"\"python3 Scripts/Vendor.py sync ${name}\" (docs/Dependencies.md §7.3).")
	endif()
endfunction()

# GLM: header-only math, Onyx INTERFACE target glm::glm. Every translation unit agrees on the clip-space depth range and
# on the quaternion and Euler helpers.
ox_require_vendored(GLM)
add_library(glm INTERFACE)
add_library(glm::glm ALIAS glm)
target_include_directories(glm SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/GLM")
target_compile_definitions(glm INTERFACE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_ENABLE_EXPERIMENTAL)
ox_vendor_silence(glm)

# Spdlog: logging through its upstream CMake (spdlog::spdlog, compiled); the bundled fmt is Onyx's formatter, since
# std::format is banned (Arch §1). spdlog adds MSVC's /utf-8 PUBLIC, which fmt requires.
ox_require_vendored(Spdlog)
set(SPDLOG_BUILD_EXAMPLE OFF)
set(SPDLOG_BUILD_TESTS OFF)
set(SPDLOG_INSTALL OFF)
set(SPDLOG_FMT_EXTERNAL OFF)
set(SPDLOG_USE_STD_FORMAT OFF)
add_subdirectory(Spdlog "${CMAKE_CURRENT_BINARY_DIR}/Spdlog" SYSTEM EXCLUDE_FROM_ALL)
ox_vendor_silence(spdlog)

# NlohmannJson: the JSON data model, Onyx INTERFACE target nlohmann_json::nlohmann_json without implicit conversions.
ox_require_vendored(NlohmannJson)
add_library(nlohmann_json INTERFACE)
add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
target_include_directories(nlohmann_json SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/NlohmannJson/single_include")
target_compile_definitions(nlohmann_json INTERFACE JSON_USE_IMPLICIT_CONVERSIONS=0)
ox_vendor_silence(nlohmann_json)

# Doctest: the test framework, Onyx INTERFACE target doctest::doctest; its implementation is
# Integration/DoctestImpl.cpp, compiled into OnyxTestSupport. The pinned scripts/cmake/doctest.cmake provides
# doctest_discover_tests (a global function) to cmake/OnyxTesting.cmake.
ox_require_vendored(Doctest)
add_library(doctest INTERFACE)
add_library(doctest::doctest ALIAS doctest)
target_include_directories(doctest SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Doctest")
ox_vendor_silence(doctest)
include("${CMAKE_CURRENT_SOURCE_DIR}/Doctest/scripts/cmake/doctest.cmake")

# Stb: two Onyx STATIC C targets from the Integration/Stb*Impl.c files. OnyxStbRuntime (stb_image_write and
# stb_truetype) is linked by Onyx; OnyxStbImage (stb_image) by OnyxTools and the tests. stb_vorbis.c is compiled only
# inside OnyxMiniaudio. The configuration is PUBLIC, so every file that includes an stb header agrees with the
# implementation. Onyx never calls stb's process-global flip or gamma setters.
ox_require_vendored(Stb)
set(oxStbDefinitions STBI_NO_GIF STBI_NO_PSD STBI_NO_PIC STBI_NO_PNM STBI_NO_STDIO STBI_WRITE_NO_STDIO
	STBI_MAX_DIMENSIONS=16384)
add_library(OnyxStbRuntime STATIC EXCLUDE_FROM_ALL Integration/StbRuntimeImpl.c)
add_library(OnyxStbImage STATIC EXCLUDE_FROM_ALL Integration/StbImageImpl.c)
foreach(oxStbTarget IN ITEMS OnyxStbRuntime OnyxStbImage)
	target_include_directories(${oxStbTarget} SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Stb")
	target_compile_definitions(${oxStbTarget} PUBLIC ${oxStbDefinitions})
	target_link_libraries(${oxStbTarget} PRIVATE $<$<PLATFORM_ID:Linux>:m>)
	ox_vendor_silence(${oxStbTarget})
endforeach()

# Integration/SanitizerDefaults.cpp (Arch D98): the compiled-in sanitizer option sets and suppressions, linked into
# every executable of a sanitizer preset by ox_configure_executable; host tools link the variant without
# LeakSanitizer. The option strings are those of cmake/OnyxCompilerSettings.cmake, which the CTest environment uses too.
if(NOT OX_SANITIZE STREQUAL "")
	foreach(oxVariant IN ITEMS OnyxSanitizerDefaults OnyxSanitizerDefaultsHostTool)
		if(oxVariant STREQUAL "OnyxSanitizerDefaultsHostTool")
			set(oxDetectLeaks 0)
		else()
			set(oxDetectLeaks 1)
		endif()
		ox_get_asan_options(${oxDetectLeaks} oxAsanOptions)
		add_library(${oxVariant} OBJECT EXCLUDE_FROM_ALL Integration/SanitizerDefaults.cpp)
		target_include_directories(${oxVariant} PRIVATE "${OX_GENERATED_DIRECTORY}")
		target_compile_definitions(${oxVariant} PRIVATE
			"OX_SANITIZER_ASAN_DEFAULT_OPTIONS=\"${oxAsanOptions}\""
			"OX_SANITIZER_UBSAN_DEFAULT_OPTIONS=\"${OX_SANITIZER_UBSAN_OPTIONS}\""
			"OX_SANITIZER_LSAN_DEFAULT_OPTIONS=\"detect_leaks=${oxDetectLeaks}\""
			"OX_SANITIZER_TSAN_DEFAULT_OPTIONS=\"${OX_SANITIZER_TSAN_OPTIONS}\"")
		ox_vendor_silence(${oxVariant})
	endforeach()
endif()
