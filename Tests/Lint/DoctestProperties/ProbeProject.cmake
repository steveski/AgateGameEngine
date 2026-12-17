# The scratch project of "Lint: DoctestProperties" (docs/Design/Testing.md §2.2, §18; Arch D82, T15, T19), included by
# the CMakeLists.txt that DoctestProperties.cmake writes into its scratch directory. It loads the repository's own
# cmake/OnyxTesting.cmake with the pinned doctest discovery script and checks the module's TIMEOUT factor (T15), each
# mismatch ending the configure with a FATAL_ERROR that names it: _ox_get_test_timeout_multiplier gives every pair of
# sanitizer value and MSVC Debug the factor of the matrix below, this build's OX_TEST_TIMEOUT_MULTIPLIER is the factor
# of its own pair, and a child "cmake -P" that asks for the factor of an unknown sanitizer fails with a message that
# names it. It then sets OX_TEST_TIMEOUT_MULTIPLIER to the factor of an MSVC Debug build, so that the registration is
# seen applying a factor other than 1, builds EnvironmentProbe.cpp and registers its two cases through
# _ox_discover_tests, the registration of ox_add_test_executable and ox_add_system_tests: one executable discovered
# twice with disjoint specs, as OnyxSystemTests is, under the labels lint (every label's entries) and gpu (the lavapipe
# and device-creating entries too, "unset:" ones included). For the probe it writes each label's
# ENVIRONMENT_MODIFICATION list, as ox_get_test_environment returns it, to <build>/ExpectedEnvironment/<label>.txt, one
# entry per line; for DoctestProperties.cmake it writes <build>/ExpectedEnvironment.cmake (the variables the lists set
# and unset, each list's length and entries, each label's expected TIMEOUT, OX_TEST_TIMEOUT_<label> times the factor
# of the registration, and that factor) and <build>/ProbeExecutable.txt (the probe's path).
#
# Input: OX_REPOSITORY_DIRECTORY, the repository root.

if(NOT EXISTS "${OX_REPOSITORY_DIRECTORY}/cmake/OnyxTesting.cmake")
	message(FATAL_ERROR "OX_REPOSITORY_DIRECTORY must name the repository root; it is \"${OX_REPOSITORY_DIRECTORY}\".")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
enable_testing()

# OnyxTesting.cmake takes this one helper from OnyxCompilerSettings.cmake, whose global build settings (warnings, the
# sanitizer flags, the linker, Acronyms.inc) a probe of the registration does not need: write a file only when its
# content changes.
function(_ox_write_if_changed path content)
	if(EXISTS "${path}")
		file(READ "${path}" existingContent)
		if(existingContent STREQUAL content)
			return()
		endif()
	endif()
	file(WRITE "${path}" "${content}")
endfunction()

# No sanitizer: the environment lists hold the entries of every label, without sanitizer option sets.
set(OX_SANITIZE "")
include("${OX_REPOSITORY_DIRECTORY}/Vendor/Doctest/scripts/cmake/doctest.cmake")
include("${OX_REPOSITORY_DIRECTORY}/cmake/OnyxTesting.cmake")

# The factor matrix of _ox_get_test_timeout_multiplier (Design/Testing.md T15): the sanitizer's factor, times 5 in an
# MSVC Debug build.
function(_ox_check_test_timeout_multiplier sanitize msvcDebug expected)
	_ox_get_test_timeout_multiplier("${sanitize}" ${msvcDebug} actual)
	if(NOT actual STREQUAL expected)
		message(FATAL_ERROR "_ox_get_test_timeout_multiplier gives the sanitizer \"${sanitize}\" with MSVC Debug "
			"${msvcDebug} the factor \"${actual}\", not ${expected} (Design/Testing.md T15).")
	endif()
endfunction()
_ox_check_test_timeout_multiplier("" FALSE 1)
_ox_check_test_timeout_multiplier("" TRUE 5)
_ox_check_test_timeout_multiplier("Address;Undefined" FALSE 3)
_ox_check_test_timeout_multiplier("Address;Undefined" TRUE 15)
_ox_check_test_timeout_multiplier("Thread" FALSE 10)
_ox_check_test_timeout_multiplier("Thread" TRUE 50)

# This build's factor: the module passes OX_SANITIZE and whether this is an MSVC Debug build (clang-cl included), so a
# build with another compiler or configuration keeps the sanitizer's factor alone. Only this check sees the factor that
# the module chooses, since the probe's cases are registered under the factor that this project sets below.
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
	set(oxBuildMsvcDebug TRUE)
