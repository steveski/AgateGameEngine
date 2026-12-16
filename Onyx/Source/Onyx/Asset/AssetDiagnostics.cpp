#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"

#include "Onyx/Core/Reflection.h"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<DiagnosticSeverity>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Info", "Warning", "Error" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<SubAssetStatus>()
	{
		static constexpr std::array<std::string_view, 5> Names = { "Kept", "Renamed", "Reindexed", "Added",
			"Vanished" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<AssetChangeKind>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Added", "Modified", "Removed" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<AssetDiagnostic>& type)
	{
		type.Name("AssetDiagnostic").Documentation("One problem or fact about one file, from an import, scan or load.");
		type.Field("Severity", &AssetDiagnostic::Severity, "How serious it is: Info, Warning or Error.");
		type.Field("Path", &AssetDiagnostic::Path,
			"Project path of the file concerned: the source, its .meta or a dependency.");
		type.Field("Pointer", &AssetDiagnostic::Pointer,
			"RFC 6901 JSON Pointer into the glTF JSON, .meta or .oxmat; empty when none applies.");
		type.Field("Message", &AssetDiagnostic::Message, "One sentence naming the offending item.");
	}

	template<>
	void DescribeType(TypeBuilder<SubAssetChange>& type)
	{
		type.Name("SubAssetChange").Documentation("What re-importing did to one sub-asset of a source.");
		type.Field("Path", &SubAssetChange::Path, "Project path of the parent file.");
		type.Field("Handle", &SubAssetChange::Handle,
			"The sub-asset's handle, kept when Renamed or Reindexed; the lost handle when Vanished.");
		type.Field("Kind", &SubAssetChange::Kind, "Mesh, Material or Texture.");
		type.Field("Index", &SubAssetChange::Index, "The index after the import; the recorded one when Vanished.");
		type.Field("Name", &SubAssetChange::Name, "The name after the import; the recorded one when Vanished.");
		type.Field("PreviousIndex", &SubAssetChange::PreviousIndex,
			"The recorded index; equal to Index unless Reindexed, and Index when Added.");
		type.Field("PreviousName", &SubAssetChange::PreviousName,
			"The recorded name; equal to Name unless Renamed, and Name when Added.");
		type.Field("Status", &SubAssetChange::Status, "Kept, Renamed, Reindexed, Added or Vanished.");
	}

	bool HasErrors(std::span<const AssetDiagnostic> diagnostics)
	{
		return std::any_of(diagnostics.begin(), diagnostics.end(),
			[](const AssetDiagnostic& diagnostic) { return diagnostic.Severity == DiagnosticSeverity::Error; });
	}

}
