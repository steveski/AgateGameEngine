# OnyxShaderTools: the glslang wrapper behind OnyxShaderCompiler (docs/Architecture.md §3.1, D8). A build tool only,
# with no Onyx dependency, so shaders compile in parallel with the engine; therefore no precompiled oxpch.h.
ox_add_library(OnyxShaderTools STATIC
	SOURCE_DIRS Source/OnyxShaderTools
	INCLUDE_ROOT Source)
