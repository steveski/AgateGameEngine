# clang-tidy lints (docs/Design/Testing.md §9.2, §18, T14; docs/Requirements.md B3, B11, M10). "Lint: tidy" runs the
# repository's .clang-tidy over every Onyx-owned translation unit of this build tree (Tests/Lint/NamingSamples/Bad.cpp
# excepted), with the diagnostics of each unit cached in TidyCache/ under a key over all of its inputs; "Lint: Tidy
# self-test" proves the cache, the scope, the header exclusion and the tool pin in temporary repositories. clang-tidy
# runs only in Clang presets (Testing.md §2.1), so both tests exist only there.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	ox_add_script_test(NAME "Lint: tidy" LABEL lint SCRIPT Scripts/Tidy.py ARGS --build-dir "${CMAKE_BINARY_DIR}")
	ox_add_script_test(NAME "Lint: Tidy self-test" LABEL lint SCRIPT Scripts/Tidy.py ARGS --self-test)
endif()
