# "Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2" (docs/Design/Testing.md §9.6; docs/Architecture.md
# D99). sol2 includes <lua/lua.h> whenever __has_include finds one, and CPATH directories precede every -isystem
# directory, so only the plain -I of OnyxLuaHeaders' generated forwarding headers keeps a host Lua away from sol2. This
# script reads OnyxVendorSmoke's own compile command from the build's compile_commands.json and first checks that it
# passes the forwarding headers' directory as a plain -I and the vendored Lua/src directory not at all: OnyxLua keeps
# that directory PRIVATE, so a consumer reaches Lua only as <lua/...> and a stray <lua.h> finds no vendored header.
# It then writes a fake host Lua 5.4.8 into its scratch directory: lua/{lua.h,lauxlib.h,lualib.h}, system headers that
# include the vendored ones, so the fake differs only in LUA_VERSION_RELEASE_NUM, 50408, and compiles
# Tests/Vendor/VendorSmoke.cpp with that command and the fake directory
#   1. on CPATH, and 2. as an -isystem directory ahead of every other: both compiles must succeed, so the forwarding
#      headers won and VendorSmoke.cpp's static_assert(LUA_VERSION_RELEASE_NUM == 50409) after <sol/sol.hpp> held;
#   3. on CPATH, and 4. as -isystem, each without the forwarding headers' -I: both must fail at that static_assert, so
#      the compiler does see the fake in both places and steps 1 and 2 prove the forwarding headers.
# The compiles write their objects into the scratch directory, never into the build directory, and run without the
# caller's CPATH, C_INCLUDE_PATH, CPLUS_INCLUDE_PATH and OBJC_INCLUDE_PATH. On success the scratch directory is removed;
# on failure it stays for inspection and the message names it.
#
#   cmake -DOX_COMPILE_COMMANDS=<build>/compile_commands.json -DOX_SOURCE=<repository>/Tests/Vendor/VendorSmoke.cpp
#         -DOX_LUA_INCLUDE_DIRECTORY=<the include directory of OnyxLuaHeaders>
#         -DOX_VENDORED_LUA_DIRECTORY=<repository>/Vendor/Lua/src -DOX_SCRATCH_DIRECTORY=<empty or missing directory>
#         -P HostLuaHeaders.cmake
cmake_minimum_required(VERSION 3.28)

foreach(oxRequired IN ITEMS OX_COMPILE_COMMANDS OX_SOURCE OX_LUA_INCLUDE_DIRECTORY OX_VENDORED_LUA_DIRECTORY
		OX_SCRATCH_DIRECTORY)
	if("${${oxRequired}}" STREQUAL "")
		message(FATAL_ERROR "HostLuaHeaders.cmake needs -D${oxRequired}=<value>.")
	endif()
endforeach()

# The static_assert message of VendorSmoke.cpp that a version mismatch prints.
set(oxAssertionMessage "sol2 was compiled against a Lua other than the vendored 5.4.9")
set(oxFakeDirectory "${OX_SCRATCH_DIRECTORY}/HostLua")

file(REMOVE_RECURSE "${OX_SCRATCH_DIRECTORY}")
file(MAKE_DIRECTORY "${oxFakeDirectory}/lua")

# Fails the test with what went wrong, the arguments joined as they are (compiler output keeps its semicolons), and
# names the kept scratch directory.
function(_ox_fail)
	set(text "")
	math(EXPR lastArgument "${ARGC} - 1")
	foreach(argumentIndex RANGE ${lastArgument})
		string(APPEND text "${ARGV${argumentIndex}}")
	endforeach()
	message(FATAL_ERROR "${text}\nThe scratch directory stays in ${OX_SCRATCH_DIRECTORY}.")
endfunction()

# 0. OnyxVendorSmoke's compile command. CMake writes each compile_commands.json entry as an object whose braces start
# their own lines, and a JSON string holds no raw newline, so the object around the source's "file" member is cut out
# and only it is parsed.
if(NOT EXISTS "${OX_COMPILE_COMMANDS}")
	_ox_fail("${OX_COMPILE_COMMANDS} does not exist; OnyxVendorSmoke exports its compile command, so configure the "
		"build again.")
endif()
file(READ "${OX_COMPILE_COMMANDS}" oxDatabase)
string(REPLACE "\\" "\\\\" oxEscapedSource "${OX_SOURCE}")
string(REPLACE "\"" "\\\"" oxEscapedSource "${oxEscapedSource}")
string(FIND "${oxDatabase}" "\"file\": \"${oxEscapedSource}\"" oxFilePosition)
if(oxFilePosition EQUAL -1)
	_ox_fail("${OX_COMPILE_COMMANDS} has no entry for ${OX_SOURCE}.")
