# OnyxShaderCompiler: the host tool that compiles GLSL to SPIR-V at build time (docs/Architecture.md §3.1, D8).
ox_add_executable(OnyxShaderCompiler HOST_TOOL
	SOURCE_DIRS Source
	INCLUDE_ROOT Source)

target_link_libraries(OnyxShaderCompiler
	PRIVATE
		OnyxShaderTools)
