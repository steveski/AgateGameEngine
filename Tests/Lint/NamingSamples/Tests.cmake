# Naming samples (docs/Design/Testing.md §9.2-§9.3, Arch §16.6; docs/Requirements.md B11, M10). Good.cpp holds one
# correctly named declaration of every naming kind that .clang-tidy configures, and Bad.cpp the misnamed counterparts,
# each ending with "// EXPECT: <kind>". They compile only into the EXCLUDE_FROM_ALL OBJECT library OnyxNamingSamples,
# with the flags of every Onyx target, so the compile database holds their commands and nothing builds them.
# "Lint: NamingSamples" requires no diagnostic in Good.cpp and exactly the annotated (line, kind) set in Bad.cpp
# (Scripts/Tidy.py --naming-samples). clang-tidy runs only in Clang presets (Testing.md §2.1), so both exist only there.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	ox_add_library(OnyxNamingSamples OBJECT
		SOURCES "${CMAKE_CURRENT_LIST_DIR}/Good.cpp" "${CMAKE_CURRENT_LIST_DIR}/Bad.cpp")
	set_target_properties(OnyxNamingSamples PROPERTIES EXCLUDE_FROM_ALL ON)
	ox_add_script_test(NAME "Lint: NamingSamples" LABEL lint SCRIPT Scripts/Tidy.py
		ARGS --build-dir "${CMAKE_BINARY_DIR}" --naming-samples)
endif()
