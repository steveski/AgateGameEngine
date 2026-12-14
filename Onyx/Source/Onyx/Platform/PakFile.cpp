#include "oxpch.h"

#include "Onyx/Platform/PakFile.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/VFS/FileTree.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The pak reader (Core.md §3.2, C14). Open validates the header and the table of contents; entry data is checked when
// it is read. Every read is a positional File::ReadAt, so a PakFile serves several threads without a lock.
namespace Onyx {

	namespace {

		constexpr size_t HeaderBytes = static_cast<size_t>(PakFile::HeaderSize);
		constexpr size_t EntryBytes = static_cast<size_t>(PakFile::TocEntrySize);

		// Header fields: offsets into the 64-byte header (PakFile.h)
		constexpr size_t FormatVersionField = 8;
		constexpr size_t EntryCountField = 12;
		constexpr size_t TocOffsetField = 16;
		constexpr size_t TocSizeField = 24;
		constexpr size_t TocCRC32Field = 32;
		constexpr size_t FileSizeField = 40;
		constexpr size_t HeaderCRC32Field = 60; // The CRC-32 of the bytes before it

		// The header's reserved bytes, which are zero: [36, 40) and [48, 60)
		struct ByteRange
		{
			size_t Begin = 0;
			size_t End = 0;
		};
		constexpr std::array<ByteRange, 2> ReservedHeaderBytes = { ByteRange{ 36, 40 }, ByteRange{ 48, 60 } };

		// Fields of each 32-byte entry of the table of contents
		constexpr size_t EntryOffsetField = 0;
		constexpr size_t EntrySizeField = 8;
		constexpr size_t EntryCRC32Field = 16;
		constexpr size_t EntryPathOffsetField = 20;
		constexpr size_t EntryPathLengthField = 24;
		constexpr size_t EntryReservedField = 28;

		// Entry data and padding are checked in chunks of this size, so no check needs a buffer of an entry's size
		constexpr size_t CheckChunkBytes = size_t{ 64 } * 1024;

		// The validated header fields that the table of contents needs
		struct PakHeader
		{
			uint32_t EntryCount = 0;
			uint64_t TocOffset = 0;
			uint64_t TocSize = 0;
			uint32_t TocCRC32 = 0;
		};

		// Little-endian on every host (Core.md §3.2)
		uint32_t LoadUInt32(std::span<const std::byte> bytes, size_t offset)
		{
			uint32_t value = 0;
			for (size_t index = 0; index < 4; ++index)
				value |= static_cast<uint32_t>(bytes[offset + index]) << (8u * index);
			return value;
		}

		uint64_t LoadUInt64(std::span<const std::byte> bytes, size_t offset)
		{
			return static_cast<uint64_t>(LoadUInt32(bytes, offset))
				| (static_cast<uint64_t>(LoadUInt32(bytes, offset + 4)) << 32u);
		}

		// The bytes as a string; an empty span may have no data pointer
		std::string ToString(std::span<const std::byte> bytes)
		{
			return std::string(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
		}

		uint32_t ComputeCRC32(std::span<const std::byte> bytes)
		{
			CRC32 crc;
			crc.Update(bytes);
			return crc.GetValue();
		}

		std::string Quote(std::string_view path)
		{
			return NativeFileSystem::QuotePath(path);
		}

		Error MakeCorruptError(std::string_view pakPath, std::string_view problem)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("The pak {} is corrupt: {}", Quote(pakPath), problem),
				.Hint = "The file is damaged, truncated or no Onyx pak; export the game again" };
		}

		// Fills destination from offset; a short read means that the file ends early
		Result<void> ReadExactly(
			const File& file, uint64_t offset, std::span<std::byte> destination, std::string_view pakPath)
		{
			const Result<size_t> read = file.ReadAt(offset, destination);
			if (!read.IsOk())
				return read.GetError();
			if (read.GetValue() != destination.size())
			{
				return MakeCorruptError(pakPath,
					fmt::format("it ends at byte {}, before byte {}, so it is truncated", offset + read.GetValue(),
						offset + destination.size()));
			}
			return {};
		}

