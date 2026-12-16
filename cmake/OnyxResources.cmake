# Engine resources (docs/Design/Assets.md §8, docs/Architecture.md §3.1, D26, D98, D109): the custom target
# OnyxResources fills <bin>/Resources/, which the engine mounts as Engine/, with the built-in environments that
# OnyxCooker cooks at build time (Engine/Environments/<Name>.oxenv) and the built-in fonts copied from the pinned
# Dear ImGui tag (Engine/Fonts/<Name>.ttf). License texts are cmake/OnyxPackaging.cmake's alone (Design/Export.md
# §6.3), so no two rules write one file. OnyxResources is part of every configuration, Dist included, because the
# editor and the player read Engine/ at run time and exports take it from the runtime's Resources/ (Export.md E4); in
# sanitizer presets the build-time OnyxCooker runs with the defaults that ox_configure_executable links (D98).
#
# The root CMakeLists.txt includes this module after add_subdirectory(Tools/OnyxCooker), so the OnyxCooker target
# exists here.
#
#   ox_cook_environment(NAME <Name> SOURCE <file.hdr>)
#     Cooks the Radiance HDR file SOURCE (absolute, or relative to the calling directory) into
#     <bin>/Resources/Environments/<Name>.oxenv with a custom command that depends on OnyxCooker and SOURCE and runs
#     "OnyxCooker --engine-environment --input <SOURCE> --output <output>"; the output belongs to OnyxResources. NAME
#     is the PascalCase stem that BuiltinAssets::GetEngineResourcePath names (Studio, Outdoor), each cooked once.
#
# WP 3.0 ships this module as a skeleton (Arch D109): OnyxCooker is still the placeholder that exits 3, so
# ox_cook_environment checks and registers its environment without adding the command yet, and OnyxResources has
# nothing to build. WP 3.2 adds the cook commands and the font copies with the outputs and dependencies above.
include_guard(GLOBAL)

# <bin>/Resources/, the directory that the engine mounts as Engine/
set(OX_RESOURCES_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Resources")

# The fonts that OnyxResources copies to <bin>/Resources/Fonts/ (Arch D26): Builtin/Fonts/Default and Mono
set(OX_ENGINE_FONTS
	"${PROJECT_SOURCE_DIR}/Vendor/ImGui/misc/fonts/Roboto-Medium.ttf"
	"${PROJECT_SOURCE_DIR}/Vendor/ImGui/misc/fonts/Cousine-Regular.ttf")

add_custom_target(OnyxResources ALL)

function(ox_cook_environment)
	cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;SOURCE" "")
	if(arg_UNPARSED_ARGUMENTS OR NOT arg_NAME OR NOT arg_SOURCE)
		message(FATAL_ERROR "ox_cook_environment: usage is ox_cook_environment(NAME <Name> SOURCE <file.hdr>).")
	endif()
	if(NOT arg_NAME MATCHES "^[A-Z][A-Za-z0-9]*$")
		message(FATAL_ERROR "ox_cook_environment(${arg_NAME}): NAME is the PascalCase file stem of the environment, "
			"such as Studio.")
	endif()
	cmake_path(ABSOLUTE_PATH arg_SOURCE BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE OUTPUT_VARIABLE source)
	if(NOT EXISTS "${source}" OR IS_DIRECTORY "${source}")
		message(FATAL_ERROR "ox_cook_environment(${arg_NAME}): the source ${source} is not a file; python3 "
			"Scripts/Vendor.py verify checks the vendored trees.")
	endif()
	get_property(environments GLOBAL PROPERTY OX_ENGINE_ENVIRONMENTS)
	if(arg_NAME IN_LIST environments)
		message(FATAL_ERROR "ox_cook_environment(${arg_NAME}): the environment is cooked already; two rules would "
			"write one file.")
	endif()
	set_property(GLOBAL APPEND PROPERTY OX_ENGINE_ENVIRONMENTS "${arg_NAME}")
endfunction()

# The built-in environments (Design/Assets.md §8): Builtin/Environments/Studio and Outdoor
ox_cook_environment(NAME Studio SOURCE "${PROJECT_SOURCE_DIR}/Vendor/PolyHaven/studio_small_09_2k.hdr")
ox_cook_environment(NAME Outdoor
	SOURCE "${PROJECT_SOURCE_DIR}/Vendor/PolyHaven/kloofendal_48d_partly_cloudy_puresky_2k.hdr")

foreach(oxEngineFont IN LISTS OX_ENGINE_FONTS)
	if(NOT EXISTS "${oxEngineFont}")
		message(FATAL_ERROR "OnyxResources: the engine font ${oxEngineFont} is missing; python3 Scripts/Vendor.py "
			"verify checks the vendored trees.")
	endif()
endforeach()

message(STATUS "OnyxResources: OnyxCooker is not built yet, so the engine environments and fonts are not written to "
	"${OX_RESOURCES_DIRECTORY} (Arch D109)")
