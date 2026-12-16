#include "oxpch.h"

#include "Onyx/Asset/Internal/SubAssetPath.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The kind of a singular kind folder, exact case; nullopt for any other segment ("Meshes", "mesh", "Model")
		std::optional<AssetType> ParseKindFolder(std::string_view folder)
		{
			for (const AssetType kind : { AssetType::Mesh, AssetType::Material, AssetType::Texture })
			{
				if (folder == GetAssetTypeName(kind))
					return kind;
			}
			return std::nullopt;
		}

	}

	bool IsSubAssetKind(AssetType type)
	{
		return type == AssetType::Mesh || type == AssetType::Material || type == AssetType::Texture;
	}

	bool IsBeforeInMetaOrder(AssetType leftKind, uint32_t leftIndex, AssetType rightKind, uint32_t rightIndex)
	{
		if (leftKind != rightKind)
			return GetAssetTypeName(leftKind) < GetAssetTypeName(rightKind);
		return leftIndex < rightIndex;
	}

	std::vector<SubAssetPath> ParseSubAssetPaths(std::string_view path)
	{
		std::vector<SubAssetPath> readings;
		// Each '/' that has text before it may end the file part; the kind folder follows it up to the next '/'
		for (size_t separator = path.find('/'); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			const size_t folderStart = separator + 1;
			const size_t folderEnd = path.find('/', folderStart);
			if (folderEnd == std::string_view::npos)
				break;
			const std::optional<AssetType> kind = ParseKindFolder(path.substr(folderStart, folderEnd - folderStart));
			const std::string_view last = path.substr(folderEnd + 1);
			if (separator == 0 || !kind.has_value() || last.empty())
				continue;
			readings.push_back(SubAssetPath{
				.File = path.substr(0, separator), .Kind = *kind, .Name = last, .Index = ParseSubAssetIndex(last) });
		}
		return readings;
	}

	std::optional<uint32_t> ParseSubAssetIndex(std::string_view text)
	{
		constexpr size_t MaxDigits = 10; // 4294967295
		if (text.size() < 2 || text.size() > 1 + MaxDigits || text.front() != '#')
			return std::nullopt;
		const std::string_view digits = text.substr(1);
		if (digits.size() > 1 && digits.front() == '0')
			return std::nullopt;
		uint64_t value = 0;
		for (const char digit : digits)
		{
			if (digit < '0' || digit > '9')
				return std::nullopt;
			value = value * 10 + static_cast<uint64_t>(digit - '0');
		}
		if (value > std::numeric_limits<uint32_t>::max())
			return std::nullopt;
		return static_cast<uint32_t>(value);
	}

	std::string FormatSubAssetIndex(uint32_t index)
	{
		return fmt::format("#{}", index);
	}

	std::string MakeSubAssetPath(std::string_view file, AssetType kind, std::string_view last)
	{
		OX_CORE_ASSERT(IsSubAssetKind(kind), "A sub-asset path needs the kind Mesh, Material or Texture, not {}",
			static_cast<uint32_t>(kind));
		return fmt::format("{}/{}/{}", file, GetAssetTypeName(kind), last);
	}

}
