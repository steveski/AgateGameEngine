#include "oxpch.h"

#include "Onyx/Asset/Internal/PakRegistry.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace Onyx::Utils {

	Result<PakRegistry> PakRegistry::Read(const PakFile& pak)
	{
		const std::string sourceName = JoinPath(pak.GetPath(), DocumentPath);
		const PakEntry* document = pak.Find(DocumentPath);
		if (document == nullptr)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{} is missing: the pak {} has no asset registry", sourceName, pak.GetPath()),
				.Hint = "Export the game again" };
		}
		const uint64_t maxBytes = JSONParseOptions().MaxBytes;
		if (document->Size > maxBytes)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{} holds {} bytes, more than the {} bytes of the JSON limit", sourceName,
					document->Size, maxBytes),
				.Hint = "Export the game again" };
		}
		const Result<Buffer> bytes = pak.Read(*document);
		if (!bytes.IsOk())
			return bytes.GetError();
		const Result<JSON> parsed = ParseJSON(bytes.GetValue().GetText(), { .SourceName = sourceName });
		if (!parsed.IsOk())
			return parsed.GetError();
		Result<std::vector<AssetRegistryEntry>> entries =
			DeserializeAssetRegistryDocument(parsed.GetValue(), sourceName);
		if (!entries.IsOk())
			return entries.GetError();

		PakRegistry registry;
		registry.m_Entries = std::move(entries).GetValue();
		for (size_t index = 0; index < registry.m_Entries.size(); ++index)
		{
			const AssetRegistryEntry& entry = registry.m_Entries[index];
			if (pak.Find(entry.Data) == nullptr)
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("{}: the data {} of {} is not in the pak", sourceName, entry.Data,
						entry.Parent.IsValid() ? fmt::format("the sub-asset {}", entry.Handle.ToString()) : entry.Path),
					.Pointer = AppendJSONPointer(AppendJSONPointer("/Assets", index), "Data"),
					.Hint = "Export the game again" };
			}
			registry.m_Indices.emplace(entry.Handle, index);
		}
		return registry;
	}

	AssetRefreshReport PakRegistry::Register(AssetRegistry& registry) const
	{
		// The document sorts a model's sub-assets before the model itself ("Material" < "Model"), so every file
		// registers first
		AssetRefreshReport report;
		for (const bool isSubAssetPass : { false, true })
		{
			for (const AssetRegistryEntry& entry : m_Entries)
			{
				if (entry.Parent.IsValid() != isSubAssetPass)
					continue;
				AssetMetadata metadata = { .Handle = entry.Handle,
					.Type = entry.AssetType,
					.Path = entry.Path,
					.Parent = entry.Parent,
					.SubAssetIndex = entry.Index,
					.Name = entry.Name,
					.Settings = entry.Settings };
				if (const Result<void> added = registry.Add(std::move(metadata)); !added.IsOk())
				{
					report.Diagnostics.push_back({ .Severity = DiagnosticSeverity::Error,
						.Path = entry.Path,
						.Message = fmt::format("The pak's asset {} is not registered: {}", entry.Handle.ToString(),
							added.GetError().Message) });
					continue;
				}
				report.Changes.push_back({ .Handle = entry.Handle,
					.Type = entry.AssetType,
					.Kind = AssetChangeKind::Added,
					.Path = entry.Path });
			}
		}
		std::ranges::sort(report.Changes, [](const AssetChange& left, const AssetChange& right) {
			return std::tie(left.Path, left.Handle) < std::tie(right.Path, right.Handle);
		});
		std::ranges::stable_sort(report.Diagnostics, {}, &AssetDiagnostic::Path);
		return report;
	}

	const std::string* PakRegistry::FindData(AssetHandle handle) const
	{
		const auto index = m_Indices.find(handle);
		return index == m_Indices.end() ? nullptr : &m_Entries[index->second].Data;
	}

}
