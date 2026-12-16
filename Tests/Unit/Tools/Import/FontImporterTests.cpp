#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/FontImporter.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		// ImGui's fonts, which Onyx ships as its built-in fonts (Design/Assets.md §8, D26)
		constexpr std::string_view RobotoFile = "Vendor/ImGui/misc/fonts/Roboto-Medium.ttf";
		constexpr std::string_view CousineFile = "Vendor/ImGui/misc/fonts/Cousine-Regular.ttf";

		// The sfnt table directory (OpenType "Table directory"): a 12-byte header with numTables at offset 4, then one
		// 16-byte record per table: tag, checksum, offset and length, big-endian
		constexpr size_t TableDirectoryHeaderSize = 12;
		constexpr size_t TableRecordSize = 16;

		Testing::ImportCapture ImportFont(Buffer bytes)
		{
			const FontImporter importer{};
			return Testing::CaptureImport(
				importer, Testing::MakeImportSource("Assets/Fonts/Body.ttf", std::move(bytes), std::monostate{}));
		}

		std::vector<std::byte> ReadFontBytes(std::string_view file)
		{
			const Buffer bytes = Testing::ReadRepositoryFile(file);
			const std::span<const std::byte> data = bytes.GetBytes();
			return std::vector<std::byte>(data.begin(), data.end());
		}

		uint32_t ReadBigEndian(std::span<const std::byte> bytes, size_t offset, size_t size)
		{
			uint32_t value = 0;
			for (size_t index = 0; index < size; ++index)
				value = (value << 8u) | std::to_integer<uint32_t>(bytes[offset + index]);
			return value;
		}

		void WriteBigEndian32(std::vector<std::byte>& bytes, size_t offset, uint32_t value)
		{
			for (size_t index = 0; index < 4; ++index)
				bytes[offset + index] = static_cast<std::byte>((value >> (24 - 8 * index)) & 0xFFu);
		}

		size_t GetTableCount(std::span<const std::byte> font)
		{
			REQUIRE(font.size() >= TableDirectoryHeaderSize);
			return ReadBigEndian(font, 4, 2);
		}

		// The offset of the table record of tag in font's table directory; a missing tag fails the running case
		size_t FindTableRecord(std::span<const std::byte> font, std::string_view tag)
		{
			const size_t tableCount = GetTableCount(font);
			for (size_t table = 0; table < tableCount; ++table)
			{
				const size_t record = TableDirectoryHeaderSize + table * TableRecordSize;
				REQUIRE(record + TableRecordSize <= font.size());
				bool matches = true;
				for (size_t index = 0; index < 4; ++index)
					matches = matches && std::to_integer<char>(font[record + index]) == tag[index];
				if (matches)
					return record;
			}
			const std::string message = "The font has no table " + std::string(tag);
			FAIL(message);
			return 0;
		}

		// A TrueType collection of faceCount faces, all of them font: the 'ttcf' header (version 1.0, one offset per
		// face) followed by font, whose table offsets, which count from the start of the file, move by the header's
		// size
		std::vector<std::byte> MakeCollection(std::span<const std::byte> font, uint32_t faceCount)
		{
			const auto headerSize = static_cast<uint32_t>(12 + 4 * size_t{ faceCount });
			std::vector<std::byte> collection(headerSize);
			for (size_t index = 0; index < 4; ++index)
				collection[index] = static_cast<std::byte>("ttcf"[index]);
			WriteBigEndian32(collection, 4, 0x00010000);
			WriteBigEndian32(collection, 8, faceCount);
			for (size_t face = 0; face < faceCount; ++face)
				WriteBigEndian32(collection, 12 + 4 * face, headerSize);
			collection.insert(collection.end(), font.begin(), font.end());
			const size_t tableCount = GetTableCount(font);
			for (size_t table = 0; table < tableCount; ++table)
			{
				const size_t offsetField = headerSize + TableDirectoryHeaderSize + table * TableRecordSize + 8;
				REQUIRE(offsetField + 4 <= collection.size());
				WriteBigEndian32(collection, offsetField, ReadBigEndian(collection, offsetField, 4) + headerSize);
			}
			return collection;
		}

		void WriteBigEndian16(std::vector<std::byte>& bytes, size_t offset, uint32_t value)
		{
			bytes[offset] = static_cast<std::byte>((value >> 8u) & 0xFFu);
			bytes[offset + 1] = static_cast<std::byte>(value & 0xFFu);
		}

		// The offset of table tag of font, from its table record
		size_t GetTableOffset(std::span<const std::byte> font, std::string_view tag)
		{
			return ReadBigEndian(font, FindTableRecord(font, tag) + 8, 4);
		}

		// The cmap subtable that stb_truetype uses in Roboto and in Cousine: the last encoding record of either font is
		// a Unicode one (platform 3, encoding 10 for Roboto's format 12 and encoding 1 for Cousine's format 4), and
		// stbtt_InitFont keeps the last Unicode record. format is the subtable format that the case expects.
		size_t FindUsedCharacterMapSubtable(std::span<const std::byte> font, uint32_t format)
		{
			const size_t cmap = GetTableOffset(font, "cmap");
			const size_t recordCount = ReadBigEndian(font, cmap + 2, 2);
			REQUIRE(recordCount > 0);
			const size_t record = cmap + 4 + 8 * (recordCount - 1);
			REQUIRE(ReadBigEndian(font, record, 2) == 3);
			const size_t subtable = cmap + ReadBigEndian(font, record + 4, 4);
			REQUIRE(ReadBigEndian(font, subtable, 2) == format);
			return subtable;
		}

		// The glyph data offsets of a font with short 'loca' entries (indexToLocFormat 0, as in Roboto and Cousine)
		std::vector<size_t> ReadGlyphLocations(std::span<const std::byte> font)
		{
			const size_t head = GetTableOffset(font, "head");
			REQUIRE(ReadBigEndian(font, head + 50, 2) == 0);
			const size_t glyphCount = ReadBigEndian(font, GetTableOffset(font, "maxp") + 4, 2);
			const size_t locations = GetTableOffset(font, "loca");
			std::vector<size_t> offsets;
			for (size_t entry = 0; entry <= glyphCount; ++entry)
				offsets.push_back(2 * size_t{ ReadBigEndian(font, locations + 2 * entry, 2) });
			return offsets;
		}

		// Checks that capture failed with one error whose message contains expected, and cooked nothing
		void CheckRefused(const Testing::ImportCapture& capture, std::string_view expected)
		{
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Error) == 1);
			const AssetDiagnostic* error = capture.FindDiagnostic(DiagnosticSeverity::Error);
			REQUIRE(error != nullptr);
			CAPTURE(error->Message);
			CHECK(error->Message.find(expected) != std::string::npos);
			CHECK(error->Path == "Assets/Fonts/Body.ttf");
			CHECK(capture.Products.empty());
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("FontImporter: Roboto and Cousine pass without a product")
		{
			std::string_view file;
			SUBCASE("Roboto")
			{
				file = RobotoFile;
			}
			SUBCASE("Cousine")
			{
				file = CousineFile;
			}

			const Testing::ImportCapture capture = ImportFont(Testing::ReadRepositoryFile(file));
			CHECK(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
			// The file is used as it is: nothing is cooked and nothing is listed
			CHECK(capture.Products.empty());
			CHECK(capture.SubAssets.empty());
		}

		TEST_CASE("FontImporter: a truncated or inconsistent table directory is an error")
		{
			std::vector<std::byte> font = ReadFontBytes(RobotoFile);
			SUBCASE("The file ends inside the table directory")
			{
				const size_t directorySize = TableDirectoryHeaderSize + GetTableCount(font) * TableRecordSize;
				font.resize(directorySize - 1);
			}
			SUBCASE("A table ends beyond the file")
			{
				const size_t record = FindTableRecord(font, "glyf");
				WriteBigEndian32(font, record + 8, static_cast<uint32_t>(font.size() - 2));
			}
			SUBCASE("The cmap table is missing")
			{
				const size_t record = FindTableRecord(font, "cmap");
				font[record + 3] = static_cast<std::byte>('q');
			}
			SUBCASE("The file is no sfnt font")
			{
				const std::string_view text = "Plain text, without an sfnt header or tables.\n";
				const std::span<const std::byte> textBytes = std::as_bytes(std::span(text));
				font.assign(textBytes.begin(), textBytes.end());
			}

			const Testing::ImportCapture capture = ImportFont(Buffer::Copy(font));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("FontImporter: a collection passes with a warning that only face 0 is used")
		{
			const std::vector<std::byte> font = ReadFontBytes(CousineFile);
			const Testing::ImportCapture capture = ImportFont(Buffer::Copy(MakeCollection(font, 2)));
			CHECK(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 1);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("FontImporter: a malformed collection header is an error")
		{
			std::vector<std::byte> font = MakeCollection(ReadFontBytes(CousineFile), 2);
			std::string_view expected;
			SUBCASE("A version other than 1.0 and 2.0")
			{
				WriteBigEndian32(font, 4, 0x00030000);
				expected = "version 0x00030000";
			}
			SUBCASE("No faces")
			{
				WriteBigEndian32(font, 8, 0);
				expected = "holds no faces";
			}
			SUBCASE("Face offsets beyond the file")
			{
				WriteBigEndian32(font, 8, 0x40000000);
				expected = "face offsets, which end beyond the file";
			}
			SUBCASE("Face 0 at the collection header")
			{
				WriteBigEndian32(font, 12, 0);
				expected = "does not start with an sfnt version";
			}
			SUBCASE("A header cut short")
			{
				font.resize(10);
				expected = "collection header ends beyond the file";
			}

			CheckRefused(ImportFont(Buffer::Copy(font)), expected);
		}

		TEST_CASE("FontImporter: a file above MaxFontFileSize is an error")
		{
			// Roboto followed by zeros, which no table covers: at the limit it passes, and a byte more fails first
			std::vector<std::byte> font = ReadFontBytes(RobotoFile);
			font.resize(static_cast<size_t>(MaxFontFileSize) + 1);
			const Testing::ImportCapture atLimit =
				ImportFont(Buffer::Copy(std::span<const std::byte>(font).first(static_cast<size_t>(MaxFontFileSize))));
			CHECK(atLimit.Succeeded);
			CHECK(atLimit.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);

			CheckRefused(ImportFont(Buffer::Copy(font)), "more than the 67108864 bytes that a font may have");
		}

		TEST_CASE("FontImporter: tables that stb_truetype reads past their end are errors")
		{
			// Each case breaks one rule of the bounded sfnt check; every other part of the font stays valid
			std::vector<std::byte> font = ReadFontBytes(RobotoFile);
			std::string_view expected;
			SUBCASE("A file too short for an sfnt version")
			{
				font.resize(3);
				expected = "too few for an sfnt version";
			}
			SUBCASE("TrueType outlines without 'loca'")
			{
				font[FindTableRecord(font, "loca") + 3] = static_cast<std::byte>('b');
				expected = "a 'glyf' table but no 'loca' table";
			}
			SUBCASE("Neither TrueType nor CFF outlines")
			{
				font[FindTableRecord(font, "glyf") + 3] = static_cast<std::byte>('g');
				expected = "neither TrueType outlines";
			}
			SUBCASE("A 'head' table shorter than its 54 bytes")
			{
				WriteBigEndian32(font, FindTableRecord(font, "head") + 12, 50);
				expected = "the 'head' table holds 50 bytes";
			}
			SUBCASE("An 'hhea' table shorter than its 36 bytes")
			{
				WriteBigEndian32(font, FindTableRecord(font, "hhea") + 12, 30);
				expected = "the 'hhea' table holds 30 bytes";
			}
			SUBCASE("A 'maxp' table too short for its glyph count")
			{
				WriteBigEndian32(font, FindTableRecord(font, "maxp") + 12, 4);
				expected = "the 'maxp' table holds 4 bytes";
			}
			SUBCASE("An ascender at the descender")
			{
				const size_t hhea = GetTableOffset(font, "hhea");
				WriteBigEndian16(font, hhea + 4, ReadBigEndian(font, hhea + 6, 2));
				expected = "leave no height";
			}
			SUBCASE("No horizontal metrics")
			{
				WriteBigEndian16(font, GetTableOffset(font, "hhea") + 34, 0);
				expected = "numberOfHMetrics is 0";
			}
			SUBCASE("An 'hmtx' table shorter than its metrics")
			{
				// Roboto's 1250 glyphs each have a 4-byte metric
				WriteBigEndian32(font, FindTableRecord(font, "hmtx") + 12, 4998);
				expected = "the 'hmtx' table holds 4998 bytes, fewer than the 5000";
			}
			SUBCASE("An unknown 'loca' format")
			{
				WriteBigEndian16(font, GetTableOffset(font, "head") + 50, 2);
				expected = "indexToLocFormat is 2";
			}
			SUBCASE("A 'loca' table shorter than its entries")
			{
				// 1251 two-byte entries for 1250 glyphs
				WriteBigEndian32(font, FindTableRecord(font, "loca") + 12, 2500);
				expected = "the 'loca' table holds 2500 bytes, fewer than the 2502";
			}
			SUBCASE("A 'loca' entry beyond the 'glyf' table")
			{
				const size_t glyfRecord = FindTableRecord(font, "glyf");
				WriteBigEndian32(font, glyfRecord + 12, ReadBigEndian(font, glyfRecord + 12, 4) - 2);
				expected = "'loca' entry 1250 is byte 117708, beyond the 117706-byte 'glyf' table";
			}
			SUBCASE("Descending 'loca' entries")
			{
				const std::vector<size_t> locations = ReadGlyphLocations(font);
				REQUIRE(locations[1] > 0);
				WriteBigEndian16(font, GetTableOffset(font, "loca") + 4, static_cast<uint32_t>(locations[1] / 2 - 1));
				expected = "'loca' entry 2 is byte";
			}
			SUBCASE("A glyph shorter than its header")
			{
				const std::vector<size_t> locations = ReadGlyphLocations(font);
				WriteBigEndian16(font, GetTableOffset(font, "loca") + 4, static_cast<uint32_t>(locations[1] / 2 + 2));
				expected = "glyph 1 holds 4 bytes, fewer than the 10 of a glyph header";
			}
			SUBCASE("A required table at offset 0, which stb_truetype takes for a missing one")
			{
				WriteBigEndian32(font, FindTableRecord(font, "hmtx") + 8, 0);
				expected = "the font has no 'hmtx' table";
			}
			SUBCASE("A CFF table that stbtt_InitFont refuses")
			{
				// 'glyf' becomes a 'CFF ' table that names no charstrings: a header, a name INDEX of one name, a top
				// DICT INDEX of one empty dictionary, and empty string and global subroutine INDEXes
				const std::array<uint8_t, 19> cff = { 0x01, 0x00, 0x04, 0x01, 0x00, 0x01, 0x01, 0x01, 0x02, 0x41, 0x00,
					0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00 };
				const size_t record = FindTableRecord(font, "glyf");
				const size_t table = ReadBigEndian(font, record + 8, 4);
				for (size_t index = 0; index < 4; ++index)
					font[record + index] = static_cast<std::byte>("CFF "[index]);
				for (size_t index = 0; index < cff.size(); ++index)
					font[table + index] = static_cast<std::byte>(cff[index]);
				expected = "stbtt_InitFont fails";
			}

			CheckRefused(ImportFont(Buffer::Copy(font)), expected);
		}

		TEST_CASE("FontImporter: a cmap subtable that stb_truetype cannot read within the table is an error")
		{
			// stb_truetype uses Roboto's format-12 subtable and Cousine's format-4 subtable
			std::vector<std::byte> font;
			std::string_view expected;
			SUBCASE("A 'cmap' table shorter than its header")
			{
				font = ReadFontBytes(RobotoFile);
				WriteBigEndian32(font, FindTableRecord(font, "cmap") + 12, 2);
				expected = "fewer than its 4-byte header";
			}
			SUBCASE("Encoding records beyond the 'cmap' table")
			{
				font = ReadFontBytes(RobotoFile);
				WriteBigEndian16(font, GetTableOffset(font, "cmap") + 2, 0x1000);
				expected = "encoding records end beyond";
			}
			SUBCASE("No Unicode or symbol subtable")
			{
				// Every record becomes a Macintosh one, which stb_truetype does not read
				font = ReadFontBytes(RobotoFile);
				const size_t cmap = GetTableOffset(font, "cmap");
				for (size_t record = 0; record < ReadBigEndian(font, cmap + 2, 2); ++record)
					WriteBigEndian16(font, cmap + 4 + 8 * record, 1);
				expected = "has no Unicode subtable";
			}
			SUBCASE("A subtable that starts beyond the 'cmap' table")
			{
				font = ReadFontBytes(RobotoFile);
				const size_t cmap = GetTableOffset(font, "cmap");
				const size_t recordCount = ReadBigEndian(font, cmap + 2, 2);
				WriteBigEndian32(font, cmap + 4 + 8 * (recordCount - 1) + 4, 0x7FFFFFFF);
				expected = "starts beyond the 'cmap' table";
			}
			SUBCASE("A format that stb_truetype does not read")
			{
				font = ReadFontBytes(RobotoFile);
				WriteBigEndian16(font, FindUsedCharacterMapSubtable(font, 12), 2);
				expected = "has format 2";
			}
			SUBCASE("Format 0 glyph indices beyond the table")
			{
				font = ReadFontBytes(RobotoFile);
				const size_t subtable = FindUsedCharacterMapSubtable(font, 12);
				WriteBigEndian16(font, subtable, 0);
				WriteBigEndian16(font, subtable + 2, 0xFFFF);
				expected = "the glyph indices of the format-0 'cmap' subtable end";
			}
			SUBCASE("Format 6 glyph indices beyond the table")
			{
				font = ReadFontBytes(RobotoFile);
				const size_t subtable = FindUsedCharacterMapSubtable(font, 12);
				WriteBigEndian16(font, subtable, 6);
				WriteBigEndian16(font, subtable + 8, 0xFFFF);
				expected = "the glyph indices of the format-6 'cmap' subtable end";
			}
			SUBCASE("Format 12 groups beyond the table")
			{
				font = ReadFontBytes(RobotoFile);
				WriteBigEndian32(font, FindUsedCharacterMapSubtable(font, 12) + 12, 0x10000000);
				expected = "the groups of the format-12 'cmap' subtable end";
			}
			SUBCASE("A format 4 segment count that is odd")
			{
				font = ReadFontBytes(CousineFile);
				WriteBigEndian16(font, FindUsedCharacterMapSubtable(font, 4) + 6, 33);
				expected = "segCountX2 is 33";
			}
			SUBCASE("Format 4 search fields that do not match the segment count")
			{
				// Cousine's 17 segments call for searchRange 32
				font = ReadFontBytes(CousineFile);
				WriteBigEndian16(font, FindUsedCharacterMapSubtable(font, 4) + 8, 34);
				expected = "searchRange 34";
			}
			SUBCASE("Format 4 segment arrays beyond the table")
			{
				// 1000 segments, with the search fields that they call for
				font = ReadFontBytes(CousineFile);
				const size_t subtable = FindUsedCharacterMapSubtable(font, 4);
				WriteBigEndian16(font, subtable + 6, 2000);
				WriteBigEndian16(font, subtable + 8, 1024);
				WriteBigEndian16(font, subtable + 10, 9);
				WriteBigEndian16(font, subtable + 12, 976);
				expected = "the segment arrays of the format-4 'cmap' subtable end";
			}
			SUBCASE("A format 4 idRangeOffset beyond the table")
			{
				// Segment 0's glyph indices move 65534 bytes past its idRangeOffset field
				font = ReadFontBytes(CousineFile);
				const size_t subtable = FindUsedCharacterMapSubtable(font, 4);
				const size_t segmentCountTimes2 = ReadBigEndian(font, subtable + 6, 2);
				REQUIRE(ReadBigEndian(font, subtable + 16 + segmentCountTimes2, 2)
					<= ReadBigEndian(font, subtable + 14, 2));
				WriteBigEndian16(font, subtable + 16 + 3 * segmentCountTimes2, 0xFFFE);
				expected = "the glyph indices of segment 0 of the format-4 'cmap' subtable end";
			}

			CheckRefused(ImportFont(Buffer::Copy(font)), expected);
		}

		TEST_CASE("FontImporter: an ASCII glyph that cannot be rendered as an SDF is an error")
		{
			std::vector<std::byte> font = ReadFontBytes(CousineFile);
			std::string_view expected;
			SUBCASE("A codepoint mapped beyond the glyph count")
			{
				// With 30 glyphs left, Cousine's 'loca' and 'hmtx' still suffice, but ';' maps to glyph 30
				WriteBigEndian16(font, GetTableOffset(font, "maxp") + 4, 30);
				expected = "but the font has 30 glyphs";
			}
			SUBCASE("An inverted bounding box")
			{
				// xMin and xMax of every glyph trade places
				const std::vector<size_t> locations = ReadGlyphLocations(font);
				const size_t glyf = GetTableOffset(font, "glyf");
				for (size_t glyph = 0; glyph + 1 < locations.size(); ++glyph)
				{
					if (locations[glyph + 1] - locations[glyph] < 10)
						continue;
					const size_t header = glyf + locations[glyph];
					const uint32_t minimumX = ReadBigEndian(font, header + 2, 2);
					WriteBigEndian16(font, header + 2, ReadBigEndian(font, header + 6, 2));
					WriteBigEndian16(font, header + 6, minimumX);
				}
				expected = "has an inverted bounding box";
			}
			SUBCASE("An SDF larger than a glyph page")
			{
				// An ascender of 1 above a descender of 0 scales one font unit to 48 px
				const size_t hhea = GetTableOffset(font, "hhea");
				WriteBigEndian16(font, hhea + 4, 1);
				WriteBigEndian16(font, hhea + 6, 0);
				expected = "larger than a glyph page of 1024 by 1024";
			}

			CheckRefused(ImportFont(Buffer::Copy(font)), expected);
		}
	}

}
