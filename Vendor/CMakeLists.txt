# Third-party code (docs/Dependencies.md §1, §4-§6; docs/Architecture.md §3.5, D19, D20, D21, D83, D98, D99): every
# dependency is vendored under Vendor/<Name>/ at its locked pin by Scripts/Vendor.py and built from source offline;
# nothing here downloads. The root CMakeLists.txt adds this directory after the global settings of
# cmake/OnyxCompilerSettings.cmake, so the language level, the MSVC runtime, the floating-point mode, the sanitizer
# flags and the ignorelist apply here too, and CMAKE_POLICY_DEFAULT_CMP0077 lets the plain variables below override
# the upstream option()s.
#
# Rules for every entry, in the order of Dependencies §5 (VulkanHeaders before NVRHI), then Asio (§4) and MoltenVK:
# - an upstream CMake project is added with add_subdirectory(... SYSTEM EXCLUDE_FROM_ALL) after its option overrides;
# - an Onyx-written target uses SYSTEM include directories and, when it compiles, EXCLUDE_FROM_ALL, so only what an
#   Onyx target links is built; the one non-SYSTEM include directory is OnyxLuaHeaders' (Arch D99);
# - every vendor target is silenced with ox_vendor_silence (an upstream project's whole directory with
#   ox_vendor_silence_directory) and never treats warnings as errors.
# The data entries (MiniaudioTestData, GltfSampleAssets, PolyHaven, FontLicenses, Cereal) need no target: tests, the
# cooker and the packaging read their files by path.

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

# The targets that the CMake files of an added directory and of its subdirectories define.
function(_ox_get_directory_targets directory outVariable)
	get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
	get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
	foreach(subdirectory IN LISTS subdirectories)
		_ox_get_directory_targets("${subdirectory}" subdirectoryTargets)
		list(APPEND targets ${subdirectoryTargets})
	endforeach()
	set(${outVariable} "${targets}" PARENT_SCOPE)
endfunction()

# ox_vendor_silence for every library that an upstream project defines in the given directory of Vendor/ (added with
# add_subdirectory) and below, its helper and stub libraries included; its custom targets compile nothing.
function(ox_vendor_silence_directory directory)
	_ox_get_directory_targets("${CMAKE_CURRENT_SOURCE_DIR}/${directory}" targets)
	foreach(target IN LISTS targets)
		get_target_property(type ${target} TYPE)
		if(NOT type STREQUAL "UTILITY")
			ox_vendor_silence(${target})
		endif()
	endforeach()
endfunction()

# A vendored tree is complete once Scripts/Vendor.py has written its VERSION.txt file, the last one it writes (never
# "VERSION", which macOS and Windows file systems open for #include <version>: docs/Decisions.md, 2.amend-5).
function(ox_require_vendored name)
	if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${name}/VERSION.txt")
		message(FATAL_ERROR "Vendor/${name} is missing or incomplete. Restore it with "
			"\"python3 Scripts/Vendor.py sync ${name}\" (docs/Dependencies.md §7.3).")
	endif()
endfunction()

find_package(Threads REQUIRED)

