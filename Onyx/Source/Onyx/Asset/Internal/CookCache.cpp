#include "oxpch.h"

#include "Onyx/Asset/Internal/CookCache.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <utility>

namespace Onyx::Utils {

	std::string GetCookedEntryPath(std::string_view projectDirectory, const CookKey& key, AssetType productType)
	{
		const std::string_view extension = GetCookedExtension(productType);
		OX_CORE_ASSERT(!extension.empty(), "Only cooked product types have cache entries");
		return JoinPath(JoinPath(projectDirectory, ".onyx/Cache/Cooked"), ToHex(key) + std::string(extension));
	}

	AssetMeta MakeMetaMirror(const AssetRegistry& registry, const AssetMetadata& file)
	{
		AssetMeta meta = { .AssetType = file.Type, .Handle = file.Handle, .Importer = file.Settings };
		for (const AssetMetadata* subAsset : registry.GetSubAssets(file.Handle))
		{
			meta.SubAssets.push_back({ .Handle = subAsset->Handle,
				.Kind = subAsset->Type,
				.Index = subAsset->SubAssetIndex,
				.Name = subAsset->Name });
		}
		return meta;
	}

	std::vector<ProductID> GetCookedProducts(const AssetMeta& meta)
	{
		std::vector<ProductID> products;
		products.reserve(meta.SubAssets.size() + 1);
		products.push_back({ .Type = meta.AssetType, .Index = 0 });
		for (const SubAssetRecord& record : meta.SubAssets)
			products.push_back({ .Type = record.Kind, .Index = record.Index });
		return products;
	}

	Digest256 ComputeValidationIdentity(const std::optional<Digest256>& digest, const ImportSettings& importer)
	{
		// Only this process compares identities, so any unambiguous layout serves: a tag, the digest's presence and
		// bytes, then the settings text (a failure to write it is deterministic too)
		SHA256 hash;
		hash.Update(std::string_view("OnyxValidation\0", 15));
		hash.Update(std::string_view(digest.has_value() ? "\1" : "\0", 1));
		if (digest.has_value())
			hash.Update(*digest);
		const Result<std::string> settings = WriteJSON(SerializeImportSettings(importer));
		hash.Update(
			settings.IsOk() ? std::string_view(settings.GetValue()) : std::string_view(settings.GetError().Message));
		return hash.Finalize();
	}

	const CookAttempt* CookCache::FindAttempt(AssetHandle source) const
	{
		const auto attempt = m_Attempts.find(source);
		return attempt == m_Attempts.end() ? nullptr : &attempt->second;
	}

	bool CookCache::HasAttempted(AssetHandle source, const Digest256& identity) const
	{
		const CookAttempt* attempt = FindAttempt(source);
		return attempt != nullptr && attempt->Identity == identity;
	}

	bool CookCache::HasFailed(AssetHandle source, const Digest256& identity) const
	{
		const CookAttempt* attempt = FindAttempt(source);
		return attempt != nullptr && !attempt->Succeeded && attempt->Identity == identity;
	}

	void CookCache::RecordAttempt(AssetHandle source, CookAttempt attempt)
	{
		m_Attempts.insert_or_assign(source, std::move(attempt));
	}

	void CookCache::SetIdentity(AssetHandle source, const std::optional<Digest256>& identity)
	{
		if (const auto attempt = m_Attempts.find(source); attempt != m_Attempts.end())
		{
			attempt->second.Identity = identity;
			attempt->second.Unpublished.clear();
		}
	}

	void CookCache::SetUnpublished(AssetHandle source, const Digest256& identity, std::vector<ProductID> products)
	{
		const auto attempt = m_Attempts.find(source);
		if (attempt != m_Attempts.end() && attempt->second.Succeeded && attempt->second.Identity == identity)
			attempt->second.Unpublished = std::move(products);
	}

	bool CookCache::IsUnpublished(AssetHandle source, const Digest256& identity, const ProductID& product) const
	{
		const CookAttempt* attempt = FindAttempt(source);
		return attempt != nullptr && attempt->Succeeded && attempt->Identity == identity
			&& std::ranges::find(attempt->Unpublished, product) != attempt->Unpublished.end();
	}

	void CookCache::ReconcileAttempt(AssetHandle source, const Digest256& identity)
	{
		const auto attempt = m_Attempts.find(source);
		if (attempt == m_Attempts.end())
			return;
		if (!attempt->second.Identity.has_value())
			attempt->second.Identity = identity;
		else if (*attempt->second.Identity != identity)
			m_Attempts.erase(attempt);
	}

	void CookCache::PruneAttempts(const std::function<bool(AssetHandle source)>& keep)
	{
		std::erase_if(m_Attempts, [&](const auto& attempt) { return !keep(attempt.first); });
	}

	bool CookCache::IsValidatedFont(const Digest256& digest) const
	{
		return m_ValidatedFonts.contains(digest);
	}

	void CookCache::AddValidatedFont(const Digest256& digest)
	{
		m_ValidatedFonts.insert(digest);
	}

	const Result<std::vector<std::string>>* CookCache::FindDependencies(
		std::string_view path, const Digest256& sourceDigest) const
	{
		const auto list = m_Dependencies.find(path);
		if (list == m_Dependencies.end() || list->second.SourceDigest != sourceDigest)
			return nullptr;
		return &list->second.Dependencies;
	}

	void CookCache::SetDependencies(
		std::string_view path, const Digest256& sourceDigest, Result<std::vector<std::string>> dependencies)
	{
		m_Dependencies.insert_or_assign(
			std::string(path), DependencyList{ .SourceDigest = sourceDigest, .Dependencies = std::move(dependencies) });
	}

	void CookCache::PruneDependencies(const std::function<bool(std::string_view path)>& keep)
	{
		std::erase_if(m_Dependencies, [&](const auto& list) { return !keep(list.first); });
	}

}
