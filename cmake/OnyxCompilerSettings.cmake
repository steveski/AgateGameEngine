# Global build settings (docs/Architecture.md §3.3) and the Onyx target helpers (Arch §3.1, D88, D98, D109).
#
# The root CMakeLists.txt includes this module after OnyxOptions.cmake and before add_subdirectory(Vendor), so every
# setting below, the sanitizer flags and the ignorelist included, applies to vendor code too (Arch §3.3, D98). It also
# generates <build>/Generated/Acronyms.inc from Scripts/Acronyms.json (Arch D87) and, in sanitizer presets,
# <build>/Generated/SanitizerSuppressions.inc from Tests/Sanitizers/*.supp (Arch D98).
#
# Helpers (every Onyx target is created through them):
#   ox_filter_platform_sources(<listVariable>)
#   ox_add_library(<Target> STATIC|OBJECT [sources] [INCLUDE_ROOT <directory>] [PRECOMPILED_HEADER])
#   ox_add_executable(<Target> [HOST_TOOL] [WIN32] [sources] [INCLUDE_ROOT <directory>] [PRECOMPILED_HEADER])
#   ox_configure_executable(<Target> [HOST_TOOL])
#   ox_add_build_info(<Target>)
#   ox_get_asan_options(<detectLeaks 0|1> <outVariable>)  (the ASAN_OPTIONS of a sanitizer preset)
# where [sources] is any of SOURCE_DIRS <directory>... (globbed recursively), SOURCE_GLOBS <expression>... (globbed
# without recursion), SOURCES <file>... (added as they are) and EXCLUDE <file>... (removed from the globbed files).
# Relative paths are relative to CMAKE_CURRENT_SOURCE_DIR, as for add_library(); a Tests.cmake file passes
# ${CMAKE_CURRENT_LIST_DIR}-based paths.
include_guard(GLOBAL)

set(OX_GENERATED_DIRECTORY "${CMAKE_BINARY_DIR}/Generated")
set(OX_PRECOMPILED_HEADER "${CMAKE_SOURCE_DIR}/Onyx/Source/oxpch.h")
set(OX_SOURCE_EXTENSIONS cpp h)

# Language: C++20 without extensions, no module scanning (Arch §3.3); the vendored C code is C11.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Vendor projects declare older minimum versions: plain variables override their option()s (CMP0077), and they honour
# the MSVC runtime and debug-information settings (CMP0091, CMP0141) and IPO (CMP0069) set here (Dependencies §1).
set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0141 NEW)

# MSVC: the static runtime for every target (Arch D20) and embedded debug information (/Z7).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

# Executables go to <build>/bin/, next to Resources/ (Arch §2).
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Floating point is never contracted or relaxed engine-wide (Arch §3.3, Sim §5.3); MSVC conformance flags; /bigobj for
# the sol2 usertype-heavy binding files.
if(MSVC)
	add_compile_options(/fp:precise /utf-8 /Zc:preprocessor /bigobj)
	add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/permissive->" "$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>"
		"$<$<COMPILE_LANGUAGE:CXX>:/EHsc>")
else()
	add_compile_options(-ffp-contract=off)
endif()

# <windows.h> arrives through NVRHI's PUBLIC VK_USE_PLATFORM_WIN32_KHR, so its macro hygiene is global (Arch §3.2).
if(WIN32)
	add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# Definitions of every Onyx target (Arch §3.2), applied by the helpers below.
if(OX_DIST)
	set(OX_COMPILE_DEFINITIONS OX_DIST)
elseif(CMAKE_BUILD_TYPE STREQUAL "Debug")
	set(OX_COMPILE_DEFINITIONS OX_DEBUG OX_ENABLE_ASSERTS)
else()
	set(OX_COMPILE_DEFINITIONS OX_RELEASE OX_ENABLE_ASSERTS)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
	list(APPEND OX_COMPILE_DEFINITIONS OX_PLATFORM_WINDOWS)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
	list(APPEND OX_COMPILE_DEFINITIONS OX_PLATFORM_MACOS)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	list(APPEND OX_COMPILE_DEFINITIONS OX_PLATFORM_LINUX)
else()
	message(FATAL_ERROR "Onyx builds for Linux, Windows and macOS (Arch §1); the target system is "
		"${CMAKE_SYSTEM_NAME}.")
endif()
if(OX_ENABLE_PROFILING)
	list(APPEND OX_COMPILE_DEFINITIONS OX_ENABLE_PROFILING)
endif()

# The configuration name that BuildInfo.inc carries (Core.md §2.7).
if(OX_DIST)
	set(OX_CONFIGURATION "Dist")
else()
	set(OX_CONFIGURATION "${CMAKE_BUILD_TYPE}")
endif()

# Writes content to path unless the file already holds exactly that content, so dependents are not rebuilt.
function(_ox_write_if_changed path content)
	if(EXISTS "${path}")
		file(READ "${path}" existingContent)
		if(existingContent STREQUAL content)
			return()
		endif()
	endif()
	file(WRITE "${path}" "${content}")
