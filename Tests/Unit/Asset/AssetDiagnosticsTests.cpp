#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The document of text; it REQUIREs, so a CHECK never calls it
		JSON Parse(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text, { .SourceName = "Expected" });
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		// The names of an enumeration as a vector, for one comparison; never throws, so a CHECK may call it
		template<typename T>
		std::vector<std::string_view> GetNames()
		{
			const std::span<const std::string_view> names = GetEnumNames<T>();
			return { names.begin(), names.end() };
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetDiagnostics: HasErrors is true exactly when an Error diagnostic is present")
		{
			std::vector<AssetDiagnostic> diagnostics;
			CHECK_FALSE(HasErrors(diagnostics));
			diagnostics.push_back({ .Severity = DiagnosticSeverity::Info, .Message = "Decoded 4 MiB." });
			diagnostics.push_back({ .Severity = DiagnosticSeverity::Warning, .Message = "A primitive was dropped." });
			CHECK_FALSE(HasErrors(diagnostics));
			diagnostics.push_back({ .Severity = DiagnosticSeverity::Error, .Message = "The file is truncated." });
			CHECK(HasErrors(diagnostics));
			CHECK(HasErrors(std::span(diagnostics).subspan(2)));
		}

		TEST_CASE("AssetDiagnostics: enumerators and records are written by name")
		{
			CHECK(GetNames<DiagnosticSeverity>() == std::vector<std::string_view>{ "Info", "Warning", "Error" });
			CHECK(GetNames<SubAssetStatus>()
				== std::vector<std::string_view>{ "Kept", "Renamed", "Reindexed", "Added", "Vanished" });
			CHECK(GetNames<AssetChangeKind>() == std::vector<std::string_view>{ "Added", "Modified", "Removed" });

			const AssetDiagnostic diagnostic = { .Severity = DiagnosticSeverity::Warning,
				.Path = "Assets/Models/Ship.glb",
				.Pointer = "/meshes/0/primitives/1",
				.Message = "The primitive has no POSITION and was dropped." };
			const JSON diagnosticJSON = ToJSON(GetTypeInfo<AssetDiagnostic>(), &diagnostic);
			const JSON expectedDiagnosticJSON =
				Parse(R"({"Message": "The primitive has no POSITION and was dropped.", )"
					  R"("Path": "Assets/Models/Ship.glb", )"
					  R"("Pointer": "/meshes/0/primitives/1", "Severity": "Warning"})");
			CHECK(diagnosticJSON == expectedDiagnosticJSON);

			const SubAssetChange change = { .Path = "Assets/Models/Ship.glb",
				.Handle = AssetHandle(0xae7b8d32da1f0fff),
				.Kind = AssetType::Mesh,
				.Index = 0,
				.Name = "Keel",
				.PreviousIndex = 0,
				.PreviousName = "Hull",
				.Status = SubAssetStatus::Renamed };
			const JSON changeJSON = ToJSON(GetTypeInfo<SubAssetChange>(), &change);
			const JSON expectedChangeJSON =
				Parse(R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", )"
					  R"("Name": "Keel", "Path": "Assets/Models/Ship.glb", )"
					  R"("PreviousIndex": 0, "PreviousName": "Hull", "Status": "Renamed"})");
			CHECK(changeJSON == expectedChangeJSON);

			// And read back by the same names
			SubAssetChange readBack;
			REQUIRE(FromJSON(GetTypeInfo<SubAssetChange>(), changeJSON, &readBack).IsOk());
			CHECK(readBack.Handle == change.Handle);
			CHECK(readBack.Kind == AssetType::Mesh);
			CHECK(readBack.PreviousName == "Hull");
			CHECK(readBack.Status == SubAssetStatus::Renamed);
		}
	}

}
