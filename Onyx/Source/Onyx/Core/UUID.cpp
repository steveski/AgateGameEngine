#include "oxpch.h"

#include "Onyx/Core/UUID.h"

#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Random.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx {

	std::string UUID::ToString() const
	{
		return ToHex64(m_Value);
	}

	std::optional<UUID> UUID::Parse(std::string_view text)
	{
		const std::optional<uint64_t> value = ParseHex64(text);
		if (!value || *value == 0)
			return std::nullopt;
		return UUID(*value);
	}

	std::string AssetHandle::ToString() const
	{
		return ToHex64(m_Value);
	}

	std::optional<AssetHandle> AssetHandle::Parse(std::string_view text)
	{
		const std::optional<uint64_t> value = ParseHex64(text);
		if (!value || *value == 0)
			return std::nullopt;
		return AssetHandle(*value);
	}

	AssetHandle AssetHandle::Generate()
	{
		// UUIDGenerator never yields a value below FirstGenerated, so generated handles stay clear of the built-ins
		return AssetHandle(UUIDGenerator::GetEditTime().Next().GetValue());
	}

}
