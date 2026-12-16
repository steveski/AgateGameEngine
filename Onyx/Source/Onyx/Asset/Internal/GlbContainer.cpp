#include "oxpch.h"

#include "Onyx/Asset/Internal/GlbContainer.h"

#include "Onyx/Asset/Internal/LittleEndianReader.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		// The .glb layout (glTF 2.0 §4.4) with cgltf's names: a 12-byte header (magic, version, length) and chunks,
		// each an 8-byte chunk header (length, type) and its data
		constexpr uint32_t GlbMagic = 0x46546C67; // "glTF"
		constexpr uint32_t GlbVersion = 2;
		constexpr uint32_t GlbJSONChunkType = 0x4E4F534A;   // "JSON"
		constexpr uint32_t GlbBinaryChunkType = 0x004E4942; // "BIN\0"
		constexpr uint64_t GlbHeaderSize = 12;
		constexpr uint64_t GlbChunkHeaderSize = 8;

		Error MakeContainerError(std::string_view sourcePath, std::string_view rule)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: {}", sourcePath, rule),
				.Hint = "Export the model again as glTF 2.0 (.gltf or .glb)" };
		}

	}

	Result<std::string_view> GetGltfJSONText(std::span<const std::byte> source, std::string_view sourcePath)
	{
		// Every size below is computed in 64 bits, so no chunk length plus a header can wrap (Arch §1: 64-bit only)
		const uint64_t size = source.size();
		if (size < GlbHeaderSize)
		{
			return MakeContainerError(sourcePath,
				fmt::format("the file is {} bytes, shorter than the 12 bytes that a glTF file needs", size));
		}

		const std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
		LittleEndianReader header(source);
		if (header.ReadUInt32() != GlbMagic)
			return text;

		const uint32_t version = header.ReadUInt32();
		const uint32_t length = header.ReadUInt32();
		if (version != GlbVersion)
		{
			return MakeContainerError(
				sourcePath, fmt::format("the .glb header has version {}; only version 2 (glTF 2.0) is read", version));
		}
		if (length > size)
		{
			return MakeContainerError(
				sourcePath, fmt::format("the .glb header declares {} bytes, but the file has {}", length, size));
		}
		if (size < GlbHeaderSize + GlbChunkHeaderSize)
			return MakeContainerError(sourcePath, "the .glb file ends inside the header of its JSON chunk");

		const uint32_t jsonLength = header.ReadUInt32();
		const uint32_t jsonType = header.ReadUInt32();
		const uint64_t afterJSONHeader = size - GlbHeaderSize - GlbChunkHeaderSize;
		if (jsonLength > afterJSONHeader)
		{
			return MakeContainerError(sourcePath,
				fmt::format(
					"the .glb JSON chunk declares {} bytes, but {} follow its header", jsonLength, afterJSONHeader));
		}
		if (jsonType != GlbJSONChunkType)
		{
			return MakeContainerError(sourcePath,
				fmt::format(
					"the first .glb chunk has the type 0x{:08X}, not JSON (0x{:08X})", jsonType, GlbJSONChunkType));
		}

		// Like cgltf, a second chunk is read only when its header fits; fewer trailing bytes are ignored
		const uint64_t afterJSONChunk = afterJSONHeader - jsonLength;
		if (afterJSONChunk >= GlbChunkHeaderSize)
		{
			LittleEndianReader binaryHeader(source, GlbHeaderSize + GlbChunkHeaderSize + jsonLength);
			const uint32_t binaryLength = binaryHeader.ReadUInt32();
			const uint32_t binaryType = binaryHeader.ReadUInt32();
			if (binaryLength > afterJSONChunk - GlbChunkHeaderSize)
			{
				return MakeContainerError(sourcePath,
					fmt::format("the .glb BIN chunk declares {} bytes, but {} follow its header", binaryLength,
						afterJSONChunk - GlbChunkHeaderSize));
			}
			if (binaryType != GlbBinaryChunkType)
			{
				return MakeContainerError(sourcePath,
					fmt::format("the second .glb chunk has the type 0x{:08X}, not BIN (0x{:08X})", binaryType,
						GlbBinaryChunkType));
			}
		}
		return text.substr(GlbHeaderSize + GlbChunkHeaderSize, jsonLength);
	}

}
