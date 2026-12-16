# Engine resources (docs/Design/Assets.md §8, docs/Architecture.md §3.1, D26, D98, D109): the custom target
# OnyxResources fills <bin>/Resources/, which the engine mounts as Engine/, with the built-in environments that
# OnyxCooker cooks at build time (Engine/Environments/<Name>.oxenv) and the built-in fonts copied from the pinned
# Dear ImGui tag (Engine/Fonts/<Name>.ttf). License texts are cmake/OnyxPackaging.cmake's alone (Design/Export.md
# §6.3), so no two rules write one file. OnyxResources is part of every configuration, Dist included, because the
# editor and the player read Engine/ at run time and exports take it from the runtime's Resources/ (Export.md E4); in
# sanitizer presets the build-time OnyxCooker runs with the defaults that ox_configure_executable links (D98).
#
# The root CMakeLists.txt includes this module after add_subdirectory(Tools/OnyxCooker), so the OnyxCooker target
# exists here. Every output is a source of OnyxResources, so building the target runs the commands that make them;
# CMake attaches a custom command only to the targets of its own directory, so the commands and the target share the
# root directory.
#
#   ox_cook_environment(NAME <Name> SOURCE <file.hdr>)
#     Cooks the Radiance HDR file SOURCE (absolute, or relative to the root directory) into
#     <bin>/Resources/Environments/<Name>.oxenv with a custom command that depends on OnyxCooker and SOURCE, creates
#     the directory and runs "OnyxCooker --engine-environment --input <SOURCE> --output <output>"; the output belongs
#     to OnyxResources. NAME is the PascalCase stem that BuiltinAssets::GetEngineResourcePath names (Studio, Outdoor),
#     each cooked once. Called from another directory it stops with an error.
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
	# CMake attaches a custom command only to targets of its own directory and silently builds nothing for others
	get_target_property(resourcesDirectory OnyxResources SOURCE_DIR)
	if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL resourcesDirectory)
		message(FATAL_ERROR "ox_cook_environment(${arg_NAME}): call it from ${resourcesDirectory}, the directory "
			"that defines OnyxResources, which owns the output.")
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

	set(directory "${OX_RESOURCES_DIRECTORY}/Environments")
	set(output "${directory}/${arg_NAME}.oxenv")
	add_custom_command(OUTPUT "${output}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
		COMMAND OnyxCooker --engine-environment --input "${source}" --output "${output}"
		DEPENDS OnyxCooker "${source}"
		COMMENT "Cooking the engine environment ${arg_NAME}"
		VERBATIM)
	target_sources(OnyxResources PRIVATE "${output}")
endfunction()

# Copies each of OX_ENGINE_FONTS to <bin>/Resources/Fonts/ whenever it differs; the copies belong to OnyxResources
function(_ox_copy_engine_fonts)
	set(directory "${OX_RESOURCES_DIRECTORY}/Fonts")
	foreach(font IN LISTS OX_ENGINE_FONTS)
		if(NOT EXISTS "${font}")
			message(FATAL_ERROR "OnyxResources: the engine font ${font} is missing; python3 Scripts/Vendor.py verify "
				"checks the vendored trees.")
		endif()
		cmake_path(GET font FILENAME name)
		set(output "${directory}/${name}")
		add_custom_command(OUTPUT "${output}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
			COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${font}" "${output}"
			DEPENDS "${font}"
			COMMENT "Copying the engine font ${name}"
			VERBATIM)
		target_sources(OnyxResources PRIVATE "${output}")
	endforeach()
endfunction()

# The built-in environments (Design/Assets.md §8): Builtin/Environments/Studio and Outdoor
ox_cook_environment(NAME Studio SOURCE "${PROJECT_SOURCE_DIR}/Vendor/PolyHaven/studio_small_09_2k.hdr")
ox_cook_environment(NAME Outdoor
	SOURCE "${PROJECT_SOURCE_DIR}/Vendor/PolyHaven/kloofendal_48d_partly_cloudy_puresky_2k.hdr")

_ox_copy_engine_fonts()
