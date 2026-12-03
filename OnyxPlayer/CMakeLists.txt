# OnyxPlayer: the game runtime, linking only the engine (docs/Architecture.md §3.1, D2, D84). A GUI executable that
# enters through main on Windows, a plain executable on Linux and macOS; exports assemble the macOS .app from it.
ox_add_executable(OnyxPlayer WIN32
	SOURCE_DIRS Source
	INCLUDE_ROOT Source)

target_link_libraries(OnyxPlayer
	PRIVATE
		Onyx)
