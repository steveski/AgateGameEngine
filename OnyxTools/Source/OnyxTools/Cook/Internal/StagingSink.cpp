#include "oxpch.h"

#include "OnyxTools/Cook/Internal/StagingSink.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The position of product (type, index) in the order in which importers write products: AssetType by value,
		// then Index
		uint64_t GetProductOrder(AssetType type, uint32_t index)
		{
			return (uint64_t{ static_cast<uint32_t>(type) } << 32u) | index;
		}

		Digest256 HashBytes(std::span<const std::byte> bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			return hash.Finalize();
		}

	}

	std::vector<std::optional<Digest256>> ComputeSourceDigests(const ImportSource& source)
	{
		std::vector<std::optional<Digest256>> digests;
		digests.reserve(source.Files.size() + 1);
		digests.emplace_back(HashBytes(source.Bytes.GetBytes()));
		for (const ImportFile& file : source.Files)
		{
			if (file.Bytes.has_value())
				digests.emplace_back(HashBytes(file.Bytes->GetBytes()));
			else
				digests.emplace_back(std::nullopt);
		}
		return digests;
	}

	StagingSink::StagingSink(
		AssetMeta meta, std::vector<std::optional<Digest256>> sources, std::string_view outputDirectory)
		: m_Meta(std::move(meta)), m_Sources(std::move(sources)), m_OutputDirectory(outputDirectory)
	{
		OX_CORE_ASSERT(GetImporterVersion(m_Meta.AssetType).has_value(),
			"Only cooked source types stage products, not AssetType {}", static_cast<uint32_t>(m_Meta.AssetType));

		m_ProductOrder.resize(m_Meta.SubAssets.size());
		for (size_t entryIndex = 0; entryIndex < m_ProductOrder.size(); ++entryIndex)
			m_ProductOrder[entryIndex] = entryIndex;
		std::ranges::sort(m_ProductOrder, {}, [this](size_t entryIndex) { return GetEntryOrder(entryIndex); });
	}

	uint64_t StagingSink::GetEntryOrder(size_t entryIndex) const
	{
		const SubAssetRecord& record = m_Meta.SubAssets[entryIndex];
		return GetProductOrder(record.Kind, record.Index);
	}

	const SubAssetRecord* StagingSink::FindSubAsset(AssetType kind, uint32_t index) const
	{
		const uint64_t order = GetProductOrder(kind, index);
		const auto found = std::ranges::lower_bound(
			m_ProductOrder, order, {}, [this](size_t entryIndex) { return GetEntryOrder(entryIndex); });
		if (found == m_ProductOrder.end() || GetEntryOrder(*found) != order)
			return nullptr;
		return &m_Meta.SubAssets[*found];
	}

	CookKey StagingSink::ComputeKey(AssetType type, uint32_t index)
	{
		// MakeCookKeyInputs serializes the whole .meta for the canonical texts, so it runs once per product type
		if (!m_KeyInputs.has_value() || m_KeyInputs->ProductType != type)
			m_KeyInputs = MakeCookKeyInputs(m_Meta, type, index, m_Sources);
		m_KeyInputs->ProductIndex = index;
		return ComputeCookKey(*m_KeyInputs);
	}

	Result<void> StagingSink::Write(AssetType type, uint32_t index, Buffer cookedBytes)
	{
		if (m_Failure.has_value())
			return *m_Failure;

		const bool isOwnProduct = type == m_Meta.AssetType && index == 0;
		const SubAssetRecord* subAsset = isOwnProduct ? nullptr : FindSubAsset(type, index);
		OX_CORE_ASSERT(isOwnProduct || subAsset != nullptr,
			"An importer wrote product ({}, {}), which is neither its source's own product nor a sub-asset of its "
			"table",
			static_cast<uint32_t>(type), index);
		OX_CORE_ASSERT(m_Products.empty()
				|| GetProductOrder(m_Products.back().Type, m_Products.back().Index) < GetProductOrder(type, index),
			"An importer wrote product ({}, {}) out of (Type, Index) order", static_cast<uint32_t>(type), index);

		StagedProduct product{ .Type = type,
			.Index = index,
			.Name = subAsset != nullptr ? subAsset->Name : std::string(),
			.Handle = subAsset != nullptr ? subAsset->Handle : m_Meta.Handle,
			.Key = ComputeKey(type, index) };
		product.File = JoinPath(m_OutputDirectory, ToHex(product.Key) + std::string(GetCookedExtension(type)));

		// The writer is destroyed with its temporary file on every failure below, so nothing of the product stays
		const auto fail = [&](const Error& error) {
			m_Failure = Error{ .Code = error.Code,
				.Message = fmt::format("Cannot stage the cooked {} {} as {}: {}", GetAssetTypeName(type), index,
					product.File, error.Message),
				.Pointer = error.Pointer,
				.Hint = error.Hint };
			return *m_Failure;
		};
		Result<Scope<AtomicFileWriter>> writer = AtomicFileWriter::Create(product.File);
		if (!writer.IsOk())
			return fail(writer.GetError());
		product.Writer = std::move(writer).GetValue();
		if (const Result<void> written = product.Writer->Write(cookedBytes.GetBytes()); !written.IsOk())
			return fail(written.GetError());
		if (const Result<void> closed = product.Writer->Close(); !closed.IsOk())
			return fail(closed.GetError());
		m_Products.push_back(std::move(product));
		return {};
	}

}
