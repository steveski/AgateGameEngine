#include "oxpch.h"

#include "Onyx/Scene/PrefabLibrary.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"

#include <string>
#include <utility>

// The prefab cache of Design/Scene.md §7: one read and one validation per handle, kept until a change notification
// names the handle, and a failure until any change notification, so a broken prefab is read and logged once
namespace Onyx {

	namespace {

		// The failure of a handle that no asset is registered under, worded as AssetManager words it
		Error MakeUnregisteredError(AssetHandle handle)
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("No asset has the handle {}", handle.ToString()),
				.Hint = "The prefab may be deleted or not imported yet; asset.refresh registers new files" };
		}

		// The prefab of the registered asset metadata, whose reference path is path: its runtime bytes, parsed and
		// validated by Prefab::Load with readTemplate, whose SourceName becomes path
		Result<Ref<const Prefab>> ReadPrefab(AssetManager& assets, const AssetMetadata& metadata,
			const std::string& path, const SceneReadContext& readTemplate)
		{
			if (metadata.Type != AssetType::Prefab)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("{} is a {}; Prefab expected", path, GetAssetTypeName(metadata.Type)),
					.Hint = "Pass the handle of a Prefab asset (.oxprefab)" };
			}
			const Result<Buffer> bytes = assets.ReadRuntimeData(metadata.Handle);
			if (!bytes.IsOk())
				return bytes.GetError();
			const Result<JSON> document = ParseJSON(bytes.GetValue().GetText(), { .SourceName = path });
			if (!document.IsOk())
				return document.GetError();
			SceneReadContext context = readTemplate;
			context.SourceName = path;
			return Prefab::Load(document.GetValue(), context);
		}

	}

	PrefabLibrary::PrefabLibrary(AssetManager& assets, SceneReadContext readContext)
		: m_Assets(assets), m_ReadContext(std::move(readContext))
	{
		// A prefab is a document whatever the caller reads otherwise (Scene.md §4): a well-formed handle that names no
		// registered asset is kept with a warning, and each read collects its own diagnostics
		m_ReadContext.Code = ErrorCode::ParseError;
		m_ReadContext.Diagnostics = {};
		m_Assets.AddListener(this);
	}

	PrefabLibrary::~PrefabLibrary()
	{
		m_Assets.RemoveListener(this);
	}

	Result<Ref<const Prefab>> PrefabLibrary::Get(AssetHandle handle)
	{
		if (const auto prefab = m_Prefabs.find(handle); prefab != m_Prefabs.end())
			return prefab->second;
		if (const auto failure = m_Failures.find(handle); failure != m_Failures.end())
			return failure->second;

		// The log names the asset's path, or the handle when no asset is registered under it
		const AssetRegistry& registry = m_Assets.GetRegistry();
		const AssetMetadata* metadata = registry.Find(handle);
		const std::string name = metadata != nullptr ? registry.GetReferencePath(handle) : handle.ToString();
		Result<Ref<const Prefab>> prefab = metadata != nullptr
			? ReadPrefab(m_Assets, *metadata, name, m_ReadContext)
			: Result<Ref<const Prefab>>(MakeUnregisteredError(handle));
		if (prefab.IsOk())
		{
			m_Prefabs.emplace(handle, prefab.GetValue());
			return prefab;
		}

		// Cached, so it is logged once until a change notification drops it
		OX_CORE_ERROR("Prefab {} cannot be used: {}", name, prefab.GetError().ToString());
		m_Failures.emplace(handle, prefab.GetError());
		return prefab;
	}

	void PrefabLibrary::OnAssetsChanged(std::span<const AssetChange> changes)
	{
		for (const AssetChange& change : changes)
			m_Prefabs.erase(change.Handle);
		// A failure can depend on other files (from Phase 9, a script's declared fields), so any change drops them all,
		// those of the named handles included
		if (!changes.empty())
			m_Failures.clear();
	}

}