endfunction()

# Sanitizers (Arch §3.2, D98; Design/Testing.md §8.4): global compile and link flags with the preset-wide ignorelist,
# set before add_subdirectory(Vendor) so vendor code is instrumented and sees the ignorelist too. The runtime option
# sets are defined once here: OnyxTesting.cmake puts them into the CTest environment, and Vendor/CMakeLists.txt
# compiles them into Vendor/Integration/SanitizerDefaults.cpp, which every executable of a sanitizer preset links.
set(OX_SANITIZER_ASAN_OPTIONS "halt_on_error=1:detect_stack_use_after_return=1:check_initialization_order=1")
string(APPEND OX_SANITIZER_ASAN_OPTIONS ":strict_init_order=1")
set(OX_SANITIZER_UBSAN_OPTIONS "print_stacktrace=1:halt_on_error=1")
set(OX_SANITIZER_TSAN_OPTIONS "halt_on_error=1:second_deadlock_stack=1")

# ASAN_OPTIONS with (detectLeaks 1) or without (0) LeakSanitizer; host tools and device-creating labels use 0.
function(ox_get_asan_options detectLeaks outVariable)
	set(${outVariable} "detect_leaks=${detectLeaks}:${OX_SANITIZER_ASAN_OPTIONS}" PARENT_SCOPE)
endfunction()

if(OX_SANITIZE STREQUAL "Address;Undefined")
	set(oxSanitizerFlags -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
	set(oxSanitizerLinkFlags -fsanitize=address,undefined)
elseif(OX_SANITIZE STREQUAL "Thread")
	set(oxSanitizerFlags -fsanitize=thread)
	set(oxSanitizerLinkFlags -fsanitize=thread)
endif()
if(NOT OX_SANITIZE STREQUAL "")
	set(oxIgnorelist "${CMAKE_SOURCE_DIR}/Tests/Sanitizers/Ignorelist.txt")
	add_compile_options(${oxSanitizerFlags} "-fsanitize-ignorelist=${oxIgnorelist}")
	add_link_options(${oxSanitizerLinkFlags})

	# The compiled-in ASan, LSan and TSan suppressions: each file's exact bytes as a raw string literal.
	set(oxDelimiter "OnyxSupp")
	set(oxSuppressionsContent "// Generated by cmake/OnyxCompilerSettings.cmake from Tests/Sanitizers/*.supp ")
	string(APPEND oxSuppressionsContent "(Arch D98); do not edit.\n")
	string(APPEND oxSuppressionsContent "// Vendor/Integration/SanitizerDefaults.cpp returns these exact bytes from ")
	string(APPEND oxSuppressionsContent "__asan_default_suppressions,\n")
	string(APPEND oxSuppressionsContent "// __lsan_default_suppressions and __tsan_default_suppressions.\n")
	foreach(oxKind IN ITEMS Asan Lsan Tsan)
		set(oxSuppressionsFile "${CMAKE_SOURCE_DIR}/Tests/Sanitizers/${oxKind}.supp")
		if(NOT EXISTS "${oxSuppressionsFile}")
			message(FATAL_ERROR "${oxSuppressionsFile} is missing (Arch D98).")
		endif()
		set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${oxSuppressionsFile}")
		file(READ "${oxSuppressionsFile}" oxSuppressions)
		string(FIND "${oxSuppressions}" ")${oxDelimiter}\"" oxDelimiterPosition)
		if(NOT oxDelimiterPosition EQUAL -1)
			message(FATAL_ERROR "${oxSuppressionsFile} contains the raw-string delimiter \")${oxDelimiter}\"\" that "
				"SanitizerSuppressions.inc uses; reword that line.")
		endif()
		string(APPEND oxSuppressionsContent
			"constexpr char ${oxKind}Suppressions[] = R\"${oxDelimiter}(${oxSuppressions})${oxDelimiter}\";\n")
	endforeach()
	_ox_write_if_changed("${OX_GENERATED_DIRECTORY}/SanitizerSuppressions.inc" "${oxSuppressionsContent}")
endif()

# libFuzzer instrumentation everywhere in the fuzz preset; the fuzz targets themselves add -fsanitize=fuzzer
# (Design/Testing.md §8.2).
if(OX_BUILD_FUZZERS)
	add_compile_options(-fsanitize=fuzzer-no-link)
	add_link_options(-fsanitize=fuzzer-no-link)
endif()

# ccache (Arch §3.2, D110): opt-in, ccache only, launched through "cmake -E env" with absolute paths inside the
# repository, because Ninja runs the launcher in <build>/. The launcher sets the cache, temporary and configuration
# locations (CCACHE_DIR, CCACHE_TEMPDIR, CCACHE_CONFIGPATH) and unsets every CCACHE_* variable that names another place
# to write, so no build-time environment redirects ccache; configure refuses those variables and a Ccache.conf that
# names such a place, and proves with "ccache -k" that ccache uses exactly the repository's cache and temporary
# directories and Ccache.conf's sloppiness. The user's own cache and configuration are never read or written.
set(OX_CCACHE_REDIRECTING_VARIABLES
	CCACHE_REMOTE_STORAGE CCACHE_SECONDARY_STORAGE CCACHE_LOGFILE CCACHE_STATSLOG CCACHE_DEBUGDIR)

function(_ox_split_sloppiness value outVariable)
	string(REGEX REPLACE "[ \t,]+" ";" items "${value}")
	list(REMOVE_ITEM items "")
	list(SORT items)
	set(${outVariable} "${items}" PARENT_SCOPE)
endfunction()

function(_ox_query_ccache executable environment key outVariable)
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -E env ${environment} "${executable}" -k "${key}"
		RESULT_VARIABLE result
		OUTPUT_VARIABLE output
		ERROR_VARIABLE error
		OUTPUT_STRIP_TRAILING_WHITESPACE)
	if(NOT result EQUAL 0)
		message(FATAL_ERROR "\"${executable} -k ${key}\" failed with ${result}; OX_USE_CCACHE needs a ccache that "
			"supports -k (--get-config). ccache said: ${error}")
	endif()
	set(${outVariable} "${output}" PARENT_SCOPE)
