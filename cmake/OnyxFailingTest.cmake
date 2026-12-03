# The command of a test that cannot run in this build (cmake/OnyxTesting.cmake): a script test registered while no
# Python 3.12 was found runs "cmake -DOX_FAILURE_MESSAGE=<reason> -P OnyxFailingTest.cmake" instead, so the test is
# reported as failed with its reason and never silently dropped (Design/Testing.md §2.2).
cmake_minimum_required(VERSION 3.28)

if("${OX_FAILURE_MESSAGE}" STREQUAL "")
	set(OX_FAILURE_MESSAGE "This test cannot run in this build.")
endif()
message(FATAL_ERROR "${OX_FAILURE_MESSAGE}")
