#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"

#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every reader reports Unsupported and the version and extension queries return neutral values.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Asset module is a stub", operation),
				.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
		}

	}

	std::optional<uint32_t> GetImporterVersion(AssetType)
	{
		return std::nullopt;
	}

	std::optional<uint32_t> GetCookedFormatVersion(AssetType)
	{
		return std::nullopt;
	}

	std::string_view GetCookedExtension(AssetType)
	{
		return {};
	}

	Result<std::span<const std::byte>> ReadCookedPayload(std::span<const std::byte>, AssetType)
	{
		return MakeStubError("ReadCookedPayload");
	}

	Result<MeshData> ReadCookedMesh(const Buffer&)
	{
		return MakeStubError("ReadCookedMesh");
	}

	Result<TextureData> ReadCookedTexture(const Buffer&)
	{
		return MakeStubError("ReadCookedTexture");
	}

	Result<EnvironmentData> ReadCookedEnvironment(const Buffer&)
	{
		return MakeStubError("ReadCookedEnvironment");
	}

	Result<ModelData> ReadCookedModel(const Buffer&)
	{
		return MakeStubError("ReadCookedModel");
	}

	Result<CookedClipInfo> ReadCookedClipInfo(const Buffer&)
	{
		return MakeStubError("ReadCookedClipInfo");
	}

}
