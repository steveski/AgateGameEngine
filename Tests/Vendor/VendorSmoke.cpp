// OnyxVendorSmoke, the vendor smoke target (docs/Design/Testing.md §9.6; docs/Architecture.md D99; docs/Dependencies.md
// §5). One translation unit includes the public headers of every vendored library, the umbrella headers and those that
// Onyx includes, and compiles like every Onyx source: C++20 with the Onyx warning set as errors, so a vendored include
// directory that is not a system directory, or a header that does not compile with Onyx's flags, fails the build. The
// executable links every vendored library and calls one cheap function of each, so every link is real; where a library
// can compare its compiled configuration with the headers, it does. It exits 0 when every check holds and 1 after
// naming each failed one ("Vendor: smoke target runs", in every preset, sanitizers included).
//
// It is lint L4's one exemption: besides Script/Internal/ScriptSol.h it alone includes <sol/sol.hpp>, and besides
// Scene/EnTT.h it alone includes EnTT (Arch §4). "Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2"
// compiles it with a fake host Lua of another version on CPATH and as an -isystem directory
// (Tests/Vendor/HostLuaHeaders.cmake).

// Vulkan-Headers. GLFW declares its Vulkan functions only after vulkan.h (Dependencies §5).
#include <vulkan/vulkan.h>
#include <vulkan/vulkan.hpp>

// GLFW, which includes no OpenGL header here: GLFW_INCLUDE_NONE is an INTERFACE definition of glfw.
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

// NVRHI and its Vulkan backend.
#include <nvrhi/common/aftermath.h>
#include <nvrhi/common/containers.h>
#include <nvrhi/common/misc.h>
#include <nvrhi/common/resource.h>
#include <nvrhi/common/resourcebindingmap.h>
#include <nvrhi/nvrhi.h>
#include <nvrhi/utils.h>
#include <nvrhi/validation.h>
#include <nvrhi/vulkan.h>

// GLM: ext.hpp includes every extension, the experimental ones too (GLM_ENABLE_EXPERIMENTAL).
#include <glm/ext.hpp>
#include <glm/glm.hpp>

// miniaudio.
#include <miniaudio.h>

// Lua 5.4.9 through OnyxLuaHeaders' forwarding headers, entered first from this file, which is no system header: only
// the forwarding headers' system_header pragma then keeps LUAL_BUFFERSIZE's (int) cast (luaconf.h:775, lauxlib.h:198)
// from -Wold-style-cast -Werror (Arch D99). Through sol2, a system header, they would be system headers anyway.
#include <lua/lauxlib.h>
#include <lua/lua.h>
#include <lua/lualib.h>

// sol2 includes Lua's headers as <lua/lua.h> as well, which only the forwarding headers may provide: a host lua.h of
// another version that reached sol2 fails here (Arch D99).
#include <sol/sol.hpp>
static_assert(LUA_VERSION_RELEASE_NUM == 50409, "sol2 was compiled against a Lua other than the vendored 5.4.9");

// Jolt Physics: Jolt.h precedes every other Jolt header.
#include <Jolt/Jolt.h>
// The Jolt headers of Onyx's physics.
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

// EnTT.
#include <entt/entt.hpp>

// Dear ImGui with its GLFW backend and imgui_stdlib.
#include <backends/imgui_impl_glfw.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

// ImGuizmo, which expects imgui.h before it.
#include <ImGuizmo.h>

// spdlog and its bundled fmt.
#include <spdlog/fmt/fmt.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>

// nlohmann/json.
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

// cgltf with its writer.
#include <cgltf.h>
#include <cgltf_write.h>

// stb.
#include <stb_image.h>
#include <stb_image_write.h>
#include <stb_truetype.h>

// MikkTSpace.
#include <mikktspace.h>

// glslang with its default resource limits and the include helper of its standalone compiler.
#include <SPIRV/GlslangToSpv.h>
#include <StandAlone/DirStackFileIncluder.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/build_info.h>

// asio, standalone. GCC (16.2, -O2 and above) reports -Wnull-dereference in asio's scheduler
// (asio/detail/impl/scheduler.ipp:356) once io_context::run is inlined into a function of a file that is no system
// header, although asio's directory is a system include directory: that middle-end warning honours the diagnostic state
// at its location, which this pragma sets for the asio headers alone. Clang reports nothing.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference"
#endif
#include <asio.hpp>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// doctest, last: its short macro names (CHECK, INFO, ...) must not meet another library's headers.
#include <doctest/doctest.h>

