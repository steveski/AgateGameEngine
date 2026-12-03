#pragma once

// Dear ImGui's user configuration (docs/Dependencies.md §5-§6): OnyxImGui defines IMGUI_USER_CONFIG as this file's
// absolute path for itself and for every file that includes imgui.h, so the ImGui, ImGuizmo and backend sources and
// the editor agree on one configuration. Obsolete functions are compiled out, so the editor uses only the current
// API. ImTextureID keeps ImGui's default type, ImU64, which holds the nvrhi::ITexture pointers of the editor's
// renderer backend (RHI.md §9).
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
