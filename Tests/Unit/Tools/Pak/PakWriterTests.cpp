#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/TempDirectory.h"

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

		uint32_t ComputeCRC32(std::span<const std::byte> bytes)
		{
			CRC32 crc;
			crc.Update(bytes);
			return crc.GetValue();
		}

		Buffer ReadWholeFile(const std::string& path)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(path);
			RequireOk(bytes);
			return std::move(bytes).GetValue();
		}

		// One file of the input
		struct SampleFile
		{
			std::string_view Path = {};
			size_t Size = 0;
			uint32_t Seed = 0;
		};

		// Text and binary files, an empty one, one larger than 64 KiB and nested directories, in no particular order
		constexpr std::array<SampleFile, 7> SampleFiles = {
			SampleFile{ "Textures/Wall.oxtex", 1000, 1 },
			SampleFile{ "Assets/Scripts/Player.lua", 333, 2 },
			SampleFile{ "AssetRegistry.json", 77, 3 },
			SampleFile{ "Empty.txt", 0, 4 },
			SampleFile{ "Engine/Shaders/Onyx/Lit.frag.spv", 4096, 5 },
			SampleFile{ "Big.bin", 70'000, 6 },
			SampleFile{ "Assets/Scripts.txt", 15, 7 },
		};

		// Builds the bytes of a pak by hand, as PakFile.h lays them out, so the writer is checked against the format
		// rather than against the reader
		class ExpectedPak
		{
		public:
			explicit ExpectedPak(size_t size)
				: m_Bytes(size)
			{}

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

			void SetBytes(size_t offset, std::span<const std::byte> bytes)
			{
				std::copy(bytes.begin(), bytes.end(), m_Bytes.begin() + static_cast<std::ptrdiff_t>(offset));
			}

			void SetText(size_t offset, std::string_view text)
			{
				SetBytes(offset, std::as_bytes(std::span(text.data(), text.size())));
			}

			std::span<const std::byte> GetBytes(size_t offset, size_t count) const
			{
				return std::span<const std::byte>(m_Bytes).subspan(offset, count);
			}

			std::span<const std::byte> GetBytes() const { return m_Bytes; }
		private:
			std::vector<std::byte> m_Bytes; // Zero-initialized, as every gap and reserved byte must be
		};

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("PakWriter: two writes of the same input are byte-identical")
		{
			const Testing::TempDirectory directory;
			// The same files, added in opposite orders, to two writers
			PakWriter forward;
			PakWriter backward;
			for (const SampleFile& file : SampleFiles)
				RequireOk(forward.AddFile(file.Path, MakeBytes(file.Size, file.Seed)));
			for (auto file = SampleFiles.rbegin(); file != SampleFiles.rend(); ++file)
				RequireOk(backward.AddFile(file->Path, MakeBytes(file->Size, file->Seed)));
			CHECK(forward.GetFileCount() == SampleFiles.size());

			const std::string first = JoinPath(directory.GetPath(), "First.oxpak");
			const std::string second = JoinPath(directory.GetPath(), "Second.oxpak");
			const std::string reversed = JoinPath(directory.GetPath(), "Reversed.oxpak");
			RequireOk(forward.Write(first));
			RequireOk(forward.Write(second));
			RequireOk(backward.Write(reversed));
			// ReadWholeFile stops the case when a file cannot be read, so it runs as a statement, never inside a CHECK
			const Buffer firstBytes = ReadWholeFile(first);
			const Buffer secondBytes = ReadWholeFile(second);
			const Buffer reversedBytes = ReadWholeFile(reversed);
			CHECK(HaveSameBytes(secondBytes.GetBytes(), firstBytes.GetBytes()));
			CHECK(HaveSameBytes(reversedBytes.GetBytes(), firstBytes.GetBytes()));
			// Writing over an existing pak gives the same bytes again
			RequireOk(backward.Write(first));
			const Buffer rewrittenBytes = ReadWholeFile(first);
			CHECK(HaveSameBytes(rewrittenBytes.GetBytes(), firstBytes.GetBytes()));

			// And the pak holds exactly the input, in path byte order
			const Result<Ref<PakFile>> opened = PakFile::Open(first);
			RequireOk(opened);
			const PakFile& pak = *opened.GetValue();
			RequireOk(pak.VerifyAll());
			std::vector<SampleFile> sorted(SampleFiles.begin(), SampleFiles.end());
			std::sort(sorted.begin(), sorted.end(),
				[](const SampleFile& left, const SampleFile& right) { return left.Path < right.Path; });
			const std::span<const PakEntry> entries = pak.GetEntries();
			REQUIRE(entries.size() == sorted.size());
			for (size_t index = 0; index < sorted.size(); ++index)
			{
				CAPTURE(sorted[index].Path);
				CHECK(entries[index].Path == sorted[index].Path);
				const Result<Buffer> data = pak.Read(entries[index]);
				RequireOk(data);
				CHECK(HaveSameBytes(
					data.GetValue().GetBytes(), MakeBytes(sorted[index].Size, sorted[index].Seed).GetBytes()));
			}
		}

		TEST_CASE("PakWriter: the bytes follow format v1 exactly")
		{
			const Testing::TempDirectory directory;
			const Buffer binary = MakeBytes(17, 9);
			PakWriter writer;
			RequireOk(writer.AddFile("B.txt", Buffer::Copy(std::string_view("bb"))));
			RequireOk(writer.AddFile("A/C.bin", Buffer::Copy(binary.GetBytes())));
			const std::string path = JoinPath(directory.GetPath(), "Layout.oxpak");
			RequireOk(writer.Write(path));

			// A/C.bin at 64 (17 bytes), B.txt at 96, the table of contents at 112: two 32-byte entries, then the path
			// table "A/C.binB.txt", 76 bytes; 188 bytes in all
			ExpectedPak expected(188);
			expected.SetText(0, std::string_view("OXPAK\0\0\0", 8));
			expected.SetUInt32(8, 1);
			expected.SetUInt32(12, 2);
			expected.SetUInt64(16, 112);
			expected.SetUInt64(24, 76);
			expected.SetUInt64(40, 188);
			expected.SetBytes(64, binary.GetBytes());
			expected.SetText(96, "bb");
			expected.SetUInt64(112, 64);
			expected.SetUInt64(120, 17);
			expected.SetUInt32(128, ComputeCRC32(binary.GetBytes()));
			expected.SetUInt32(132, 0);
			expected.SetUInt32(136, 7);
			expected.SetUInt64(144, 96);
			expected.SetUInt64(152, 2);
			expected.SetUInt32(160, ComputeCRC32(expected.GetBytes(96, 2)));
			expected.SetUInt32(164, 7);
			expected.SetUInt32(168, 5);
			expected.SetText(176, "A/C.binB.txt");
			expected.SetUInt32(32, ComputeCRC32(expected.GetBytes(112, 76)));
			expected.SetUInt32(60, ComputeCRC32(expected.GetBytes(0, 60)));

			const Buffer written = ReadWholeFile(path);
			REQUIRE(written.GetSize() == expected.GetBytes().size());
			for (size_t offset = 0; offset < written.GetSize(); ++offset)
			{
				CAPTURE(offset);
				CHECK(written.GetBytes()[offset] == expected.GetBytes()[offset]);
			}
		}

		TEST_CASE("PakWriter: a writer without files writes a valid empty pak")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Empty.oxpak");
			const PakWriter writer;
			RequireOk(writer.Write(path));

			// The header alone: no entry, and the empty table of contents at 64 with the CRC-32 of nothing, 0
			ExpectedPak expected(64);
			expected.SetText(0, std::string_view("OXPAK\0\0\0", 8));
			expected.SetUInt32(8, 1);
			expected.SetUInt64(16, 64);
			expected.SetUInt64(40, 64);
			expected.SetUInt32(60, ComputeCRC32(expected.GetBytes(0, 60)));
			const Buffer written = ReadWholeFile(path);
			CHECK(HaveSameBytes(written.GetBytes(), expected.GetBytes()));

			const Result<Ref<PakFile>> pak = PakFile::Open(path);
			RequireOk(pak);
			CHECK(pak.GetValue()->GetEntries().empty());
			RequireOk(pak.GetValue()->VerifyAll());
		}

		TEST_CASE(
			"PakWriter: AddFile refuses invalid paths, duplicates, case collisions and files that are also directories")
		{
			PakWriter writer;
			RequireOk(writer.AddFile("Assets/A.lua", Buffer::Copy(std::string_view("a"))));
			RequireOk(writer.AddFile("Château.txt", Buffer::Copy(std::string_view("c"))));

			struct Refusal
			{
				std::string_view Path = {};
				ErrorCode Code = ErrorCode::Internal;
			};
			const std::array<Refusal, 16> refusals = {
				Refusal{ "", ErrorCode::InvalidArgument },
				Refusal{ "a//b", ErrorCode::InvalidArgument },
				Refusal{ "Assets\\A.lua", ErrorCode::InvalidArgument },
				Refusal{ "nul.txt", ErrorCode::InvalidArgument },
				Refusal{ "Assets/", ErrorCode::InvalidArgument },
				Refusal{ "../Outside.txt", ErrorCode::PathOutsideProject },
				Refusal{ "/etc/passwd", ErrorCode::PathOutsideProject },
				Refusal{ "Assets/A.lua", ErrorCode::Conflict },       // Added before
				Refusal{ "assets/a.LUA", ErrorCode::Conflict },       // Folds equal to Assets/A.lua
				Refusal{ "CHÂTEAU.txt", ErrorCode::Conflict },        // Folds equal to Château.txt (Latin-1)
				Refusal{ "Assets/A.lua/B.txt", ErrorCode::Conflict }, // Below a file
				Refusal{ "Assets", ErrorCode::Conflict },             // The directory of Assets/A.lua
				Refusal{ "Château.txt/Inside", ErrorCode::Conflict },
				Refusal{ "assets/B.lua", ErrorCode::Conflict },       // Its directory folds equal to Assets
				Refusal{ "ASSETS", ErrorCode::Conflict },             // Folds equal to the directory Assets
				Refusal{ "CHÂTEAU.txt/Inside", ErrorCode::Conflict }, // Its directory folds equal to Château.txt
			};
			for (const Refusal& refusal : refusals)
			{
				CAPTURE(refusal.Path);
				const Result<void> added = writer.AddFile(refusal.Path, Buffer::Copy(std::string_view("x")));
				REQUIRE_FALSE(added.IsOk());
				CHECK(added.GetError().Code == refusal.Code);
			}

			// A refused file changes nothing: the pak holds the two files that were added
			CHECK(writer.GetFileCount() == 2);
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Refusals.oxpak");
			RequireOk(writer.Write(path));
			const Result<Ref<PakFile>> pak = PakFile::Open(path);
			RequireOk(pak);
			const std::span<const PakEntry> entries = pak.GetValue()->GetEntries();
			REQUIRE(entries.size() == 2);
			CHECK(entries[0].Path == "Assets/A.lua");
			CHECK(entries[1].Path == "Château.txt");
			const Result<Buffer> data = pak.GetValue()->Read(entries[0]);
			RequireOk(data);
			CHECK(data.GetValue().GetText() == "a");
		}
	}

}