endfunction()

if(OX_USE_CCACHE)
	find_program(OX_CCACHE_EXECUTABLE NAMES ccache DOC "ccache executable for OX_USE_CCACHE")
	if(NOT OX_CCACHE_EXECUTABLE)
		message(FATAL_ERROR "OX_USE_CCACHE is ON, but ccache was not found on PATH. Install ccache (sccache is not "
			"supported, Arch §3.2) or configure with -DOX_USE_CCACHE=OFF.")
	endif()
	set(oxCcacheDirectory "${CMAKE_SOURCE_DIR}/.cache/ccache")
	set(oxCcacheTemporaryDirectory "${oxCcacheDirectory}/tmp")
	set(oxCcacheConfiguration "${CMAKE_SOURCE_DIR}/Scripts/Ccache.conf")
	set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${oxCcacheConfiguration}")

	# Without CCACHE_TEMPDIR, ccache writes its temporary files to $XDG_RUNTIME_DIR/ccache-tmp; the variables below
	# would send logs, statistics, debug files or cache entries elsewhere, and environment variables override
	# Ccache.conf.
	set(oxCcacheEnvironment "")
	foreach(oxVariable IN LISTS OX_CCACHE_REDIRECTING_VARIABLES)
		if(DEFINED ENV{${oxVariable}})
			message(FATAL_ERROR "${oxVariable} is set in the environment; it would send ccache's output to a place the "
				"build does not control, possibly outside the repository (Arch D110). Unset it or configure with "
				"-DOX_USE_CCACHE=OFF.")
		endif()
		list(APPEND oxCcacheEnvironment "--unset=${oxVariable}")
	endforeach()
	list(APPEND oxCcacheEnvironment "CCACHE_DIR=${oxCcacheDirectory}" "CCACHE_TEMPDIR=${oxCcacheTemporaryDirectory}"
		"CCACHE_CONFIGPATH=${oxCcacheConfiguration}")
	file(STRINGS "${oxCcacheConfiguration}" oxLocationLines
		REGEX "^[ \t]*(cache_dir|temporary_dir|log_file|stats_log|debug_dir|remote_storage|secondary_storage)[ \t]*=")
	if(oxLocationLines)
		message(FATAL_ERROR "${oxCcacheConfiguration} must not set a location (cache_dir, temporary_dir, log_file, "
			"stats_log, debug_dir, remote_storage, secondary_storage): the build sets the cache and temporary "
			"directories itself and writes nothing else (Arch D110).")
	endif()

	file(STRINGS "${oxCcacheConfiguration}" oxSloppinessLines REGEX "^[ \t]*sloppiness[ \t]*=")
	list(LENGTH oxSloppinessLines oxSloppinessLineCount)
	if(NOT oxSloppinessLineCount EQUAL 1)
		message(FATAL_ERROR "${oxCcacheConfiguration} must set sloppiness exactly once.")
	endif()
	string(REGEX REPLACE "^[ \t]*sloppiness[ \t]*=" "" oxExpectedSloppiness "${oxSloppinessLines}")
	_ox_split_sloppiness("${oxExpectedSloppiness}" oxExpectedSloppiness)

	foreach(oxKey IN ITEMS cache_dir temporary_dir)
		if(oxKey STREQUAL "cache_dir")
			set(oxExpectedDirectory "${oxCcacheDirectory}")
		else()
			set(oxExpectedDirectory "${oxCcacheTemporaryDirectory}")
		endif()
		_ox_query_ccache("${OX_CCACHE_EXECUTABLE}" "${oxCcacheEnvironment}" ${oxKey} oxReportedDirectory)
		cmake_path(SET oxReportedDirectoryNormal NORMALIZE "${oxReportedDirectory}")
		cmake_path(SET oxExpectedDirectoryNormal NORMALIZE "${oxExpectedDirectory}")
		if(NOT oxReportedDirectoryNormal STREQUAL oxExpectedDirectoryNormal)
			message(FATAL_ERROR "ccache reports ${oxKey} \"${oxReportedDirectory}\", not \"${oxExpectedDirectory}\", "
				"although the launcher sets CCACHE_DIR, CCACHE_TEMPDIR and CCACHE_CONFIGPATH (Arch D110). Use a ccache "
				"that honours them or configure with -DOX_USE_CCACHE=OFF.")
		endif()
	endforeach()
	_ox_query_ccache("${OX_CCACHE_EXECUTABLE}" "${oxCcacheEnvironment}" sloppiness oxReportedSloppiness)
	_ox_split_sloppiness("${oxReportedSloppiness}" oxReportedSloppinessItems)
	if(NOT oxReportedSloppinessItems STREQUAL oxExpectedSloppiness)
		list(JOIN oxExpectedSloppiness "," oxExpectedSloppinessText)
		message(FATAL_ERROR "ccache reports sloppiness \"${oxReportedSloppiness}\", but ${oxCcacheConfiguration} "
			"sets \"${oxExpectedSloppinessText}\": a CCACHE_* environment variable overrides the repository's "
			"configuration (Arch D110). Unset it or configure with -DOX_USE_CCACHE=OFF.")
	endif()

	set(CMAKE_C_COMPILER_LAUNCHER "${CMAKE_COMMAND}" -E env ${oxCcacheEnvironment} "${OX_CCACHE_EXECUTABLE}")
	set(CMAKE_CXX_COMPILER_LAUNCHER "${CMAKE_COMMAND}" -E env ${oxCcacheEnvironment} "${OX_CCACHE_EXECUTABLE}")
	# CMake does not add Clang's PCH timestamp switch, without which ccache cannot reuse precompiled headers.
	if(CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
		add_compile_options("SHELL:-Xclang -fno-pch-timestamp")
	endif()
	message(STATUS "ccache: ${OX_CCACHE_EXECUTABLE} with ${oxCcacheDirectory} (temporary files in "
		"${oxCcacheTemporaryDirectory}) and ${oxCcacheConfiguration}")
endif()

# Linker (Arch §3.2, D83): AUTO links Clang builds with lld when it is found, detected at every configure; GCC keeps
# GNU ld, which links GCC's slim LTO objects (lld cannot) and reports static-library order bugs like the release
# container does.
set(oxLinkWithLld OFF)
if(NOT OX_USE_LLD STREQUAL "OFF")
	if(MSVC)
		if(OX_USE_LLD STREQUAL "ON")
			message(FATAL_ERROR "OX_USE_LLD=ON applies to GCC and Clang builds; MSVC links with link.exe.")
		endif()
	elseif(OX_USE_LLD STREQUAL "ON" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
		if(OX_USE_LLD STREQUAL "ON" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND OX_DIST)
			message(FATAL_ERROR "OX_USE_LLD=ON cannot link GCC's link-time-optimized Dist objects (Arch D83); use "
				"OX_USE_LLD=AUTO or OFF, which link GCC builds with GNU ld.")
		endif()
		include(CheckLinkerFlag)
		unset(OX_LINKER_SUPPORTS_LLD CACHE)
		check_linker_flag(CXX "-fuse-ld=lld" OX_LINKER_SUPPORTS_LLD)
		if(OX_LINKER_SUPPORTS_LLD)
			set(oxLinkWithLld ON)
		elseif(OX_USE_LLD STREQUAL "ON")
			message(FATAL_ERROR "OX_USE_LLD is ON, but the compiler cannot link with -fuse-ld=lld; install lld or use "
				"OX_USE_LLD=AUTO.")
		endif()
	endif()
endif()
if(oxLinkWithLld)
	add_link_options(-fuse-ld=lld)
	message(STATUS "Linker: lld (OX_USE_LLD=${OX_USE_LLD})")
elseif(NOT MSVC)
	message(STATUS "Linker: the compiler's default (OX_USE_LLD=${OX_USE_LLD})")
endif()

# Link-time optimization for Dist, vendor code included (Arch §3.2, Assets §5.4).
if(OX_DIST)
	# Static libraries of GCC's and LLVM Clang's LTO objects need the compiler's own archiver and ranlib (gcc-ar and
	# gcc-ranlib, llvm-ar and llvm-ranlib), which CMake looks up next to the compiler; MSVC's lib and Apple's ar and
	# ranlib read LTO objects themselves, so CMake looks up no wrapper for them.
	if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
		foreach(oxLanguage IN ITEMS C CXX)
			if(NOT CMAKE_${oxLanguage}_COMPILER_AR OR NOT CMAKE_${oxLanguage}_COMPILER_RANLIB)
				message(FATAL_ERROR "OX_DIST needs link-time optimization, and its static libraries need the "
					"compiler's archiver and ranlib (gcc-ar and gcc-ranlib for GCC, llvm-ar and llvm-ranlib for "
					"Clang), which were not found next to ${CMAKE_${oxLanguage}_COMPILER}. Install them (for Clang, "
					"the LLVM tools of the same version).")
			endif()
		endforeach()
	endif()
	include(CheckIPOSupported)
	block(SCOPE_FOR VARIABLES PROPAGATE oxIpoSupported oxIpoOutput)
		# The check's test project ignores add_link_options() but takes the language flags, so it links with lld
		# exactly when the build does.
		if(oxLinkWithLld)
			string(APPEND CMAKE_C_FLAGS " -fuse-ld=lld")
			string(APPEND CMAKE_CXX_FLAGS " -fuse-ld=lld")
		endif()
		check_ipo_supported(RESULT oxIpoSupported OUTPUT oxIpoOutput LANGUAGES C CXX)
	endblock()
	if(NOT oxIpoSupported)
		message(FATAL_ERROR "OX_DIST needs link-time optimization, which this toolchain does not support: "
			"${oxIpoOutput}")
	endif()
	set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()

# <build>/Generated/Acronyms.inc (Arch D87, Core.md §2.6): one string literal per acronym of Scripts/Acronyms.json,
# each followed by a comma, for Core's reflected-name assertion. Read with the strictness of every Onyx document; an
# edit of the list reconfigures the build.
function(_ox_generate_acronyms_include)
	set(source "${CMAKE_SOURCE_DIR}/Scripts/Acronyms.json")
	set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
	file(READ "${source}" json)
	string(JSON memberCount ERROR_VARIABLE error LENGTH "${json}")
	if(error)
		message(FATAL_ERROR "${source} is not valid JSON: ${error}")
	endif()
	math(EXPR lastMember "${memberCount} - 1")
	foreach(index RANGE ${lastMember})
		string(JSON key MEMBER "${json}" ${index})
		if(NOT key MATCHES "^(Acronyms|FormatVersion|Type)$")
			message(FATAL_ERROR "${source}: unknown key \"${key}\" (an Acronyms document has Acronyms, FormatVersion "
				"and Type).")
		endif()
	endforeach()
	string(JSON type ERROR_VARIABLE error GET "${json}" Type)
	if(error OR NOT type STREQUAL "Acronyms")
		message(FATAL_ERROR "${source}: Type must be \"Acronyms\".")
	endif()
	string(JSON formatVersion ERROR_VARIABLE error GET "${json}" FormatVersion)
	if(error OR NOT formatVersion STREQUAL "1")
		message(FATAL_ERROR "${source}: FormatVersion must be 1.")
	endif()
	string(JSON listType ERROR_VARIABLE error TYPE "${json}" Acronyms)
	if(error OR NOT listType STREQUAL "ARRAY")
		message(FATAL_ERROR "${source}: Acronyms must be an array of strings.")
	endif()
	string(JSON acronymCount LENGTH "${json}" Acronyms)
	if(acronymCount EQUAL 0)
		message(FATAL_ERROR "${source}: Acronyms is empty.")
	endif()

	set(content "// Generated by cmake/OnyxCompilerSettings.cmake from Scripts/Acronyms.json (Arch D87); ")
	string(APPEND content "do not edit.\n")
	string(APPEND content "// One string literal per acronym, each followed by a comma, for an array initializer.\n")
	set(acronyms "")
	math(EXPR lastAcronym "${acronymCount} - 1")
	foreach(index RANGE ${lastAcronym})
		string(JSON elementType TYPE "${json}" Acronyms ${index})
		string(JSON acronym GET "${json}" Acronyms ${index})
		if(NOT elementType STREQUAL "STRING" OR NOT acronym MATCHES "^[A-Z][A-Z0-9]*$")
			message(FATAL_ERROR "${source}: Acronyms/${index} must be an upper-case acronym such as \"GPU\" or "
				"\"SHA\".")
		endif()
		if(acronym IN_LIST acronyms)
			message(FATAL_ERROR "${source}: \"${acronym}\" is listed twice.")
		endif()
		list(APPEND acronyms "${acronym}")
		string(APPEND content "\"${acronym}\",\n")
	endforeach()
	_ox_write_if_changed("${OX_GENERATED_DIRECTORY}/Acronyms.inc" "${content}")
endfunction()

_ox_generate_acronyms_include()

# Turns a path relative to CMAKE_CURRENT_SOURCE_DIR into an absolute, normalized one.
function(_ox_absolute_path path outVariable)
	cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE OUTPUT_VARIABLE absolute)
	set(${outVariable} "${absolute}" PARENT_SCOPE)
endfunction()

# ox_filter_platform_sources(<listVariable>) (Arch D88): keeps the platform-neutral files of the list and those of the
# operating systems being built for. A file is platform-specific when a directory of its repository-relative path is
# an OS word (Platform/Linux/, Platform/Posix/) or when its name ends with one (VulkanLoaderMacOS.cpp); the OS words
# are Linux, Windows, MacOS and Posix (Linux and macOS). A file with several markers needs all of them active. This is
# the only place that selects platform sources; Scripts/CheckFiles.py rule F16 rejects other platform-named files.
function(ox_filter_platform_sources listVariable)
	if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
		set(activeSystems Windows)
	elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
		set(activeSystems MacOS Posix)
	else()
		set(activeSystems Linux Posix)
	endif()
	set(keptSources "")
	foreach(source IN LISTS ${listVariable})
		set(relativeSource "${source}")
		cmake_path(IS_ABSOLUTE relativeSource isAbsolute)
		if(isAbsolute)
			cmake_path(IS_PREFIX CMAKE_SOURCE_DIR "${source}" NORMALIZE isInRepository)
			if(isInRepository)
				cmake_path(RELATIVE_PATH relativeSource BASE_DIRECTORY "${CMAKE_SOURCE_DIR}")
			endif()
		endif()
		cmake_path(GET relativeSource PARENT_PATH directory)
		cmake_path(GET relativeSource STEM LAST_ONLY stem)
		string(REPLACE "/" ";" markers "${directory}")
		list(FILTER markers INCLUDE REGEX "^(Linux|Windows|MacOS|Posix)$")
		if(stem MATCHES "(Linux|Windows|MacOS|Posix)$")
			list(APPEND markers "${CMAKE_MATCH_1}")
		endif()
		set(keep TRUE)
		foreach(marker IN LISTS markers)
			if(NOT marker IN_LIST activeSystems)
				set(keep FALSE)
			endif()
		endforeach()
		if(keep)
			list(APPEND keptSources "${source}")
		endif()
	endforeach()
	set(${listVariable} "${keptSources}" PARENT_SCOPE)
endfunction()

# Collects a target's files: SOURCE_DIRS globbed recursively and SOURCE_GLOBS without recursion (every *.cpp and *.h,
# CONFIGURE_DEPENDS, so a new file reconfigures the build, Arch §2), minus EXCLUDE, through the platform filter; then
# SOURCES as given.
function(_ox_collect_sources outVariable)
	cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCE_DIRS;SOURCE_GLOBS;SOURCES;EXCLUDE")
	set(recursiveExpressions "")
	foreach(directory IN LISTS arg_SOURCE_DIRS)
		_ox_absolute_path("${directory}" directory)
		foreach(extension IN LISTS OX_SOURCE_EXTENSIONS)
			list(APPEND recursiveExpressions "${directory}/*.${extension}")
		endforeach()
	endforeach()
	set(expressions "")
	foreach(expression IN LISTS arg_SOURCE_GLOBS)
		_ox_absolute_path("${expression}" expression)
		list(APPEND expressions "${expression}")
	endforeach()
	set(globbed "")
	if(recursiveExpressions)
		file(GLOB_RECURSE globbed LIST_DIRECTORIES false CONFIGURE_DEPENDS ${recursiveExpressions})
	endif()
	if(expressions)
		file(GLOB flatGlobbed LIST_DIRECTORIES false CONFIGURE_DEPENDS ${expressions})
		list(APPEND globbed ${flatGlobbed})
	endif()
	foreach(excluded IN LISTS arg_EXCLUDE)
		_ox_absolute_path("${excluded}" excluded)
		list(REMOVE_ITEM globbed "${excluded}")
	endforeach()
	ox_filter_platform_sources(globbed)
	set(explicitSources "")
	foreach(source IN LISTS arg_SOURCES)
		_ox_absolute_path("${source}" source)
		list(APPEND explicitSources "${source}")
	endforeach()
	set(sources ${globbed} ${explicitSources})
	list(REMOVE_DUPLICATES sources)
	set(${outVariable} "${sources}" PARENT_SCOPE)
endfunction()

# Placeholders (Arch D109): while a target has no compiled source, it compiles a generated
# <build>/Generated/Placeholders/<Target>.cpp, an empty translation unit for a library and, for an executable, a main
# that reports "<Target> is not built yet" and exits 3. A stale placeholder is removed once real sources exist.
function(_ox_add_placeholder_if_needed target kind sourcesVariable)
	set(placeholder "${OX_GENERATED_DIRECTORY}/Placeholders/${target}.cpp")
	set(compiledSources ${${sourcesVariable}})
	list(FILTER compiledSources INCLUDE REGEX "\\.(c|cpp)$")
	if(compiledSources)
		file(REMOVE "${placeholder}")
		return()
	endif()
	set(content "// Generated by cmake/OnyxCompilerSettings.cmake (Arch D109): the placeholder of ${target}, compiled ")
	string(APPEND content "while the\n// target has no source of its own. Do not edit.\n")
	if(kind STREQUAL "EXECUTABLE")
		string(APPEND content "#include <cstdio>\n\nint main()\n{\n\tstd::fputs(\"${target} is not built yet\\n\", ")
		string(APPEND content "stderr);\n\treturn 3;\n}\n")
	endif()
	_ox_write_if_changed("${placeholder}" "${content}")
	list(APPEND ${sourcesVariable} "${placeholder}")
	set(${sourcesVariable} "${${sourcesVariable}}" PARENT_SCOPE)
endfunction()

# Settings shared by every Onyx target: the Onyx warning set as errors (never on vendor targets, Arch §3.1), the Onyx
# definitions (Arch §3.2), the include root and, for Onyx-dependent targets, the precompiled header oxpch.h.
function(_ox_apply_target_settings target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "PRECOMPILED_HEADER" "INCLUDE_ROOT;INCLUDE_SCOPE" "")
	target_link_libraries(${target} PRIVATE OnyxWarnings)
	set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
	target_compile_definitions(${target} PRIVATE ${OX_COMPILE_DEFINITIONS})
	if(arg_INCLUDE_ROOT)
		_ox_absolute_path("${arg_INCLUDE_ROOT}" includeRoot)
		target_include_directories(${target} ${arg_INCLUDE_SCOPE} "${includeRoot}")
	endif()
	if(arg_PRECOMPILED_HEADER)
		target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${OX_PRECOMPILED_HEADER}>")
	endif()
endfunction()

# ox_add_library(<Target> STATIC|OBJECT [sources] [INCLUDE_ROOT <directory>] [PRECOMPILED_HEADER]): an Onyx library
# from globbed sources, with the placeholder while it has none; INCLUDE_ROOT is PUBLIC.
function(ox_add_library target type)
	if(NOT type MATCHES "^(STATIC|OBJECT)$")
		message(FATAL_ERROR "ox_add_library(${target} ${type}): the type must be STATIC or OBJECT.")
	endif()
	cmake_parse_arguments(PARSE_ARGV 2 arg "PRECOMPILED_HEADER" "INCLUDE_ROOT"
		"SOURCE_DIRS;SOURCE_GLOBS;SOURCES;EXCLUDE")
	if(arg_UNPARSED_ARGUMENTS)
		message(FATAL_ERROR "ox_add_library(${target}): unknown arguments ${arg_UNPARSED_ARGUMENTS}.")
	endif()
	_ox_collect_sources(sources SOURCE_DIRS ${arg_SOURCE_DIRS} SOURCE_GLOBS ${arg_SOURCE_GLOBS}
		SOURCES ${arg_SOURCES} EXCLUDE ${arg_EXCLUDE})
	_ox_add_placeholder_if_needed(${target} LIBRARY sources)
	add_library(${target} ${type} ${sources})
	set(settings INCLUDE_SCOPE PUBLIC)
	if(arg_INCLUDE_ROOT)
		list(APPEND settings INCLUDE_ROOT "${arg_INCLUDE_ROOT}")
	endif()
	if(arg_PRECOMPILED_HEADER)
		list(APPEND settings PRECOMPILED_HEADER)
	endif()
	_ox_apply_target_settings(${target} ${settings})
endfunction()

# ox_add_executable(<Target> [HOST_TOOL] [WIN32] [sources] [INCLUDE_ROOT <directory>] [PRECOMPILED_HEADER]): an Onyx
# executable from globbed sources (the placeholder main while it has none), configured by ox_configure_executable.
# HOST_TOOL marks a build tool (OnyxShaderCompiler, OnyxCooker, OnyxSanitizerProbe); WIN32 makes a Windows GUI
# executable that still enters through main. INCLUDE_ROOT is PRIVATE.
function(ox_add_executable target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "HOST_TOOL;WIN32;PRECOMPILED_HEADER" "INCLUDE_ROOT"
		"SOURCE_DIRS;SOURCE_GLOBS;SOURCES;EXCLUDE")
	if(arg_UNPARSED_ARGUMENTS)
		message(FATAL_ERROR "ox_add_executable(${target}): unknown arguments ${arg_UNPARSED_ARGUMENTS}.")
	endif()
	_ox_collect_sources(sources SOURCE_DIRS ${arg_SOURCE_DIRS} SOURCE_GLOBS ${arg_SOURCE_GLOBS}
		SOURCES ${arg_SOURCES} EXCLUDE ${arg_EXCLUDE})
	_ox_add_placeholder_if_needed(${target} EXECUTABLE sources)
	add_executable(${target} ${sources})
	if(arg_WIN32 AND WIN32)
		set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON)
		if(MSVC)
			target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
		endif()
	endif()
	set(settings INCLUDE_SCOPE PRIVATE)
	if(arg_INCLUDE_ROOT)
		list(APPEND settings INCLUDE_ROOT "${arg_INCLUDE_ROOT}")
	endif()
	if(arg_PRECOMPILED_HEADER)
		list(APPEND settings PRECOMPILED_HEADER)
	endif()
	_ox_apply_target_settings(${target} ${settings})
	if(arg_HOST_TOOL)
		ox_configure_executable(${target} HOST_TOOL)
	else()
		ox_configure_executable(${target})
	endif()
