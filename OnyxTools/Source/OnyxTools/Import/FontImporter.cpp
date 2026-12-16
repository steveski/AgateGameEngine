#include "oxpch.h"

#include "OnyxTools/Import/FontImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The font importer (Design/Assets.md §3.3, A13). stb_truetype trusts every offset of a font ("NO SECURITY
// GUARANTEE"), so a bounded sfnt check runs first: face 0's table directory and every table it lists lie inside the
// file, and so do the fixed fields and the cmap, hmtx and loca entries that stb_truetype reads to initialize the face,
// find a glyph and measure it. Only then does stbtt_InitFont run, followed by the SDF render of ASCII 32-126 that the
// Renderer performs when it loads the font (Renderer.md §13). Glyph outlines (glyf records, CFF charstrings) are
// parsed by stb_truetype as they are: fonts are trusted data (§10, §14). The first failing check is the import's one
// error.
namespace Onyx {

	namespace {

		// The SDF glyphs of Renderer.md §13: 48 px, padding 6, the edge at 128 and 128/6 per pixel, in R8 pages of
		// 1024 × 1024 texels
		constexpr float GlyphPixelHeight = 48.0f;
		constexpr int GlyphPadding = 6;
		constexpr unsigned char GlyphOnEdgeValue = 128;
		constexpr float GlyphPixelDistanceScale = 128.0f / 6.0f;
		constexpr int64_t GlyphPageSize = 1024;
		constexpr int FirstRenderedCodepoint = 0x20; // ' '
		constexpr int LastRenderedCodepoint = 0x7E;  // '~'

		// The sfnt layout (OpenType, "Organization of an OpenType font")
		constexpr uint32_t TrueTypeVersion = 0x00010000;
		constexpr uint32_t AppleTrueTypeTag = 0x74727565; // 'true'
		constexpr uint32_t OpenTypeTag = 0x4F54544F;      // 'OTTO': CFF outlines
		constexpr uint32_t CollectionTag = 0x74746366;    // 'ttcf'
		constexpr uint64_t CollectionHeaderSize = 12;     // Tag, version and numFonts; then a u32 offset per face
		constexpr uint64_t TableDirectoryHeaderSize = 12; // sfntVersion, numTables and three search fields
		constexpr uint64_t TableRecordSize = 16;          // Tag, checksum, offset and length

		// The fields that stb_truetype reads at fixed offsets, so the tables must be at least this long
		constexpr uint64_t HeadTableSize = 54;             // indexToLocFormat @50
		constexpr uint64_t HorizontalHeaderTableSize = 36; // ascender @4, descender @6, numberOfHMetrics @34
		constexpr uint64_t MaximumProfileFieldsSize = 6;   // numGlyphs @4
		constexpr uint32_t GlyphCountWithoutMaxp = 0xFFFF; // stbtt_InitFont's glyph count when maxp is absent
		constexpr uint64_t GlyphHeaderSize = 10;           // numberOfContours and the bounding box

