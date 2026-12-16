#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"

// A font asset (Design/Assets.md §3.3, §7): the file as it is, whose face 0 the Renderer rasterizes into SDF glyph
// pages (Renderer.md §13). stb_truetype is unsafe on malformed files ("NO SECURITY GUARANTEE"), so fonts are trusted
// data (§10, §14): the engine's own and the project's, which FontImporter's checks (A13) validate where a font is
// imported (asset.import, OnyxCooker) and which report a failure in the editor. Loading checks nothing: a font file
// placed under Assets/ by other means loads unchecked. Plain values; thread-compatible.
namespace Onyx {

	// A TrueType or OpenType font (AssetManager::Get<FontAsset>)
	struct FontAsset
	{
		static constexpr AssetType StaticType = AssetType::Font;

		// The whole .ttf or .otf file as read, unchecked (the import checks allow at most MaxFontFileSize bytes);
		// face 0 is used
		Buffer Data = {};
	};

}