else()
	set(oxBuildMsvcDebug FALSE)
endif()
_ox_get_test_timeout_multiplier("${OX_SANITIZE}" ${oxBuildMsvcDebug} oxBuildMultiplier)
if(NOT OX_TEST_TIMEOUT_MULTIPLIER STREQUAL oxBuildMultiplier)
	message(FATAL_ERROR "OX_TEST_TIMEOUT_MULTIPLIER is \"${OX_TEST_TIMEOUT_MULTIPLIER}\" in this build (the sanitizer "
		"\"${OX_SANITIZE}\", MSVC Debug ${oxBuildMsvcDebug}), not ${oxBuildMultiplier} (Design/Testing.md T15).")
endif()

# The refusal: any other sanitizer value is a FATAL_ERROR of the function, which would end this configure, so a child
# "cmake -P" loads the module as this project does, but without the module's optional find_package(Python3), and asks
# for the factor of "Memory"; it must fail and name the value. The module's TestOutput/ directory lands in the child's
# working directory, inside this build.
set(oxRefusalDirectory "${CMAKE_BINARY_DIR}/RefusedSanitizer")
file(MAKE_DIRECTORY "${oxRefusalDirectory}")
file(WRITE "${oxRefusalDirectory}/RefusedSanitizer.cmake"
	"# Generated by Tests/Lint/DoctestProperties/ProbeProject.cmake; do not edit.\n"
	"cmake_minimum_required(VERSION 3.28)\n"
	# The child needs no interpreter, so CMake's documented switch makes the module's optional find_package(Python3) a
	# no-op: FindPython3's behaviour in script mode, which only CMake 4.4.3 has run here, stays out of a check that CI
	# also runs with CMake 3.28 (linux-gcc13). The child's module therefore reports that it found no Python.
	"set(CMAKE_DISABLE_FIND_PACKAGE_Python3 TRUE)\n"
	"include(\"\${OX_REPOSITORY_DIRECTORY}/Vendor/Doctest/scripts/cmake/doctest.cmake\")\n"
	"include(\"\${OX_REPOSITORY_DIRECTORY}/cmake/OnyxTesting.cmake\")\n"
	"_ox_get_test_timeout_multiplier(Memory FALSE multiplier)\n"
	"message(STATUS \"_ox_get_test_timeout_multiplier accepted Memory with the factor \${multiplier}.\")\n")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DOX_REPOSITORY_DIRECTORY=${OX_REPOSITORY_DIRECTORY}"
		-P "${oxRefusalDirectory}/RefusedSanitizer.cmake"
	WORKING_DIRECTORY "${oxRefusalDirectory}"
	RESULT_VARIABLE oxRefusalResult
	OUTPUT_VARIABLE oxRefusalOutput
	ERROR_VARIABLE oxRefusalOutput)
# CMake wraps a message at its spaces, so the output is matched with every run of whitespace made one space.
string(REGEX REPLACE "[ \t\r\n]+" " " oxRefusalText "${oxRefusalOutput}")
if(oxRefusalResult EQUAL 0
		OR NOT oxRefusalText MATCHES "_ox_get_test_timeout_multiplier: \"Memory\" is no OX_SANITIZE value")
	message(FATAL_ERROR "_ox_get_test_timeout_multiplier did not refuse the sanitizer \"Memory\" with a FATAL_ERROR "
		"that names it (exit ${oxRefusalResult}):\n${oxRefusalOutput}")
endif()

# The probe's cases are registered as an MSVC Debug build registers them, under the factor that the function gives that
# build (the matrix above proves it): the registration must be seen applying a factor other than 1, and this build's
# own factor is 1 everywhere but in MSVC Debug, whose factor 3.amend-11 added (docs/Decisions.md). A registration that
# dropped the factor would give each case its label's bare timeout, which DoctestProperties.cmake refuses.
_ox_get_test_timeout_multiplier("${OX_SANITIZE}" TRUE OX_TEST_TIMEOUT_MULTIPLIER)

set(oxProbeTarget OnyxDoctestPropertiesProbe)
set(oxProbeLabels lint gpu)
set(oxExpectedDirectory "${CMAKE_BINARY_DIR}/ExpectedEnvironment")
file(MAKE_DIRECTORY "${oxExpectedDirectory}")