		// Reads and checks the header: magic, version, CRC-32, reserved bytes, the recorded file size and the placement
		// of the table of contents
		Result<PakHeader> ReadHeader(const File& file, std::string_view pakPath)
		{
			const uint64_t fileSize = file.GetSize();
			if (fileSize < PakFile::HeaderSize)
			{
				return MakeCorruptError(pakPath,
					fmt::format("it has {} bytes, fewer than the {}-byte header, so it is truncated or no pak",
						fileSize, PakFile::HeaderSize));
			}

			std::array<std::byte, HeaderBytes> header = {};
			OX_TRY(ReadExactly(file, 0, header, pakPath));
			const bool hasMagic = std::equal(PakFile::Magic.begin(), PakFile::Magic.end(), header.begin(),
				[](char expected, std::byte actual) { return static_cast<std::byte>(expected) == actual; });
			if (!hasMagic)
				return MakeCorruptError(pakPath, "it does not start with the pak magic \"OXPAK\"");

			// The version comes before the CRC-32: a newer format may lay out the rest of its header differently
			const uint32_t formatVersion = LoadUInt32(header, FormatVersionField);
			if (formatVersion > PakFile::FormatVersion)
			{
				return Error{ .Code = ErrorCode::VersionTooNew,
					.Message = fmt::format("The pak {} has format version {}, but this build reads version {} at most",
						Quote(pakPath), formatVersion, PakFile::FormatVersion),
					.Hint = "Open it with the Onyx version that exported it, or export the game again" };
			}

			const uint32_t storedHeaderCRC = LoadUInt32(header, HeaderCRC32Field);
			const uint32_t headerCRC = ComputeCRC32(std::span<const std::byte>(header).first(HeaderCRC32Field));
			if (storedHeaderCRC != headerCRC)
			{
				return MakeCorruptError(pakPath,
					fmt::format("its header records the CRC-32 {:#010x}, but its first {} bytes give {:#010x}",
						storedHeaderCRC, HeaderCRC32Field, headerCRC));
			}
			if (formatVersion == 0)
				return MakeCorruptError(pakPath, "its format version is 0, which no pak has");
			for (const ByteRange& reserved : ReservedHeaderBytes)
			{
				const auto first = header.begin() + static_cast<std::ptrdiff_t>(reserved.Begin);
				const auto last = header.begin() + static_cast<std::ptrdiff_t>(reserved.End);
				if (std::any_of(first, last, [](std::byte value) { return value != std::byte{ 0 }; }))
				{
					return MakeCorruptError(pakPath,
						fmt::format(
							"the reserved header bytes {} to {} are not zero", reserved.Begin, reserved.End - 1));
				}
			}

			const uint64_t recordedFileSize = LoadUInt64(header, FileSizeField);
			if (recordedFileSize != fileSize)
			{
				return MakeCorruptError(pakPath,
					fmt::format("it has {} bytes, but its header records {}, so it was truncated or extended", fileSize,
						recordedFileSize));
			}

			const PakHeader result = { .EntryCount = LoadUInt32(header, EntryCountField),
				.TocOffset = LoadUInt64(header, TocOffsetField),
				.TocSize = LoadUInt64(header, TocSizeField),
				.TocCRC32 = LoadUInt32(header, TocCRC32Field) };
			// Checked arithmetic: the table of contents lies after the header and ends the file, without overflowing
			if (result.TocOffset < PakFile::HeaderSize || result.TocOffset > fileSize
				|| result.TocSize != fileSize - result.TocOffset)
			{
				return MakeCorruptError(pakPath,
					fmt::format(
						"its table of contents ({} bytes from byte {}) must follow the header and end the {}-byte "
						"file",
						result.TocSize, result.TocOffset, fileSize));
			}
			return result;
		}

