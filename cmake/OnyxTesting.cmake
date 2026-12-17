# Test registration (docs/Design/Testing.md §2; docs/Architecture.md §16.1, D82, D109, D118). Included by the root
# CMakeLists.txt when OX_BUILD_TESTS is ON, after add_subdirectory(Vendor), which provides doctest_discover_tests.
#
#   ox_add_test_executable(<Target> LABEL <label> [SOURCE_DIRS <directory>...] [SOURCE_GLOBS <expression>...]
#       [COVERAGE_PRODUCER] [COMPILE_DEFINITIONS <definition>...])
#   ox_add_system_tests(FEATURE_SPEC <spec> EXPORT_SPEC <spec> [REQUIRES_INPUT <pattern> <path>]...)
#   ox_add_helper_test(NAME <name> EXECUTABLE <Target> HELPER <helper> LABEL <label> [ARGS <argument>...]
#       [WORKING_DIRECTORY <directory>] [PROPERTIES <name> <value>...])
#   ox_add_script_test(NAME <name> LABEL <label> SCRIPT <script.py> [ARGS <argument>...]
#       [WORKING_DIRECTORY <directory>] [PROPERTIES <name> <value>...])
#   ox_apply_test_label(<test> LABEL <label> [COVERAGE_PRODUCER])
#   ox_get_test_environment(<label> <outVariable>)
#
# Test-executable directories and globs are relative to Tests/; script paths are relative to the repository root.
# Every registration carries its label's scalar properties (Testing.md §2.1): LABELS, TIMEOUT (multiplied by the
# build's factor of _ox_get_test_timeout_multiplier, T15: 3 under ASan and UBSan and 10 under TSan, times 5 in an MSVC
# Debug build), PROCESSORS or RUN_SERIAL where the label needs them, SKIP_RETURN_CODE 77 and, for coverage producers,
# FIXTURES_REQUIRED Coverage; doctest registrations also pass
# --no-intro=true --no-version=true. The list-valued ENVIRONMENT_MODIFICATION (Testing.md §2.3, with the sanitizer
# option sets of §8.4) never travels through doctest_discover_tests, which flattens PROPERTIES (Arch D82): a generated
# CTest script <build>/Tests/<Target>-<Label>-Properties.cmake sets it after discovery, and Scripts/RunTests.py checks
# every registered test against it. Tests registered at configure time (helper and script tests) get the same list
# directly.
#
# Pending cases (Testing.md §2.4, T17) need nothing here: OX_TEST_PENDING("N.k") (Tests/Support/Testing.h) marks a case
# with doctest's skip decorator, and the discovery runs "--list-test-cases" without --no-skip, which lists only
# unskipped cases, so a pending case compiles but is never registered.
include_guard(GLOBAL)

if(NOT COMMAND doctest_discover_tests)
	message(FATAL_ERROR "OnyxTesting.cmake needs doctest_discover_tests from "
		"Vendor/Doctest/scripts/cmake/doctest.cmake, which Vendor/CMakeLists.txt includes; include OnyxTesting.cmake "
		"after add_subdirectory(Vendor).")
endif()