		// A failed check (§3.3): ParseError naming it
		Error MakeFontError(std::string message)
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = std::move(message) };
		}

		// Big-endian reads of the font's bytes; the checks establish that each lies inside the file before it is made
		class FontBytes
		{
		public:
			explicit FontBytes(std::span<const std::byte> bytes)
				: m_Bytes(bytes)
			{}

			uint64_t GetSize() const { return m_Bytes.size(); }
			// Whether size bytes at offset lie inside the file
			bool Holds(uint64_t offset, uint64_t size) const
			{
				return offset <= m_Bytes.size() && size <= m_Bytes.size() - offset;
			}

			uint32_t ReadUInt16(uint64_t offset) const { return Read(offset, 2); }
			uint32_t ReadUInt32(uint64_t offset) const { return Read(offset, 4); }
			int32_t ReadInt16(uint64_t offset) const { return static_cast<int16_t>(ReadUInt16(offset)); }
		private:
			uint32_t Read(uint64_t offset, size_t size) const
			{
				OX_CORE_ASSERT(Holds(offset, size), "The font checks read {} bytes at offset {} of a {}-byte file",
					size, offset, m_Bytes.size());
				uint32_t value = 0;
				for (size_t index = 0; index < size; ++index)
					value = (value << 8u) | std::to_integer<uint32_t>(m_Bytes[static_cast<size_t>(offset) + index]);
				return value;
			}
		private:
			std::span<const std::byte> m_Bytes;
		};

		// A table tag for messages: 'cmap', or its hex value when a byte is not printable ASCII
		std::string DescribeTag(uint32_t tag)
		{
			std::string text;
			for (uint32_t index = 0; index < 4; ++index)
			{
				const uint32_t character = (tag >> (24u - 8u * index)) & 0xFFu;
				if (character < 0x20u || character > 0x7Eu)
					return fmt::format("0x{:08X}", tag);
				text.push_back(static_cast<char>(character));
			}
			return fmt::format("'{}'", text);
		}

		bool IsSfntVersion(uint32_t version)
		{
			return version == TrueTypeVersion || version == AppleTrueTypeTag || version == OpenTypeTag;
		}

		// Where face 0's table directory starts and how many faces the file holds
		struct FaceLocation
		{
			uint32_t Offset = 0;
			uint32_t FaceCount = 1;
			bool IsCollection = false;
		};

		// One table of face 0's directory: its bytes in the file
		struct FontTable
		{
			uint64_t Offset = 0;
			uint64_t Length = 0;
		};

		// The tables that stb_truetype reads, found as stbtt_InitFont finds them: the first record with the tag
		struct FontTables
		{
			FontTable CharacterMap = {};                  // cmap
			FontTable Header = {};                        // head
			FontTable HorizontalHeader = {};              // hhea
			FontTable HorizontalMetrics = {};             // hmtx
			std::optional<FontTable> MaximumProfile = {}; // maxp
			std::optional<FontTable> GlyphData = {};      // glyf: TrueType outlines, with loca
			std::optional<FontTable> GlyphLocations = {}; // loca
		};

		// The face's values that later checks need
		struct FaceMetrics
		{
			uint32_t GlyphCount = 0;     // maxp's numGlyphs, or stbtt_InitFont's 0xFFFF without maxp
			uint32_t LocationFormat = 0; // head's indexToLocFormat: 0 for u16 offsets / 2, 1 for u32 offsets
		};

		Result<FaceLocation> LocateFaceZero(const FontBytes& font)
		{
			if (!font.Holds(0, 4))
			{
				return MakeFontError(fmt::format(
					"the file holds {} bytes, too few for an sfnt version or a collection tag", font.GetSize()));
			}
			const uint32_t tag = font.ReadUInt32(0);
			if (IsSfntVersion(tag))
				return FaceLocation{};
			if (tag != CollectionTag)
			{
				return MakeFontError(fmt::format("the file starts with 0x{:08X}, which is neither an sfnt version "
												 "(0x00010000, 'true' or 'OTTO') nor a font collection ('ttcf')",
					tag));
			}

			if (!font.Holds(0, CollectionHeaderSize))
			{
				return MakeFontError(fmt::format(
					"the font collection header ends beyond the file, which holds {} bytes", font.GetSize()));
			}
			const uint32_t version = font.ReadUInt32(4);
			if (version != 0x00010000 && version != 0x00020000)
			{
				return MakeFontError(fmt::format(
					"the font collection has version 0x{:08X}; collections have version 1.0 or 2.0", version));
			}
			const uint32_t faceCount = font.ReadUInt32(8);
			if (faceCount == 0)
				return MakeFontError("the font collection holds no faces");
			if (!font.Holds(CollectionHeaderSize, uint64_t{ faceCount } * 4))
			{
				return MakeFontError(
					fmt::format("the font collection lists {} face offsets, which end beyond the file", faceCount));
			}
			const uint32_t offset = font.ReadUInt32(CollectionHeaderSize);
			if (!font.Holds(offset, 4) || !IsSfntVersion(font.ReadUInt32(offset)))
			{
				return MakeFontError(fmt::format(
					"face 0 of the font collection, at byte {}, does not start with an sfnt version", offset));
			}
			return FaceLocation{ .Offset = offset, .FaceCount = faceCount, .IsCollection = true };
		}

		// The table directory of the face at faceOffset and every table it lists lie inside the file
		Result<void> CheckTableDirectory(const FontBytes& font, uint32_t faceOffset)
		{
			if (!font.Holds(faceOffset, TableDirectoryHeaderSize))
			{
				return MakeFontError(
					fmt::format("the table directory at byte {} ends beyond the file, which holds {} bytes", faceOffset,
						font.GetSize()));
			}
			const uint32_t tableCount = font.ReadUInt16(uint64_t{ faceOffset } + 4);
			const uint64_t recordsOffset = faceOffset + TableDirectoryHeaderSize;
			if (!font.Holds(recordsOffset, tableCount * TableRecordSize))
			{
				return MakeFontError(fmt::format(
					"the table directory lists {} tables, whose records end at byte {}, beyond the file, which holds "
					"{} bytes",
					tableCount, recordsOffset + tableCount * TableRecordSize, font.GetSize()));
			}
			for (uint32_t table = 0; table < tableCount; ++table)
			{
				const uint64_t record = recordsOffset + table * TableRecordSize;
				const uint32_t offset = font.ReadUInt32(record + 8);
				const uint32_t length = font.ReadUInt32(record + 12);
				if (!font.Holds(offset, length))
				{
					return MakeFontError(
						fmt::format("the {} table, {} bytes at byte {}, ends beyond the file, which holds {} bytes",
							DescribeTag(font.ReadUInt32(record)), length, offset, font.GetSize()));
				}
			}
			return {};
		}

		// The table tag of the face at faceOffset, found as stb_truetype finds it: the first record with the tag, and
		// none when that record's offset is 0, which stb_truetype takes for a missing table
		std::optional<FontTable> FindTable(const FontBytes& font, uint32_t faceOffset, uint32_t tag)
		{
			const uint32_t tableCount = font.ReadUInt16(uint64_t{ faceOffset } + 4);
			for (uint32_t table = 0; table < tableCount; ++table)
			{
				const uint64_t record = faceOffset + TableDirectoryHeaderSize + table * TableRecordSize;
				if (font.ReadUInt32(record) != tag)
					continue;
				const uint32_t offset = font.ReadUInt32(record + 8);
				if (offset == 0)
					return std::nullopt;
				return FontTable{ .Offset = offset, .Length = font.ReadUInt32(record + 12) };
			}
			return std::nullopt;
		}

		// The tag of four ASCII letters ("cmap")
		constexpr uint32_t MakeTag(std::string_view letters)
		{
			uint32_t tag = 0;
			for (const char letter : letters)
				tag = (tag << 8u) | uint32_t{ static_cast<uint8_t>(letter) };
			return tag;
		}

		Result<FontTables> FindTables(const FontBytes& font, uint32_t faceOffset)
		{
			FontTables tables;
			const std::array<std::pair<std::string_view, FontTable*>, 4> required = {
				std::pair{ "cmap", &tables.CharacterMap }, std::pair{ "head", &tables.Header },
				std::pair{ "hhea", &tables.HorizontalHeader }, std::pair{ "hmtx", &tables.HorizontalMetrics }
			};
			for (const auto& [tag, table] : required)
			{
				const std::optional<FontTable> found = FindTable(font, faceOffset, MakeTag(tag));
				if (!found.has_value())
					return MakeFontError(fmt::format("the font has no '{}' table, which every font needs", tag));
				*table = *found;
			}
			tables.MaximumProfile = FindTable(font, faceOffset, MakeTag("maxp"));
			tables.GlyphData = FindTable(font, faceOffset, MakeTag("glyf"));
			tables.GlyphLocations = FindTable(font, faceOffset, MakeTag("loca"));
			if (tables.GlyphData.has_value())
			{
				if (!tables.GlyphLocations.has_value())
					return MakeFontError(
						"the font has a 'glyf' table but no 'loca' table, which TrueType outlines need");
			}
			else if (!FindTable(font, faceOffset, MakeTag("CFF ")).has_value())
			{
				return MakeFontError(
					"the font has neither TrueType outlines ('glyf' and 'loca') nor CFF outlines ('CFF ')");
			}
			return tables;
		}

		// The fixed fields that stbtt_InitFont, stbtt_ScaleForPixelHeight and the glyph metrics read, and the hmtx
		// entries that the glyph count and numberOfHMetrics call for
		Result<FaceMetrics> CheckFixedFields(const FontBytes& font, const FontTables& tables)
		{
			if (tables.Header.Length < HeadTableSize)
			{
				return MakeFontError(fmt::format(
					"the 'head' table holds {} bytes, fewer than its {}", tables.Header.Length, HeadTableSize));
			}
			if (tables.HorizontalHeader.Length < HorizontalHeaderTableSize)
			{
				return MakeFontError(fmt::format("the 'hhea' table holds {} bytes, fewer than its {}",
					tables.HorizontalHeader.Length, HorizontalHeaderTableSize));
			}

			FaceMetrics metrics{ .GlyphCount = GlyphCountWithoutMaxp };
			if (tables.MaximumProfile.has_value())
			{
				if (tables.MaximumProfile->Length < MaximumProfileFieldsSize)
				{
					return MakeFontError(fmt::format(
						"the 'maxp' table holds {} bytes, too few for its glyph count", tables.MaximumProfile->Length));
				}
				metrics.GlyphCount = font.ReadUInt16(tables.MaximumProfile->Offset + 4);
			}

			// stbtt_ScaleForPixelHeight divides by ascender - descender
			const int32_t ascender = font.ReadInt16(tables.HorizontalHeader.Offset + 4);
			const int32_t descender = font.ReadInt16(tables.HorizontalHeader.Offset + 6);
			if (ascender - descender <= 0)
			{
				return MakeFontError(
					fmt::format("the 'hhea' ascender {} and descender {} leave no height to scale the glyphs to",
						ascender, descender));
			}

			// Glyph i's advance is entry min(i, numberOfHMetrics - 1), and its side bearing follows the entries
			const uint32_t metricCount = font.ReadUInt16(tables.HorizontalHeader.Offset + 34);
			if (metricCount == 0)
				return MakeFontError("the 'hhea' numberOfHMetrics is 0; a font has at least one horizontal metric");
			const uint64_t metricsSize = 4 * uint64_t{ metricCount }
				+ 2 * uint64_t{ metrics.GlyphCount - std::min(metrics.GlyphCount, metricCount) };
			if (tables.HorizontalMetrics.Length < metricsSize)
			{
				return MakeFontError(fmt::format(
					"the 'hmtx' table holds {} bytes, fewer than the {} that {} glyphs with {} horizontal metrics need",
					tables.HorizontalMetrics.Length, metricsSize, metrics.GlyphCount, metricCount));
			}

			metrics.LocationFormat = font.ReadUInt16(tables.Header.Offset + 50);
			if (tables.GlyphData.has_value() && metrics.LocationFormat > 1)
			{
				return MakeFontError(fmt::format(
					"the 'head' indexToLocFormat is {}; TrueType outlines need 0 or 1", metrics.LocationFormat));
			}
			return metrics;
		}

		// The bytes that stbtt_FindGlyphIndex reads in the cmap subtable at subtable, whatever the codepoint: they
		// must end inside the cmap table, at end
		Result<void> CheckCharacterMapSubtable(const FontBytes& font, uint64_t subtable, uint64_t end, uint32_t format)
		{
			const auto checkEnd = [end, format](uint64_t readEnd, std::string_view what) -> Result<void> {
				if (readEnd <= end)
					return {};
				return MakeFontError(fmt::format("the {} of the format-{} 'cmap' subtable end at byte {}, beyond the "
												 "'cmap' table, which ends at byte {}",
					what, format, readEnd, end));
			};
			switch (format)
			{
				case 0:
				{
					// Byte glyph indices for the codepoints below length - 6
					OX_TRY(checkEnd(subtable + 4, "header"));
					return checkEnd(subtable + font.ReadUInt16(subtable + 2), "glyph indices");
				}
				case 4:
				{
					OX_TRY(checkEnd(subtable + 14, "header"));
					const uint32_t segmentCountTimes2 = font.ReadUInt16(subtable + 6);
					const uint32_t segmentCount = segmentCountTimes2 / 2;
					if (segmentCount == 0 || segmentCountTimes2 % 2 != 0)
					{
						return MakeFontError(fmt::format(
							"the format-4 'cmap' subtable's segCountX2 is {}, not twice a segment count of at least 1",
							segmentCountTimes2));
					}
					// stbtt_FindGlyphIndex binary-searches by searchRange, entrySelector and rangeShift, so only
					// their defined values keep its reads inside the segment arrays
					uint32_t power = 1;
					uint32_t exponent = 0;
					while (power * 2 <= segmentCount)
					{
						power *= 2;
						++exponent;
					}
					const uint32_t searchRange = font.ReadUInt16(subtable + 8);
					const uint32_t entrySelector = font.ReadUInt16(subtable + 10);
					const uint32_t rangeShift = font.ReadUInt16(subtable + 12);
					if (searchRange != 2 * power || entrySelector != exponent
						|| rangeShift != segmentCountTimes2 - 2 * power)
					{
						return MakeFontError(fmt::format(
							"the format-4 'cmap' subtable has searchRange {}, entrySelector {} and rangeShift {}; {} "
							"segments call for {}, {} and {}",
							searchRange, entrySelector, rangeShift, segmentCount, 2 * power, exponent,
							segmentCountTimes2 - 2 * power));
					}
					// endCode, reservedPad, startCode, idDelta and idRangeOffset
					const uint64_t endCodes = subtable + 14;
					const uint64_t startCodes = endCodes + segmentCountTimes2 + 2;
					const uint64_t rangeOffsets = startCodes + 2 * uint64_t{ segmentCountTimes2 };
					OX_TRY(checkEnd(rangeOffsets + segmentCountTimes2, "segment arrays"));
					for (uint32_t segment = 0; segment < segmentCount; ++segment)
					{
						const uint32_t last = font.ReadUInt16(endCodes + 2 * uint64_t{ segment });
						const uint32_t first = font.ReadUInt16(startCodes + 2 * uint64_t{ segment });
						const uint64_t rangeOffsetField = rangeOffsets + 2 * uint64_t{ segment };
						const uint32_t rangeOffset = font.ReadUInt16(rangeOffsetField);
						// A non-zero idRangeOffset counts bytes from its own field to the segment's glyph indices
						if (rangeOffset != 0 && first <= last)
						{
							OX_TRY(checkEnd(rangeOffsetField + rangeOffset + 2 * uint64_t{ last - first + 1 },
								fmt::format("glyph indices of segment {}", segment)));
						}
					}
					return {};
				}
				case 6:
				{
					OX_TRY(checkEnd(subtable + 10, "header"));
					const uint32_t entryCount = font.ReadUInt16(subtable + 8);
					return checkEnd(subtable + 10 + 2 * uint64_t{ entryCount }, "glyph indices");
				}
				case 12:
				case 13:
				{
					OX_TRY(checkEnd(subtable + 16, "header"));
					const uint32_t groupCount = font.ReadUInt32(subtable + 12);
					return checkEnd(subtable + 16 + 12 * uint64_t{ groupCount }, "groups");
				}
				default:
					return MakeFontError(fmt::format(
						"the 'cmap' subtable that stb_truetype uses has format {}; it reads formats 0, 4, 6, 12 and 13",
						format));
			}
		}

		// The cmap subtable that stb_truetype uses, chosen as stbtt_InitFont chooses it: the last Unicode encoding
		// record (platform 0, or platform 3 with encoding 1 or 10), else the last symbol record (platform 3, encoding
		// 0). Its reads must lie inside the cmap table.
		Result<void> CheckCharacterMap(const FontBytes& font, const FontTable& cmap)
		{
			const uint64_t end = cmap.Offset + cmap.Length;
			if (cmap.Length < 4)
				return MakeFontError(
					fmt::format("the 'cmap' table holds {} bytes, fewer than its 4-byte header", cmap.Length));
			const uint32_t recordCount = font.ReadUInt16(cmap.Offset + 2);
			if (4 + 8 * uint64_t{ recordCount } > cmap.Length)
			{
				return MakeFontError(fmt::format(
					"the 'cmap' table's {} encoding records end beyond its {} bytes", recordCount, cmap.Length));
			}

			std::optional<uint64_t> unicodeRecord;
			std::optional<uint64_t> symbolRecord;
			for (uint32_t index = 0; index < recordCount; ++index)
			{
				const uint64_t record = cmap.Offset + 4 + 8 * uint64_t{ index };
				const uint32_t platform = font.ReadUInt16(record);
				const uint32_t encoding = font.ReadUInt16(record + 2);
				if (platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10)))
					unicodeRecord = record;
				else if (platform == 3 && encoding == 0)
					symbolRecord = record;
			}
			const std::optional<uint64_t> record = unicodeRecord.has_value() ? unicodeRecord : symbolRecord;
			if (!record.has_value())
			{
				return MakeFontError("the 'cmap' table has no Unicode subtable (platform 0, or platform 3 with "
									 "encoding 1 or 10) and no symbol subtable (platform 3, encoding 0)");
			}

			const uint64_t subtable = cmap.Offset + font.ReadUInt32(*record + 4);
			if (subtable + 2 > end)
			{
				return MakeFontError(
					fmt::format("the 'cmap' subtable at byte {} starts beyond the 'cmap' table, which ends at byte {}",
						subtable, end));
			}
			return CheckCharacterMapSubtable(font, subtable, end, font.ReadUInt16(subtable));
		}

		// The loca entries of a TrueType face: one per glyph and one more, each inside glyf, ascending, and every
		// glyph that has data long enough for the glyph header that stb_truetype reads to measure it
		Result<void> CheckGlyphLocations(
			const FontBytes& font, const FontTable& locations, const FontTable& glyphs, const FaceMetrics& metrics)
		{
			const uint64_t entrySize = metrics.LocationFormat == 0 ? 2 : 4;
			const uint64_t entryCount = uint64_t{ metrics.GlyphCount } + 1;
			if (locations.Length < entryCount * entrySize)
			{
				return MakeFontError(
					fmt::format("the 'loca' table holds {} bytes, fewer than the {} that {} glyphs need",
						locations.Length, entryCount * entrySize, metrics.GlyphCount));
			}
			uint64_t previous = 0;
			for (uint64_t entry = 0; entry < entryCount; ++entry)
			{
				const uint64_t field = locations.Offset + entry * entrySize;
				const uint64_t location =
					metrics.LocationFormat == 0 ? 2 * uint64_t{ font.ReadUInt16(field) } : font.ReadUInt32(field);
				if (location > glyphs.Length)
				{
					return MakeFontError(fmt::format(
						"'loca' entry {} is byte {}, beyond the {}-byte 'glyf' table", entry, location, glyphs.Length));
				}
				if (entry > 0 && location < previous)
				{
					return MakeFontError(fmt::format("'loca' entry {} is byte {}, before entry {} at byte {}", entry,
						location, entry - 1, previous));
				}
				if (entry > 0 && location != previous && location - previous < GlyphHeaderSize)
				{
					return MakeFontError(fmt::format("glyph {} holds {} bytes, fewer than the {} of a glyph header",
						entry - 1, location - previous, GlyphHeaderSize));
				}
				previous = location;
			}
			return {};
		}

		// "U+0041 'A'"
		std::string DescribeCodepoint(int codepoint)
		{
			return fmt::format("U+{:04X} '{}'", codepoint, static_cast<char>(codepoint));
		}

		// stbtt_InitFont on face 0, then the SDF of every glyph of ASCII 32-126 as the Renderer renders it
		Result<void> RenderGlyphs(std::span<const std::byte> bytes, uint32_t faceOffset, uint32_t glyphCount)
		{
			// The data stays in bytes, which outlives font
			stbtt_fontinfo font{};
			const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
			if (stbtt_InitFont(&font, data, static_cast<int>(faceOffset)) == 0)
				return MakeFontError("stb_truetype cannot read face 0 (stbtt_InitFont fails)");

			const float scale = stbtt_ScaleForPixelHeight(&font, GlyphPixelHeight);
			for (int codepoint = FirstRenderedCodepoint; codepoint <= LastRenderedCodepoint; ++codepoint)
			{
				const int glyph = stbtt_FindGlyphIndex(&font, codepoint);
				if (glyph < 0 || static_cast<uint32_t>(glyph) >= glyphCount)
				{
					return MakeFontError(fmt::format("the 'cmap' table maps {} to glyph {}, but the font has {} glyphs",
						DescribeCodepoint(codepoint), glyph, glyphCount));
				}
				int left = 0;
				int top = 0;
				int right = 0;
				int bottom = 0;
				stbtt_GetGlyphBitmapBox(&font, glyph, scale, scale, &left, &top, &right, &bottom);
				// An empty glyph, such as the space, has no SDF
				if (left == right || top == bottom)
					continue;
				if (right < left || bottom < top)
				{
					return MakeFontError(fmt::format(
						"glyph {} of {} has an inverted bounding box", glyph, DescribeCodepoint(codepoint)));
				}
				const int64_t width = int64_t{ right } - left + 2 * int64_t{ GlyphPadding };
				const int64_t height = int64_t{ bottom } - top + 2 * int64_t{ GlyphPadding };
				if (width > GlyphPageSize || height > GlyphPageSize)
				{
					return MakeFontError(fmt::format(
						"the SDF of {} at {} px would be {} by {} texels, larger than a glyph page of {} by {}",
						DescribeCodepoint(codepoint), GlyphPixelHeight, width, height, GlyphPageSize, GlyphPageSize));
				}
				int sdfWidth = 0;
				int sdfHeight = 0;
				int sdfLeft = 0;
				int sdfTop = 0;
				unsigned char* sdf = stbtt_GetGlyphSDF(&font, scale, glyph, GlyphPadding, GlyphOnEdgeValue,
					GlyphPixelDistanceScale, &sdfWidth, &sdfHeight, &sdfLeft, &sdfTop);
				stbtt_FreeSDF(sdf, nullptr);
			}
			return {};
		}

		// Every check of §3.3 in order; diagnostics receives the collection warning
		Result<void> CheckFont(
			std::span<const std::byte> bytes, std::string_view path, std::vector<AssetDiagnostic>& diagnostics)
		{
			if (bytes.size() > MaxFontFileSize)
			{
				return MakeFontError(fmt::format("the font holds {} bytes, more than the {} bytes that a font may have",
					bytes.size(), MaxFontFileSize));
			}
			const FontBytes font(bytes);
			const Result<FaceLocation> face = LocateFaceZero(font);
			if (!face.IsOk())
				return face.GetError();
			const uint32_t faceOffset = face.GetValue().Offset;
			if (face.GetValue().IsCollection)
			{
				diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
					.Path = std::string(path),
					.Message = fmt::format("the file is a font collection of {} faces, and only face 0 is used",
						face.GetValue().FaceCount) });
			}

			OX_TRY(CheckTableDirectory(font, faceOffset));
			const Result<FontTables> found = FindTables(font, faceOffset);
			if (!found.IsOk())
				return found.GetError();
			const FontTables& tables = found.GetValue();
			const Result<FaceMetrics> metrics = CheckFixedFields(font, tables);
			if (!metrics.IsOk())
				return metrics.GetError();
			OX_TRY(CheckCharacterMap(font, tables.CharacterMap));
			if (tables.GlyphData.has_value() && tables.GlyphLocations.has_value())
			{
				OX_TRY(CheckGlyphLocations(font, *tables.GlyphLocations, *tables.GlyphData, metrics.GetValue()));
			}
			return RenderGlyphs(bytes, faceOffset, metrics.GetValue().GlyphCount);
		}

	}

	Result<std::vector<SubAssetDescriptor>> FontImporter::ListSubAssets(const ImportSource&) const
	{
		return std::vector<SubAssetDescriptor>();
	}

	ImportResult FontImporter::Import(const ImportSource& source, std::span<const SubAssetRecord>, IProductSink&) const
	{
		OX_CORE_ASSERT(IsImportSettingsOf(AssetType::Font, source.Settings),
			"A Font source takes no import settings (std::monostate), not settings alternative {}",
			source.Settings.index());
		std::vector<AssetDiagnostic> diagnostics;
		const Result<void> checked = CheckFont(source.Bytes.GetBytes(), source.Path, diagnostics);
		if (!checked.IsOk())
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, checked.GetError()));
		return Utils::MakeImportResult(std::move(diagnostics));
	}

}
