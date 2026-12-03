#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/VirtualFileSystem.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The pak reader (Core.md §3.2, C14; Assets §6.1). Format v1, little-endian, no timestamps, so a pak depends only on
// its input (OnyxTools' PakWriter writes it, WP 2.4):
//   Header, 64 bytes: 0 char[8] "OXPAK\0\0\0"; 8 u32 FormatVersion (1); 12 u32 EntryCount; 16 u64 TocOffset;
//     24 u64 TocSize; 32 u32 TocCRC32 (of the TOC and the path table); 36 u32 0; 40 u64 FileSize; 48 u8[12] 0;
//     60 u32 HeaderCRC32 (of bytes 0-59).
//   Data from offset 64: each entry 16-byte aligned at or after the previous entry's end, zero padding between them.
//   TOC, last (TocOffset + TocSize = FileSize): EntryCount entries of 32 bytes in path byte order (0 u64 Offset;
//     8 u64 Size, Offset + Size <= TocOffset; 16 u32 CRC32 of the data; 20 u32 PathOffset and 24 u32 PathLength into
//     the path table, UTF-8 without a terminator; 28 u32 0), then the path table.
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then every function that returns a Result
// returns Unsupported and Find returns nullptr.
namespace Onyx {

	// One file of a pak
	struct PakEntry
	{
		std::string Path = {}; // Project path inside the pak ("Assets/Textures/Wall.oxtex")
		uint64_t Offset = 0;   // Of the data, from the start of the pak; a multiple of PakFile::DataAlignment
		uint64_t Size = 0;     // Of the data, in bytes
		uint32_t CRC32 = 0;    // CRC-32 (IEEE) of the data
	};

	// A validated, immutable pak. Every read is a positional read, so all members are thread-safe (miniaudio's job
	// thread streams clips from a mounted pak, Arch §6).
	class PakFile
	{
	public:
		static constexpr std::array<char, 8> Magic = { 'O', 'X', 'P', 'A', 'K', '\0', '\0', '\0' };
		static constexpr uint32_t FormatVersion = 1;
		static constexpr uint64_t HeaderSize = 64; // The first entry's data starts here
		static constexpr uint64_t TocEntrySize = 32;
		static constexpr uint64_t DataAlignment = 16; // Of every entry's Offset

		// Opens and validates the pak at path: ParseError for a bad magic, header CRC or TOC CRC, a FileSize that is
		// not the file's size, unsorted or duplicate paths, paths that fail ValidateProjectPath or collide (as
		// ProjectPathSet), and overlapping, misaligned or out-of-range entries (checked arithmetic); VersionTooNew for
		// a FormatVersion above 1; NotFound or IOError from the file system. Entry data is checked by Read, OpenStream
		// and VerifyAll.
		static Result<Ref<PakFile>> Open(std::string_view path);
		~PakFile() = default;

		PakFile(const PakFile&) = delete;
		PakFile& operator=(const PakFile&) = delete;

		// Every entry, sorted by Path bytes
		std::span<const PakEntry> GetEntries() const { return m_Entries; }
		// The entry whose path equals path byte for byte (binary search), else nullptr
		const PakEntry* Find(std::string_view path) const;
		// The data of entry, which belongs to this pak (asserted); its CRC-32 is checked on every read (ParseError)
		Result<Buffer> Read(const PakEntry& entry) const;
		// The data of entry for random access: its CRC-32 is checked once, here (ParseError), then reads go straight to
		// the pak. entry belongs to this pak (asserted); the PakFile must outlive the stream.
		Result<Scope<VFSFile>> OpenStream(const PakEntry& entry) const;
		// Checks every entry's CRC-32 and that every padding byte between header, entries and TOC is zero (ParseError
		// naming the first defect); the exporter's re-check of a written pak (Export.md §2)
		Result<void> VerifyAll() const;

		// The path the pak was opened from
		const std::string& GetPath() const { return m_Path; }
	private:
		PakFile() = default;
	private:
		std::string m_Path;
		Scope<File> m_File;
		std::vector<PakEntry> m_Entries;
	};

}