# Every test writes only below <build>/TestOutput/ (Arch §16.1); Tmp/ is every test's TMPDIR and must exist, because
# Python and GCC fall back to /tmp when TMPDIR names no directory.
set(OX_TEST_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/TestOutput")
file(MAKE_DIRECTORY "${OX_TEST_OUTPUT_DIRECTORY}" "${OX_TEST_OUTPUT_DIRECTORY}/Tmp")

# Script tests need Python 3.12 or newer; without it each one is registered as a failing test, never dropped.
find_package(Python3 3.12 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
	message(STATUS "Script tests: Python ${Python3_VERSION} (${Python3_EXECUTABLE})")
else()
	message(STATUS "Script tests: Python 3.12 not found; every script test is registered as a failing test")
endif()

# The label table (Design/Testing.md §2.1): timeouts in seconds, processors and serial labels; the lavapipe labels and
# the device-creating labels decide the environment (§2.3) and the ASan option set (§8.4, Arch D61).
set(OX_TEST_LABELS unit editor gpu golden scenario feature export coverage lint vendor packaging perf fuzz)
set(OX_TEST_TIMEOUT_unit 60)
set(OX_TEST_TIMEOUT_editor 120)
set(OX_TEST_TIMEOUT_gpu 300)
set(OX_TEST_TIMEOUT_golden 300)
set(OX_TEST_TIMEOUT_scenario 600)
set(OX_TEST_TIMEOUT_feature 900)
set(OX_TEST_TIMEOUT_export 1200)
set(OX_TEST_TIMEOUT_coverage 120)
set(OX_TEST_TIMEOUT_lint 1800)
set(OX_TEST_TIMEOUT_vendor 600)
set(OX_TEST_TIMEOUT_packaging 3600)
set(OX_TEST_TIMEOUT_perf 3600)
set(OX_TEST_TIMEOUT_fuzz 900)
set(OX_TEST_PROCESSORS_gpu 4)
set(OX_TEST_PROCESSORS_golden 4)
set(OX_TEST_PROCESSORS_scenario 4)
set(OX_TEST_PROCESSORS_feature 4)
set(OX_TEST_PROCESSORS_export 4)
set(OX_TEST_PROCESSORS_fuzz 1)
set(OX_TEST_RUN_SERIAL_LABELS packaging perf)
set(OX_TEST_LAVAPIPE_LABELS gpu golden scenario feature export)
set(OX_TEST_DEVICE_LABELS gpu golden scenario feature export packaging perf)

# _ox_get_test_timeout_multiplier(<sanitize> <msvcDebug> <outVariable>): the factor by which a build multiplies every
# label's TIMEOUT, since ctest has no timeout multiplier (Design/Testing.md T15). <sanitize> is the build's OX_SANITIZE:
# empty gives 1, Address;Undefined 3 and Thread 10, for the run time that the instrumentation adds. <msvcDebug> is a
# CMake boolean, true in an MSVC Debug build, clang-cl included, because the Debug configuration and not the compiler
# makes the build slow: the debug CRT (/MTd, Arch D20) with its checked iterators and debug heap, and /Od /Ob0 /RTC1.
# In such a build the heaviest unit cases ran about 9 to 13 times as long as in Clang debug, past the 60 s unit timeout,
# so it multiplies the factor by 5; 10 would push the feature label's run past the windows CI job's 120-minute limit,
# its 900 s becoming 150 minutes (docs/Decisions.md, 3.amend-11). The factors multiply. Any other <sanitize> value is a
# programmer error, since OnyxOptions.cmake refuses it: a FATAL_ERROR that names it.
function(_ox_get_test_timeout_multiplier sanitize msvcDebug outVariable)
	if(sanitize STREQUAL "")
		set(multiplier 1)
	elseif(sanitize STREQUAL "Address;Undefined")
		set(multiplier 3)
	elseif(sanitize STREQUAL "Thread")
		set(multiplier 10)
	else()
		message(FATAL_ERROR "_ox_get_test_timeout_multiplier: \"${sanitize}\" is no OX_SANITIZE value; the values are "
			"empty, \"Address;Undefined\" and \"Thread\" (OnyxOptions.cmake).")
	endif()
	if(msvcDebug)
		math(EXPR multiplier "${multiplier} * 5")
	endif()
	set(${outVariable} ${multiplier} PARENT_SCOPE)
endfunction()

set(oxMsvcDebug FALSE)
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
	set(oxMsvcDebug TRUE)
endif()
_ox_get_test_timeout_multiplier("${OX_SANITIZE}" ${oxMsvcDebug} OX_TEST_TIMEOUT_MULTIPLIER)
unset(oxMsvcDebug)

function(_ox_require_test_label label)
	if(NOT label IN_LIST OX_TEST_LABELS)
		message(FATAL_ERROR "\"${label}\" is not a test label; the labels are ${OX_TEST_LABELS} "
			"(Design/Testing.md §2.1).")
	endif()
endfunction()

# The scalar CTest properties of a label: LABELS, TIMEOUT, PROCESSORS or RUN_SERIAL, SKIP_RETURN_CODE and, for a
# coverage producer, FIXTURES_REQUIRED Coverage (Design/Testing.md §2.1, §6.3).
function(_ox_get_label_properties label isCoverageProducer outVariable)
	_ox_require_test_label(${label})
	math(EXPR timeout "${OX_TEST_TIMEOUT_${label}} * ${OX_TEST_TIMEOUT_MULTIPLIER}")
	set(properties LABELS ${label} TIMEOUT ${timeout} SKIP_RETURN_CODE 77)
	if(DEFINED OX_TEST_PROCESSORS_${label})
		list(APPEND properties PROCESSORS ${OX_TEST_PROCESSORS_${label}})
	endif()
	if(label IN_LIST OX_TEST_RUN_SERIAL_LABELS)
		list(APPEND properties RUN_SERIAL TRUE)
	endif()
	if(isCoverageProducer)
		list(APPEND properties FIXTURES_REQUIRED Coverage)
	endif()
	set(${outVariable} ${properties} PARENT_SCOPE)
endfunction()

# ox_get_test_environment(<label> <outVariable>): the ENVIRONMENT_MODIFICATION list of every test with that label in
# this build (Design/Testing.md §2.3, §8.4): caches, settings and temporary files inside TestOutput/, the test write
# guard's root at TestOutput/ (ONYX_TEST_WRITE_ROOTS, Platform/TestWriteGuard.h) and no Python bytecode beside the
# scripts, for every label (Arch §16.1, D110), lavapipe and the loader filters for the device-creating labels, and the
# sanitizer option sets of the preset, with LeakSanitizer only on labels that never create a Vulkan device (Arch D61).
function(ox_get_test_environment label outVariable)
	_ox_require_test_label(${label})
	set(environment
		"XDG_CACHE_HOME=set:${OX_TEST_OUTPUT_DIRECTORY}/Cache"
		"ONYX_SETTINGS_DIR=set:${OX_TEST_OUTPUT_DIRECTORY}/Settings/CTest"
		"TMPDIR=set:${OX_TEST_OUTPUT_DIRECTORY}/Tmp"
		"ONYX_TEST_WRITE_ROOTS=set:${OX_TEST_OUTPUT_DIRECTORY}"
		"PYTHONDONTWRITEBYTECODE=set:1")
	if(label IN_LIST OX_TEST_LAVAPIPE_LABELS)
		list(APPEND environment
			"VK_LOADER_DRIVERS_SELECT=set:*lvp*"
			"LP_NUM_THREADS=set:4"
			"VK_LAYER_SETTINGS_PATH=unset:"
			"VK_LAYER_VALIDATE_SYNC=unset:"
			"VK_INSTANCE_LAYERS=unset:"
			"VK_ICD_FILENAMES=unset:"
			"VK_DRIVER_FILES=unset:"
			"ONYX_GPU=unset:")
	endif()
	if(label IN_LIST OX_TEST_DEVICE_LABELS)
		list(APPEND environment
			"VK_LOADER_LAYERS_DISABLE=set:~implicit~"
			"MESA_SHADER_CACHE_DIR=set:${OX_TEST_OUTPUT_DIRECTORY}/MesaShaderCache")
	endif()
	if(OX_SANITIZE STREQUAL "Address;Undefined")
		if(label IN_LIST OX_TEST_DEVICE_LABELS)
			ox_get_asan_options(0 asanOptions)
		else()
			ox_get_asan_options(1 asanOptions)
		endif()
		list(APPEND environment "ASAN_OPTIONS=set:${asanOptions}" "UBSAN_OPTIONS=set:${OX_SANITIZER_UBSAN_OPTIONS}")
	elseif(OX_SANITIZE STREQUAL "Thread")
		list(APPEND environment "TSAN_OPTIONS=set:${OX_SANITIZER_TSAN_OPTIONS}")
	endif()
	set(${outVariable} "${environment}" PARENT_SCOPE)
endfunction()

# ox_apply_test_label(<test> LABEL <label> [COVERAGE_PRODUCER]): gives a test registered with add_test in this
# directory its label's scalar properties and environment, as every registration helper does.
function(ox_apply_test_label testName)
	cmake_parse_arguments(PARSE_ARGV 1 arg "COVERAGE_PRODUCER" "LABEL" "")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_LABEL)
		message(FATAL_ERROR "ox_apply_test_label(${testName}): usage is ox_apply_test_label(<test> LABEL <label> "
			"[COVERAGE_PRODUCER]).")
	endif()
	_ox_get_label_properties(${arg_LABEL} "${arg_COVERAGE_PRODUCER}" properties)
	ox_get_test_environment(${arg_LABEL} environment)
	set_tests_properties("${testName}" PROPERTIES ${properties} ENVIRONMENT_MODIFICATION "${environment}")
endfunction()

# Writes <build>/Tests/<Target>-<Label>-Properties.cmake, the CTest script that sets the list-valued properties of the
# tests doctest discovered for target and label, and appends it to TEST_INCLUDE_FILES right after doctest's own
# include file, so it sees the discovered test list (Arch D82, Design/Testing.md §2.2). The list is written one bracket
# argument per element, so Scripts/RunTests.py can read the values it checks.
function(_ox_write_test_properties target label testListVariable)
	ox_get_test_environment(${label} environment)
	set(propertiesFile "${CMAKE_CURRENT_BINARY_DIR}/${target}-${label}-Properties.cmake")
	set(content "# Generated by cmake/OnyxTesting.cmake (Arch D82, Design/Testing.md §2.2-§2.3); do not edit.\n")
	string(APPEND content "# The list-valued properties of the ${target} tests labelled ${label}, set after doctest's ")
	string(APPEND content "discovery,\n# which passes only scalar properties.\n")
	string(APPEND content "set(OX_TEST_ENVIRONMENT_MODIFICATION\n")
	foreach(entry IN LISTS environment)
		string(FIND "${entry}" "]==]" closingBracket)
		if(NOT closingBracket EQUAL -1)
			message(FATAL_ERROR "The test environment entry \"${entry}\" contains \"]==]\".")
		endif()
		string(APPEND content "\t[==[${entry}]==]\n")
	endforeach()
	string(APPEND content ")\n")
	string(APPEND content "if(NOT \"\${${testListVariable}}\" STREQUAL \"\")\n")
	string(APPEND content "\tset_tests_properties(\${${testListVariable}}\n")
	string(APPEND content "\t\tPROPERTIES ENVIRONMENT_MODIFICATION \"\${OX_TEST_ENVIRONMENT_MODIFICATION}\")\n")
	string(APPEND content "endif()\n")
	string(APPEND content "unset(OX_TEST_ENVIRONMENT_MODIFICATION)\n")
	_ox_write_if_changed("${propertiesFile}" "${content}")
	set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${propertiesFile}")
endfunction()

# Registers the doctest cases of target, filtered by spec when it is not empty, under label: one CTest test and one
# process per case (T1), discovered at build time by a POST_BUILD run of "<Target> --list-test-cases".
function(_ox_discover_tests target label spec)
	get_target_property(isCoverageProducer ${target} OX_COVERAGE_PRODUCER)
	_ox_get_label_properties(${label} ${isCoverageProducer} properties)
	set(testListVariable "${target}_${label}_TESTS")
	if(spec STREQUAL "")
		doctest_discover_tests(${target}
			EXTRA_ARGS --no-intro=true --no-version=true
			PROPERTIES ${properties}
			TEST_LIST ${testListVariable})
	else()
		doctest_discover_tests(${target}
			TEST_SPEC "${spec}"
			EXTRA_ARGS --no-intro=true --no-version=true
			PROPERTIES ${properties}
			TEST_LIST ${testListVariable})
	endif()
	_ox_write_test_properties(${target} ${label} ${testListVariable})
endfunction()

# Creates a test executable from its globbed sources and Tests/Support/TestMain.cpp, only once the glob finds a test
# source (Arch D109): nothing links test support before Core exists. Every test executable compiles its own TestMain,
# whose behaviour depends on OX_TEST_COVERAGE_PRODUCER (a producer writes this process's Commands dump at exit,
# Testing.md §3), and links OnyxTestSupport.
function(_ox_create_test_executable target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "COVERAGE_PRODUCER" "" "SOURCE_DIRS;SOURCE_GLOBS;COMPILE_DEFINITIONS")
	set(testsDirectory "${CMAKE_SOURCE_DIR}/Tests")
	set(sourceDirectories "")
	foreach(directory IN LISTS arg_SOURCE_DIRS)
		list(APPEND sourceDirectories "${testsDirectory}/${directory}")
	endforeach()
	set(sourceGlobs "")
	foreach(expression IN LISTS arg_SOURCE_GLOBS)
		list(APPEND sourceGlobs "${testsDirectory}/${expression}")
	endforeach()
	_ox_collect_sources(sources SOURCE_DIRS ${sourceDirectories} SOURCE_GLOBS ${sourceGlobs})
	set(testSources ${sources})
	list(FILTER testSources INCLUDE REGEX "\\.cpp$")
	if(NOT testSources)
		message(STATUS "${target}: no test source yet, so the executable is not created (Arch D109)")
		return()
	endif()

	set(testMain "${testsDirectory}/Support/TestMain.cpp")
	if(NOT EXISTS "${testMain}")
		message(FATAL_ERROR "${target} has test sources, but ${testMain} is missing.")
	endif()
	add_executable(${target} ${sources} "${testMain}")
	_ox_apply_target_settings(${target} PRECOMPILED_HEADER)
	target_link_libraries(${target} PRIVATE OnyxTestSupport)
	if(arg_COVERAGE_PRODUCER)
		set(isCoverageProducer TRUE)
		target_compile_definitions(${target} PRIVATE OX_TEST_COVERAGE_PRODUCER)
	else()
		set(isCoverageProducer FALSE)
	endif()
	if(arg_COMPILE_DEFINITIONS)
		target_compile_definitions(${target} PRIVATE ${arg_COMPILE_DEFINITIONS})
	endif()
	set_target_properties(${target} PROPERTIES OX_COVERAGE_PRODUCER ${isCoverageProducer})
	ox_configure_executable(${target})
endfunction()

function(ox_add_test_executable target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "COVERAGE_PRODUCER" "LABEL" "SOURCE_DIRS;SOURCE_GLOBS;COMPILE_DEFINITIONS")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_LABEL OR (NOT arg_SOURCE_DIRS AND NOT arg_SOURCE_GLOBS))
		message(FATAL_ERROR "ox_add_test_executable(${target}): usage is ox_add_test_executable(<Target> LABEL "
			"<label> SOURCE_DIRS <directory>... [SOURCE_GLOBS <expression>...] [COVERAGE_PRODUCER] "
			"[COMPILE_DEFINITIONS <definition>...]).")
	endif()
	_ox_require_test_label(${arg_LABEL})
	set(producerOption "")
	if(arg_COVERAGE_PRODUCER)
		set(producerOption COVERAGE_PRODUCER)
	endif()
	_ox_create_test_executable(${target} ${producerOption}
		SOURCE_DIRS ${arg_SOURCE_DIRS}
		SOURCE_GLOBS ${arg_SOURCE_GLOBS}
		COMPILE_DEFINITIONS ${arg_COMPILE_DEFINITIONS})
	if(TARGET ${target})
		_ox_discover_tests(${target} ${arg_LABEL} "")
	endif()
