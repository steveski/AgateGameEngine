#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>

namespace Onyx {

	TEST_SUITE("Core")
	{
		TEST_CASE("UUID: ToString and Parse round-trip, while uppercase, 15 digits and all zeros are rejected")
		{
			for (const uint64_t value : { uint64_t{ 1 }, uint64_t{ 0xff }, uint64_t{ 0x10000 },
					 uint64_t{ 0x0123456789abcdefu }, uint64_t{ 0xfedcba9876543210u }, UINT64_MAX })
			{
				CAPTURE(value);
				const UUID uuid(value);
				const std::string text = uuid.ToString();
				CHECK(text.size() == 16);
				CHECK(UUID::Parse(text) == uuid);
			}
			CHECK(UUID(0x0123456789abcdefu).ToString() == "0123456789abcdef");

			// The null UUID prints for logs, but is never parsed: JSON writes it as null
			CHECK(UUID().IsNull());
			CHECK(UUID().ToString() == "0000000000000000");
			CHECK(UUID::Parse("0000000000000000") == std::nullopt);

			CHECK(UUID::Parse("0123456789ABCDEF") == std::nullopt);
			CHECK(UUID::Parse("0123456789abcdeF") == std::nullopt);
			CHECK(UUID::Parse("123456789abcdef") == std::nullopt);
			CHECK(UUID::Parse("00123456789abcdef") == std::nullopt);
			CHECK(UUID::Parse("0123456789abcdeg") == std::nullopt);
			CHECK(UUID::Parse("{123456789abcdef") == std::nullopt);
			CHECK(UUID::Parse("") == std::nullopt);
			CHECK(UUID(5) < UUID(6));
		}

		TEST_CASE("AssetHandle: the UUID text rules, the built-in range and edit-time generation")
		{
			const AssetHandle handle(0x0123456789abcdefu);
			CHECK(handle.ToString() == "0123456789abcdef");
			CHECK(AssetHandle::Parse("0123456789abcdef") == handle);
			CHECK(AssetHandle::Parse("0123456789ABCDEF") == std::nullopt);
			CHECK(AssetHandle::Parse("123456789abcdef") == std::nullopt);
			CHECK(AssetHandle::Parse("0000000000000000") == std::nullopt);
			CHECK(AssetHandle().ToString() == "0000000000000000");
			CHECK_FALSE(AssetHandle().IsValid());

			CHECK(AssetHandle(0x01).IsBuiltin());
			CHECK(AssetHandle(0xff).IsBuiltin());
			CHECK_FALSE(AssetHandle(0x100).IsBuiltin());
			CHECK_FALSE(AssetHandle().IsBuiltin());

			// Generate draws from the edit-time generator: the same values as a generator of the same state
			const RandomState state = Random(1234).GetState();
			UUIDGenerator::InitializeEditTime(state);
			UUIDGenerator reference(state);
			for (int draw = 0; draw < 100; ++draw)
			{
				const AssetHandle generated = AssetHandle::Generate();
				CHECK(generated.GetValue() == reference.Next().GetValue());
				CHECK(generated.GetValue() >= AssetHandle::FirstGenerated);
			}
		}
	}

}
