#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"

#include "Onyx/Asset/Internal/AssetText.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace Onyx {

	namespace {

		// The enumerator names, index = value
		constexpr std::array<std::string_view, 12> AssetTypeNames = { "None", "Texture", "Environment", "Model", "Mesh",
			"Material", "Prefab", "Scene", "Script", "AudioClip", "Font", "Other" };
		static_assert(AssetTypeNames.size() == static_cast<size_t>(AssetType::Other) + 1,
			"AssetTypeNames names every AssetType enumerator");

		// A source extension (lower case, with its '.') and the type of the files that carry it
		struct SourceExtension
		{
			std::string_view Extension = {};
			AssetType Type = AssetType::None;
		};

		// The source files of Design/Assets.md §2.1; every other extension is Other
		constexpr std::array<SourceExtension, 17> SourceExtensions = { {
			{ .Extension = ".png", .Type = AssetType::Texture },
			{ .Extension = ".jpg", .Type = AssetType::Texture },
			{ .Extension = ".jpeg", .Type = AssetType::Texture },
			{ .Extension = ".tga", .Type = AssetType::Texture },
			{ .Extension = ".bmp", .Type = AssetType::Texture },
			{ .Extension = ".hdr", .Type = AssetType::Environment },
			{ .Extension = ".gltf", .Type = AssetType::Model },
			{ .Extension = ".glb", .Type = AssetType::Model },
			{ .Extension = ".oxmat", .Type = AssetType::Material },
			{ .Extension = ".oxprefab", .Type = AssetType::Prefab },
			{ .Extension = ".oxscene", .Type = AssetType::Scene },
			{ .Extension = ".lua", .Type = AssetType::Script },
			{ .Extension = ".wav", .Type = AssetType::AudioClip },
			{ .Extension = ".ogg", .Type = AssetType::AudioClip },
			{ .Extension = ".flac", .Type = AssetType::AudioClip },
			{ .Extension = ".ttf", .Type = AssetType::Font },
			{ .Extension = ".otf", .Type = AssetType::Font },
		} };

	}

	template<>
	std::span<const std::string_view> GetEnumNames<AssetType>()
	{
		return AssetTypeNames;
	}

	std::string_view GetAssetTypeName(AssetType type)
	{
		const auto index = static_cast<size_t>(type);
		OX_CORE_ASSERT(index < AssetTypeNames.size(), "{} is not an AssetType enumerator", static_cast<uint32_t>(type));
		return index < AssetTypeNames.size() ? AssetTypeNames[index] : std::string_view();
	}

	std::optional<AssetType> ParseAssetType(std::string_view name)
	{
		const auto found = std::find(AssetTypeNames.begin(), AssetTypeNames.end(), name);
		if (found == AssetTypeNames.end())
			return std::nullopt;
		return static_cast<AssetType>(found - AssetTypeNames.begin());
	}

	AssetType GetAssetTypeForPath(std::string_view path)
	{
		// Platform's GetExtension reads the last segment: "" for a name without a '.' or with only a leading one
		const std::string_view extension = GetExtension(path);
		for (const SourceExtension& source : SourceExtensions)
		{
			if (Utils::EqualsIgnoringASCIICase(extension, source.Extension))
				return source.Type;
		}
		return AssetType::Other;
	}

	bool IsAssetFileName(std::string_view fileName)
	{
		// An empty name names no file
		if (fileName.empty() || fileName.front() == '.')
			return false;
		return !Utils::EndsWithIgnoringASCIICase(fileName, ".meta")
			&& !Utils::EqualsIgnoringASCIICase(fileName, "Thumbs.db")
			&& !Utils::EqualsIgnoringASCIICase(fileName, "desktop.ini");
	}

}