endif()
string(SUBSTRING "${oxDatabase}" 0 ${oxFilePosition} oxBefore)
string(FIND "${oxBefore}" "\n{" oxObjectStart REVERSE)
string(SUBSTRING "${oxDatabase}" ${oxFilePosition} -1 oxAfter)
string(FIND "${oxAfter}" "\n}" oxObjectEnd)
if(oxObjectStart EQUAL -1 OR oxObjectEnd EQUAL -1)
	_ox_fail("${OX_COMPILE_COMMANDS} does not have the layout CMake writes: no object braces around ${OX_SOURCE}.")
endif()
math(EXPR oxObjectStart "${oxObjectStart} + 1")
math(EXPR oxObjectLength "${oxFilePosition} - ${oxObjectStart} + ${oxObjectEnd} + 2")
string(SUBSTRING "${oxDatabase}" ${oxObjectStart} ${oxObjectLength} oxEntry)
string(JSON oxDirectory ERROR_VARIABLE oxJSONError GET "${oxEntry}" directory)
if(NOT oxJSONError)
	string(JSON oxCommand ERROR_VARIABLE oxJSONError GET "${oxEntry}" command)
endif()
if(oxJSONError)
	_ox_fail("The compile_commands.json entry of ${OX_SOURCE} has no directory and command: ${oxJSONError}\n${oxEntry}")
endif()
separate_arguments(oxArguments UNIX_COMMAND "${oxCommand}")

# A directory of the compile command as an absolute, normalized path without a trailing separator, so two spellings of
# one directory compare equal; a relative one is relative to the command's working directory.
function(_ox_get_command_directory directory outVariable)
	cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${oxDirectory}" NORMALIZE)
	string(REGEX REPLACE "(.)/+$" "\\1" directory "${directory}")
	set(${outVariable} "${directory}" PARENT_SCOPE)
endfunction()
_ox_get_command_directory("${OX_VENDORED_LUA_DIRECTORY}" oxVendoredLuaDirectory)

# The command with its object written to the scratch directory, and the positions of the forwarding headers' include
# directory, which must be a plain -I, never a system one (Arch D99). No include option (-I, -isystem, -idirafter,
# -iquote; joined to its directory or before it) may name the vendored Lua/src directory, which OnyxLua keeps PRIVATE.
set(oxCompileArguments "")
set(oxForwardingIndices "")
set(oxNextIsOutput FALSE)
set(oxPrevious "")
foreach(oxArgument IN LISTS oxArguments)
	list(LENGTH oxCompileArguments oxIndex)
	if(oxArgument MATCHES "^@")
		_ox_fail("The compile command of ${OX_SOURCE} uses the response file ${oxArgument}, which this test cannot "
			"read:\n${oxCommand}")
	endif()
	if(oxNextIsOutput)
		set(oxArgument "${OX_SCRATCH_DIRECTORY}/VendorSmoke.o")
		set(oxNextIsOutput FALSE)
	elseif(oxArgument STREQUAL "-o")
		set(oxNextIsOutput TRUE)
	endif()
	if(oxArgument STREQUAL "-I${OX_LUA_INCLUDE_DIRECTORY}")
		list(APPEND oxForwardingIndices ${oxIndex})
	elseif(oxArgument STREQUAL OX_LUA_INCLUDE_DIRECTORY)
		if(oxPrevious STREQUAL "-I")
			math(EXPR oxOptionIndex "${oxIndex} - 1")
			list(APPEND oxForwardingIndices ${oxOptionIndex} ${oxIndex})
		else()
			_ox_fail("The compile command of ${OX_SOURCE} passes ${OX_LUA_INCLUDE_DIRECTORY} after \"${oxPrevious}\", "
				"not as a plain -I: OnyxLuaHeaders must stay a non-SYSTEM INTERFACE target (Arch D99).\n${oxCommand}")
		endif()
	elseif(oxArgument MATCHES "^-(isystem|idirafter)(.+)$" AND CMAKE_MATCH_2 STREQUAL OX_LUA_INCLUDE_DIRECTORY)
		_ox_fail("The compile command of ${OX_SOURCE} passes ${OX_LUA_INCLUDE_DIRECTORY} as \"${oxArgument}\", not as "
			"a plain -I: OnyxLuaHeaders must stay a non-SYSTEM INTERFACE target (Arch D99).\n${oxCommand}")
	endif()
	set(oxIncludeDirectory "")
	if(oxPrevious MATCHES "^-(I|isystem|idirafter|iquote)$")
		set(oxIncludeDirectory "${oxArgument}")
		set(oxIncludeOption "${oxPrevious} ${oxArgument}")
	elseif(oxArgument MATCHES "^-(I|isystem|idirafter|iquote)(.+)$")
		set(oxIncludeDirectory "${CMAKE_MATCH_2}")
		set(oxIncludeOption "${oxArgument}")
	endif()
	if(NOT oxIncludeDirectory STREQUAL "")
		_ox_get_command_directory("${oxIncludeDirectory}" oxIncludeDirectory)
		if(oxIncludeDirectory STREQUAL oxVendoredLuaDirectory)
			_ox_fail("The compile command of ${OX_SOURCE} has the vendored Lua headers' directory as an include "
				"directory (\"${oxIncludeOption}\"): OnyxLua must keep ${OX_VENDORED_LUA_DIRECTORY} PRIVATE, so "
				"consumers reach Lua only as <lua/...> through OnyxLuaHeaders (Arch D99).\n${oxCommand}")
		endif()
	endif()
	list(APPEND oxCompileArguments "${oxArgument}")
	set(oxPrevious "${oxArgument}")