		// Reads the table of contents and checks its CRC-32 and every entry: reserved bytes, the path's place in the
		// path table, a valid project path, a 16-byte aligned start at or after the previous entry's end, data before
		// the table of contents and the path byte order
		Result<std::vector<PakEntry>> ReadTableOfContents(
			const File& file, const PakHeader& header, std::string_view pakPath)
		{
			const uint64_t entriesSize = uint64_t{ header.EntryCount } * PakFile::TocEntrySize;
			if (entriesSize > header.TocSize)
			{
				return MakeCorruptError(pakPath,
					fmt::format("its table of contents has {} bytes, too few for its {} entries of {} bytes",
						header.TocSize, header.EntryCount, PakFile::TocEntrySize));
			}

			Buffer toc(static_cast<size_t>(header.TocSize));
			OX_TRY(ReadExactly(file, header.TocOffset, toc.GetBytes(), pakPath));
			const uint32_t tocCRC = ComputeCRC32(toc.GetBytes());
			if (tocCRC != header.TocCRC32)
			{
				return MakeCorruptError(pakPath,
					fmt::format(
						"its header records the CRC-32 {:#010x} for the table of contents, which gives {:#010x}",
						header.TocCRC32, tocCRC));
			}

			const std::span<const std::byte> tocBytes = toc.GetBytes();
			const std::span<const std::byte> pathTable = tocBytes.subspan(static_cast<size_t>(entriesSize));
			std::vector<PakEntry> entries;
			entries.reserve(header.EntryCount);
			uint64_t previousEnd = PakFile::HeaderSize;
			for (uint32_t index = 0; index < header.EntryCount; ++index)
			{
				const std::span<const std::byte> record = tocBytes.subspan(index * EntryBytes, EntryBytes);
				const uint64_t offset = LoadUInt64(record, EntryOffsetField);
				const uint64_t size = LoadUInt64(record, EntrySizeField);
				const uint32_t pathOffset = LoadUInt32(record, EntryPathOffsetField);
				const uint32_t pathLength = LoadUInt32(record, EntryPathLengthField);
				if (LoadUInt32(record, EntryReservedField) != 0)
					return MakeCorruptError(pakPath, fmt::format("entry {} has nonzero reserved bytes", index));
				if (uint64_t{ pathOffset } + pathLength > pathTable.size())
				{
					return MakeCorruptError(pakPath,
						fmt::format("the path of entry {} ({} bytes from byte {}) lies outside the {}-byte path table",
							index, pathLength, pathOffset, pathTable.size()));
				}

				// Messages name an entry by its index until its path is known to be a valid project path
				std::string path = ToString(pathTable.subspan(pathOffset, pathLength));
				if (const Result<void> valid = ValidateProjectPath(path); !valid.IsOk())
				{
					return MakeCorruptError(
						pakPath, fmt::format("entry {} has an invalid path: {}", index, valid.GetError().Message));
				}
				if (offset % PakFile::DataAlignment != 0)
				{
					return MakeCorruptError(pakPath,
						fmt::format("the data of {} starts at byte {}, which is no multiple of {}", Quote(path), offset,
							PakFile::DataAlignment));
				}
				if (offset < previousEnd)
				{
					return MakeCorruptError(pakPath,
						entries.empty()
							? fmt::format("the data of {} starts at byte {}, inside the {}-byte header", Quote(path),
								  offset, PakFile::HeaderSize)
							: fmt::format("the data of {} starts at byte {} and overlaps the data of {}, which ends at "
										  "byte {}",
								  Quote(path), offset, Quote(entries.back().Path), previousEnd));
				}
				if (offset > header.TocOffset || size > header.TocOffset - offset)
				{
					return MakeCorruptError(pakPath,
						fmt::format("the data of {} ({} bytes from byte {}) reaches past the table of contents at byte "
									"{}",
							Quote(path), size, offset, header.TocOffset));
				}
				if (!entries.empty() && path <= entries.back().Path)
				{
					return MakeCorruptError(pakPath,
						path == entries.back().Path
							? fmt::format("it holds the path {} twice", Quote(path))
							: fmt::format("its entry {} follows {}, against the path byte order", Quote(path),
								  Quote(entries.back().Path)));
				}

				previousEnd = offset + size;
				entries.push_back(PakEntry{ .Path = std::move(path),
					.Offset = offset,
					.Size = size,
					.CRC32 = LoadUInt32(record, EntryCRC32Field) });
			}
			return entries;
		}

		// Case collisions and files that are also directories (Core.md C11)
		Result<void> CheckFileTree(std::span<const PakEntry> entries, std::string_view pakPath)
		{
			std::vector<std::string_view> paths;
			paths.reserve(entries.size());
			for (const PakEntry& entry : entries)
				paths.emplace_back(entry.Path);
			if (const Result<void> tree = Utils::ValidateFileTree(paths); !tree.IsOk())
				return MakeCorruptError(pakPath, tree.GetError().Message);
			return {};
		}

		// Checks an entry's data against its CRC-32, reading it in chunks
		Result<void> CheckEntryData(
			const File& file, const PakEntry& entry, std::string_view pakPath, std::span<std::byte> chunk)
		{
			CRC32 crc;
			for (uint64_t done = 0; done < entry.Size;)
			{
				const std::span<std::byte> part =
					chunk.first(static_cast<size_t>(std::min<uint64_t>(chunk.size(), entry.Size - done)));
				OX_TRY(ReadExactly(file, entry.Offset + done, part, pakPath));
				crc.Update(part);
				done += part.size();
			}
			if (crc.GetValue() != entry.CRC32)
			{
				return MakeCorruptError(pakPath,
					fmt::format("the data of {} gives the CRC-32 {:#010x}, but its entry records {:#010x}",
						Quote(entry.Path), crc.GetValue(), entry.CRC32));
			}
			return {};
		}

		// Checks that the bytes [begin, end) are zero
		Result<void> CheckPadding(
			const File& file, uint64_t begin, uint64_t end, std::string_view pakPath, std::span<std::byte> chunk)
		{
			for (uint64_t position = begin; position < end;)
			{
				const std::span<std::byte> part =
					chunk.first(static_cast<size_t>(std::min<uint64_t>(chunk.size(), end - position)));
				OX_TRY(ReadExactly(file, position, part, pakPath));
				const auto nonzero =
					std::find_if(part.begin(), part.end(), [](std::byte value) { return value != std::byte{ 0 }; });
				if (nonzero != part.end())
				{
					return MakeCorruptError(pakPath,
						fmt::format("the padding byte {} is not zero",
							position + static_cast<uint64_t>(nonzero - part.begin())));
				}
				position += part.size();
			}
			return {};
		}

