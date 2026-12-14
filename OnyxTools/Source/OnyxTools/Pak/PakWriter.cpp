#include "oxpch.h"

#include "OnyxTools/Pak/PakWriter.h"

#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/PakFile.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The pak writer (Core.md §3.2, C14). The reader, Platform's PakFile, owns the format constants; the field offsets
// below follow the layout that PakFile.h documents, and the PakFile and PakWriter tests check one against the other
// and both against hand-built bytes.
namespace Onyx {

	namespace {

		constexpr size_t HeaderBytes = static_cast<size_t>(PakFile::HeaderSize);
		constexpr size_t EntryBytes = static_cast<size_t>(PakFile::TocEntrySize);

		// Header fields: offsets into the 64-byte header
		constexpr size_t FormatVersionField = 8;
		constexpr size_t EntryCountField = 12;
		constexpr size_t TocOffsetField = 16;
		constexpr size_t TocSizeField = 24;
		constexpr size_t TocCRC32Field = 32;
		constexpr size_t FileSizeField = 40;
		constexpr size_t HeaderCRC32Field = 60; // The CRC-32 of the bytes before it

		// Fields of each 32-byte entry of the table of contents; bytes 28-31 stay zero
		constexpr size_t EntryOffsetField = 0;
		constexpr size_t EntrySizeField = 8;
		constexpr size_t EntryCRC32Field = 16;
		constexpr size_t EntryPathOffsetField = 20;
		constexpr size_t EntryPathLengthField = 24;
		constexpr size_t EntryReservedField = 28;

		// EntryCount, PathOffset and PathLength are u32 fields
		constexpr uint64_t MaxEntryCount = std::numeric_limits<uint32_t>::max();
		constexpr uint64_t MaxPathTableBytes = std::numeric_limits<uint32_t>::max();

		// The zero bytes that align an entry or the table of contents: fewer than DataAlignment at a time
		constexpr std::array<std::byte, static_cast<size_t>(PakFile::DataAlignment)> Padding = {};

		// Where one file goes
		struct EntryLayout
		{
			std::string_view Path = {};
			std::span<const std::byte> Data = {};
			uint64_t Offset = 0;
		};

		// Little-endian on every host (Core.md §3.2)
		void StoreUInt32(std::span<std::byte> bytes, size_t offset, uint32_t value)
		{
			for (size_t index = 0; index < 4; ++index)
				bytes[offset + index] = static_cast<std::byte>((value >> (8u * index)) & 0xFFu);
		}

		void StoreUInt64(std::span<std::byte> bytes, size_t offset, uint64_t value)
		{
			StoreUInt32(bytes, offset, static_cast<uint32_t>(value & 0xFFFFFFFFu));
			StoreUInt32(bytes, offset + 4, static_cast<uint32_t>(value >> 32u));
		}

		// The first multiple of DataAlignment at or after offset
		uint64_t AlignToData(uint64_t offset)
		{
			return (offset + PakFile::DataAlignment - 1) / PakFile::DataAlignment * PakFile::DataAlignment;
		}

		uint32_t ComputeCRC32(std::span<const std::byte> bytes)
		{
			CRC32 crc;
			crc.Update(bytes);
			return crc.GetValue();
		}

		Error MakeClashError(std::string_view message)
		{
			return Error{ .Code = ErrorCode::Conflict,
				.Message = std::string(message),
				.Hint = "A pak is a tree of files: a path cannot name a file and a directory at once" };
		}

	}

