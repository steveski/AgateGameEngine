#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Field offsets of format v1 (PakFile.h), which the cases patch
		constexpr size_t FormatVersionField = 8;
		constexpr size_t EntryCountField = 12;
		constexpr size_t TocOffsetField = 16;
		constexpr size_t TocCRC32Field = 32;
		constexpr size_t FileSizeField = 40;
		constexpr size_t HeaderCRC32Field = 60;
		constexpr size_t EntryOffsetField = 0;
		constexpr size_t EntrySizeField = 8;
		constexpr size_t EntryPathOffsetField = 20;
		constexpr size_t EntryPathLengthField = 24;
		constexpr size_t EntryReservedField = 28;

		template<typename T>
		void RequireOk(const Result<T>& result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
		}

		// Deterministic bytes: an xorshift32 sequence from seed, so no case reads a clock or rand (rule F9)
		Buffer MakeBytes(size_t size, uint32_t seed)
		{
			Buffer bytes(size);
			uint32_t state = seed;
			for (std::byte& value : bytes.GetBytes())
			{
				state ^= state << 13u;
				state ^= state >> 17u;
				state ^= state << 5u;
				value = static_cast<std::byte>(state & 0xFFu);
			}
			return bytes;
		}

		bool HaveSameBytes(std::span<const std::byte> first, std::span<const std::byte> second)
		{
			return std::equal(first.begin(), first.end(), second.begin(), second.end());
		}

		// A pak's bytes, patched field by field. Reseal* recompute the CRC-32 of the table of contents and of the
		// header, so a case meets exactly the check that it targets.
		class PakImage
		{
		public:
			explicit PakImage(std::span<const std::byte> bytes)
				: m_Bytes(bytes.begin(), bytes.end())
			{}

			uint64_t GetUInt64(size_t offset) const
			{
				uint64_t value = 0;
				for (size_t index = 0; index < 8; ++index)
					value |= static_cast<uint64_t>(m_Bytes.at(offset + index)) << (8u * index);
				return value;
			}

			void SetUInt32(size_t offset, uint32_t value)
			{
				for (size_t index = 0; index < 4; ++index)
					m_Bytes.at(offset + index) = static_cast<std::byte>((value >> (8u * index)) & 0xFFu);
			}

			void SetUInt64(size_t offset, uint64_t value)
			{
				SetUInt32(offset, static_cast<uint32_t>(value & 0xFFFFFFFFu));
				SetUInt32(offset + 4, static_cast<uint32_t>(value >> 32u));
			}

			void SetByte(size_t offset, std::byte value) { m_Bytes.at(offset) = value; }
			void SetText(size_t offset, std::string_view text)
			{
				for (size_t index = 0; index < text.size(); ++index)
					SetByte(offset + index, static_cast<std::byte>(text[index]));
			}

			size_t GetTocOffset() const { return static_cast<size_t>(GetUInt64(TocOffsetField)); }
			// The offset of field in entry index of the table of contents
			size_t GetEntryField(size_t index, size_t field) const
			{
				return GetTocOffset() + index * static_cast<size_t>(PakFile::TocEntrySize) + field;
			}
			// The offset of the path table, after entryCount entries
			size_t GetPathTableOffset(size_t entryCount) const
			{
				return GetTocOffset() + entryCount * static_cast<size_t>(PakFile::TocEntrySize);
			}

			// The CRC-32 of the table of contents, then the header's
			void ResealTableOfContents()
			{
				CRC32 crc;
				crc.Update(std::span<const std::byte>(m_Bytes).subspan(GetTocOffset()));
				SetUInt32(TocCRC32Field, crc.GetValue());
				ResealHeader();
			}

			void ResealHeader()
			{
				CRC32 crc;
				crc.Update(std::span<const std::byte>(m_Bytes).first(HeaderCRC32Field));
				SetUInt32(HeaderCRC32Field, crc.GetValue());
			}

			void Resize(size_t size) { m_Bytes.resize(size); }
			std::span<const std::byte> GetBytes() const { return m_Bytes; }
		private:
			std::vector<std::byte> m_Bytes;
		};

		// The pak of most cases: A.txt (100 bytes at 64), B.txt (50 at 176), C/D.bin (20 at 240), the table of
		// contents at 272 (3 entries, then "A.txtB.txtC/D.bin") and 385 bytes in all
		constexpr size_t SampleEntryCount = 3;

		std::vector<std::byte> WriteSamplePak(const std::string& path)
		{
			PakWriter writer;
			RequireOk(writer.AddFile("C/D.bin", MakeBytes(20, 3)));
			RequireOk(writer.AddFile("B.txt", MakeBytes(50, 2)));
			RequireOk(writer.AddFile("A.txt", MakeBytes(100, 1)));
			RequireOk(writer.Write(path));
			Result<Buffer> bytes = FileSystem::ReadFile(path);
			RequireOk(bytes);
			const std::span<const std::byte> data = bytes.GetValue().GetBytes();
			REQUIRE(data.size() == 385);
			return { data.begin(), data.end() };
		}

		// Writes image to path and opens it
		Result<Ref<PakFile>> OpenImage(const PakImage& image, const std::string& path)
		{
			RequireOk(FileSystem::WriteFileAtomic(path, image.GetBytes()));
			return PakFile::Open(path);
		}

		// Checks that opening image fails with code and a message that contains fragment
		void CheckOpenFails(const PakImage& image, const std::string& path, ErrorCode code, std::string_view fragment)
		{
			const Result<Ref<PakFile>> pak = OpenImage(image, path);
			REQUIRE_FALSE(pak.IsOk());
			CAPTURE(pak.GetError().ToString());
			CHECK(pak.GetError().Code == code);
			CHECK(pak.GetError().Message.find(fragment) != std::string::npos);
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("PakFile: bad magic, header CRC, TOC CRC, entry CRC, truncation and overlaps each fail")
		{
			const Testing::TempDirectory directory;
			const std::vector<std::byte> sample = WriteSamplePak(JoinPath(directory.GetPath(), "Sample.oxpak"));
			const std::string path = JoinPath(directory.GetPath(), "Damaged.oxpak");
			{
				const PakImage intact(sample);
				Result<Ref<PakFile>> pak = OpenImage(intact, path);
				RequireOk(pak);
				CHECK(pak.GetValue()->GetEntries().size() == SampleEntryCount);
				RequireOk(pak.GetValue()->VerifyAll());
			}

			SUBCASE("Bad magic")
			{
				PakImage image(sample);
				image.SetByte(0, std::byte{ 'X' });
				CheckOpenFails(image, path, ErrorCode::ParseError, "does not start with the pak magic");
			}
			SUBCASE("Header CRC")
			{
				// A reserved byte, which the header's CRC-32 covers
				PakImage image(sample);
				image.SetByte(50, std::byte{ 1 });
				CheckOpenFails(image, path, ErrorCode::ParseError, "its header records the CRC-32");
			}
			SUBCASE("TOC CRC")
			{
				// The last byte of the path table: "C/D.bin" becomes "C/D.bix"
				PakImage image(sample);
				image.SetByte(sample.size() - 1, std::byte{ 'x' });
				CheckOpenFails(image, path, ErrorCode::ParseError, "for the table of contents");
			}
			SUBCASE("Entry CRC")
			{
				// Open checks no entry data; every read of A.txt does, while the other entries stay readable
				PakImage image(sample);
				image.SetByte(64, sample[64] ^ std::byte{ 0xFF });
				const Result<Ref<PakFile>> opened = OpenImage(image, path);
				RequireOk(opened);
				const PakFile& pak = *opened.GetValue();
				const PakEntry* damaged = pak.Find("A.txt");
				REQUIRE(damaged != nullptr);
				const Result<Buffer> read = pak.Read(*damaged);
				REQUIRE_FALSE(read.IsOk());
				CHECK(read.GetError().Code == ErrorCode::ParseError);
				CHECK(read.GetError().Message.find("the data of \"A.txt\" gives the CRC-32") != std::string::npos);
				const Result<Scope<VFSFile>> stream = pak.OpenStream(*damaged);
				REQUIRE_FALSE(stream.IsOk());
				CHECK(stream.GetError().Message == read.GetError().Message);
				const Result<void> verified = pak.VerifyAll();
				REQUIRE_FALSE(verified.IsOk());
				CHECK(verified.GetError().Message == read.GetError().Message);

				const PakEntry* intact = pak.Find("B.txt");
				REQUIRE(intact != nullptr);
				const Result<Buffer> intactRead = pak.Read(*intact);
				RequireOk(intactRead);
				CHECK(HaveSameBytes(intactRead.GetValue().GetBytes(), MakeBytes(50, 2).GetBytes()));
			}
			SUBCASE("Truncation")
			{
				PakImage withoutLastByte(sample);
				withoutLastByte.Resize(sample.size() - 1);
				CheckOpenFails(withoutLastByte, path, ErrorCode::ParseError, "so it was truncated or extended");

				// A truncated file whose header was rewritten to match: the table of contents no longer ends it
				PakImage rewritten(sample);
				rewritten.Resize(sample.size() - 1);
				rewritten.SetUInt64(FileSizeField, sample.size() - 1);
				rewritten.ResealHeader();
				CheckOpenFails(rewritten, path, ErrorCode::ParseError, "must follow the header and end the");

				PakImage headerOnly(sample);
				headerOnly.Resize(63);
				CheckOpenFails(headerOnly, path, ErrorCode::ParseError, "fewer than the 64-byte header");

				PakImage empty(sample);
				empty.Resize(0);
				CheckOpenFails(empty, path, ErrorCode::ParseError, "fewer than the 64-byte header");

				PakImage extended(sample);
				extended.Resize(sample.size() + 1);
				CheckOpenFails(extended, path, ErrorCode::ParseError, "so it was truncated or extended");
			}
			SUBCASE("Overlaps")
			{
				// B.txt starts inside A.txt (bytes 64 to 163)
				PakImage overlapping(sample);
				overlapping.SetUInt64(overlapping.GetEntryField(1, EntryOffsetField), 112);
				overlapping.ResealTableOfContents();
				CheckOpenFails(overlapping, path, ErrorCode::ParseError,
					"the data of \"B.txt\" starts at byte 112 and overlaps the data of \"A.txt\", which ends at byte "
					"164");

				PakImage inHeader(sample);
				inHeader.SetUInt64(inHeader.GetEntryField(0, EntryOffsetField), 48);
				inHeader.ResealTableOfContents();
				CheckOpenFails(inHeader, path, ErrorCode::ParseError, "starts at byte 48, inside the 64-byte header");
			}
		}

		TEST_CASE("PakFile: misaligned, out-of-range, unsorted, duplicate, invalid and colliding entries fail")
		{
			const Testing::TempDirectory directory;
			const std::vector<std::byte> sample = WriteSamplePak(JoinPath(directory.GetPath(), "Sample.oxpak"));
			const std::string path = JoinPath(directory.GetPath(), "Damaged.oxpak");
			const PakImage intact(sample);
			const size_t pathTable = intact.GetPathTableOffset(SampleEntryCount); // "A.txtB.txtC/D.bin"

			SUBCASE("Misaligned")
			{
				PakImage image(sample);
				image.SetUInt64(image.GetEntryField(1, EntryOffsetField), 177);
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError, "starts at byte 177, which is no multiple of 16");
			}
			SUBCASE("Out of range")
			{
				PakImage image(sample);
				image.SetUInt64(image.GetEntryField(2, EntrySizeField), 1000);
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError, "reaches past the table of contents at byte 272");
				PakImage huge(sample);
				huge.SetUInt64(huge.GetEntryField(2, EntrySizeField), UINT64_MAX - 16);
				huge.ResealTableOfContents();
				CheckOpenFails(huge, path, ErrorCode::ParseError, "reaches past the table of contents");
			}
			SUBCASE("Unsorted")
			{
				PakImage image(sample);
				image.SetText(pathTable, "B.txtA.txt");
				image.ResealTableOfContents();
				CheckOpenFails(
					image, path, ErrorCode::ParseError, "\"A.txt\" follows \"B.txt\", against the path byte order");
			}
			SUBCASE("Duplicate")
			{
				PakImage image(sample);
				image.SetText(pathTable + 5, "A.txt");
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError, "it holds the path \"A.txt\" twice");
			}
			SUBCASE("Invalid path")
			{
				PakImage image(sample);
				image.SetText(pathTable, "A:txt");
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError, "entry 0 has an invalid path");
			}
			SUBCASE("Case collision")
			{
				// C/D.bin becomes a.txt, which folds equal to A.txt and still sorts last
				PakImage image(sample);
				image.SetText(pathTable + 10, "a.txt");
				image.SetUInt32(image.GetEntryField(2, EntryPathLengthField), 5);
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError, "collides with");
			}
			SUBCASE("Directories that differ only in case")
			{
				// A.txt becomes A/xyz and C/D.bin a/D.bin, each as long as before and still in byte order, so the pak
				// holds the directories A and a, which one directory of Windows or macOS would merge
				PakImage image(sample);
				image.SetText(pathTable, "A/xyz");
				image.SetText(pathTable + 10, "a/D.bin");
				image.ResealTableOfContents();
				CheckOpenFails(image, path, ErrorCode::ParseError,
					"\"a/D.bin\" collides with \"A\": its directory \"a\" differs from it only in case");
			}
			SUBCASE("A file that is also a directory")
			{
				// B.txt becomes C, a file beside C/D.bin
				PakImage image(sample);
				image.SetText(pathTable + 5, "C");
				image.SetUInt32(image.GetEntryField(1, EntryPathLengthField), 1);
				image.ResealTableOfContents();
				CheckOpenFails(
					image, path, ErrorCode::ParseError, "\"C\" is a file and also the directory of \"C/D.bin\"");
			}
			SUBCASE("A path outside the path table")
			{
				PakImage image(sample);
				image.SetUInt32(image.GetEntryField(0, EntryPathOffsetField), 1000);
				image.ResealTableOfContents();
				CheckOpenFails(
					image, path, ErrorCode::ParseError, "the path of entry 0 (5 bytes from byte 1000) lies outside");
			}
			SUBCASE("Reserved bytes")
			{
				PakImage entry(sample);
				entry.SetUInt32(entry.GetEntryField(0, EntryReservedField), 1);
				entry.ResealTableOfContents();
				CheckOpenFails(entry, path, ErrorCode::ParseError, "entry 0 has nonzero reserved bytes");

				PakImage header(sample);
				header.SetByte(36, std::byte{ 1 });
				header.ResealHeader();
				CheckOpenFails(header, path, ErrorCode::ParseError, "the reserved header bytes 36 to 39 are not zero");
			}
			SUBCASE("Too many entries for the table of contents")
			{
				PakImage image(sample);
				image.SetUInt32(EntryCountField, 10);
				image.ResealHeader();
				CheckOpenFails(image, path, ErrorCode::ParseError, "too few for its 10 entries");
			}
			SUBCASE("A table of contents inside the header")
			{
				PakImage image(sample);
				image.SetUInt64(TocOffsetField, 32);
				image.SetUInt64(TocOffsetField + 8, sample.size() - 32);
				image.ResealHeader();
				CheckOpenFails(image, path, ErrorCode::ParseError, "must follow the header and end the");
			}
		}

		TEST_CASE("PakFile: a newer format version is VersionTooNew, while version 0 is corrupt")
		{
			const Testing::TempDirectory directory;
			const std::vector<std::byte> sample = WriteSamplePak(JoinPath(directory.GetPath(), "Sample.oxpak"));
			const std::string path = JoinPath(directory.GetPath(), "Version.oxpak");

			PakImage newer(sample);
			newer.SetUInt32(FormatVersionField, 2);
			newer.ResealHeader();
			CheckOpenFails(
				newer, path, ErrorCode::VersionTooNew, "has format version 2, but this build reads version 1");

			// The version is read before the header's CRC-32, which a newer format may place elsewhere
			PakImage unsealed(sample);
			unsealed.SetUInt32(FormatVersionField, 0xFFFFFFFFu);
			CheckOpenFails(unsealed, path, ErrorCode::VersionTooNew, "has format version 4294967295");

			PakImage zero(sample);
			zero.SetUInt32(FormatVersionField, 0);
			zero.ResealHeader();
			CheckOpenFails(zero, path, ErrorCode::ParseError, "its format version is 0");
		}

		TEST_CASE("PakFile: a written pak finds and reads every entry, also as a stream")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Game.oxpak");
			// Big.bin spans several of the 64 KiB chunks in which streams and VerifyAll check data
			PakWriter writer;
			RequireOk(writer.AddFile("Zeta.txt", Buffer::Copy(std::string_view("Last in byte order\n"))));
			RequireOk(writer.AddFile("Empty.txt", Buffer()));
			RequireOk(writer.AddFile("Dir/Sub/Leaf.txt", Buffer::Copy(std::string_view("Leaf\n"))));
			RequireOk(writer.AddFile("Big.bin", MakeBytes(200'000, 7)));
			RequireOk(writer.Write(path));

			const Result<Ref<PakFile>> opened = PakFile::Open(path);
			RequireOk(opened);
			const PakFile& pak = *opened.GetValue();
			CHECK(pak.GetPath() == path);
			RequireOk(pak.VerifyAll());

			const std::span<const PakEntry> entries = pak.GetEntries();
			REQUIRE(entries.size() == 4);
			CHECK(entries[0].Path == "Big.bin");
			CHECK(entries[1].Path == "Dir/Sub/Leaf.txt");
			CHECK(entries[2].Path == "Empty.txt");
			CHECK(entries[3].Path == "Zeta.txt");
			CHECK(entries[0].Offset == PakFile::HeaderSize);
			for (size_t index = 0; index < entries.size(); ++index)
			{
				CAPTURE(entries[index].Path);
				CHECK(entries[index].Offset % PakFile::DataAlignment == 0);
				if (index > 0)
					CHECK(entries[index].Offset >= entries[index - 1].Offset + entries[index - 1].Size);
				CHECK(pak.Find(entries[index].Path) == &entries[index]);
			}

			// Exact bytes only: no other case, no directory, nothing empty
			CHECK(pak.Find("big.bin") == nullptr);
			CHECK(pak.Find("Dir") == nullptr);
			CHECK(pak.Find("Dir/Sub") == nullptr);
			CHECK(pak.Find("Missing.txt") == nullptr);
			CHECK(pak.Find("") == nullptr);

			const Buffer big = MakeBytes(200'000, 7);
			const Result<Buffer> bigRead = pak.Read(entries[0]);
			RequireOk(bigRead);
			CHECK(HaveSameBytes(bigRead.GetValue().GetBytes(), big.GetBytes()));
			const Result<Buffer> leafRead = pak.Read(entries[1]);
			RequireOk(leafRead);
			CHECK(leafRead.GetValue().GetText() == "Leaf\n");
			const Result<Buffer> emptyRead = pak.Read(entries[2]);
			RequireOk(emptyRead);
			CHECK(emptyRead.GetValue().GetSize() == 0);

			const Result<Scope<VFSFile>> stream = pak.OpenStream(entries[0]);
			RequireOk(stream);
			const VFSFile& file = *stream.GetValue();
			CHECK(file.GetSize() == 200'000);
			// At the start, across the 64 KiB boundary, at the end, and beyond it
			const std::array<uint64_t, 5> offsets = { 0, 65'500, 199'990, 200'000, 300'000 };
			for (const uint64_t offset : offsets)
			{
				CAPTURE(offset);
				std::array<std::byte, 100> window = {};
				const Result<size_t> read = file.ReadAt(offset, window);
				RequireOk(read);
				const size_t expected = offset >= 200'000 ? 0 : std::min<size_t>(100, 200'000 - offset);
				REQUIRE(read.GetValue() == expected);
				CHECK(HaveSameBytes(std::span<const std::byte>(window).first(expected),
					big.GetBytes().subspan(std::min<size_t>(offset, 200'000), expected)));
			}

			const Result<Scope<VFSFile>> emptyStream = pak.OpenStream(entries[2]);
			RequireOk(emptyStream);
			CHECK(emptyStream.GetValue()->GetSize() == 0);
			std::array<std::byte, 4> window = {};
			const Result<size_t> emptyStreamRead = emptyStream.GetValue()->ReadAt(0, window);
			RequireOk(emptyStreamRead);
			CHECK(emptyStreamRead.GetValue() == 0);

			// An entry that is not one of the pak's own, even one equal to it, is a programmer error
			const PakEntry copy = {
				.Path = entries[1].Path, .Offset = entries[1].Offset, .Size = entries[1].Size, .CRC32 = entries[1].CRC32
			};
			CHECK_THROWS_AS(static_cast<void>(pak.Read(copy)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(pak.OpenStream(copy)), Testing::AssertionFailure);
		}

		TEST_CASE("PakFile: VerifyAll finds a nonzero padding byte that reads leave alone")
		{
			const Testing::TempDirectory directory;
			const std::vector<std::byte> sample = WriteSamplePak(JoinPath(directory.GetPath(), "Sample.oxpak"));
			const std::string path = JoinPath(directory.GetPath(), "Padded.oxpak");

			// Between A.txt (ends at 164) and B.txt (starts at 176), and between C/D.bin (ends at 260) and the table
			// of contents at 272
			for (const size_t offset : { size_t{ 170 }, size_t{ 265 } })
			{
				CAPTURE(offset);
				PakImage image(sample);
				image.SetByte(offset, std::byte{ 1 });
				const Result<Ref<PakFile>> opened = OpenImage(image, path);
				RequireOk(opened);
				for (const PakEntry& entry : opened.GetValue()->GetEntries())
					RequireOk(opened.GetValue()->Read(entry));
				const Result<void> verified = opened.GetValue()->VerifyAll();
				REQUIRE_FALSE(verified.IsOk());
				CHECK(verified.GetError().Code == ErrorCode::ParseError);
				CHECK(verified.GetError().Message.find(fmt::format("the padding byte {} is not zero", offset))
					!= std::string::npos);
			}
		}

		TEST_CASE("PakFile: a missing pak is NotFound")
		{
			const Testing::TempDirectory directory;
			const Result<Ref<PakFile>> pak = PakFile::Open(JoinPath(directory.GetPath(), "Missing.oxpak"));
			REQUIRE_FALSE(pak.IsOk());
			CHECK(pak.GetError().Code == ErrorCode::NotFound);
		}
	}

}
