# OnyxEditorLib, the editor's static library (Source/OnyxEditor/<Area>/), and OnyxEditor, the thin console executable
# around it (Source/Main.cpp); a plain executable on every OS (docs/Architecture.md §3.1, D2). Not built with OX_DIST.
ox_add_library(OnyxEditorLib STATIC
	SOURCE_DIRS Source/OnyxEditor
	INCLUDE_ROOT Source
	PRECOMPILED_HEADER)

# OnyxImGui (Dear ImGui with docking, ImGuizmo, the GLFW backend and imgui_stdlib) is PUBLIC, because editor headers
# use ImGui and ImGuizmo types (Arch §4); asio stays inside Automation/TCPTransport.cpp (Arch D27).
target_link_libraries(OnyxEditorLib
	PUBLIC
		Onyx
		OnyxTools
		OnyxImGui
	PRIVATE
		OnyxAsio)

ox_add_executable(OnyxEditor
	SOURCE_GLOBS Source/*.cpp Source/*.h)

target_link_libraries(OnyxEditor
	PRIVATE
		OnyxEditorLib)