endforeach()
if(NOT oxForwardingIndices)
	_ox_fail("The compile command of ${OX_SOURCE} lacks \"-I${OX_LUA_INCLUDE_DIRECTORY}\", the forwarding headers of "
		"OnyxLuaHeaders (Arch D99):\n${oxCommand}")
endif()
if(NOT "${OX_SCRATCH_DIRECTORY}/VendorSmoke.o" IN_LIST oxCompileArguments)
	_ox_fail("The compile command of ${OX_SOURCE} names no object file after -o:\n${oxCommand}")
endif()
set(oxWithoutForwarding "${oxCompileArguments}")
list(REMOVE_AT oxWithoutForwarding ${oxForwardingIndices})

# The fake host Lua: system headers, as an installed Lua's are, so the only difference the compiler sees is the
# release number.
foreach(oxHeader IN ITEMS lua.h lauxlib.h lualib.h)
	set(oxContent "// A fake host Lua 5.4.8 written by Tests/Vendor/HostLuaHeaders.cmake.\n")
	string(APPEND oxContent "#pragma GCC system_header\n")
	string(APPEND oxContent "#include \"${OX_VENDORED_LUA_DIRECTORY}/${oxHeader}\"\n")
	if(oxHeader STREQUAL "lua.h")
		string(APPEND oxContent "#undef LUA_VERSION_RELEASE_NUM\n#define LUA_VERSION_RELEASE_NUM 50408\n")
	endif()
	file(WRITE "${oxFakeDirectory}/lua/${oxHeader}" "${oxContent}")
endforeach()

# Compiles one case: the arguments with the fake on CPATH (CPATH) or as the first -isystem directory (ISYSTEM). With
# EXPECT_SUCCESS the compile must succeed; otherwise it must fail at VendorSmoke.cpp's static_assert.
function(_ox_compile description placement expectation argumentsVariable)
	set(arguments ${${argumentsVariable}})
	set(environment --unset=CPATH --unset=C_INCLUDE_PATH --unset=CPLUS_INCLUDE_PATH --unset=OBJC_INCLUDE_PATH)
	if(placement STREQUAL "CPATH")
		list(APPEND environment "CPATH=${oxFakeDirectory}")
	else()
		list(INSERT arguments 1 -isystem "${oxFakeDirectory}")
	endif()
	execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${environment} ${arguments}
		WORKING_DIRECTORY "${oxDirectory}"
		RESULT_VARIABLE result
		OUTPUT_VARIABLE output
		ERROR_VARIABLE output)
	if(expectation STREQUAL "EXPECT_SUCCESS")
		if(NOT result EQUAL 0)
			_ox_fail("${description}: the compile failed (${result}), so a host lua/lua.h reached sol2:\n${output}")
		endif()
	elseif(result EQUAL 0)
		_ox_fail("${description}: the compile succeeded, so the compiler never saw the fake host Lua and the "
			"positive cases prove nothing.")
	else()
		string(FIND "${output}" "${oxAssertionMessage}" assertionPosition)
		if(assertionPosition EQUAL -1)
			_ox_fail("${description}: the compile failed (${result}), but not at the static_assert of "
				"LUA_VERSION_RELEASE_NUM:\n${output}")
		endif()
	endif()
	message(STATUS "${description}: as expected")
endfunction()

_ox_compile("1. fake host Lua on CPATH" CPATH EXPECT_SUCCESS oxCompileArguments)
_ox_compile("2. fake host Lua as the first -isystem directory" ISYSTEM EXPECT_SUCCESS oxCompileArguments)
_ox_compile("3. fake host Lua on CPATH, forwarding headers removed" CPATH EXPECT_FAILURE oxWithoutForwarding)
_ox_compile("4. fake host Lua as -isystem, forwarding headers removed" ISYSTEM EXPECT_FAILURE oxWithoutForwarding)

file(REMOVE_RECURSE "${OX_SCRATCH_DIRECTORY}")
message(STATUS "Vendor: a fake host Lua 5.4.8 on CPATH and as -isystem never reached sol2; without the forwarding "
	"headers it did, and the static_assert caught it")