		// True when entry is one of entries itself, not a copy (std::less orders unrelated pointers too). Only
		// assertions call it, and Dist compiles them out.
		[[maybe_unused]] bool IsEntryOf(std::span<const PakEntry> entries, const PakEntry& entry)
		{
			const std::less<const PakEntry*> isBefore;
			return !entries.empty() && !isBefore(&entry, entries.data())
				&& isBefore(&entry, entries.data() + entries.size());
		}

		// A pak entry opened for random access: positional reads straight from the pak's file, which outlives it
		class PakStream final : public VFSFile
		{
		public:
			PakStream(const File& file, uint64_t offset, uint64_t size)
				: m_File(file), m_Offset(offset), m_Size(size)
			{}

			Result<size_t> ReadAt(uint64_t offset, std::span<std::byte> destination) const override
			{
				if (offset >= m_Size)
					return size_t{ 0 };
				const size_t count = static_cast<size_t>(std::min<uint64_t>(destination.size(), m_Size - offset));
				return m_File.ReadAt(m_Offset + offset, destination.first(count));
			}

			uint64_t GetSize() const override { return m_Size; }
		private:
			const File& m_File;
			uint64_t m_Offset = 0;
			uint64_t m_Size = 0;
		};

	}

	Result<Ref<PakFile>> PakFile::Open(std::string_view path)
	{
		Result<Scope<File>> opened = File::OpenRead(path);
		if (!opened.IsOk())
			return opened.GetError();
		Scope<File> file = std::move(opened).GetValue();

		const Result<PakHeader> header = ReadHeader(*file, path);
		if (!header.IsOk())
			return header.GetError();
		Result<std::vector<PakEntry>> entries = ReadTableOfContents(*file, header.GetValue(), path);
		if (!entries.IsOk())
			return entries.GetError();
		OX_TRY(CheckFileTree(entries.GetValue(), path));

		Ref<PakFile> pak(new PakFile());
		pak->m_Path = std::string(path);
		pak->m_File = std::move(file);
		pak->m_Entries = std::move(entries).GetValue();
		return pak;
	}

	const PakEntry* PakFile::Find(std::string_view path) const
	{
		const auto found = std::lower_bound(m_Entries.begin(), m_Entries.end(), path,
			[](const PakEntry& entry, std::string_view value) { return std::string_view(entry.Path) < value; });
		if (found == m_Entries.end() || found->Path != path)
			return nullptr;
		return &*found;
	}

	Result<Buffer> PakFile::Read(const PakEntry& entry) const
	{
		OX_CORE_ASSERT(IsEntryOf(m_Entries, entry), "PakFile::Read takes an entry of the pak {}, which {} is not",
			Quote(m_Path), Quote(entry.Path));
		Buffer data(static_cast<size_t>(entry.Size));
		OX_TRY(ReadExactly(*m_File, entry.Offset, data.GetBytes(), m_Path));
		const uint32_t crc = ComputeCRC32(data.GetBytes());
		if (crc != entry.CRC32)
		{
			return MakeCorruptError(m_Path,
				fmt::format("the data of {} gives the CRC-32 {:#010x}, but its entry records {:#010x}",
					Quote(entry.Path), crc, entry.CRC32));
		}
		return data;
	}

	Result<Scope<VFSFile>> PakFile::OpenStream(const PakEntry& entry) const
	{
		OX_CORE_ASSERT(IsEntryOf(m_Entries, entry), "PakFile::OpenStream takes an entry of the pak {}, which {} is not",
			Quote(m_Path), Quote(entry.Path));
		std::vector<std::byte> chunk(static_cast<size_t>(std::min<uint64_t>(CheckChunkBytes, entry.Size)));
		OX_TRY(CheckEntryData(*m_File, entry, m_Path, chunk));
		return Scope<VFSFile>(CreateScope<PakStream>(*m_File, entry.Offset, entry.Size));
	}

	Result<void> PakFile::VerifyAll() const
	{
		// The table of contents' offset is no member, so the header is read (and checked) again
		const Result<PakHeader> header = ReadHeader(*m_File, m_Path);
		if (!header.IsOk())
			return header.GetError();

		std::vector<std::byte> chunk(CheckChunkBytes);
		uint64_t position = HeaderSize;
		for (const PakEntry& entry : m_Entries)
		{
			OX_TRY(CheckPadding(*m_File, position, entry.Offset, m_Path, chunk));
			OX_TRY(CheckEntryData(*m_File, entry, m_Path, chunk));
			position = entry.Offset + entry.Size;
		}
		return CheckPadding(*m_File, position, header.GetValue().TocOffset, m_Path, chunk);
	}

}
