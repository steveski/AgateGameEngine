# Tests (docs/Design/Testing.md §2-§3; docs/Architecture.md §16.1). Built only with OX_BUILD_TESTS.
#
# OnyxTestSupport (namespace Onyx::Testing, include root Tests/) holds Tests/Support/** except TestMain.cpp, which
# every test executable compiles itself, plus doctest's implementation (Vendor/Integration/DoctestImpl.cpp). The five
# doctest executables, one label family each, glob their sources below Tests/ and exist only once a test source does
# (Arch D109). Extra registrations live in Tests/**/Tests.cmake files, included at the end in sorted order (T3), so
# no work package edits a shared list.

ox_add_library(OnyxTestSupport STATIC
	SOURCE_DIRS Support
	EXCLUDE Support/TestMain.cpp
	SOURCES "${CMAKE_SOURCE_DIR}/Vendor/Integration/DoctestImpl.cpp"
	INCLUDE_ROOT .
	PRECOMPILED_HEADER)
set_source_files_properties("${CMAKE_SOURCE_DIR}/Vendor/Integration/DoctestImpl.cpp"
	PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

# The compiled-in absolute paths of Testing.md §3: TestOutput/, the repository root and the executables' bin/.
target_compile_definitions(OnyxTestSupport PUBLIC
	"OX_TEST_OUTPUT_DIRECTORY=\"${OX_TEST_OUTPUT_DIRECTORY}\""
	"OX_TEST_REPOSITORY_DIRECTORY=\"${CMAKE_SOURCE_DIR}\""
	"OX_TEST_BINARY_DIRECTORY=\"${CMAKE_RUNTIME_OUTPUT_DIRECTORY}\"")

target_link_libraries(OnyxTestSupport
	PUBLIC
		Onyx
		OnyxTools
		OnyxEditorLib
		OnyxStbImage
		doctest::doctest)

# unit: CPU tests of every module and of OnyxTools, the robustness corpora runners, the fuzz entries and the CPU
# benchmark helpers of Tests/Perf/<Module>/; never Tests/Tools/, whose stand-in executables carry their own Tests.cmake
# (Testing.md §2.1). Like OnyxGPUTests, it compiles with Onyx's Vulkan dispatcher configuration, because the RHI and
# Platform unit tests include their modules' Internal/ headers, which include the Vulkan headers (Arch §3.2).
ox_add_test_executable(OnyxUnitTests LABEL unit
	SOURCE_DIRS Unit Fuzz/Entries Perf/*
	SOURCE_GLOBS Robustness/*.cpp
	COMPILE_DEFINITIONS VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES)
ox_add_test_executable(OnyxEditorTests LABEL editor
	SOURCE_DIRS Editor
	COVERAGE_PRODUCER)
ox_add_test_executable(OnyxGPUTests LABEL gpu
	SOURCE_DIRS GPU
	COVERAGE_PRODUCER
	COMPILE_DEFINITIONS VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES)
ox_add_test_executable(OnyxGoldenTests LABEL golden
	SOURCE_DIRS Golden)
ox_add_system_tests(
	FEATURE_SPEC "FeatureTest:*,Parity:*,PlayerShell:*,Shell:*"
	EXPORT_SPEC "Export*,Player:*,Trifall:*,Readme:*"
	REQUIRES_INPUT "Trifall:*" "Examples/Trifall/Project.oxproj")

# The third-party edges of the test executables (Arch §3.1, D28; Testing.md §3), each set once its executable exists.
# The unit tests of a module include its Internal/ headers and link that module's third-party targets: Platform's GLFW
# and Vulkan headers, RHI's NVRHI Vulkan backend, Physics' Jolt, Script's Lua and sol2, Audio's miniaudio, Core's and
# Renderer's stb_image_write and stb_truetype, the importers' cgltf (the Asset and OnyxTools tests write synthetic glTF
# files with cgltf_write and compare URI decoding with cgltf_decode_uri, Assets.md §13) and MikkTSpace, and
# OnyxShaderTools, which has no Onyx dependency, for the ShaderCompiler cases of Tests/Unit/Shaders/ (RHI.md §15). EnTT
# and NVRHI come with Onyx, stb_image with OnyxTestSupport. The GPU tests include the Vulkan and NVRHI Vulkan headers,
# drive windows on GLFW Null and recompile every shader with reflection through OnyxShaderTools (ShaderBindings,
# BindingProbes; RHI.md §15).
if(TARGET OnyxUnitTests)
	target_link_libraries(OnyxUnitTests
		PRIVATE
			glfw
			Vulkan::Headers
			nvrhi_vk
			Jolt::Jolt
			OnyxLua
			OnyxSol2
			OnyxMiniaudio
			OnyxStbRuntime
			OnyxCgltf
			OnyxMikkTSpace
			OnyxShaderTools)
endif()
if(TARGET OnyxGPUTests)
	target_link_libraries(OnyxGPUTests
		PRIVATE
			glfw
			Vulkan::Headers
			nvrhi_vk
			OnyxShaderTools)
endif()

file(GLOB_RECURSE oxTestRegistrations LIST_DIRECTORIES false CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Tests.cmake")
list(SORT oxTestRegistrations)
foreach(oxTestRegistration IN LISTS oxTestRegistrations)
	include("${oxTestRegistration}")
endforeach()
