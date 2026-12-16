#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/ScriptImporter.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

namespace Onyx {

	namespace {

		constexpr std::string_view ScriptPath = "Assets/Scripts/Player.lua";

		Testing::ImportCapture ImportScript(std::string_view text)
		{
			const ScriptImporter importer{};
			return Testing::CaptureImport(
				importer, Testing::MakeImportSource(ScriptPath, Buffer::Copy(text), std::monostate{}));
		}

		// Checks that capture failed with one error about the script and cooked nothing
		void CheckRefused(const Testing::ImportCapture& capture)
		{
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Error) == 1);
			const AssetDiagnostic* error = capture.FindDiagnostic(DiagnosticSeverity::Error);
			REQUIRE(error != nullptr);
			CHECK(error->Path == ScriptPath);
			CHECK(capture.Products.empty());
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("ScriptImporter: UTF-8 text passes with or without a byte order mark and cooks nothing"
			* OX_TEST_PENDING("3.2"))
		{
			std::string_view text;
			SUBCASE("ASCII")
			{
				text = "local speed = 4\nprint(speed)\n";
			}
			SUBCASE("A byte order mark and two-, three- and four-byte sequences")
			{
				text = "\xEF\xBB\xBF"
					   "local name = 'Gr\xC3\xBC"
					   "n \xE2\x82\xAC \xF0\x9F\x8E\xAE'\n";
			}
			SUBCASE("No bytes")
			{
				text = "";
			}

			const Testing::ImportCapture capture = ImportScript(text);
			CHECK(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
			// The file is loaded as it is (ReadScriptAsset): nothing is cooked and nothing is listed
			CHECK(capture.Products.empty());
			CHECK(capture.SubAssets.empty());
		}

		TEST_CASE("ScriptImporter: a binary chunk is an error" * OX_TEST_PENDING("3.2"))
		{
			// Lua's precompiled chunks start with "\x1BLua"; a byte order mark in front hides none
			std::string_view text;
			SUBCASE("At the start")
			{
				text = "\x1B"
					   "Lua\x54";
			}
			SUBCASE("After a byte order mark")
			{
				text = "\xEF\xBB\xBF\x1B"
					   "Lua\x54";
			}

			CheckRefused(ImportScript(text));
		}

		TEST_CASE("ScriptImporter: invalid UTF-8 is an error" * OX_TEST_PENDING("3.2"))
		{
			std::string_view text;
			SUBCASE("A sequence cut off at the end")
			{
				text = "local name = '\xC3";
			}
			SUBCASE("An overlong encoding")
			{
				text = "local slash = '\xC0\xAF'\n";
			}
			SUBCASE("An encoded surrogate")
			{
				text = "local surrogate = '\xED\xA0\x80'\n";
			}
			SUBCASE("A byte that UTF-8 never uses")
			{
				text = "local byte = '\xFF'\n";
			}

			CheckRefused(ImportScript(text));
		}

		TEST_CASE("ScriptImporter: a file above MaxScriptFileSize is an error" * OX_TEST_PENDING("3.2"))
		{
			// One Lua comment that is a byte longer than the limit; at the limit it passes
			std::string text = "--";
			text.resize(static_cast<size_t>(MaxScriptFileSize), '-');
			const Testing::ImportCapture atLimit = ImportScript(text);
			CHECK(atLimit.Succeeded);
			CHECK(atLimit.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);

			text.push_back('-');
			CheckRefused(ImportScript(text));
		}
	}

}
