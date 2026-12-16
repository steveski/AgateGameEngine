#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		// The handles of Design/Assets.md §2.2's Model example, two meshes that share a name and a script
		constexpr AssetHandle ShipHandle = AssetHandle(0x8f3a6c1e2b4d5f70);
		constexpr AssetHandle HullHandle = AssetHandle(0xae7b8d32da1f0fff);
		constexpr AssetHandle MastHandle = AssetHandle(0x22cef15cb85f3a7d);
		constexpr AssetHandle WoodHandle = AssetHandle(0xbe8d73ba35f9fef5);
		constexpr AssetHandle SailHandle = AssetHandle(0x5a11000000000002);
		constexpr AssetHandle SecondSailHandle = AssetHandle(0x5a11000000000003);
		constexpr AssetHandle PlayerHandle = AssetHandle(0x3f9a0c4e1b2d5e67);

		constexpr std::string_view CallerPointer = "/Entities/0/Components/MeshRenderer/Mesh";

		void RequireOk(const Result<void>& result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
		}

		AssetMetadata MakeSubAsset(AssetHandle handle, AssetType kind, uint32_t index, std::string name)
		{
			return AssetMetadata{ .Handle = handle,
				.Type = kind,
				.Path = "Assets/Models/Ship.glb",
				.Parent = ShipHandle,
				.SubAssetIndex = index,
				.Name = std::move(name) };
		}

		// The built-ins, Assets/Models/Ship.glb with the meshes Hull (#0) and Mast (#1), the material Wood (#0) and
		// the unnamed meshes #2 and #3 that share the name "Sail", and Assets/Scripts/Player.lua
		AssetRegistry MakeRegistry()
		{
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			RequireOk(registry.Add(AssetMetadata{ .Handle = ShipHandle,
				.Type = AssetType::Model,
				.Path = "Assets/Models/Ship.glb",
				.Settings = GetDefaultImportSettings(AssetType::Model) }));
			RequireOk(registry.Add(MakeSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));
			RequireOk(registry.Add(MakeSubAsset(MastHandle, AssetType::Mesh, 1, "Mast")));
			RequireOk(registry.Add(MakeSubAsset(WoodHandle, AssetType::Material, 0, "Wood")));
			RequireOk(registry.Add(MakeSubAsset(SailHandle, AssetType::Mesh, 2, "Sail")));
			RequireOk(registry.Add(MakeSubAsset(SecondSailHandle, AssetType::Mesh, 3, "Sail")));
			RequireOk(registry.Add(AssetMetadata{
				.Handle = PlayerHandle, .Type = AssetType::Script, .Path = "Assets/Scripts/Player.lua" }));
			return registry;
		}

		// The handle that reference resolves to; a failed check otherwise
		AssetHandle Resolve(const AssetRegistry& registry, std::string_view reference, AssetType expected)
		{
			const Result<AssetHandle> resolved = ResolveAssetReference(registry, reference, expected, CallerPointer);
			if (!resolved.IsOk())
			{
				FAIL_CHECK(resolved.GetError().ToString());
				return AssetHandle();
			}
			return resolved.GetValue();
		}

	}

	TEST_SUITE("Asset")
	{
		// The two AssetHandle cases test Core, which has merged, so they run from WP 3.0 on
		TEST_CASE("AssetHandle: Parse accepts only ^[0-9a-f]{16}$")
		{
			CHECK(AssetHandle::Parse("8f3a6c1e2b4d5f70") == ShipHandle);
			CHECK(AssetHandle::Parse("0000000000000001") == BuiltinAssets::CubeMesh);
			for (const std::string_view text :
				{ "", "8F3A6C1E2B4D5F70", "8f3a6c1e2b4d5f7", "08f3a6c1e2b4d5f70", "8f3a6c1e2b4d5f7g",
					" 8f3a6c1e2b4d5f7", "8f3a6c1e2b4d5f70 ", "0x8f3a6c1e2b4d5f", "0000000000000000" })
			{
				CAPTURE(text);
				CHECK(AssetHandle::Parse(text) == std::nullopt);
			}
		}

		TEST_CASE("AssetHandle: Generate never returns a reserved value")
		{
			UUIDGenerator::InitializeEditTime(Random(20261215).GetState());
			for (int draw = 0; draw < 10000; ++draw)
			{
				const AssetHandle handle = AssetHandle::Generate();
				CHECK(handle.IsValid());
				CHECK_FALSE(handle.IsBuiltin());
				CHECK(handle.GetValue() >= AssetHandle::FirstGenerated);
			}
		}

		TEST_CASE("AssetReference: resolves handles, Assets/ paths, Builtin/ paths and sub-asset name and #index paths"
			* OX_TEST_PENDING("3.1"))
		{
			const AssetRegistry registry = MakeRegistry();
			CHECK(Resolve(registry, "ae7b8d32da1f0fff", AssetType::Mesh) == HullHandle);
			CHECK(Resolve(registry, "3f9a0c4e1b2d5e67", AssetType::None) == PlayerHandle);
			CHECK(Resolve(registry, "Assets/Scripts/Player.lua", AssetType::Script) == PlayerHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb", AssetType::Model) == ShipHandle);
			CHECK(Resolve(registry, "Builtin/Meshes/Cube", AssetType::Mesh) == BuiltinAssets::CubeMesh);
			CHECK(Resolve(registry, "Builtin/Materials/Red", AssetType::Material) == BuiltinAssets::RedMaterial);
			CHECK(Resolve(registry, "Builtin/Textures/Checker", AssetType::Texture) == BuiltinAssets::CheckerTexture);
			CHECK(Resolve(registry, "Builtin/Environments/Studio", AssetType::Environment)
				== BuiltinAssets::StudioEnvironment);
			CHECK(Resolve(registry, "Builtin/Fonts/Mono", AssetType::Font) == BuiltinAssets::MonoFont);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Mesh/Hull", AssetType::Mesh) == HullHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Mesh/#1", AssetType::Mesh) == MastHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Mesh/#2", AssetType::Mesh) == SailHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Mesh/#3", AssetType::Mesh) == SecondSailHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Material/Wood", AssetType::Material) == WoodHandle);
			CHECK(Resolve(registry, "Assets/Models/Ship.glb/Material/#0", AssetType::Material) == WoodHandle);

			// The registry's own path forms resolve back to their handles
			CHECK(registry.GetReferencePath(HullHandle) == "Assets/Models/Ship.glb/Mesh/Hull");
			CHECK(registry.GetReferencePath(SailHandle) == "Assets/Models/Ship.glb/Mesh/#2");
			CHECK(registry.GetReferencePath(BuiltinAssets::CubeMesh) == "Builtin/Meshes/Cube");
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Mesh/#1") == MastHandle);
		}

		TEST_CASE(
			"AssetReference: malformed input is InvalidArgument with the caller's pointer" * OX_TEST_PENDING("3.1"))
		{
			const AssetRegistry registry = MakeRegistry();
			for (const std::string_view reference : { "", "Assets/../Assets/Scripts/Player.lua",
					 "Assets\\Scripts\\Player.lua", "Assets//Scripts/Player.lua", "Assets/Scripts/Player.lua/",
					 "AE7B8D32DA1F0FFF", "Engine/Fonts/Roboto-Medium.ttf", "/Assets/Scripts/Player.lua",
					 "C:/Assets/Scripts/Player.lua", "Scripts/Player.lua", "Assets/Models/Ship.glb/Mesh/Sail" })
			{
				CAPTURE(reference);
				const Result<AssetHandle> resolved =
					ResolveAssetReference(registry, reference, AssetType::None, CallerPointer);
				REQUIRE_FALSE(resolved.IsOk());
				CHECK(resolved.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(resolved.GetError().Pointer == CallerPointer);
				CHECK_FALSE(resolved.GetError().Hint.empty());
			}

			// Documents pass their own code (Arch D33)
			const Result<AssetHandle> inDocument = ResolveAssetReference(
				registry, "Assets\\Scripts\\Player.lua", AssetType::Script, "/Script", ErrorCode::ParseError);
			REQUIRE_FALSE(inDocument.IsOk());
			CHECK(inDocument.GetError().Code == ErrorCode::ParseError);
			CHECK(inDocument.GetError().Pointer == "/Script");

			// The shared name "Sail" hints at both index paths
			const Result<AssetHandle> ambiguous =
				ResolveAssetReference(registry, "Assets/Models/Ship.glb/Mesh/Sail", AssetType::Mesh, CallerPointer);
			REQUIRE_FALSE(ambiguous.IsOk());
			CHECK(ambiguous.GetError().Hint.find("Assets/Models/Ship.glb/Mesh/#2") != std::string::npos);
			CHECK(ambiguous.GetError().Hint.find("Assets/Models/Ship.glb/Mesh/#3") != std::string::npos);
		}

		TEST_CASE("AssetReference: a wrong type names both types and suggests sub-asset paths" * OX_TEST_PENDING("3.1"))
		{
			const AssetRegistry registry = MakeRegistry();
			const Result<AssetHandle> resolved =
				ResolveAssetReference(registry, "Assets/Models/Ship.glb", AssetType::Mesh, CallerPointer);
			REQUIRE_FALSE(resolved.IsOk());
			const Error& error = resolved.GetError();
			CHECK(error.Code == ErrorCode::InvalidArgument);
			CHECK(error.Pointer == CallerPointer);
			CHECK(error.Message.find("Model") != std::string::npos);
			CHECK(error.Message.find("Mesh") != std::string::npos);
			CHECK(error.Hint.find("Assets/Models/Ship.glb/Mesh/Hull") != std::string::npos);

			// A handle of the wrong type fails alike
			const Result<AssetHandle> byHandle =
				ResolveAssetReference(registry, "3f9a0c4e1b2d5e67", AssetType::Material, CallerPointer);
			REQUIRE_FALSE(byHandle.IsOk());
			CHECK(byHandle.GetError().Message.find("Script") != std::string::npos);
			CHECK(byHandle.GetError().Message.find("Material") != std::string::npos);
		}

		TEST_CASE("AssetReference: an unknown path suggests the case-insensitive match" * OX_TEST_PENDING("3.1"))
		{
			const AssetRegistry registry = MakeRegistry();
			const Result<AssetHandle> resolved =
				ResolveAssetReference(registry, "Assets/scripts/player.lua", AssetType::Script, CallerPointer);
			REQUIRE_FALSE(resolved.IsOk());
			CHECK(resolved.GetError().Code == ErrorCode::NotFound);
			CHECK(resolved.GetError().Pointer == CallerPointer);
			CHECK(resolved.GetError().Hint.find("Assets/Scripts/Player.lua") != std::string::npos);
			CHECK(registry.FindEquivalentPath("Assets/scripts/player.lua") == "Assets/Scripts/Player.lua");

			// Built-ins use plural folders and sub-assets singular ones: each failure suggests the other form
			const Result<AssetHandle> singular =
				ResolveAssetReference(registry, "Builtin/Mesh/Cube", AssetType::Mesh, CallerPointer);
			REQUIRE_FALSE(singular.IsOk());
			CHECK(singular.GetError().Code == ErrorCode::NotFound);
			CHECK(singular.GetError().Hint.find("Builtin/Meshes/Cube") != std::string::npos);
			const Result<AssetHandle> plural =
				ResolveAssetReference(registry, "Assets/Models/Ship.glb/Meshes/Hull", AssetType::Mesh, CallerPointer);
			REQUIRE_FALSE(plural.IsOk());
			CHECK(plural.GetError().Code == ErrorCode::NotFound);
			CHECK(plural.GetError().Hint.find("Assets/Models/Ship.glb/Mesh/Hull") != std::string::npos);

			// An unknown handle is NotFound too
			const Result<AssetHandle> unknown =
				ResolveAssetReference(registry, "0123456789abcdef", AssetType::None, CallerPointer);
			REQUIRE_FALSE(unknown.IsOk());
			CHECK(unknown.GetError().Code == ErrorCode::NotFound);
		}
	}

}
