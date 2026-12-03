# OnyxEditorLib, the editor's static library (Source/OnyxEditor/<Area>/), and OnyxEditor, the thin console executable
# around it (Source/Main.cpp); a plain executable on every OS (docs/Architecture.md §3.1, D2). Not built with OX_DIST.
ox_add_library(OnyxEditorLib STATIC
	SOURCE_DIRS Source/OnyxEditor
	INCLUDE_ROOT Source
	PRECOMPILED_HEADER)

target_link_libraries(OnyxEditorLib
	PUBLIC
		Onyx
		OnyxTools)

ox_add_executable(OnyxEditor
	SOURCE_GLOBS Source/*.cpp Source/*.h)

target_link_libraries(OnyxEditor
	PRIVATE
		OnyxEditorLib)
