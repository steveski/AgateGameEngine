#include "OnyxCooker/CookReport.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"

#include <span>
#include <string>
#include <utility>

namespace Onyx::Cooker {

	JSON MakeCookReport(std::span<const CookedProduct> products, std::span<const SubAssetRecord> subAssets,
		std::span<const AssetDiagnostic> diagnostics)
	{
		// CookedProduct is no reflected type (an OnyxTools value), so its entries are built here; the sub-asset rows
		// and diagnostics are reflected and written as everywhere else (Arch §8.2)
		JSON productEntries = JSON::array();
		for (const CookedProduct& product : products)
		{
			JSON entry = JSON::object();
			entry["Type"] = std::string(GetAssetTypeName(product.Type));
			entry["Index"] = product.Index;
			entry["Name"] = product.Name;
			entry["Handle"] = product.Handle.ToString();
			entry["Key"] = ToHex(product.Key);
			entry["File"] = std::string(GetFileName(product.File));
			productEntries.push_back(std::move(entry));
		}

		JSON subAssetEntries = JSON::array();
		for (const SubAssetRecord& record : subAssets)
			subAssetEntries.push_back(ToJSON(GetTypeInfo<SubAssetRecord>(), &record));

		JSON diagnosticEntries = JSON::array();
		for (const AssetDiagnostic& diagnostic : diagnostics)
			diagnosticEntries.push_back(ToJSON(GetTypeInfo<AssetDiagnostic>(), &diagnostic));

		JSON report = JSON::object();
		report["FormatVersion"] = CookReportFormatVersion;
		report["Type"] = std::string(CookReportType);
		report["Products"] = std::move(productEntries);
		report["SubAssets"] = std::move(subAssetEntries);
		report["Diagnostics"] = std::move(diagnosticEntries);
		return report;
	}

}