endfunction()

# ox_configure_executable(<Target> [HOST_TOOL]) (Arch §3.1): the one setup of every Onyx executable, called exactly
# once per executable (ox_add_executable and ox_add_test_executable call it).
# - Windows: embeds cmake/Windows/Onyx.manifest (UTF-8 active code page, longPathAware, Windows 10 and 11).
# - An 8 MiB main-thread stack, because Lua recursion plus nested script callbacks can exceed Windows' 1 MiB default:
#   /STACK on Windows and -stack_size on macOS (its default, made explicit). On Linux the main-thread stack is the
#   process's RLIMIT_STACK (8 MiB by default), which no ELF linker option sets.
# - Sanitizer presets: links Vendor/Integration/SanitizerDefaults.cpp, the compiled-in default options and suppressions
#   (Arch D98); HOST_TOOL executables get the variant with detect_leaks=0.
# - macOS: WP 5.0's amendment adds the ox_copy_moltenvk(<Target>) call for executables that are not host tools
#   (Arch D100).
function(ox_configure_executable target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "HOST_TOOL" "" "")
	if(arg_UNPARSED_ARGUMENTS)
		message(FATAL_ERROR "ox_configure_executable(${target}): unknown arguments ${arg_UNPARSED_ARGUMENTS}.")
	endif()
	get_target_property(type ${target} TYPE)
	if(NOT type STREQUAL "EXECUTABLE")
		message(FATAL_ERROR "ox_configure_executable(${target}): ${target} is a ${type}, not an executable.")
	endif()
	get_target_property(isConfigured ${target} OX_CONFIGURED_EXECUTABLE)
	if(isConfigured)
		message(FATAL_ERROR "ox_configure_executable(${target}) was already called for this executable.")
	endif()
	if(arg_HOST_TOOL)
		set(isHostTool TRUE)
	else()
		set(isHostTool FALSE)
	endif()
	set_target_properties(${target} PROPERTIES OX_CONFIGURED_EXECUTABLE TRUE OX_HOST_TOOL ${isHostTool})

	if(WIN32)
		target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/cmake/Windows/Onyx.manifest")
	endif()

	if(MSVC)
		target_link_options(${target} PRIVATE /STACK:8388608)
	elseif(APPLE)
		target_link_options(${target} PRIVATE "LINKER:-stack_size,0x800000")
	endif()

	if(NOT OX_SANITIZE STREQUAL "")
		if(isHostTool)
			target_link_libraries(${target} PRIVATE OnyxSanitizerDefaultsHostTool)
		else()
			target_link_libraries(${target} PRIVATE OnyxSanitizerDefaults)
		endif()
	endif()
