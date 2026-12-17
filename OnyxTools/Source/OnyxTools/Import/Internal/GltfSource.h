#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <cgltf.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// One glTF source as cgltf v1.15 reads it inside the importer's limits and sandbox (Design/Assets.md §3.2 steps 1-4,
// §10). cgltf allocates through a counting allocator that refuses to pass MaxGltfAllocationSize bytes in total, and
// reads external buffers only through a sandbox that serves the files of ImportSource::Files whose paths
// FindGltfDependencies(source.Bytes, source.Path) lists, never the file system. Private to OnyxTools' Import area
// (Arch D28); one instance per import, used on one thread.
namespace Onyx::Utils {

	class GltfSource
	{
	public:
		// Step 1 for source (which must outlive the result): the MaxSourceFileSize check, the dependency scan (whose
		// PathOutsideProject or ParseError is returned as it is, so a document that ParseJSON refuses fails here),
		// cgltf_parse with the magic choosing .gltf or .glb, the MaxGltfNodes limit, and the decoding of every
		// buffers[].uri and images[].uri as FindGltfDependencies decodes them (DecodeJSONString). Reads no buffer.
		// Errors are ParseError naming source.Path, with a JSON Pointer where one applies.
		static Result<Scope<GltfSource>> Parse(const ImportSource& source);

		~GltfSource();
		GltfSource(const GltfSource&) = delete;
		GltfSource& operator=(const GltfSource&) = delete;
		GltfSource(GltfSource&&) = delete;
		GltfSource& operator=(GltfSource&&) = delete;

		// Steps 2-4: each unsupported extensionsRequired entry, then each data: buffer whose base64 text decodes to
		// fewer bytes than its byteLength, then cgltf_load_buffers through the sandbox (a dependency that is missing
		// or shorter than its byteLength), then the ranges and alignment of every buffer view, accessor and sparse
		// accessor (CheckGltfRanges), then the node tree (CheckNodeHierarchy), then cgltf_validate. Appends the Error
		// diagnostics of the first failing step and returns false; true when the document is safe to read.
		bool Load(std::vector<AssetDiagnostic>& diagnostics);

		const ImportSource& GetSource() const { return m_Source; }
		// The parsed document; its buffers hold data after a successful Load. cgltf's functions take it non-const.
		cgltf_data& GetData() { return *m_Data; }
		const cgltf_data& GetData() const { return *m_Data; }
		// The options that cgltf_parse ran with, for cgltf's loaders (cgltf_load_buffer_base64)
		const cgltf_options& GetOptions() const { return m_Options; }
		// FindGltfDependencies(source.Bytes, source.Path)
		const std::vector<std::string>& GetDependencies() const { return m_Dependencies; }

		// The encoded bytes of image index of a loaded document (§3.2 Image row): its buffer view's
		// (cgltf_buffer_view_data), its base64 data: URI's, which cgltf_load_buffer_base64 decodes through the counting
		// allocator and storage then holds, or those of the dependency file that its uri names, which the sandbox
		// serves from ImportSource::Files as it serves buffers. The span lives as long as storage and the source.
		// ParseError naming the source and the reason at the image's JSON Pointer, which the importer reports as a
		// warning: an image with neither uri nor buffer view, a data: URI that is not base64 or decodes to no byte, a
		// file that is missing, and the allocation limit. Asserts that index names an image.
		Result<std::span<const std::byte>> GetImageBytes(size_t index, Buffer& storage);

	private:
		// Why the sandbox refused a read
		enum class ReadFailure : uint8_t
		{
			None = 0,
			NotListed, // The path is not on the dependency list
			Missing,   // Listed, but ImportSource::Files has no bytes for it
			TooShort   // Shorter than the buffer's byteLength
		};

		GltfSource(const ImportSource& source, std::vector<std::string> dependencies);

		Result<void> ParseDocument();
		Result<void> DecodeUris();
		void AppendRequiredExtensionErrors(std::vector<AssetDiagnostic>& diagnostics) const;
		Result<void> CheckDataUris() const;
		Result<void> LoadBuffers();
		// The parent links that cgltf_parse set from each node's children, refusing a node with two parents and a
		// scene root with a parent: a cycle, which no root of the node forest reaches, is a ParseError at "/nodes/<i>"
		// naming one node of it; then a node deeper than MaxGltfNodeDepth is one at the first such node in index
		// order, naming its depth and the limit. Linear in the node count and without recursion, so it bounds
		// cgltf_validate's walk up each node's parents, which would otherwise cost time quadratic in the depth.
		Result<void> CheckNodeHierarchy() const;
		Result<std::span<const std::byte>> DecodeImageDataUri(
			size_t index, const char* uriText, const std::string& pointer, Buffer& storage);
		Error MakeMemoryError(cgltf_result result, std::string_view step) const;

		// cgltf's memory and file callbacks; user is this source
		static void* Allocate(void* user, cgltf_size size) noexcept;
		static void Free(void* user, void* memory) noexcept;
		static cgltf_result ReadDependencyFile(const cgltf_memory_options* memoryOptions,
			const cgltf_file_options* fileOptions, const char* path, cgltf_size* size, void** data) noexcept;
		static void ReleaseDependencyFile(
			const cgltf_memory_options* memoryOptions, const cgltf_file_options* fileOptions, void* data) noexcept;

		struct DataDeleter
		{
			void operator()(cgltf_data* data) const { cgltf_free(data); }
		};

		const ImportSource& m_Source;
		std::vector<std::string> m_Dependencies;
		cgltf_options m_Options = {};
		uint64_t m_AllocatedBytes = 0; // Every byte cgltf has asked for, freed ones included
		bool m_IsAllocationLimitReached = false;
		ReadFailure m_ReadFailure = ReadFailure::None;
		size_t m_ReadDependency = 0;   // The dependency list's index of a Missing or TooShort file
		uint64_t m_ReadFileSize = 0;   // A TooShort file's size
		uint64_t m_ReadNeededSize = 0; // The byteLength that a TooShort file failed
		// Last, so cgltf_free runs while the members its callbacks use still exist
		std::unique_ptr<cgltf_data, DataDeleter> m_Data;
	};

	// The text of a glTF string that cgltf parsed (a name), decoded as DecodeJSONString decodes it; empty for nullptr.
	// ParseError naming sourcePath at pointer for a string that DecodeJSONString refuses, which FindGltfDependencies
	// has already excluded for a document that Parse accepted.
	Result<std::string> DecodeGltfString(const char* raw, std::string_view sourcePath, std::string_view pointer);

	// The index of element in the cgltf array that starts at first
	template<typename T>
	size_t GetGltfIndex(const T* first, const T* element)
	{
		return static_cast<size_t>(element - first);
	}

}