set(oxSetVariables "")
set(oxUnsetVariables "")
set(oxExpectedSummary "# Generated by Tests/Lint/DoctestProperties/ProbeProject.cmake; do not edit.\n")
foreach(oxLabel IN LISTS oxProbeLabels)
	ox_get_test_environment(${oxLabel} oxEnvironment)
	set(oxContent "")
	foreach(oxEntry IN LISTS oxEnvironment)
		if(NOT oxEntry MATCHES "^([A-Za-z_][A-Za-z0-9_]*)=(set|unset):")
			message(FATAL_ERROR "The probe reads \"set:\" and \"unset:\" entries only; the ${oxLabel} list holds "
				"\"${oxEntry}\".")
		endif()
		if(CMAKE_MATCH_2 STREQUAL "set")
			list(APPEND oxSetVariables "${CMAKE_MATCH_1}")
		else()
			list(APPEND oxUnsetVariables "${CMAKE_MATCH_1}")
		endif()
		string(FIND "${oxEntry}" "\n" oxNewline)
		string(FIND "${oxEntry}" "]==]" oxClosingBracket)
		if(NOT oxNewline EQUAL -1 OR NOT oxClosingBracket EQUAL -1)
			message(FATAL_ERROR "The ${oxLabel} environment entry \"${oxEntry}\" holds a line break or \"]==]\".")
		endif()
		string(APPEND oxContent "${oxEntry}\n")
	endforeach()
	file(WRITE "${oxExpectedDirectory}/${oxLabel}.txt" "${oxContent}")
	math(EXPR oxTimeout "${OX_TEST_TIMEOUT_${oxLabel}} * ${OX_TEST_TIMEOUT_MULTIPLIER}")
	string(APPEND oxExpectedSummary "set(OX_PROBE_${oxLabel}_TIMEOUT ${oxTimeout})\n")
	list(LENGTH oxEnvironment oxEntryCount)
	string(APPEND oxExpectedSummary "set(OX_PROBE_${oxLabel}_ENTRY_COUNT ${oxEntryCount})\n")
	string(APPEND oxExpectedSummary "set(OX_PROBE_${oxLabel}_ENTRIES")
	foreach(oxEntry IN LISTS oxEnvironment)
		string(APPEND oxExpectedSummary "\n\t[==[${oxEntry}]==]")
	endforeach()
	string(APPEND oxExpectedSummary ")\n")
endforeach()
list(REMOVE_DUPLICATES oxSetVariables)
list(REMOVE_DUPLICATES oxUnsetVariables)
foreach(oxName IN LISTS oxUnsetVariables)
	if(oxName IN_LIST oxSetVariables)
		message(FATAL_ERROR "${oxName} is set by one probed list and unset by another, so one environment cannot test "
			"both.")
	endif()
endforeach()
string(APPEND oxExpectedSummary "set(OX_PROBE_LABELS ${oxProbeLabels})\n")
string(APPEND oxExpectedSummary "set(OX_PROBE_TIMEOUT_MULTIPLIER ${OX_TEST_TIMEOUT_MULTIPLIER})\n")
string(APPEND oxExpectedSummary "set(OX_PROBE_SET_VARIABLES ${oxSetVariables})\n")
string(APPEND oxExpectedSummary "set(OX_PROBE_UNSET_VARIABLES ${oxUnsetVariables})\n")
file(WRITE "${CMAKE_BINARY_DIR}/ExpectedEnvironment.cmake" "${oxExpectedSummary}")

add_executable(${oxProbeTarget} "${CMAKE_CURRENT_LIST_DIR}/EnvironmentProbe.cpp")
target_include_directories(${oxProbeTarget} SYSTEM PRIVATE "${OX_REPOSITORY_DIRECTORY}/Vendor/Doctest")
target_compile_definitions(${oxProbeTarget} PRIVATE
	DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
	"OX_EXPECTED_ENVIRONMENT_DIRECTORY=\"${oxExpectedDirectory}\"")
if(MSVC)
	# std::getenv is the portable reader; MSVC's C4996 would demand _dupenv_s.
	target_compile_definitions(${oxProbeTarget} PRIVATE _CRT_SECURE_NO_WARNINGS)
	target_compile_options(${oxProbeTarget} PRIVATE /W4 /WX /utf-8)
else()
	target_compile_options(${oxProbeTarget} PRIVATE -Wall -Wextra -Werror)
endif()
set_target_properties(${oxProbeTarget} PROPERTIES OX_COVERAGE_PRODUCER FALSE)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/ProbeExecutable.txt" CONTENT "$<TARGET_FILE:${oxProbeTarget}>")

_ox_discover_tests(${oxProbeTarget} lint "LintEnvironment:*")
_ox_discover_tests(${oxProbeTarget} gpu "GPUEnvironment:*")
