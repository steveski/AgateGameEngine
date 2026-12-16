#include "oxpch.h"

#include "OnyxTools/Cook/CookedWriters.h"

#include "Onyx/Core/Log.h"

#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.2 replaces this file.
// Every writer reports Unsupported, so nothing is cooked yet.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the cooked-format writers are a stub", operation),
				.Hint = "WP 3.2 implements the importers and the cooker (Arch D109)" };
		}

	}

	Result<Buffer> WriteCookedMesh(const MeshData&)
	{
		return MakeStubError("WriteCookedMesh");
	}

	Result<Buffer> WriteCookedTexture(const TextureData&)
	{
		return MakeStubError("WriteCookedTexture");
	}

	Result<Buffer> WriteCookedEnvironment(const EnvironmentData&)
	{
		return MakeStubError("WriteCookedEnvironment");
	}

	Result<Buffer> WriteCookedModel(const ModelData&)
	{
		return MakeStubError("WriteCookedModel");
	}

	Result<Buffer> WriteCookedMaterial(const MaterialAsset&)
	{
		return MakeStubError("WriteCookedMaterial");
	}

	Result<Buffer> WriteCookedClipInfo(const CookedClipInfo&)
	{
		return MakeStubError("WriteCookedClipInfo");
	}

}
