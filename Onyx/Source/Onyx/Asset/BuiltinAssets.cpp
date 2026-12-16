#include "oxpch.h"

#include "Onyx/Asset/BuiltinAssets.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/TextureData.h"

#include <string_view>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Register adds nothing, the factories return default-constructed values and no built-in has an engine file.
namespace Onyx {

	void BuiltinAssets::Register(AssetRegistry&)
	{}

	MeshData BuiltinAssets::CreateMesh(AssetHandle)
	{
		return {};
	}

	MaterialAsset BuiltinAssets::CreateMaterial(AssetHandle)
	{
		return {};
	}

	TextureData BuiltinAssets::CreateTexture(AssetHandle)
	{
		return {};
	}

	std::string_view BuiltinAssets::GetEngineResourcePath(AssetHandle)
	{
		return {};
	}

}