# GLFW: windows, input and Vulkan surfaces through its upstream CMake (glfw), with the static MSVC runtime (Arch D20).
# X11 needs headers only, because GLFW loads the X11 libraries at run time. The Wayland backend follows OX_GLFW_WAYLAND
# (Arch §3.2, Research/RHI.md §6): AUTO builds it when wayland-scanner and the pkg-config modules that GLFW requires
# are found, detected at every configure, so packages installed later are picked up; ON fails configure without them
# (release CI); OFF never builds it. Without Wayland, X11 serves Wayland sessions through XWayland (Arch D80).
ox_require_vendored(GLFW)
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_DOCS OFF)
set(GLFW_INSTALL OFF)
set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF)
set(oxGlfwWayland OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	if(NOT OX_GLFW_WAYLAND STREQUAL "OFF")
		find_program(OX_WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner
			DOC "wayland-scanner for GLFW's Wayland backend (OX_GLFW_WAYLAND)")
		find_package(PkgConfig QUIET)
		if(PkgConfig_FOUND)
			pkg_check_modules(OX_WAYLAND QUIET
				wayland-client>=0.2.7 wayland-cursor>=0.2.7 wayland-egl>=0.2.7 xkbcommon>=0.5.0)
		endif()
		if(OX_WAYLAND_SCANNER_EXECUTABLE AND OX_WAYLAND_FOUND)
			set(oxGlfwWayland ON)
		elseif(OX_GLFW_WAYLAND STREQUAL "ON")
			message(FATAL_ERROR "OX_GLFW_WAYLAND is ON, but GLFW's Wayland backend needs wayland-scanner and the "
				"pkg-config modules wayland-client, wayland-cursor, wayland-egl and xkbcommon, which were not all "
				"found. Install libwayland-dev, libxkbcommon-dev and pkg-config (docs/Dependencies.md §8) or configure "
				"with -DOX_GLFW_WAYLAND=AUTO.")
		endif()
	endif()
elseif(OX_GLFW_WAYLAND STREQUAL "ON")
	message(FATAL_ERROR "OX_GLFW_WAYLAND=ON applies to Linux builds; this build targets ${CMAKE_SYSTEM_NAME}. Use AUTO "
		"or OFF.")
endif()
set(GLFW_BUILD_WAYLAND ${oxGlfwWayland})
message(STATUS "GLFW: Wayland backend ${oxGlfwWayland} (OX_GLFW_WAYLAND=${OX_GLFW_WAYLAND})")
add_subdirectory(GLFW "${CMAKE_CURRENT_BINARY_DIR}/GLFW" SYSTEM EXCLUDE_FROM_ALL)
# Onyx draws with Vulkan only: glfw3.h never includes an OpenGL header, which a build host need not have. A consumer
# includes vulkan.h before glfw3.h for GLFW's Vulkan declarations (Dependencies §5).
target_compile_definitions(glfw INTERFACE GLFW_INCLUDE_NONE)
ox_vendor_silence_directory(GLFW)

# VulkanHeaders: Onyx INTERFACE target Vulkan-Headers with the alias Vulkan::Headers, defined before NVRHI, whose
# CMake takes it instead of fetching its own copy. Vulkan-Headers' own CMake is not used: it can enable C++23 module
# targets (RHI.md §2). Consumers that include vulkan.hpp define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 and
# VK_NO_PROTOTYPES themselves (Arch §3.2).
ox_require_vendored(VulkanHeaders)
add_library(Vulkan-Headers INTERFACE)
add_library(Vulkan::Headers ALIAS Vulkan-Headers)
target_include_directories(Vulkan-Headers SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/VulkanHeaders/include")
ox_vendor_silence(Vulkan-Headers)

# NVRHI: the rendering abstraction through its upstream CMake (nvrhi, and the Vulkan backend nvrhi_vk), static, with
# its validation layer and no other backend. NVRHI requests C++17; C++20 like every Onyx target keeps the vulkan.hpp
# that nvrhi_vk compiles identical to the engine's (ODR). nvrhi_vk uses objects of nvrhi
# (src/common/{state-tracking,utils,format-info}.cpp) but upstream declares no link edge, so consumers that list nvrhi
# first fail with GNU ld; the edge below lets them list the two in any order (Arch D83). nvrhi_vk links
# Vulkan::Headers PRIVATE: consumers link it themselves. On Windows its PUBLIC VK_USE_PLATFORM_WIN32_KHR brings
# <windows.h>, hence the global NOMINMAX and WIN32_LEAN_AND_MEAN (Arch §3.2).
ox_require_vendored(NVRHI)
set(NVRHI_WITH_VULKAN ON)
set(NVRHI_WITH_VALIDATION ON)
set(NVRHI_WITH_DX12 OFF)
set(NVRHI_WITH_DX11 OFF)
set(NVRHI_WITH_NVAPI OFF)
set(NVRHI_WITH_RTXMU OFF)
set(NVRHI_WITH_AFTERMATH OFF)
set(NVRHI_BUILD_SHARED OFF)
set(NVRHI_BUILD_TESTS OFF)
set(NVRHI_INSTALL OFF)
set(NVRHI_FETCH_VULKAN_HEADERS OFF)
add_subdirectory(NVRHI "${CMAKE_CURRENT_BINARY_DIR}/NVRHI" SYSTEM EXCLUDE_FROM_ALL)
set_target_properties(nvrhi nvrhi_vk PROPERTIES CXX_STANDARD 20)
target_link_libraries(nvrhi_vk PUBLIC nvrhi)
ox_vendor_silence_directory(NVRHI)

# GLM: header-only math, Onyx INTERFACE target glm::glm. Every translation unit agrees on the clip-space depth range and
# on the quaternion and Euler helpers.
ox_require_vendored(GLM)
add_library(glm INTERFACE)
add_library(glm::glm ALIAS glm)
target_include_directories(glm SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/GLM")
target_compile_definitions(glm INTERFACE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_ENABLE_EXPERIMENTAL)
ox_vendor_silence(glm)

# Miniaudio: Onyx STATIC C target OnyxMiniaudio from Integration/MiniaudioImpl.c, which compiles miniaudio with the
# pinned Vendor/Stb/stb_vorbis.c (Dependencies §5-§6); miniaudio's CMake is never used, because it probes the host.
# The configuration is PUBLIC, so every file that includes miniaudio.h sees the one the implementation was compiled
# with: no MP3 decoder (Arch D42) and, on macOS, CoreAudio linked directly instead of loaded at run time. On Linux the
# backends are loaded at run time.
ox_require_vendored(Miniaudio)
ox_require_vendored(Stb)
add_library(OnyxMiniaudio STATIC EXCLUDE_FROM_ALL Integration/MiniaudioImpl.c)
target_include_directories(OnyxMiniaudio SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Miniaudio")
target_include_directories(OnyxMiniaudio SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Stb")
target_compile_definitions(OnyxMiniaudio PUBLIC MA_NO_MP3)
if(APPLE)
	target_compile_definitions(OnyxMiniaudio PUBLIC MA_NO_RUNTIME_LINKING)
	target_link_libraries(OnyxMiniaudio PRIVATE
		"-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_link_libraries(OnyxMiniaudio PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
ox_vendor_silence(OnyxMiniaudio)

# Lua: Onyx STATIC target OnyxLua, its sources compiled as C++, so errors unwind C++ frames (Scripting.md §2, Sim D10).
# PRIVATE: LUA_USER_H, the constant string-hash seed and sort pivot of Integration/OnyxLuaUser.h (Arch D16, D63),
# LUA_USE_POSIX on Linux and macOS (gmtime_r) and the vendored Lua/src directory itself; never LUA_USE_DLOPEN or
# LUA_COMPAT_5_3. Consumers reach Lua's headers only as <lua/...>, through OnyxLuaHeaders below (Arch D99): a stray
# <lua.h> finds no vendored header to fall back on, where a host Lua on CPATH would precede any -isystem directory.
# PUBLIC: SOL_USING_CXX_LUA=1, so sol2 includes the Lua headers with C++ linkage.
ox_require_vendored(Lua)
file(GLOB oxLuaSources LIST_DIRECTORIES false CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Lua/src/*.c")
add_library(OnyxLua STATIC EXCLUDE_FROM_ALL ${oxLuaSources})
set_source_files_properties(${oxLuaSources} PROPERTIES LANGUAGE CXX)
target_include_directories(OnyxLua SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Lua/src")
target_include_directories(OnyxLua PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Integration")
target_compile_definitions(OnyxLua
	PUBLIC
		SOL_USING_CXX_LUA=1
	PRIVATE
		"LUA_USER_H=\"OnyxLuaUser.h\"")
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
	target_compile_definitions(OnyxLua PRIVATE LUA_USE_POSIX)
endif()
if(MSVC)
	target_compile_definitions(OnyxLua PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
ox_vendor_silence(OnyxLua)

# Header pinning (Arch D99): sol2 includes <lua/lua.h> whenever __has_include finds one
# (sol/compatibility/lua_version.hpp:31-40), which a host Lua on CPATH or in an -isystem directory (/usr/local/include,
# a Homebrew prefix) would satisfy, so sol2 would compile against a host lua.h while OnyxLua's 5.4.9 is linked. The
# forwarding headers <build>/Generated/LuaInclude/lua/{lua.h,lauxlib.h,lualib.h} include the vendored files by
# absolute path; their directory is the include directory of OnyxLuaHeaders, the one non-SYSTEM vendor target: a plain
# -I precedes CPATH and every -isystem directory. Each forwarding header declares itself a system header first, so the
# vendored headers it includes are system headers too and LUAL_BUFFERSIZE's (int) cast (luaconf.h:775, used at
# lauxlib.h:198) never meets -Wold-style-cast -Werror; MSVC spells the pragma without "GCC", and the guard keeps
# either compiler from reporting the other's pragma as unknown (MSVC C4068, an error under /W4 /WX).
set(oxLuaIncludeDirectory "${OX_GENERATED_DIRECTORY}/LuaInclude")
foreach(oxLuaHeader IN ITEMS lua.h lauxlib.h lualib.h)
	set(oxLuaForwarding "#if defined(__GNUC__)\n#pragma GCC system_header\n#elif defined(_MSC_VER)\n")
	string(APPEND oxLuaForwarding "#pragma system_header\n#endif\n")
	string(APPEND oxLuaForwarding "// Generated by Vendor/CMakeLists.txt (docs/Architecture.md D99); do not edit. ")
	string(APPEND oxLuaForwarding "<lua/${oxLuaHeader}> is the vendored\n// Lua's, whatever host Lua lies on CPATH ")
	string(APPEND oxLuaForwarding "or in an -isystem directory.\n")
	string(APPEND oxLuaForwarding "#include \"${CMAKE_CURRENT_SOURCE_DIR}/Lua/src/${oxLuaHeader}\"\n")
	_ox_write_if_changed("${oxLuaIncludeDirectory}/lua/${oxLuaHeader}" "${oxLuaForwarding}")
endforeach()
add_library(OnyxLuaHeaders INTERFACE)
target_include_directories(OnyxLuaHeaders INTERFACE "${oxLuaIncludeDirectory}")
set_target_properties(OnyxLuaHeaders PROPERTIES FOLDER Vendor)
target_link_libraries(OnyxLua PUBLIC OnyxLuaHeaders)

# Sol2: Onyx INTERFACE target OnyxSol2 on top of OnyxLua (Scripting.md §2, Sim §3.2): every safety on, no printing to
# std::cerr, only explicitly bound usertype members; SOL_EXCEPTIONS_SAFE_PROPAGATION stays undefined (Sim D11). The
# values are numeric, because sol2 tests them with #if. Script/Internal/ScriptSol.h, the only engine file that
# includes <sol/sol.hpp>, and Tests/Vendor/VendorSmoke.cpp assert LUA_VERSION_RELEASE_NUM == 50409 after it.
ox_require_vendored(Sol2)
add_library(OnyxSol2 INTERFACE)
target_include_directories(OnyxSol2 SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Sol2/include")
target_compile_definitions(OnyxSol2 INTERFACE
	SOL_ALL_SAFETIES_ON=1
	SOL_PRINT_ERRORS=0
	SOL_DEFAULT_AUTOMAGICAL_USERTYPES=0)
target_link_libraries(OnyxSol2 INTERFACE OnyxLua)
ox_vendor_silence(OnyxSol2)

# JoltPhysics: physics through its upstream CMake (Jolt; Physics.md §2, §10). Deterministic across platforms, the
# x86-64-v2 floor (SSE4.2; Jolt's instruction-set flags and definitions are PUBLIC), RTTI and C++ exceptions on, 16
# object-layer bits, the static MSVC runtime (Arch D20) and no compute backend (no host SDK or dxc). Jolt keys its
# debug-renderer and profiler defaults on its own configuration names, so they are set explicitly: the debug renderer
# in every configuration but Dist, the profiler never (Arch D21). Only the library is configured: no tests, samples,
# warnings-as-errors, debug-symbol or flag overrides, object stream or install rules.
ox_require_vendored(JoltPhysics)
set(CROSS_PLATFORM_DETERMINISTIC ON)
set(DOUBLE_PRECISION OFF)
set(INTERPROCEDURAL_OPTIMIZATION OFF)
set(USE_SSE4_1 ON)
set(USE_SSE4_2 ON)
set(USE_AVX OFF)
set(USE_AVX2 OFF)
set(USE_AVX512 OFF)
set(USE_LZCNT OFF)
set(USE_TZCNT OFF)
set(USE_F16C OFF)
set(USE_FMADD OFF)
set(CPP_RTTI_ENABLED ON)
set(CPP_EXCEPTIONS_ENABLED ON)
set(OBJECT_LAYER_BITS 16)
set(ENABLE_ALL_WARNINGS OFF)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY ON)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
if(OX_DIST)
	set(DEBUG_RENDERER_IN_DISTRIBUTION OFF)
else()
	set(DEBUG_RENDERER_IN_DISTRIBUTION ON)
endif()
set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
set(PROFILER_IN_DISTRIBUTION OFF)
set(ENABLE_OBJECT_STREAM OFF)
set(ENABLE_INSTALL OFF)
set(OVERRIDE_CXX_FLAGS OFF)
set(GENERATE_DEBUG_SYMBOLS OFF)
set(TARGET_UNIT_TESTS OFF)
set(TARGET_HELLO_WORLD OFF)
set(TARGET_PERFORMANCE_TEST OFF)
set(TARGET_SAMPLES OFF)
set(TARGET_VIEWER OFF)
set(JPH_USE_DX12 OFF)
set(JPH_USE_VK OFF)
set(JPH_USE_MTL OFF)
set(JPH_USE_CPU_COMPUTE OFF)
add_subdirectory(JoltPhysics/Build "${CMAKE_CURRENT_BINARY_DIR}/JoltPhysics" SYSTEM EXCLUDE_FROM_ALL)
# Jolt emits its SSE4 definitions for MSVC only under Visual Studio generators (CMAKE_VS_PLATFORM_NAME,
# Jolt/Jolt.cmake:974-983), and MSVC defines no __SSE4_1__, so Ninja builds would fall back to SSE2 without them;
# PUBLIC, as Jolt emits them, so every consumer agrees (Physics.md §10).
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
	target_compile_definitions(Jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)
endif()
# Sanitizers see Jolt's allocations only through the default allocators, which Jolt itself selects only for
# configurations named ReleaseASAN or ReleaseTSAN (Jolt/Jolt.cmake:846). JPH_DISABLE_TEMP_ALLOCATOR is a switch the
# client honours: PhysicsEngine then uses TempAllocatorMalloc (Physics.md §2-§3).
if(NOT OX_SANITIZE STREQUAL "")
	target_compile_definitions(Jolt PUBLIC JPH_DISABLE_TEMP_ALLOCATOR JPH_DISABLE_CUSTOM_ALLOCATOR)
endif()
# INTERPROCEDURAL_OPTIMIZATION=OFF keeps Jolt from running its own IPO check, but its CMake then also sets
# INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF, which would exempt Jolt from Dist's link-time optimization of all code,
# vendor code included (Arch §3.2).
if(OX_DIST)
	set_target_properties(Jolt PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()
ox_vendor_silence_directory(JoltPhysics/Build)

# EnTT: header-only ECS, Onyx INTERFACE target EnTT::EnTT. The engine includes it only through Onyx/Scene/EnTT.h,
# which defines its configuration macros (Arch §4); Tests/Vendor/VendorSmoke.cpp is the one other includer.
ox_require_vendored(EnTT)
add_library(EnTT INTERFACE)
add_library(EnTT::EnTT ALIAS EnTT)
target_include_directories(EnTT SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/EnTT/src")
ox_vendor_silence(EnTT)

# ImGui and ImGuizmo: Onyx STATIC target OnyxImGui with Dear ImGui (docking), ImGuizmo (unpatched, RHI D14), the GLFW
# platform backend and imgui_stdlib. IMGUI_USER_CONFIG is PUBLIC (Integration/ImGuiConfig.h), so every file that
# includes imgui.h agrees with the library. The renderer backend is Onyx's own on NVRHI (RHI.md §9). imgui_impl_glfw
# loads libX11 at run time and needs only the X11 headers; ImGui's internal stb copies are static and do not clash
# with Vendor/Stb.
ox_require_vendored(ImGui)
ox_require_vendored(ImGuizmo)
file(GLOB oxImGuiSources LIST_DIRECTORIES false CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ImGui/imgui*.cpp")
add_library(OnyxImGui STATIC EXCLUDE_FROM_ALL
	${oxImGuiSources}
	ImGui/backends/imgui_impl_glfw.cpp
	ImGui/misc/cpp/imgui_stdlib.cpp
	ImGuizmo/src/ImGuizmo.cpp)
target_include_directories(OnyxImGui SYSTEM PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/ImGui"
	"${CMAKE_CURRENT_SOURCE_DIR}/ImGuizmo/src")
target_compile_definitions(OnyxImGui PUBLIC
	"IMGUI_USER_CONFIG=\"${CMAKE_CURRENT_SOURCE_DIR}/Integration/ImGuiConfig.h\"")
target_link_libraries(OnyxImGui PRIVATE glfw ${CMAKE_DL_LIBS})
ox_vendor_silence(OnyxImGui)

# Spdlog: logging through its upstream CMake (spdlog::spdlog, compiled); the bundled fmt is Onyx's formatter, since
# std::format is banned (Arch §1). spdlog adds MSVC's /utf-8 PUBLIC, which fmt requires.
ox_require_vendored(Spdlog)
set(SPDLOG_BUILD_EXAMPLE OFF)
set(SPDLOG_BUILD_TESTS OFF)
set(SPDLOG_INSTALL OFF)
set(SPDLOG_FMT_EXTERNAL OFF)
set(SPDLOG_USE_STD_FORMAT OFF)
add_subdirectory(Spdlog "${CMAKE_CURRENT_BINARY_DIR}/Spdlog" SYSTEM EXCLUDE_FROM_ALL)
ox_vendor_silence_directory(Spdlog)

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

# Cgltf: Onyx STATIC C target OnyxCgltf from Integration/CgltfImpl.c, the parser and the writer; linked by OnyxTools
# and the tests only (Dependencies §5).
ox_require_vendored(Cgltf)
add_library(OnyxCgltf STATIC EXCLUDE_FROM_ALL Integration/CgltfImpl.c)
target_include_directories(OnyxCgltf SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Cgltf")
target_link_libraries(OnyxCgltf PRIVATE $<$<PLATFORM_ID:Linux>:m>)
ox_vendor_silence(OnyxCgltf)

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

# MikkTSpace: Onyx STATIC C target OnyxMikkTSpace, tangent generation at import; linked by OnyxTools and the tests.
ox_require_vendored(MikkTSpace)
add_library(OnyxMikkTSpace STATIC EXCLUDE_FROM_ALL MikkTSpace/mikktspace.c)
target_include_directories(OnyxMikkTSpace SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/MikkTSpace")
target_link_libraries(OnyxMikkTSpace PRIVATE $<$<PLATFORM_ID:Linux>:m>)
ox_vendor_silence(OnyxMikkTSpace)

# Glslang: GLSL to SPIR-V through its upstream CMake (glslang::glslang and glslang::glslang-default-resource-limits),
# linked only by OnyxShaderTools (Assets G1, G2): no SPIRV-Tools optimizer, HLSL front end, binaries, tests, install
# rules or external sources; RTTI and exceptions on. Its precompiled header is off when ccache launches the compilers.
# glslang writes build_info.h into ${CMAKE_BINARY_DIR}/include; Onyx's generated headers live in Generated/.
ox_require_vendored(Glslang)
set(ENABLE_OPT OFF)
set(ALLOW_EXTERNAL_SPIRV_TOOLS OFF)
set(ENABLE_HLSL OFF)
set(ENABLE_GLSLANG_BINARIES OFF)
set(GLSLANG_TESTS OFF)
set(GLSLANG_ENABLE_INSTALL OFF)
set(BUILD_EXTERNAL OFF)
set(ENABLE_RTTI ON)
set(ENABLE_EXCEPTIONS ON)
if(OX_USE_CCACHE)
	set(ENABLE_PCH OFF)
else()
	set(ENABLE_PCH ON)
endif()
add_subdirectory(Glslang "${CMAKE_CURRENT_BINARY_DIR}/Glslang" SYSTEM EXCLUDE_FROM_ALL)
ox_vendor_silence_directory(Glslang)

# Asio: header-only Onyx INTERFACE target OnyxAsio (Dependencies §4, Arch D27), the editor's loopback TCP transport;
# included only by OnyxEditor's Automation/TCPTransport.cpp. Standalone (no Boost), without deprecated interfaces and
# without asio's automatic library selection: its POSIX implementation needs the threads library, its Windows one
# Winsock (ws2_32, mswsock) for Windows 10 and later.
ox_require_vendored(Asio)
add_library(OnyxAsio INTERFACE)
target_include_directories(OnyxAsio SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Asio/include")
target_compile_definitions(OnyxAsio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED ASIO_NO_DEFAULT_LINKED_LIBS)
target_link_libraries(OnyxAsio INTERFACE Threads::Threads)
if(WIN32)
	target_compile_definitions(OnyxAsio INTERFACE _WIN32_WINNT=0x0A00)
	target_link_libraries(OnyxAsio INTERFACE ws2_32 mswsock)
endif()
ox_vendor_silence(OnyxAsio)

# MoltenVK (macOS only): the pinned universal libMoltenVK.dylib, IMPORTED as MoltenVK::MoltenVK and loaded at run time,
# never linked (RHI.md §2). Its MoltenVK_icd.json lies beside it ($<TARGET_FILE_DIR:MoltenVK::MoltenVK>);
# ox_copy_moltenvk (cmake/OnyxMoltenVK.cmake, Arch D100) copies both next to the development executables, and exports
# copy the dylib unchanged: its install name is already @rpath/libMoltenVK.dylib (Dependencies §5).
if(APPLE)
	ox_require_vendored(MoltenVK)
	add_library(MoltenVK::MoltenVK SHARED IMPORTED GLOBAL)
	set(oxMoltenVKDirectory "${CMAKE_CURRENT_SOURCE_DIR}/MoltenVK/MoltenVK/MoltenVK/dynamic/dylib/macOS")
	set_target_properties(MoltenVK::MoltenVK PROPERTIES
		IMPORTED_LOCATION "${oxMoltenVKDirectory}/libMoltenVK.dylib"
		IMPORTED_SONAME "@rpath/libMoltenVK.dylib")
endif()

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
