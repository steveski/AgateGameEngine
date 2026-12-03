#pragma once

#include "Onyx/Core/Base.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx {

	// 64-bit identifier of entities; 0 is null and generation is explicit (UUIDGenerator in Core/Random.h, C2). JSON
	// and Lua write it as 16 lowercase hex digits, null for 0 (Arch §8.2). A value type, usable from any thread.
	class UUID
	{
	public:
		constexpr UUID() = default;
		constexpr explicit UUID(uint64_t value)
			: m_Value(value)
		{}

		constexpr uint64_t GetValue() const { return m_Value; }
		constexpr bool IsNull() const { return m_Value == 0; }
		constexpr auto operator<=>(const UUID& other) const = default;

		// 16 lowercase hex digits, also for the null UUID (logs)
		std::string ToString() const;
		// Exactly 16 lowercase hex digits ("^[0-9a-f]{16}$") that are not all zeros, else nullopt
		static std::optional<UUID> Parse(std::string_view text);
	private:
		uint64_t m_Value = 0;
	};

	// Asset identity (Arch D32): the value semantics, JSON form and hashing of UUID, but a distinct type, so reflection
	// derives AssetRef fields from the member type and an asset reference can never be confused with an entity one.
	// 0 is null; 0x01-0xff are built-in assets, 0x100-0xffff are reserved, generated handles are >= FirstGenerated
	// (Arch §9.1, Assets.md §2.4). A value type, usable from any thread.
	class AssetHandle
	{
	public:
		static constexpr uint64_t FirstBuiltin = 0x01;
		static constexpr uint64_t LastBuiltin = 0xff;
		static constexpr uint64_t FirstGenerated = 0x10000;

		constexpr AssetHandle() = default;
		constexpr explicit AssetHandle(uint64_t value)
			: m_Value(value)
		{}

		constexpr uint64_t GetValue() const { return m_Value; }
		constexpr bool IsValid() const { return m_Value != 0; }
		constexpr bool IsBuiltin() const { return m_Value >= FirstBuiltin && m_Value <= LastBuiltin; }
		constexpr auto operator<=>(const AssetHandle& other) const = default;

		// 16 lowercase hex digits, also for the null handle (logs)
		std::string ToString() const;
		// Exactly 16 lowercase hex digits ("^[0-9a-f]{16}$") that are not all zeros, else nullopt
		static std::optional<AssetHandle> Parse(std::string_view text);
		// A new handle from the edit-time UUIDGenerator (editor, importers, tools), never below FirstGenerated. Main
		// thread; asserts that UUIDGenerator::InitializeEditTime ran.
		static AssetHandle Generate();
	private:
		uint64_t m_Value = 0;
	};

}

namespace std {

	// For lookups only: simulation, files and hashes never iterate an unordered container (Arch §14)
	template<>
	struct hash<Onyx::UUID>
	{
		size_t operator()(const Onyx::UUID& uuid) const noexcept { return std::hash<uint64_t>()(uuid.GetValue()); }
	};

	// For lookups only, as std::hash<Onyx::UUID>
	template<>
	struct hash<Onyx::AssetHandle>
	{
		size_t operator()(const Onyx::AssetHandle& handle) const noexcept
		{
			return std::hash<uint64_t>()(handle.GetValue());
		}
	};

}
