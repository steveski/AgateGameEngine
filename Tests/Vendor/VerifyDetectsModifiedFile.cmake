# "Vendor: verify detects a modified file" (docs/Design/Testing.md §9.6; docs/Dependencies.md §7.2): 'Vendor.py verify'
# fails once one byte of a vendored file changes. In a fresh scratch directory this script copies Vendor/Vendor.json and
# the tree Vendor/<Entry>/, then:
#   1. runs 'Vendor.py --root <scratch> verify <Entry>' on the unmodified copy, which must pass, so the copy itself is
#      sound and the failure below can only come from the changed byte;
#   2. flips the lowest bit of the first byte of Vendor/<Entry>/<File> in the copy;
#   3. runs the same command again, which must exit with 1 and report that the TreeSHA256 of the copy's <Entry>/ differs
#      from the one Vendor.json records.
# On success the scratch directory is removed; on failure it stays for inspection and the message names it.
#
#   cmake -DOX_PYTHON=<python3> -DOX_REPOSITORY_DIRECTORY=<repository> -DOX_SCRATCH_DIRECTORY=<directory>
#         -DOX_VENDOR_ENTRY=<Name> -DOX_VENDOR_FILE=<path inside Vendor/<Name>/> -P VerifyDetectsModifiedFile.cmake
cmake_minimum_required(VERSION 3.28)

if("${OX_PYTHON}" STREQUAL "" OR OX_PYTHON MATCHES "-NOTFOUND$")
	message(FATAL_ERROR "Python 3.12 not found: install Python 3.12 or newer and reconfigure to run Scripts/Vendor.py.")
endif()
foreach(oxRequired IN ITEMS OX_REPOSITORY_DIRECTORY OX_SCRATCH_DIRECTORY OX_VENDOR_ENTRY OX_VENDOR_FILE)
	if("${${oxRequired}}" STREQUAL "")
		message(FATAL_ERROR "VerifyDetectsModifiedFile.cmake needs -D${oxRequired}=<value>.")
	endif()
endforeach()

set(oxVendorScript "${OX_REPOSITORY_DIRECTORY}/Scripts/Vendor.py")
set(oxSourceTree "${OX_REPOSITORY_DIRECTORY}/Vendor/${OX_VENDOR_ENTRY}")
set(oxCopiedVendor "${OX_SCRATCH_DIRECTORY}/Vendor")
set(oxModifiedFile "${oxCopiedVendor}/${OX_VENDOR_ENTRY}/${OX_VENDOR_FILE}")

# Fails the test with what went wrong, naming the kept scratch directory. The message is every argument joined; each is
# read through ARGV<n>, so a semicolon in a tool's output survives.
function(_ox_fail)
	set(message "")
	math(EXPR lastArgument "${ARGC} - 1")
	foreach(argumentIndex RANGE ${lastArgument})
		string(APPEND message "${ARGV${argumentIndex}}")
	endforeach()
	message(FATAL_ERROR "${message}\nThe scratch copy stays in ${OX_SCRATCH_DIRECTORY}.")
endfunction()

# Runs 'Vendor.py --root <scratch> verify <Entry>'; returns its exit code and its combined output.
function(_ox_verify_copy resultVariable outputVariable)
	execute_process(COMMAND "${OX_PYTHON}" "${oxVendorScript}" --root "${OX_SCRATCH_DIRECTORY}" verify
			"${OX_VENDOR_ENTRY}"
		RESULT_VARIABLE result
		OUTPUT_VARIABLE output
		ERROR_VARIABLE output)
	set(${resultVariable} "${result}" PARENT_SCOPE)
	set(${outputVariable} "${output}" PARENT_SCOPE)
endfunction()

if(NOT IS_DIRECTORY "${oxSourceTree}" OR NOT EXISTS "${oxSourceTree}/${OX_VENDOR_FILE}")
	message(FATAL_ERROR "Vendor/${OX_VENDOR_ENTRY}/${OX_VENDOR_FILE} does not exist: the test must name a file of a "
		"vendored tree (Tests/Vendor/Tests.cmake).")
endif()
file(REMOVE_RECURSE "${OX_SCRATCH_DIRECTORY}")
file(MAKE_DIRECTORY "${oxCopiedVendor}")
file(COPY_FILE "${OX_REPOSITORY_DIRECTORY}/Vendor/Vendor.json" "${oxCopiedVendor}/Vendor.json")
file(COPY "${oxSourceTree}" DESTINATION "${oxCopiedVendor}")

# 1. The unmodified copy verifies.
_ox_verify_copy(oxResult oxOutput)
if(NOT oxResult EQUAL 0)
	_ox_fail("Vendor.py verify rejected the unmodified copy of Vendor/${OX_VENDOR_ENTRY}/ (exit ${oxResult}):\n"
		"${oxOutput}")
endif()

# 2. One flipped bit, and nothing else changed: Python rewrites the file byte for byte, while a file(READ) and
# file(WRITE) round trip is not exact (CMake 4.4.3 drops the CR of every CRLF, which vendored files keep).
string(CONCAT oxFlipProgram
	"import pathlib, sys\n"
	"path = pathlib.Path(sys.argv[1])\n"
	"data = bytearray(path.read_bytes())\n"
	"data[0] ^= 1\n"
	"path.write_bytes(bytes(data))\n")
file(SHA256 "${oxModifiedFile}" oxHashBefore)
execute_process(COMMAND "${OX_PYTHON}" -I -c "${oxFlipProgram}" "${oxModifiedFile}"
	RESULT_VARIABLE oxResult
	OUTPUT_VARIABLE oxOutput
	ERROR_VARIABLE oxOutput)
file(SHA256 "${oxModifiedFile}" oxHashAfter)
if(NOT oxResult EQUAL 0 OR oxHashBefore STREQUAL oxHashAfter)
	_ox_fail("Flipping a bit of ${oxModifiedFile} failed (exit ${oxResult}):\n${oxOutput}")
endif()

# 3. verify now fails with exit 1 and names the changed tree.
_ox_verify_copy(oxResult oxOutput)
if(NOT oxResult EQUAL 1)
	_ox_fail("Vendor.py verify exited with ${oxResult} instead of 1 after one byte of "
		"Vendor/${OX_VENDOR_ENTRY}/${OX_VENDOR_FILE} changed:\n${oxOutput}")
endif()
string(FIND "${oxOutput}" "${OX_VENDOR_ENTRY}/: TreeSHA256 is " oxReported)
if(oxReported EQUAL -1)
	_ox_fail("Vendor.py verify failed, but not because the TreeSHA256 of ${OX_VENDOR_ENTRY}/ changed:\n${oxOutput}")
endif()

file(REMOVE_RECURSE "${OX_SCRATCH_DIRECTORY}")
message(STATUS "Vendor.py verify accepted the copy of Vendor/${OX_VENDOR_ENTRY}/ and rejected it (exit 1) once one "
	"byte of ${OX_VENDOR_FILE} changed.")
