#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"

// A font asset (Design/Assets.md §3.3, §7): the file as it is, whose face 0 the Renderer rasterizes into SDF glyph
// pages (Renderer.md §13). stb_truetype is unsafe on malformed files ("NO SECURITY GUARANTEE"), so fonts are trusted
// data (§10, §14): the engine's own and the project's, which FontImporter's checks (A13) validate where a font is
// imported (asset.import, OnyxCooker) and which report a failure in the editor. The editor also serves a project font
// only while its bytes equal those of a successful validation (IAssetDataSource::ReadRuntimeData, §6), so a font
// file placed under Assets/ by other means never reaches stb_truetype unchecked there; the player running a project
// directory loads it as read (the accepted risk of §14). Plain values; thread-compatible.
namespace Onyx {

	// A TrueType or OpenType font (AssetManager::Get<FontAsset>)
	struct FontAsset
	{
		static constexpr AssetType StaticType = AssetType::Font;

		// The whole .ttf or .otf file as read (the import checks allow at most MaxFontFileSize bytes); face 0 is used.
		// Empty only in GetOrFallback's fallback for a missing Default font (AssetManager.h), which lays out and draws
		// nothing and never reaches stbtt_InitFont.
		Buffer Data = {};
	};

}
