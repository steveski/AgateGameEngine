#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/JSON.h"
#include "OnyxTools/Cook/AssetCooker.h"

#include <cstdint>
#include <span>
#include <string_view>

// OnyxCooker's report (Design/Assets.md §8): an Onyx JSON document (Arch §8.2) that the cook form prints on stdout and
// writes to --report
namespace Onyx::Cooker {

	// The report's root "Type" and "FormatVersion" (docs/Decisions.md, 3.amend-5, Q-e)
	inline constexpr std::string_view CookReportType = "CookReport";
	inline constexpr uint32_t CookReportFormatVersion = 1;

	// The report of a cook: the root keys FormatVersion and Type, then Products [{Type, Index, Name, Handle, Key,
	// File}], SubAssets [{Kind, Index, Name, Handle}] and Diagnostics [{Severity, Path, Pointer, Message}], each in the
	// order given. Type, Kind and Severity are enumerator names; a handle is 16 lowercase hex digits (null for a null
	// sub-asset handle) and a key 64; File is the product's entry name, relative to the output directory, which holds
	// its entries flat (CookSource). WriteJSON gives the canonical text, which fails only for a string that is not
	// well-formed UTF-8. Pure; any thread.
	JSON MakeCookReport(std::span<const CookedProduct> products, std::span<const SubAssetRecord> subAssets,
		std::span<const AssetDiagnostic> diagnostics);

}
