#include "oxpch.h"

#include "Onyx/Asset/Internal/AssetText.h"

#include <algorithm>
#include <string_view>

namespace Onyx::Utils {

	bool EqualsIgnoringASCIICase(std::string_view left, std::string_view right)
	{
		return left.size() == right.size()
			&& std::equal(left.begin(), left.end(), right.begin(), [](char leftCharacter, char rightCharacter) {
				   return ToASCIILower(leftCharacter) == ToASCIILower(rightCharacter);
			   });
	}

	bool EndsWithIgnoringASCIICase(std::string_view text, std::string_view suffix)
	{
		return text.size() >= suffix.size()
			&& EqualsIgnoringASCIICase(text.substr(text.size() - suffix.size()), suffix);
	}

}
