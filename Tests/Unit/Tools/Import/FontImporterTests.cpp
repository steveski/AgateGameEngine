#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/FontImporter.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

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

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("FontImporter: Roboto and Cousine pass without a product" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("FontImporter: a truncated or inconsistent table directory is an error" * OX_TEST_PENDING("3.2"))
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

		TEST_CASE("FontImporter: a collection passes with a warning that only face 0 is used" * OX_TEST_PENDING("3.2"))
		{
			const std::vector<std::byte> font = ReadFontBytes(CousineFile);
			const Testing::ImportCapture capture = ImportFont(Buffer::Copy(MakeCollection(font, 2)));
			CHECK(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 1);
			CHECK(capture.Products.empty());
		}
	}

}