endfunction()

# ox_add_build_info(<Target>) (Arch D40, §3.2): the OnyxBuildInfo target runs cmake/OnyxBuildId.cmake at every build;
# it rewrites <build>/Generated/BuildInfo.inc only when the build ID, the version or the configuration changes. The
# target builds after it and includes the generated directory.
function(ox_add_build_info target)
	if(NOT TARGET OnyxBuildInfo)
		find_package(Git QUIET)
		if(Git_FOUND)
			set(gitExecutable "${GIT_EXECUTABLE}")
		else()
			set(gitExecutable "")
			if(OX_BUILD_ID STREQUAL "")
				message(STATUS "git was not found: the build ID is \"unknown\" (Arch D40).")
			endif()
		endif()
		set(buildInfoFile "${OX_GENERATED_DIRECTORY}/BuildInfo.inc")
		add_custom_target(OnyxBuildInfo
			COMMAND "${CMAKE_COMMAND}"
				"-DOX_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
				"-DOX_OUTPUT_FILE=${buildInfoFile}"
				"-DOX_GIT_EXECUTABLE=${gitExecutable}"
				"-DOX_BUILD_ID_OVERRIDE=${OX_BUILD_ID}"
				"-DOX_VERSION=${PROJECT_VERSION}"
				"-DOX_CONFIGURATION=${OX_CONFIGURATION}"
				-P "${CMAKE_SOURCE_DIR}/cmake/OnyxBuildId.cmake"
			BYPRODUCTS "${buildInfoFile}"
			COMMENT "Checking the build ID"
			VERBATIM)
	endif()
	add_dependencies(${target} OnyxBuildInfo)
	target_include_directories(${target} PRIVATE "${OX_GENERATED_DIRECTORY}")
endfunction()
