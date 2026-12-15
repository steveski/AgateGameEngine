# The file-hygiene lint (docs/Design/Testing.md §9.5, §18, §19; docs/Architecture.md §2, §3.5): Scripts/CheckFiles.py
# files over every file of the tree (rules F1-F18), its self-test, "Lint: include directories" and "Lint: configure
# makes no downloads".
ox_add_script_test(NAME "Lint: files" LABEL lint SCRIPT Scripts/CheckFiles.py ARGS files)
ox_add_script_test(NAME "Lint: CheckFiles self-test" LABEL lint SCRIPT Scripts/CheckFiles.py ARGS --self-test)

# "Lint: include directories" reads this build's compile_commands.json and fails when a file or directory directly
# inside an include directory of the work tree or the build tree takes a C or C++ standard header's name, letter case
# ignored (Scripts/StandardHeaders.json): on macOS and Windows '#include <version>' opens a VERSION file of such a
# directory, which no Linux build notices (docs/Decisions.md, 2026-12-15). Every preset writes the database (Ninja,
# CMAKE_EXPORT_COMPILE_COMMANDS); a build without one still registers the test, which then fails with the reason (a
# test is never dropped, Testing.md §2.2).
block(SCOPE_FOR VARIABLES)
	set(testName "Lint: include directories")
	if(CMAKE_EXPORT_COMPILE_COMMANDS AND CMAKE_GENERATOR MATCHES "Ninja|Makefiles|WMake")
		ox_add_script_test(NAME "${testName}" LABEL lint SCRIPT Scripts/CheckFiles.py
			ARGS include-directories --build-dir "${CMAKE_BINARY_DIR}")
	else()
		set(reason "${testName} reads the build's compile_commands.json, which only a Ninja or Makefile ")
		string(APPEND reason "generator with CMAKE_EXPORT_COMPILE_COMMANDS ON writes, as every configure preset ")
		string(APPEND reason "does: this build uses '${CMAKE_GENERATOR}' with CMAKE_EXPORT_COMPILE_COMMANDS ")
		string(APPEND reason "'${CMAKE_EXPORT_COMPILE_COMMANDS}'")
		add_test(NAME "${testName}"
			COMMAND "${CMAKE_COMMAND}" "-DOX_FAILURE_MESSAGE=${reason}"
				-P "${CMAKE_SOURCE_DIR}/cmake/OnyxFailingTest.cmake"
			WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
		ox_apply_test_label("${testName}" LABEL lint)
	endif()
endblock()

# "Lint: configure makes no downloads" configures this build's own configure preset again, into a scratch build
# directory under TestOutput/Tmp (never this build directory), and fails on an executed FetchContent_*,
# ExternalProject_Add or file(DOWNLOAD). CMake records no preset name in a build, so the preset is the name of this
# build directory when that is a configure preset's own binaryDir, build/<preset> (Arch §3.4); another build directory
# still registers the test, which then fails with the reason (a test is never dropped, Testing.md §2.2).
block(SCOPE_FOR VARIABLES)
	set(testName "Lint: configure makes no downloads")
	cmake_path(GET CMAKE_BINARY_DIR PARENT_PATH buildParent)
	cmake_path(GET CMAKE_BINARY_DIR FILENAME preset)
	set(presetFound FALSE)
	if(buildParent STREQUAL "${CMAKE_SOURCE_DIR}/build" AND EXISTS "${CMAKE_SOURCE_DIR}/CMakePresets.json")
		file(READ "${CMAKE_SOURCE_DIR}/CMakePresets.json" presets)
		string(JSON presetCount ERROR_VARIABLE presetsError LENGTH "${presets}" configurePresets)
		if(NOT presetsError AND presetCount GREATER 0)
			math(EXPR lastPreset "${presetCount} - 1")
			foreach(presetIndex RANGE ${lastPreset})
				string(JSON presetName GET "${presets}" configurePresets ${presetIndex} name)
				string(JSON presetHidden ERROR_VARIABLE hiddenMissing GET "${presets}" configurePresets ${presetIndex} hidden)
				if(presetName STREQUAL preset AND NOT presetHidden)
					set(presetFound TRUE)
				endif()
			endforeach()
		endif()
	endif()
	if(presetFound)
		ox_add_script_test(NAME "${testName}" LABEL lint SCRIPT Scripts/CheckFiles.py ARGS downloads --preset "${preset}")
	else()
		set(reason "${testName} needs a build directory that a configure preset created at its own binaryDir, ")
		string(APPEND reason "build/<preset>: configure with 'cmake --preset <preset>' to run it (this build is ")
		string(APPEND reason "${CMAKE_BINARY_DIR})")
		add_test(NAME "${testName}"
			COMMAND "${CMAKE_COMMAND}" "-DOX_FAILURE_MESSAGE=${reason}" -P "${CMAKE_SOURCE_DIR}/cmake/OnyxFailingTest.cmake"
			WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
		ox_apply_test_label("${testName}" LABEL lint)
	endif()
endblock()