	Result<void> PakWriter::AddFile(std::string_view path, Buffer data)
	{
		OX_TRY(ValidateProjectPath(path));
		// Checked before anything is inserted, so a failed call leaves the writer as it was
		for (size_t separator = path.find('/'); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			const std::string_view directory = path.substr(0, separator);
			if (m_Files.contains(directory))
			{
				return MakeClashError(
					fmt::format("The pak cannot hold {}: {} is a file of the pak, not a directory", path, directory));
			}
		}
		const std::string directoryPrefix = fmt::format("{}/", path);
		const auto below = m_Files.lower_bound(directoryPrefix);
		if (below != m_Files.end() && std::string_view(below->first).starts_with(directoryPrefix))
		{
			return MakeClashError(
				fmt::format("The pak cannot hold {} as a file: it is the directory of {}", path, below->first));
		}
		if (m_Files.size() >= MaxEntryCount)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("The pak cannot hold {}: a pak holds at most {} files", path, MaxEntryCount) };
		}
		if (m_PathBytes + path.size() > MaxPathTableBytes)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format(
					"The pak cannot hold {}: the paths of a pak hold at most {} bytes", path, MaxPathTableBytes) };
		}
		// A duplicate, or a path that or whose directory folds equal to another spelling of an added path or directory,
		// fails here, naming both
		OX_TRY(m_Paths.Insert(path));

		m_Files.emplace(std::string(path), std::move(data));
		m_PathBytes += path.size();
		return {};
	}

	Result<void> PakWriter::Write(std::string_view outputPath) const
	{
		// The data in path byte order (the map's order) from byte 64, each entry at the next multiple of 16
		std::vector<EntryLayout> layout;
		layout.reserve(m_Files.size());
		uint64_t dataEnd = PakFile::HeaderSize;
		for (const auto& [path, data] : m_Files)
		{
			const uint64_t offset = AlignToData(dataEnd);
			layout.push_back(EntryLayout{ .Path = path, .Data = data.GetBytes(), .Offset = offset });
			dataEnd = offset + data.GetSize();
		}
		const uint64_t tocOffset = AlignToData(dataEnd);

		// The table of contents: one 32-byte record per entry, then the path table with the paths in the same order.
		// Every byte of the uninitialized buffer is written below.
		const size_t recordBytes = layout.size() * EntryBytes;
		Buffer toc(recordBytes + static_cast<size_t>(m_PathBytes));
		const std::span<std::byte> tocBytes = toc.GetBytes();
		uint64_t pathOffset = 0;
		for (size_t index = 0; index < layout.size(); ++index)
		{
			const EntryLayout& entry = layout[index];
			const std::span<std::byte> record = tocBytes.subspan(index * EntryBytes, EntryBytes);
			StoreUInt64(record, EntryOffsetField, entry.Offset);
			StoreUInt64(record, EntrySizeField, entry.Data.size());
			StoreUInt32(record, EntryCRC32Field, ComputeCRC32(entry.Data));
			StoreUInt32(record, EntryPathOffsetField, static_cast<uint32_t>(pathOffset));
			StoreUInt32(record, EntryPathLengthField, static_cast<uint32_t>(entry.Path.size()));
			StoreUInt32(record, EntryReservedField, 0);

			const std::span<const std::byte> pathBytes = std::as_bytes(std::span(entry.Path.data(), entry.Path.size()));
			std::copy(pathBytes.begin(), pathBytes.end(),
				tocBytes.begin() + static_cast<std::ptrdiff_t>(recordBytes + pathOffset));
			pathOffset += entry.Path.size();
		}
		const uint64_t tocSize = toc.GetSize();

		std::array<std::byte, HeaderBytes> header = {};
		std::transform(PakFile::Magic.begin(), PakFile::Magic.end(), header.begin(),
			[](char character) { return static_cast<std::byte>(character); });
		StoreUInt32(header, FormatVersionField, PakFile::FormatVersion);
		StoreUInt32(header, EntryCountField, static_cast<uint32_t>(layout.size()));
		StoreUInt64(header, TocOffsetField, tocOffset);
		StoreUInt64(header, TocSizeField, tocSize);
		StoreUInt32(header, TocCRC32Field, ComputeCRC32(toc.GetBytes()));
		StoreUInt64(header, FileSizeField, tocOffset + tocSize);
		StoreUInt32(header, HeaderCRC32Field, ComputeCRC32(std::span<const std::byte>(header).first(HeaderCRC32Field)));

		Result<Scope<AtomicFileWriter>> created = AtomicFileWriter::Create(outputPath);
		if (!created.IsOk())
			return created.GetError();
		AtomicFileWriter& writer = *created.GetValue();
		OX_TRY(writer.Write(header));
		uint64_t position = PakFile::HeaderSize;
		for (const EntryLayout& entry : layout)
		{
			OX_TRY(writer.Write(std::span(Padding).first(static_cast<size_t>(entry.Offset - position))));
			OX_TRY(writer.Write(entry.Data));
			position = entry.Offset + entry.Data.size();
		}
		OX_TRY(writer.Write(std::span(Padding).first(static_cast<size_t>(tocOffset - position))));
		OX_TRY(writer.Write(toc.GetBytes()));
		return writer.Commit();
	}

}
