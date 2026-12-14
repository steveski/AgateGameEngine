#include "oxpch.h"

#include "Onyx/Platform/Internal/ExtendedLengthPath.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	namespace {

		constexpr std::string_view ExtendedPrefix = "\\\\?\\";
		constexpr std::string_view ExtendedUNCPrefix = "\\\\?\\UNC\\";
		constexpr std::string_view DevicePrefix = "\\\\.\\";

		bool IsASCIILetter(char character)
		{
			return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
		}

	}

	std::optional<std::string> MakeExtendedLengthPath(std::string_view path)
	{
		std::string text(path);
		std::replace(text.begin(), text.end(), '/', '\\');
		if (text.starts_with(ExtendedPrefix) || text.starts_with(DevicePrefix))
			return text;

		// The root, which ".." never leaves: "\\?\C:\" for a drive, "\\?\UNC\server\share\" for a share
		std::string extended;
		size_t start = 0;
		if (text.size() >= 3 && IsASCIILetter(text[0]) && text[1] == ':' && text[2] == '\\')
		{
			extended = std::string(ExtendedPrefix) + text.substr(0, 3);
			start = 3;
		}
		else if (text.starts_with("\\\\"))
		{
			const size_t serverEnd = std::min(text.find('\\', 2), text.size());
			const size_t shareEnd =
				serverEnd < text.size() ? std::min(text.find('\\', serverEnd + 1), text.size()) : text.size();
			extended = std::string(ExtendedUNCPrefix) + text.substr(2, shareEnd - 2) + '\\';
			start = std::min(shareEnd + 1, text.size());
		}
		else
		{
			return std::nullopt;
		}

		std::vector<std::string_view> segments;
		const std::string_view rest = std::string_view(text).substr(start);
		size_t segmentStart = 0;
		while (segmentStart <= rest.size())
		{
			const size_t segmentEnd = std::min(rest.find('\\', segmentStart), rest.size());
			const std::string_view segment = rest.substr(segmentStart, segmentEnd - segmentStart);
			if (segment == "..")
			{
				if (!segments.empty())
					segments.pop_back();
			}
			else if (!segment.empty() && segment != ".")
			{
				segments.push_back(segment);
			}
			segmentStart = segmentEnd + 1;
		}
		for (size_t index = 0; index < segments.size(); ++index)
		{
			if (index > 0)
				extended += '\\';
			extended.append(segments[index]);
		}
		return extended;
	}

	std::string RemoveExtendedLengthPrefix(std::string_view path)
	{
		std::string generic;
		if (path.starts_with(ExtendedUNCPrefix))
		{
			generic = "//";
			path.remove_prefix(ExtendedUNCPrefix.size());
		}
		else if (path.starts_with(ExtendedPrefix))
		{
			path.remove_prefix(ExtendedPrefix.size());
		}
		generic.append(path);
		std::replace(generic.begin(), generic.end(), '\\', '/');
		return generic;
	}

}
