# "Lint: DoctestProperties" (docs/Design/Testing.md §18, §19; Arch D82, T19): a list-valued ENVIRONMENT_MODIFICATION
# reaches a discovered doctest case's process whole. DoctestProperties.cmake configures, builds and runs a scratch
# project below this build's TestOutput/Tmp/ with the repository's cmake/OnyxTesting.cmake and the pinned doctest
# discovery, using this build's generator and C++ compiler; ox_apply_test_label gives the test the lint label's
# properties and environment.
add_test(NAME "Lint: DoctestProperties"
	COMMAND "${CMAKE_COMMAND}"
		"-DOX_REPOSITORY_DIRECTORY=${CMAKE_SOURCE_DIR}"
		"-DOX_SCRATCH_DIRECTORY=${OX_TEST_OUTPUT_DIRECTORY}/Tmp/DoctestProperties"
		"-DOX_GENERATOR=${CMAKE_GENERATOR}"
		"-DOX_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
		"-DOX_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
		"-DOX_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
		-P "${CMAKE_CURRENT_LIST_DIR}/DoctestProperties.cmake"
	WORKING_DIRECTORY "${OX_TEST_OUTPUT_DIRECTORY}")
ox_apply_test_label("Lint: DoctestProperties" LABEL lint)
# The probe's source joins the compile database, so "Lint: tidy" checks it like every Onyx-owned unit (Testing.md
# §9.2): in Clang presets, where clang-tidy runs, it compiles into the EXCLUDE_FROM_ALL OBJECT library
# OnyxDoctestPropertiesProbe with the flags of every Onyx target, as the naming samples do; nothing builds that library,
# and only the scratch project above compiles and runs the probe, so the definitions below only let the source compile
# as the scratch project compiles it.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	ox_add_library(OnyxDoctestPropertiesProbe OBJECT SOURCES "${CMAKE_CURRENT_LIST_DIR}/EnvironmentProbe.cpp")
	set_target_properties(OnyxDoctestPropertiesProbe PROPERTIES EXCLUDE_FROM_ALL ON)
	target_compile_definitions(OnyxDoctestPropertiesProbe PRIVATE
		DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
		"OX_EXPECTED_ENVIRONMENT_DIRECTORY=\"${OX_TEST_OUTPUT_DIRECTORY}/Tmp/DoctestProperties/Expected\"")
	target_link_libraries(OnyxDoctestPropertiesProbe PRIVATE doctest::doctest)
endif()
