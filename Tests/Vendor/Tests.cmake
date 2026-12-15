# Vendor tests, the vendor label (docs/Design/Testing.md §2.1, §9.6; docs/Dependencies.md §7.2; Arch D19, D99, D115).
# "Vendor: verify" runs Scripts/Vendor.py verify offline over every entry of Vendor/Vendor.json: the canonical manifest,
# each tree's TreeSHA256, LICENSE and VERSION.txt, no unlisted file under Vendor/ and no name directly in a tree that
# folds to a standard library header's. "Vendor: verify detects a modified file" proves that check on a copy below
# TestOutput/Tmp/: VerifyDetectsModifiedFile.cmake copies Vendor.json and the small MikkTSpace tree, checks that the
# copy verifies, flips one bit of mikktspace.c and expects exit 1 with the changed TreeSHA256 reported;
# ox_apply_test_label gives it the vendor label's properties and environment.
ox_add_script_test(NAME "Vendor: verify" LABEL vendor SCRIPT Scripts/Vendor.py ARGS verify)

add_test(NAME "Vendor: verify detects a modified file"
	COMMAND "${CMAKE_COMMAND}"
		"-DOX_PYTHON=${Python3_EXECUTABLE}"
		"-DOX_REPOSITORY_DIRECTORY=${CMAKE_SOURCE_DIR}"
		"-DOX_SCRATCH_DIRECTORY=${OX_TEST_OUTPUT_DIRECTORY}/Tmp/VendorVerifyDetectsModifiedFile"
		-DOX_VENDOR_ENTRY=MikkTSpace
		-DOX_VENDOR_FILE=mikktspace.c
		-P "${CMAKE_CURRENT_LIST_DIR}/VerifyDetectsModifiedFile.cmake"
	WORKING_DIRECTORY "${OX_TEST_OUTPUT_DIRECTORY}")
ox_apply_test_label("Vendor: verify detects a modified file" LABEL vendor)

# The vendor smoke target (Testing.md §9.6, Arch D99): "Vendor: smoke target runs" runs OnyxVendorSmoke, built in all
# from Tests/Vendor/VendorSmoke.cpp, and "Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2" (GCC and
# Clang presets only) checks the target's include directories (the forwarding headers' plain -I, the vendored Lua/src
# absent) and compiles VendorSmoke.cpp with the target's own flags beside a fake lua/lua.h of another version.
# OnyxVendorSmoke is an Onyx executable (the Onyx warning set as errors, the compiled-in sanitizer defaults) that links
# every vendored library, doctest's implementation (Vendor/Integration/DoctestImpl.cpp, as OnyxTestSupport compiles it)
# included, and defines the Vulkan dispatcher configuration of every Onyx file that includes vulkan.hpp (Arch §3.2).
# Its compile command must reach compile_commands.json, which the host-Lua test reads.
ox_add_executable(OnyxVendorSmoke
	SOURCES
		"${CMAKE_CURRENT_LIST_DIR}/VendorSmoke.cpp"
		"${CMAKE_SOURCE_DIR}/Vendor/Integration/DoctestImpl.cpp")
set_target_properties(OnyxVendorSmoke PROPERTIES EXPORT_COMPILE_COMMANDS ON)
target_compile_definitions(OnyxVendorSmoke PRIVATE VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES)
target_link_libraries(OnyxVendorSmoke
	PRIVATE
		glfw
		Vulkan::Headers
		nvrhi
		nvrhi_vk
		glm::glm
		OnyxMiniaudio
		OnyxLua
		OnyxSol2
		Jolt::Jolt
		EnTT::EnTT
		OnyxImGui
		spdlog::spdlog
		nlohmann_json::nlohmann_json
		doctest::doctest
		OnyxCgltf
		OnyxStbRuntime
		OnyxStbImage
		OnyxMikkTSpace
		glslang::glslang
		glslang::glslang-default-resource-limits
		OnyxAsio)
add_test(NAME "Vendor: smoke target runs" COMMAND OnyxVendorSmoke)
ox_apply_test_label("Vendor: smoke target runs" LABEL vendor)

# MSVC has neither CPATH nor -isystem, so the host-Lua test exists in GCC and Clang builds only (Testing.md §9.6); the
# windows and windows-min CI builds of OnyxVendorSmoke prove the forwarding headers' MSVC pragma instead.
# HostLuaHeaders.cmake reads OnyxVendorSmoke's compile command from compile_commands.json.
if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" AND NOT MSVC)
	add_test(NAME "Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2"
		COMMAND "${CMAKE_COMMAND}"
			"-DOX_COMPILE_COMMANDS=${CMAKE_BINARY_DIR}/compile_commands.json"
			"-DOX_SOURCE=${CMAKE_CURRENT_LIST_DIR}/VendorSmoke.cpp"
			"-DOX_LUA_INCLUDE_DIRECTORY=$<TARGET_PROPERTY:OnyxLuaHeaders,INTERFACE_INCLUDE_DIRECTORIES>"
			"-DOX_VENDORED_LUA_DIRECTORY=${CMAKE_SOURCE_DIR}/Vendor/Lua/src"
			"-DOX_SCRATCH_DIRECTORY=${OX_TEST_OUTPUT_DIRECTORY}/Tmp/VendorHostLuaHeaders"
			-P "${CMAKE_CURRENT_LIST_DIR}/HostLuaHeaders.cmake"
		WORKING_DIRECTORY "${OX_TEST_OUTPUT_DIRECTORY}")
	ox_apply_test_label("Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2" LABEL vendor)
endif()
