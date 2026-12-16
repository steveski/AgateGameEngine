#include "oxpch.h"

#include "Onyx/Scene/PrefabLibrary.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with the prefab cache. The library listens to the AssetManager as the header promises, Get reports Unsupported and
// change notifications have nothing to drop.
namespace Onyx {

	PrefabLibrary::PrefabLibrary(AssetManager& assets, SceneReadContext readContext)
		: m_Assets(assets), m_ReadContext(std::move(readContext))
	{
		m_Assets.AddListener(this);
	}

	PrefabLibrary::~PrefabLibrary()
	{
		m_Assets.RemoveListener(this);
	}

	Result<Ref<const Prefab>> PrefabLibrary::Get(AssetHandle)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "PrefabLibrary::Get is unsupported: the prefab library is a stub",
			.Hint = "WP 3.4 implements Scene's components and serialization (Arch D109)" };
	}

	void PrefabLibrary::OnAssetsChanged(std::span<const AssetChange>)
	{}

}
