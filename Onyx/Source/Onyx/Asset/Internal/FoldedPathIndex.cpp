#include "oxpch.h"

#include "Onyx/Asset/Internal/FoldedPathIndex.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		// Upper case to lower case in ASCII, Latin-1 Supplement, Greek and Cyrillic: Platform's FoldCodePoint
		// (Design/Core.md C11), whose letters beyond these and Unicode normalization are KI-2.4-1
		char32_t FoldCodePoint(char32_t value)
		{
			if (value >= U'A' && value <= U'Z')
				return value + 0x20;
			if (value >= 0xC0 && value <= 0xDE && value != 0xD7) // À-Þ without the multiplication sign
				return value + 0x20;
			if (value >= 0x391 && value <= 0x3A9 && value != 0x3A2) // Α-Ω without the unassigned U+03A2
				return value + 0x20;
			if (value >= 0x400 && value <= 0x40F) // Ѐ-Џ
				return value + 0x50;
			if (value >= 0x410 && value <= 0x42F) // А-Я
				return value + 0x20;
			return value;
		}

		bool IsContinuationByte(uint8_t byte)
		{
			return byte >= 0x80 && byte <= 0xBF;
		}

		// Conflict: level (path itself, or the directory of path that ends at level's length) folds equal to
		// equivalent, a held path or directory spelled otherwise. The message names both spellings, as
		// ProjectPathSet's does.
		Error MakeCaseCollisionError(std::string_view path, std::string_view level, std::string_view equivalent)
		{
			if (level.size() == path.size())
			{
				return Error{ .Code = ErrorCode::Conflict,
					.Message = fmt::format(
						"The asset path '{}' collides with '{}': they differ only in case", path, equivalent),
					.Hint = "Windows and macOS treat both as one file, so rename one of them" };
			}
			return Error{ .Code = ErrorCode::Conflict,
				.Message = fmt::format(
					"The directory '{}' of the asset path '{}' collides with '{}': they differ only in case", level,
					path, equivalent),
				.Hint = "Windows and macOS treat both as one directory, so spell it alike in every path" };
		}

	}

	Result<void> FoldedPathIndex::CheckInsert(std::string_view path) const
	{
		// The key of a level of path is the folded text before its end, with a '/' for a directory: keys holds both,
		// since folding keeps every '/' at its offset
		const std::string keys = FoldProjectPath(path) + '/';
		OX_CORE_ASSERT(keys.size() == path.size() + 1, "Folding changed the length of the asset path '{}'", path);

		// The longest level that the index holds decides, as in ProjectPathSet: the index holds every directory of
		// its paths in one spelling, so a directory spelled alike there is spelled alike above it too
		for (size_t length = path.size(); length > 0;)
		{
			auto entry = m_Entries.find(std::string_view(keys).substr(0, length));
			if (entry == m_Entries.end())
				entry = m_Entries.find(std::string_view(keys).substr(0, length + 1));
			if (entry != m_Entries.end())
			{
				const std::string_view level = path.substr(0, length);
				const Entry& held = entry->second;
				if (held.Spelling != level)
					return MakeCaseCollisionError(path, level, held.Spelling);
				const bool isPathLevel = length == path.size();
				if (isPathLevel && !held.IsDirectory)
				{
					return Error{ .Code = ErrorCode::Conflict,
						.Message = fmt::format("The asset path '{}' is taken already", path),
						.Hint = "Give each asset its own path" };
				}
				if (isPathLevel)
				{
					return Error{ .Code = ErrorCode::Conflict,
						.Message = fmt::format("The asset path '{}' is the directory of other assets", path),
						.Hint = "A file cannot share its path with a directory, so rename one of them" };
				}
				if (!held.IsDirectory)
				{
					return Error{ .Code = ErrorCode::Conflict,
						.Message = fmt::format(
							"The asset path '{}' lies below '{}', which is the path of another asset", path, level),
						.Hint = "A file cannot be the directory of another path, so rename one of them" };
				}
				return {};
			}
			const size_t separator = path.rfind('/', length - 1);
			if (separator == std::string_view::npos)
				break;
			length = separator;
		}
		return {};
	}

	void FoldedPathIndex::Insert(std::string_view path)
	{
		OX_CORE_ASSERT(
			CheckInsert(path).IsOk(), "The asset path '{}' cannot join the index: CheckInsert refuses it", path);
		const std::string folded = FoldProjectPath(path);
		for (size_t separator = path.find('/'); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			const auto [directory, isNew] = m_Entries.try_emplace(folded.substr(0, separator + 1));
			if (isNew)
			{
				directory->second.Spelling = std::string(path.substr(0, separator));
				directory->second.IsDirectory = true;
			}
			++directory->second.PathCount;
		}
		m_Entries.insert_or_assign(
			folded, Entry{ .Spelling = std::string(path), .IsDirectory = false, .PathCount = 0 });
	}

	void FoldedPathIndex::Erase(std::string_view path)
	{
		const std::string folded = FoldProjectPath(path);
		const auto entry = m_Entries.find(folded);
		const bool isHeld = entry != m_Entries.end() && !entry->second.IsDirectory && entry->second.Spelling == path;
		OX_CORE_ASSERT(isHeld, "The asset path '{}' is not in the index", path);
		if (!isHeld)
			return;
		m_Entries.erase(entry);
		for (size_t separator = path.find('/'); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			const auto directory = m_Entries.find(std::string_view(folded).substr(0, separator + 1));
			OX_CORE_ASSERT(directory != m_Entries.end() && directory->second.PathCount > 0,
				"The directory of the asset path '{}' that ends at byte {} is not in the index", path, separator);
			if (directory != m_Entries.end() && --directory->second.PathCount == 0)
				m_Entries.erase(directory);
		}
	}

	std::optional<std::string_view> FoldedPathIndex::FindEquivalent(std::string_view path) const
	{
		const auto entry = m_Entries.find(FoldProjectPath(path));
		if (entry == m_Entries.end() || entry->second.IsDirectory || entry->second.Spelling == path)
			return std::nullopt;
		return std::string_view(entry->second.Spelling);
	}

	std::string FoldProjectPath(std::string_view path)
	{
		// Only ASCII letters and two-byte sequences fold: every letter of the folded ranges lies in U+00C0-U+042F, and
		// its lower case below U+0800. A byte in 0xC2-0xDF followed by a continuation byte is always such a sequence
		// in UTF-8 (continuation bytes never lie in 0xC2-0xDF), so this scan folds exactly what Platform's decoding
		// fold does, ill-formed bytes included, which both keep.
		std::string folded(path);
		for (size_t offset = 0; offset < folded.size(); ++offset)
		{
			const auto byte = static_cast<uint8_t>(folded[offset]);
			if (byte >= 'A' && byte <= 'Z')
			{
				folded[offset] = static_cast<char>(byte + 0x20);
				continue;
			}
			if (byte < 0xC2 || byte > 0xDF || offset + 1 >= folded.size())
				continue;
			const auto next = static_cast<uint8_t>(folded[offset + 1]);
			if (!IsContinuationByte(next))
				continue;
			const char32_t value = (static_cast<char32_t>(byte & 0x1Fu) << 6u) | static_cast<char32_t>(next & 0x3Fu);
			const char32_t lower = FoldCodePoint(value);
			folded[offset] = static_cast<char>(0xC0u | (lower >> 6u));
			folded[offset + 1] = static_cast<char>(0x80u | (lower & 0x3Fu));
			++offset;
		}
		return folded;
	}

}
