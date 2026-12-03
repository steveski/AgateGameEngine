# OnyxCooker: the host tool that cooks the engine resources at build time, also a developer CLI
# (docs/Architecture.md §3.1, §9.2).
ox_add_executable(OnyxCooker HOST_TOOL
	SOURCE_DIRS Source
	INCLUDE_ROOT Source)

target_link_libraries(OnyxCooker
	PRIVATE
		OnyxTools)
