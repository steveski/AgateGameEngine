# Onyx: the engine static library, layered by directory (docs/Architecture.md §3.1, §4, D1). Its sources are globbed
# from Source/Onyx/<Module>/ (Arch §2); Source/ is the public include root ("Onyx/Core/Log.h") and Source/oxpch.h the
# precompiled header. Core's BuildInfo.inc and Acronyms.inc come from <build>/Generated/ (Arch D40, D87).
ox_add_library(Onyx STATIC
	SOURCE_DIRS Source/Onyx
	SOURCE_GLOBS Source/*.cpp Source/*.h
	INCLUDE_ROOT Source
	PRECOMPILED_HEADER)
ox_add_build_info(Onyx)

# Every translation unit that includes the Vulkan headers agrees on the dispatcher; inert elsewhere (Arch §3.2).
target_compile_definitions(Onyx PRIVATE VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES)

# The third-party edges of Arch §3.1. PUBLIC: the libraries that public engine headers include (glm; nlohmann in
# Core/JSON.h; spdlog and its fmt in Core/Log.h; EnTT in Scene/EnTT.h; NVRHI in RHI and Renderer, Arch §4). PRIVATE:
# GLFW and the Vulkan headers (Platform's window, RHI), NVRHI's Vulkan backend, Jolt (Physics), Lua and sol2 (Script),
# miniaudio (Audio) and stb_image_write with stb_truetype (Core's PNG encoder, Renderer's glyph atlas). nvrhi_vk links
# nvrhi PUBLIC (Vendor/CMakeLists.txt, Arch D83), so the order of these lists never matters.
target_link_libraries(Onyx
	PUBLIC
		glm::glm
		nlohmann_json::nlohmann_json
		spdlog::spdlog
		EnTT::EnTT
		nvrhi
	PRIVATE
		glfw
		nvrhi_vk
		Vulkan::Headers
		Jolt::Jolt
		OnyxLua
		OnyxSol2
		OnyxMiniaudio
		OnyxStbRuntime)
