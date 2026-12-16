#include "oxpch.h"

#include "Onyx/Asset/Internal/AssetCache.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

namespace Onyx {

	namespace {

		constexpr AssetHandle PlayerHandle = AssetHandle(0x3f9a0c4e1b2d5e67);
		constexpr AssetHandle EnemyHandle = AssetHandle(0x3f9a0c4e1b2d5e68);
		constexpr AssetHandle WallHandle = AssetHandle(0x7eae51859a74ba89);

		Error MakeParseError()
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = "Assets/Scripts/Player.lua: a binary chunk" };
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetCache: an entry is found as its own type only, and a failure and an entry replace each other")
		{
			Utils::AssetCache cache;
			const Ref<const ScriptAsset> script = CreateRef<ScriptAsset>(ScriptAsset{ .Source = "return 1\n" });
			cache.SetLoaded(PlayerHandle, script);
			CHECK(cache.FindLoaded<ScriptAsset>(PlayerHandle) == script);
			CHECK(cache.FindLoaded<TextureData>(PlayerHandle) == nullptr);
			CHECK(cache.FindLoaded<ScriptAsset>(EnemyHandle) == nullptr);
			CHECK(cache.FindLoadedAsset(PlayerHandle) != nullptr);
			CHECK(cache.FindLoadedAsset(EnemyHandle) == nullptr);
			CHECK(cache.GetLoadedCount() == 1);

			// A failure drops the entry, and a later entry drops the failure
			cache.SetFailure(PlayerHandle, MakeParseError());
			CHECK(cache.FindLoaded<ScriptAsset>(PlayerHandle) == nullptr);
			const Error* failure = cache.FindFailure(PlayerHandle);
			REQUIRE(failure != nullptr);
			CHECK(failure->Code == ErrorCode::ParseError);
			CHECK(cache.GetLoadedCount() == 0);
			cache.SetLoaded(PlayerHandle, script);
			CHECK(cache.FindFailure(PlayerHandle) == nullptr);
			CHECK(cache.GetLoadedCount() == 1);

			// Dropping an entry leaves a failure alone, and dropping either of a handle that has none changes nothing
			cache.SetFailure(EnemyHandle, MakeParseError());
			cache.DropLoaded(EnemyHandle);
			CHECK(cache.FindFailure(EnemyHandle) != nullptr);
			cache.DropLoaded(PlayerHandle);
			cache.DropFailure(PlayerHandle);
			CHECK(cache.GetLoadedCount() == 0);
			CHECK(cache.FindFailure(EnemyHandle) != nullptr);
		}

		TEST_CASE("AssetCache: ReleaseUnused drops the entries that only the cache holds and keeps failures")
		{
			Utils::AssetCache cache;
			const Ref<const ScriptAsset> held = CreateRef<ScriptAsset>();
			cache.SetLoaded(PlayerHandle, held);
			cache.SetLoaded(EnemyHandle, CreateRef<ScriptAsset>());
			cache.SetFailure(WallHandle, MakeParseError());
			CHECK(cache.ReleaseUnused() == 1);
			CHECK(cache.FindLoaded<ScriptAsset>(PlayerHandle) == held);
			CHECK(cache.FindLoadedAsset(EnemyHandle) == nullptr);
			CHECK(cache.FindFailure(WallHandle) != nullptr);
			CHECK(cache.GetLoadedCount() == 1);
			CHECK(cache.ReleaseUnused() == 0);
		}

		TEST_CASE("AssetCache: DropFailures drops the failures that its predicate selects")
		{
			Utils::AssetCache cache;
			cache.SetFailure(PlayerHandle, MakeParseError());
			cache.SetFailure(EnemyHandle, Error{ .Code = ErrorCode::IOError, .Message = "the file is locked" });
			cache.SetFailure(WallHandle, Error{ .Code = ErrorCode::IOError, .Message = "the file is locked" });
			cache.DropFailures([](AssetHandle handle, const Error& error) {
				return handle != WallHandle && error.Code == ErrorCode::IOError;
			});
			CHECK(cache.FindFailure(PlayerHandle) != nullptr);
			CHECK(cache.FindFailure(EnemyHandle) == nullptr);
			CHECK(cache.FindFailure(WallHandle) != nullptr);
		}

		TEST_CASE("AssetCache: MarkWarned is true once per handle until ClearWarned")
		{
			Utils::AssetCache cache;
			CHECK(cache.MarkWarned(PlayerHandle));
			CHECK_FALSE(cache.MarkWarned(PlayerHandle));
			CHECK(cache.MarkWarned(EnemyHandle));
			cache.ClearWarned(PlayerHandle);
			CHECK(cache.MarkWarned(PlayerHandle));
			CHECK_FALSE(cache.MarkWarned(EnemyHandle));
			// Marks are independent of entries and failures
			cache.SetFailure(EnemyHandle, MakeParseError());
			cache.DropFailure(EnemyHandle);
			CHECK_FALSE(cache.MarkWarned(EnemyHandle));
		}
	}

}
