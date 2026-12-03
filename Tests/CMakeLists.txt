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
# (Testing.md §2.1).
ox_add_test_executable(OnyxUnitTests LABEL unit
	SOURCE_DIRS Unit Fuzz/Entries Perf/*
	SOURCE_GLOBS Robustness/*.cpp)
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

file(GLOB_RECURSE oxTestRegistrations LIST_DIRECTORIES false CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Tests.cmake")
list(SORT oxTestRegistrations)
foreach(oxTestRegistration IN LISTS oxTestRegistrations)
	include("${oxTestRegistration}")
endforeach()
