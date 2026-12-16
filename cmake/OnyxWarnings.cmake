# OnyxWarnings (docs/Architecture.md §3.1): the INTERFACE target carrying the warning set of
# docs/Research/AssetsAndBuild.md §5.3. Every Onyx target links it PRIVATE and sets COMPILE_WARNING_AS_ERROR through
# the helpers of OnyxCompilerSettings.cmake; vendor targets never link it and never treat warnings as errors
# (ox_vendor_silence in Vendor/CMakeLists.txt). "cmake --compile-no-warning-as-error" turns the errors back into
# warnings for a local experiment.
include_guard(GLOBAL)

add_library(OnyxWarnings INTERFACE)

if(MSVC)
	target_compile_options(OnyxWarnings INTERFACE
		/W4 /Zc:inline /w14265 /w14062 /w14242 /w14254 /w14287 /w14296 /w14826)
else()
	# -Wdouble-promotion stays off: Clang reports it for every float compared with doctest::Approx (Assets §5.3).
	# -Wnull-dereference is Clang's only: GCC's flow-sensitive check runs at -O2 and -O3 and reports false positives
	# through EnTT's const registry get once it is inlined, which fails the GCC Release and Dist builds (Assets §5.3).
	target_compile_options(OnyxWarnings INTERFACE
		-Wall -Wextra -Wpedantic -Wshadow -Wcast-align -Wconversion -Wsign-conversion -Wformat=2
		-Wimplicit-fallthrough
		"$<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor>"
		"$<$<COMPILE_LANGUAGE:CXX>:-Wold-style-cast>"
		"$<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>"
		"$<$<NOT:$<CXX_COMPILER_ID:GNU>>:-Wnull-dereference>"
		"$<$<CXX_COMPILER_ID:GNU>:-Wduplicated-cond>"
		"$<$<CXX_COMPILER_ID:GNU>:-Wduplicated-branches>"
		"$<$<CXX_COMPILER_ID:GNU>:-Wlogical-op>")
endif()
