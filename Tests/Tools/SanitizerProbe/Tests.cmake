# OnyxSanitizerProbe (docs/Design/Testing.md §8.4, §18; docs/Architecture.md D98): a host tool that leaks one seeded
# allocation and exits 0. ox_add_executable(... HOST_TOOL) links it with the compiled-in sanitizer defaults of host
# tools (detect_leaks=0), which no other executable can show: "Sanitizers: compiled-in defaults apply without the
# environment" (Tests/Unit/Sanitizers/SanitizerDefaultsTests.cpp) starts it from bin/ with an empty environment. It
# exists only where that case does, in the presets that build AddressSanitizer (linux-clang-asan, whose unit label runs
# the case, and linux-clang-fuzz), and is built before OnyxUnitTests, which runs it.
if(OX_SANITIZE STREQUAL "Address;Undefined")
	ox_add_executable(OnyxSanitizerProbe HOST_TOOL
		SOURCE_DIRS "${CMAKE_CURRENT_LIST_DIR}"
		INCLUDE_ROOT "${CMAKE_SOURCE_DIR}/Tests")
	if(TARGET OnyxUnitTests)
		add_dependencies(OnyxUnitTests OnyxSanitizerProbe)
	endif()
endif()