#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

	// Prints the failed check of library to stderr; returns condition.
	bool Expect(bool condition, const char* library, const char* check)
	{
		if (!condition)
			std::fprintf(stderr, "OnyxVendorSmoke: %s: %s\n", library, check);
		return condition;
	}

	bool CheckVulkanHeaders()
	{
		return Expect(vk::to_string(vk::Result::eSuccess) == "Success", "VulkanHeaders",
			"vk::to_string(vk::Result::eSuccess) is not \"Success\"");
	}

	bool CheckGLFW()
	{
		int major = 0;
		int minor = 0;
		int revision = 0;
		glfwGetVersion(&major, &minor, &revision);
		return Expect(major == GLFW_VERSION_MAJOR && minor == GLFW_VERSION_MINOR && revision == GLFW_VERSION_REVISION,
			"GLFW", "glfwGetVersion differs from the GLFW_VERSION_* of glfw3.h");
	}

	bool CheckNVRHI()
	{
		return Expect(nvrhi::verifyHeaderVersion(), "NVRHI", "nvrhi::verifyHeaderVersion() is false")
			&& Expect(nvrhi::getFormatInfo(nvrhi::Format::RGBA8_UNORM).bytesPerBlock == 4, "NVRHI",
				"RGBA8_UNORM does not take 4 bytes per block")
			&& Expect(nvrhi::vulkan::convertFormat(nvrhi::Format::RGBA8_UNORM) == VK_FORMAT_R8G8B8A8_UNORM, "NVRHI",
				"nvrhi::vulkan::convertFormat(RGBA8_UNORM) is not VK_FORMAT_R8G8B8A8_UNORM");
	}

	// GLM_FORCE_DEPTH_ZERO_TO_ONE (glm::glm's INTERFACE definition) gives every projection Vulkan's depth range.
	static_assert((GLM_CONFIG_CLIP_CONTROL & GLM_CLIP_CONTROL_ZO_BIT) != 0, "glm projects depth to [-1, 1]");

	bool CheckGLM()
	{
		const glm::mat4 projection = glm::orthoRH(-1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 3.0f);
		const glm::vec4 closestPoint = projection * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f);
		return Expect(glm::length(glm::vec3(3.0f, 4.0f, 0.0f)) == 5.0f, "GLM", "the length of (3, 4, 0) is not 5")
			&& Expect(std::abs(closestPoint.z) < 1e-6f, "GLM", "the projected depth of the closest plane is not 0");
	}

	bool CheckMiniaudio()
	{
		ma_uint32 major = 0;
		ma_uint32 minor = 0;
		ma_uint32 revision = 0;
		ma_version(&major, &minor, &revision);
		return Expect(major == MA_VERSION_MAJOR && minor == MA_VERSION_MINOR && revision == MA_VERSION_REVISION,
			"Miniaudio", "ma_version differs from the MA_VERSION_* of miniaudio.h");
	}

	// Lua through sol2. With the constant string-hash seed of Vendor/Integration/OnyxLuaUser.h two states visit a
	// table's string keys in one order; Lua's own seed mixes in each state's address, so their orders would differ.
	bool CheckLua()
	{
		constexpr std::string_view KeyOrderScript = R"(
			local values = {}
			for index = 1, 64 do
				values["Key" .. index] = index
			end
			local keys = {}
			for key in pairs(values) do
				keys[#keys + 1] = key
			end
			return table.concat(keys, ",")
		)";
		sol::state first;
		sol::state second;
		first.open_libraries(sol::lib::base, sol::lib::table);
		second.open_libraries(sol::lib::base, sol::lib::table);
		const std::string firstOrder = first.script(KeyOrderScript).get<std::string>();
		const std::string secondOrder = second.script(KeyOrderScript).get<std::string>();
		return Expect(static_cast<int>(lua_version(first.lua_state())) == LUA_VERSION_NUM, "Lua",
				   "lua_version differs from the LUA_VERSION_NUM of lua.h")
			&& Expect(firstOrder == secondOrder, "Lua",
				"two states visit equal tables in different orders: OnyxLuaUser.h's seed is not in effect");
	}

	// VerifyJoltVersionID compares the version and the configuration definitions this file was compiled with (debug
	// renderer, object-layer bits, the sanitizer allocator switches, ...) with the library's.
	bool CheckJolt()
	{
		JPH::RegisterDefaultAllocator();
		return Expect(JPH::VerifyJoltVersionID(), "JoltPhysics",
			"JPH::VerifyJoltVersionID() is false: Jolt's PUBLIC definitions did not reach this file");
	}

	bool CheckEnTT()
	{
		entt::registry registry;
		const entt::entity entity = registry.create();
		registry.emplace<int>(entity, 42);
		return Expect(registry.all_of<int>(entity) && registry.get<int>(entity) == 42, "EnTT",
			"an int component did not round-trip");
	}

	// IMGUI_CHECKVERSION compares the version and the structure sizes of this file's ImGui configuration
	// (IMGUI_USER_CONFIG) with the library's.
	bool CheckImGui()
	{
		const std::array<float, 16> identity = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f };
		std::array<float, 3> translation = {};
		std::array<float, 3> rotation = {};
		std::array<float, 3> scale = {};
		ImGuizmo::DecomposeMatrixToComponents(identity.data(), translation.data(), rotation.data(), scale.data());
		return Expect(IMGUI_CHECKVERSION(), "ImGui", "IMGUI_CHECKVERSION() is false")
			&& Expect(scale == std::array<float, 3>{ 1.0f, 1.0f, 1.0f } && translation == std::array<float, 3>{},
				"ImGuizmo", "the identity matrix does not decompose to scale 1 and translation 0");
	}

	bool CheckSpdlog()
	{
		return Expect(fmt::format("{}-{}", "Onyx", 42) == "Onyx-42", "Spdlog", "fmt::format is wrong")
			&& Expect(spdlog::get("OnyxVendorSmoke") == nullptr, "Spdlog", "an unregistered logger was found");
	}

	bool CheckNlohmannJson()
	{
		const nlohmann::json document = nlohmann::json::parse(R"({ "Value": 42 })", nullptr, false);
		return Expect(!document.is_discarded() && document.at("Value").get<int>() == 42, "NlohmannJson",
			"{ \"Value\": 42 } did not parse");
	}

	// cgltf parses and writes a minimal document, and it reads numbers beyond their type's range through the saturating
	// overrides of Vendor/Integration/CgltfImpl.c (Dependencies §6).
	bool CheckCgltf()
	{
		constexpr std::string_view GltfText =
			R"({ "asset": { "version": "2.0" }, "nodes": [{ "name": "Smoke" }], "scenes": [{ "nodes": [0] }] })";
		const cgltf_options options = {};
		cgltf_data* data = nullptr;
		if (cgltf_parse(&options, GltfText.data(), GltfText.size(), &data) != cgltf_result_success)
			return Expect(false, "Cgltf", "cgltf_parse rejected a minimal glTF document");
		const bool parsed = data->nodes_count == 1 && std::strcmp(data->nodes[0].name, "Smoke") == 0;
		const cgltf_size writtenSize = cgltf_write(&options, nullptr, 0, data);
		cgltf_free(data);
		bool passed = Expect(parsed, "Cgltf", "the parsed document lacks its node")
			&& Expect(writtenSize > 0, "Cgltf", "cgltf_write wrote nothing");

		// A texture coordinate set beyond int, an accessor count beyond long long and a bound beyond double. Only the
		// texCoord check fails on glibc without the overrides, because glibc's atoll and atof saturate too; the count
		// and min checks confirm the values that the overrides guarantee with every C library.
		constexpr std::string_view OutOfRangeText =
			R"({"asset":{"version":"2.0"},"textures":[{}],)"
			R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":99999999999}}}],)"
			R"("accessors":[{"componentType":5126,"count":99999999999999999999,"type":"SCALAR",)"
			R"("min":[1e999],"max":[0]}]})";
		cgltf_data* outOfRange = nullptr;
		if (cgltf_parse(&options, OutOfRangeText.data(), OutOfRangeText.size(), &outOfRange) != cgltf_result_success
			|| outOfRange->materials_count != 1 || outOfRange->accessors_count != 1)
		{
			cgltf_free(outOfRange);
			return Expect(false, "Cgltf", "cgltf_parse did not read a glTF document with out-of-range numbers")
				&& passed;
		}
		const int texCoord = outOfRange->materials[0].pbr_metallic_roughness.base_color_texture.texcoord;
		const cgltf_size count = outOfRange->accessors[0].count;
		const cgltf_float minimum = outOfRange->accessors[0].min[0];
		cgltf_free(outOfRange);
		passed = Expect(texCoord == INT_MAX, "Cgltf",
					 "a texCoord of 99999999999 does not read as INT_MAX (glibc's atoi gives 1215752191)")
			&& passed;
		passed = Expect(count == static_cast<cgltf_size>(LLONG_MAX), "Cgltf",
					 "an accessor count of 99999999999999999999 does not read as LLONG_MAX")
			&& passed;
		const bool minimumIsInfinite = std::isinf(minimum) && minimum > 0.0f;
		passed = Expect(minimumIsInfinite, "Cgltf", "an accessor min of 1e999 does not read as +Inf") && passed;
		return passed;
	}

	// Appends what stb_image_write produces to the std::vector<unsigned char> that context points to.
	void AppendBytes(void* context, void* data, int size)
	{
		auto* bytes = static_cast<std::vector<unsigned char>*>(context);
		const auto* begin = static_cast<const unsigned char*>(data);
		bytes->insert(bytes->end(), begin, begin + size);
	}

	// stb_image_write (OnyxStbRuntime) encodes a 1x1 PNG that stb_image (OnyxStbImage) reads back; stb_truetype
	// (OnyxStbRuntime) recognises a TrueType header.
	bool CheckStb()
	{
		const std::array<unsigned char, 4> pixel = { 255, 128, 0, 255 };
		std::vector<unsigned char> pngBytes;
		const bool encoded = stbi_write_png_to_func(AppendBytes, &pngBytes, 1, 1, 4, pixel.data(), 4) != 0;
		int width = 0;
		int height = 0;
		int channels = 0;
		const bool decoded = encoded
			&& stbi_info_from_memory(pngBytes.data(), static_cast<int>(pngBytes.size()), &width, &height, &channels)
				!= 0;
		const std::array<unsigned char, 4> trueTypeHeader = { 0x00, 0x01, 0x00, 0x00 };
		return Expect(decoded && width == 1 && height == 1 && channels == 4, "Stb", "a 1x1 RGBA PNG did not round-trip")
			&& Expect(stbtt_GetNumberOfFonts(trueTypeHeader.data()) == 1, "Stb",
				"stbtt_GetNumberOfFonts does not count a TrueType font");
	}

	// One triangle in the xy plane whose u runs along x: MikkTSpace gives every corner the tangent (1, 0, 0) and the
	// sign +1.
	struct TangentTriangle
	{
		std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
		std::array<float, 6> TexCoords = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
		std::array<float, 12> Tangents = {};
	};

	TangentTriangle& GetTriangle(const SMikkTSpaceContext* context)
	{
		return *static_cast<TangentTriangle*>(context->m_pUserData);
	}

	int GetFaceCount(const SMikkTSpaceContext*)
	{
		return 1;
	}

	int GetFaceVertexCount(const SMikkTSpaceContext*, int)
	{
		return 3;
	}

	void GetPosition(const SMikkTSpaceContext* context, float position[], int, int vertex)
	{
		const size_t first = static_cast<size_t>(vertex) * 3;
		for (size_t axis = 0; axis < 3; axis++)
			position[axis] = GetTriangle(context).Positions.at(first + axis);
	}

	void GetNormal(const SMikkTSpaceContext*, float normal[], int, int)
	{
		normal[0] = 0.0f;
		normal[1] = 0.0f;
		normal[2] = 1.0f;
	}

	void GetTexCoord(const SMikkTSpaceContext* context, float texCoord[], int, int vertex)
	{
		const size_t first = static_cast<size_t>(vertex) * 2;
		texCoord[0] = GetTriangle(context).TexCoords.at(first);
		texCoord[1] = GetTriangle(context).TexCoords.at(first + 1);
	}

	void SetTangent(const SMikkTSpaceContext* context, const float tangent[], float sign, int, int vertex)
	{
		const size_t first = static_cast<size_t>(vertex) * 4;
		for (size_t axis = 0; axis < 3; axis++)
			GetTriangle(context).Tangents.at(first + axis) = tangent[axis];
		GetTriangle(context).Tangents.at(first + 3) = sign;
	}

	bool CheckMikkTSpace()
	{
		TangentTriangle triangle;
		SMikkTSpaceInterface callbacks = {};
		callbacks.m_getNumFaces = GetFaceCount;
		callbacks.m_getNumVerticesOfFace = GetFaceVertexCount;
		callbacks.m_getPosition = GetPosition;
		callbacks.m_getNormal = GetNormal;
		callbacks.m_getTexCoord = GetTexCoord;
		callbacks.m_setTSpaceBasic = SetTangent;
		SMikkTSpaceContext context = {};
		context.m_pInterface = &callbacks;
		context.m_pUserData = &triangle;
		bool tangentsMatch = genTangSpaceDefault(&context) != 0;
		for (size_t vertex = 0; vertex < 3; vertex++)
		{
			const float* tangent = &triangle.Tangents.at(vertex * 4);
			tangentsMatch = tangentsMatch && std::abs(tangent[0] - 1.0f) < 1e-5f && std::abs(tangent[1]) < 1e-5f
				&& std::abs(tangent[2]) < 1e-5f && tangent[3] == 1.0f;
		}
		return Expect(tangentsMatch, "MikkTSpace", "the tangents of a uv-aligned triangle are not (1, 0, 0) and +1");
	}

	// glslang compiles a vertex shader to SPIR-V with its default resource limits.
	bool CheckGlslang()
	{
		const glslang::Version version = glslang::GetVersion();
		bool passed = Expect(version.major == GLSLANG_VERSION_MAJOR && version.minor == GLSLANG_VERSION_MINOR
				&& version.patch == GLSLANG_VERSION_PATCH,
			"Glslang", "glslang::GetVersion() differs from the GLSLANG_VERSION_* of build_info.h");
		if (!glslang::InitializeProcess())
			return Expect(false, "Glslang", "glslang::InitializeProcess() failed");
		{
			const char* const source = "#version 450\nvoid main()\n{\n\tgl_Position = vec4(0.0);\n}\n";
			glslang::TShader shader(EShLangVertex);
			shader.setStrings(&source, 1);
			shader.setEnvInput(glslang::EShSourceGlsl, EShLangVertex, glslang::EShClientVulkan, 100);
			shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_3);
			shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);
			glslang::TProgram program;
			std::vector<unsigned int> spirv;
			if (shader.parse(GetDefaultResources(), 450, false, EShMsgDefault))
			{
				program.addShader(&shader);
				if (program.link(EShMsgDefault))
					glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex), spirv);
			}
			constexpr unsigned int SpirvMagicNumber = 0x07230203u;
			passed = Expect(!spirv.empty() && spirv.front() == SpirvMagicNumber, "Glslang",
						 "a minimal vertex shader did not compile to SPIR-V")
				&& passed;
		}
		glslang::FinalizeProcess();
		return passed;
	}

	// doctest's implementation is Vendor/Integration/DoctestImpl.cpp, which every test executable links.
	bool CheckDoctest()
	{
		return Expect(
			doctest::toString(true) == doctest::String("true"), "Doctest", "doctest::toString(true) is not \"true\"");
	}

	bool CheckAsio()
	{
		asio::io_context ioContext;
		std::error_code error;
		const asio::ip::address_v4 address = asio::ip::make_address_v4("127.0.0.1", error);
		return Expect(!error && address.is_loopback(), "Asio", "127.0.0.1 did not parse as a loopback address")
			&& Expect(ioContext.run() == 0, "Asio", "an io_context without work ran a handler");
	}

}

int main()
{
	try
	{
		// Every check runs, so one run names every failure.
		bool passed = CheckVulkanHeaders();
		passed = CheckGLFW() && passed;
		passed = CheckNVRHI() && passed;
		passed = CheckGLM() && passed;
		passed = CheckMiniaudio() && passed;
		passed = CheckLua() && passed;
		passed = CheckJolt() && passed;
		passed = CheckEnTT() && passed;
		passed = CheckImGui() && passed;
		passed = CheckSpdlog() && passed;
		passed = CheckNlohmannJson() && passed;
		passed = CheckCgltf() && passed;
		passed = CheckStb() && passed;
		passed = CheckMikkTSpace() && passed;
		passed = CheckGlslang() && passed;
		passed = CheckDoctest() && passed;
		passed = CheckAsio() && passed;
		if (!passed)
			return 1;
		std::puts("OnyxVendorSmoke: every vendored library is linked and answers as its headers describe");
		return 0;
	}
	catch (const std::exception& exception)
	{
		std::fprintf(stderr, "OnyxVendorSmoke: unexpected exception: %s\n", exception.what());
	}
	catch (...)
	{
		std::fprintf(stderr, "OnyxVendorSmoke: unexpected exception of an unknown type\n");
	}
	return 1;
}