endfunction()

# Splits a doctest filter list at its unescaped commas ("\," stays part of a pattern).
function(_ox_split_test_spec spec outVariable)
	string(REGEX MATCHALL "([^,\\\\]|\\\\.)+" patterns "${spec}")
	set(${outVariable} "${patterns}" PARENT_SCOPE)
endfunction()

# ox_add_system_tests(...) (Design/Testing.md §2.2, T2): OnyxSystemTests (Tests/System/**, a coverage producer) is
# discovered twice, with the disjoint name filters FEATURE_SPEC (label feature) and EXPORT_SPEC (label export).
# REQUIRES_INPUT <pattern> <path> (Arch D118) drops <pattern> from the specs while the repository-relative <path> does
# not exist; the glob on <path> reconfigures the next build when it appears or disappears, and the changed spec gives
# doctest's discovery new file names, so that build discovers again. A spec left empty registers nothing.
function(ox_add_system_tests)
	cmake_parse_arguments(PARSE_ARGV 0 arg "" "FEATURE_SPEC;EXPORT_SPEC" "REQUIRES_INPUT")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_FEATURE_SPEC OR NOT arg_EXPORT_SPEC)
		message(FATAL_ERROR "ox_add_system_tests: usage is ox_add_system_tests(FEATURE_SPEC <spec> EXPORT_SPEC <spec> "
			"[REQUIRES_INPUT <pattern> <path>]...).")
	endif()
	list(LENGTH arg_REQUIRES_INPUT requirementValueCount)
	math(EXPR requirementPairCheck "${requirementValueCount} % 2")
	if(NOT requirementPairCheck EQUAL 0)
		message(FATAL_ERROR "ox_add_system_tests: REQUIRES_INPUT takes <pattern> <path> pairs.")
	endif()

	_ox_split_test_spec("${arg_FEATURE_SPEC}" featurePatterns)
	_ox_split_test_spec("${arg_EXPORT_SPEC}" exportPatterns)
	set(missingInputs "")
	set(pairIndex 0)
	while(pairIndex LESS requirementValueCount)
		list(GET arg_REQUIRES_INPUT ${pairIndex} pattern)
		math(EXPR pairIndex "${pairIndex} + 1")
		list(GET arg_REQUIRES_INPUT ${pairIndex} path)
		math(EXPR pairIndex "${pairIndex} + 1")
		if(NOT pattern IN_LIST featurePatterns AND NOT pattern IN_LIST exportPatterns)
			message(FATAL_ERROR "ox_add_system_tests: REQUIRES_INPUT names \"${pattern}\", which neither spec "
				"contains.")
		endif()
		file(GLOB inputPresent LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/${path}")
		if(NOT inputPresent)
			list(REMOVE_ITEM featurePatterns "${pattern}")
			list(REMOVE_ITEM exportPatterns "${pattern}")
			list(APPEND missingInputs "\"${pattern}\" (${path})")
		endif()
	endwhile()

	_ox_create_test_executable(OnyxSystemTests COVERAGE_PRODUCER SOURCE_DIRS System)
	if(NOT TARGET OnyxSystemTests)
		return()
	endif()
	foreach(missingInput IN LISTS missingInputs)
		message(STATUS "OnyxSystemTests: the input of ${missingInput} does not exist, so those cases are not "
			"registered (Arch D118)")
	endforeach()
	list(JOIN featurePatterns "," featureSpec)
	list(JOIN exportPatterns "," exportSpec)
	if(NOT featureSpec STREQUAL "")
		_ox_discover_tests(OnyxSystemTests feature "${featureSpec}")
	endif()
	if(NOT exportSpec STREQUAL "")
		_ox_discover_tests(OnyxSystemTests export "${exportSpec}")
	endif()
endfunction()

# ox_add_helper_test(...): runs "<Target> --onyx-helper <helper> [arguments]" (dispatched by Tests/Support/TestMain.cpp,
# Arch §16.1) as one test with the label's properties; a coverage producer's helper tests require the Coverage
# fixture like its cases.
function(ox_add_helper_test)
	cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;EXECUTABLE;HELPER;LABEL;WORKING_DIRECTORY" "ARGS;PROPERTIES")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_NAME OR NOT arg_EXECUTABLE OR NOT arg_HELPER OR NOT arg_LABEL)
		message(FATAL_ERROR "ox_add_helper_test: usage is ox_add_helper_test(NAME <name> EXECUTABLE <Target> HELPER "
			"<helper> LABEL <label> [ARGS <argument>...] [WORKING_DIRECTORY <directory>] "
			"[PROPERTIES <name> <value>...]).")
	endif()
	if(NOT TARGET ${arg_EXECUTABLE})
		message(FATAL_ERROR "ox_add_helper_test(${arg_NAME}): ${arg_EXECUTABLE} does not exist; a test executable is "
			"created only once it has a test source (Arch D109).")
	endif()
	set(workingDirectory "${CMAKE_CURRENT_BINARY_DIR}")
	if(arg_WORKING_DIRECTORY)
		set(workingDirectory "${arg_WORKING_DIRECTORY}")
	endif()
	add_test(NAME "${arg_NAME}"
		COMMAND ${arg_EXECUTABLE} --onyx-helper ${arg_HELPER} ${arg_ARGS}
		WORKING_DIRECTORY "${workingDirectory}")
	get_target_property(isCoverageProducer ${arg_EXECUTABLE} OX_COVERAGE_PRODUCER)
	if(isCoverageProducer)
		ox_apply_test_label("${arg_NAME}" LABEL ${arg_LABEL} COVERAGE_PRODUCER)
	else()
		ox_apply_test_label("${arg_NAME}" LABEL ${arg_LABEL})
	endif()
	if(arg_PROPERTIES)
		set_tests_properties("${arg_NAME}" PROPERTIES ${arg_PROPERTIES})
	endif()
endfunction()

# ox_add_script_test(...): runs a Python script with the interpreter found above, from the repository root unless
# WORKING_DIRECTORY says otherwise. Without Python 3.12 the test is still registered and fails, naming the reason.
function(ox_add_script_test)
	cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;LABEL;SCRIPT;WORKING_DIRECTORY" "ARGS;PROPERTIES")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_NAME OR NOT arg_LABEL OR NOT arg_SCRIPT)
		message(FATAL_ERROR "ox_add_script_test: usage is ox_add_script_test(NAME <name> LABEL <label> SCRIPT "
			"<script.py> [ARGS <argument>...] [WORKING_DIRECTORY <directory>] [PROPERTIES <name> <value>...]).")
	endif()
	cmake_path(ABSOLUTE_PATH arg_SCRIPT BASE_DIRECTORY "${CMAKE_SOURCE_DIR}" NORMALIZE OUTPUT_VARIABLE script)
	if(NOT EXISTS "${script}")
		message(FATAL_ERROR "ox_add_script_test(${arg_NAME}): the script ${script} does not exist.")
	endif()
	set(workingDirectory "${CMAKE_SOURCE_DIR}")
	if(arg_WORKING_DIRECTORY)
		set(workingDirectory "${arg_WORKING_DIRECTORY}")
	endif()
	if(Python3_Interpreter_FOUND)
		add_test(NAME "${arg_NAME}"
			COMMAND "${Python3_EXECUTABLE}" "${script}" ${arg_ARGS}
			WORKING_DIRECTORY "${workingDirectory}")
	else()
		set(reason "Python 3.12 not found: install Python 3.12 or newer and reconfigure to run ${script}")
		add_test(NAME "${arg_NAME}"
			COMMAND "${CMAKE_COMMAND}" "-DOX_FAILURE_MESSAGE=${reason}"
				-P "${CMAKE_SOURCE_DIR}/cmake/OnyxFailingTest.cmake"
			WORKING_DIRECTORY "${workingDirectory}")
	endif()
	ox_apply_test_label("${arg_NAME}" LABEL ${arg_LABEL})
	if(arg_PROPERTIES)
		set_tests_properties("${arg_NAME}" PROPERTIES ${arg_PROPERTIES})
	endif()
endfunction()
