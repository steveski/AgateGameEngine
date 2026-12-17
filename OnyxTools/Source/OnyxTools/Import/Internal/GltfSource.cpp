#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfSource.h"

#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Import/Internal/GltfRanges.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"
#include "OnyxTools/Import/Internal/JSONStringDecoding.h"

#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The extensions that the importer implements, the only ones extensionsRequired may name (§3.2 step 2)
		constexpr std::array<std::string_view, 5> SupportedRequiredExtensions = { "KHR_lights_punctual",
			"KHR_materials_emissive_strength", "KHR_materials_unlit", "KHR_mesh_quantization",
			"KHR_texture_transform" };
		constexpr std::string_view SupportedRequiredExtensionList =
			"KHR_lights_punctual, KHR_materials_emissive_strength, KHR_materials_unlit, KHR_mesh_quantization and "
			"KHR_texture_transform";

		// What cgltf_load_buffers requires just before a data: URI's first comma to decode it
		constexpr std::string_view Base64Marker = ";base64";

		Error MakeGltfError(std::string message, std::string pointer = {})
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = std::move(message), .Pointer = std::move(pointer) };
		}

		// The bytes of the first entry of files named path, nullptr when there is none or it is missing
		const Buffer* FindFileBytes(std::span<const ImportFile> files, std::string_view path)
		{
			for (const ImportFile& file : files)
			{
				if (file.Path == path)
					return file.Bytes.has_value() ? &*file.Bytes : nullptr;
			}
			return nullptr;
		}

		// cgltf's result as the end of a sentence
		std::string_view DescribeResult(cgltf_result result)
		{
			switch (result)
			{
				case cgltf_result_success:
					return "it succeeded";
				case cgltf_result_data_too_short:
					return "the data ends before the structure that it declares";
				case cgltf_result_unknown_format:
					return "its format is unknown";
				case cgltf_result_invalid_json:
					return "its JSON is invalid";
				case cgltf_result_invalid_gltf:
					return "it is no valid glTF 2.0 (a required member is missing, or a value has the wrong type or "
						   "range)";
				case cgltf_result_invalid_options:
					return "the options are invalid";
				case cgltf_result_file_not_found:
					return "a file is missing";
				case cgltf_result_io_error:
					return "a read failed";
				case cgltf_result_out_of_memory:
					return "memory ran out";
				case cgltf_result_legacy_gltf:
					return "it is glTF 1.0, which Onyx does not read";
				case cgltf_result_max_enum:
					break;
			}
			return "an unknown error occurred";
		}

		// cgltf_load_buffer_base64's alphabet (RFC 4648 §4); it stops at any other byte, padding included
		bool IsBase64Digit(char character)
		{
			return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
				|| (character >= '0' && character <= '9') || character == '+' || character == '/';
		}

		// Decodes the uri of each of the count elements in place, so cgltf's loaders and the sandbox see the text that
		// FindGltfDependencies resolved. The decoded text is never longer than the raw one: every escape is at least
		// as long as the bytes that it stands for.
		template<typename T>
		Result<void> DecodeUrisInPlace(
			T* elements, size_t count, std::string_view arrayPointer, std::string_view sourcePath)
		{
			for (size_t index = 0; index < count; ++index)
			{
				char* uri = elements[index].uri;
				if (uri == nullptr)
					continue;
				const std::string pointer = AppendJSONPointer(AppendJSONPointer(arrayPointer, index), "uri");
				const Result<std::string> decoded = DecodeGltfString(uri, sourcePath, pointer);
				if (!decoded.IsOk())
					return decoded.GetError();
				const std::string& text = decoded.GetValue();
				OX_CORE_ASSERT(text.size() <= std::strlen(uri), "Decoding lengthened the URI at {}", pointer);
				std::memcpy(uri, text.data(), text.size());
				uri[text.size()] = '\0';
			}
			return {};
		}

	}

	GltfSource::GltfSource(const ImportSource& source, std::vector<std::string> dependencies)
		: m_Source(source), m_Dependencies(std::move(dependencies))
	{
		m_Options.type = cgltf_file_type_invalid; // The magic decides between .gltf and .glb
		m_Options.memory.alloc_func = &GltfSource::Allocate;
		m_Options.memory.free_func = &GltfSource::Free;
		m_Options.memory.user_data = this;
		m_Options.file.read = &GltfSource::ReadDependencyFile;
		m_Options.file.release = &GltfSource::ReleaseDependencyFile;
		m_Options.file.user_data = this;
	}

	GltfSource::~GltfSource() = default;

	Result<Scope<GltfSource>> GltfSource::Parse(const ImportSource& source)
	{
		if (source.Bytes.GetSize() > MaxSourceFileSize)
		{
			return MakeGltfError(fmt::format("{} holds {} bytes, more than the {} that a source may hold", source.Path,
				source.Bytes.GetSize(), MaxSourceFileSize));
		}
		Result<std::vector<std::string>> dependencies = FindGltfDependencies(source.Bytes, source.Path);
		if (!dependencies.IsOk())
			return dependencies.GetError();

		Scope<GltfSource> gltf(new GltfSource(source, std::move(dependencies).GetValue()));
		OX_TRY(gltf->ParseDocument());
		OX_TRY(gltf->DecodeUris());
		return gltf;
	}

	Result<void> GltfSource::ParseDocument()
	{
		const std::span<const std::byte> bytes = m_Source.Bytes.GetBytes();
		cgltf_data* data = nullptr;
		const cgltf_result result = cgltf_parse(&m_Options, bytes.data(), bytes.size(), &data);
		if (result != cgltf_result_success)
		{
			if (result == cgltf_result_out_of_memory)
				return MakeMemoryError(result, "parsing it");
			return MakeGltfError(
				fmt::format("{} cannot be read as glTF 2.0: {}", m_Source.Path, DescribeResult(result)));
		}
		m_Data.reset(data);

		if (m_Data->nodes_count > MaxGltfNodes)
		{
			return MakeGltfError(fmt::format("{} has {} nodes, more than the {} that a model may have", m_Source.Path,
									 m_Data->nodes_count, MaxGltfNodes),
				"/nodes");
		}
		return {};
	}

	Result<void> GltfSource::DecodeUris()
	{
		OX_TRY(DecodeUrisInPlace(m_Data->buffers, m_Data->buffers_count, "/buffers", m_Source.Path));
		return DecodeUrisInPlace(m_Data->images, m_Data->images_count, "/images", m_Source.Path);
	}

	bool GltfSource::Load(std::vector<AssetDiagnostic>& diagnostics)
	{
		const size_t diagnosticCount = diagnostics.size();
		AppendRequiredExtensionErrors(diagnostics);
		if (diagnostics.size() != diagnosticCount)
			return false;

		Result<void> loaded = CheckDataUris();
		if (loaded.IsOk())
			loaded = LoadBuffers();
		if (loaded.IsOk())
			loaded = CheckGltfRanges(*m_Data, m_Source.Path);
		if (loaded.IsOk())
			loaded = CheckNodeHierarchy();
		if (loaded.IsOk())
		{
			// Every range that cgltf_validate computes and every component that it reads is checked above, and its
			// walk up each node's parents ends within MaxGltfNodeDepth steps
			const cgltf_result result = cgltf_validate(m_Data.get());
			if (result != cgltf_result_success)
			{
				loaded = MakeGltfError(
					fmt::format("{} fails cgltf's validation: {}", m_Source.Path, DescribeResult(result)));
			}
		}
		if (loaded.IsOk())
			return true;
		diagnostics.push_back(MakeErrorDiagnostic(m_Source.Path, loaded.GetError()));
		return false;
	}

	Result<void> GltfSource::CheckNodeHierarchy() const
	{
		constexpr uint32_t OnWalk = std::numeric_limits<uint32_t>::max(); // No depth: one is at most MaxGltfNodes
		const size_t nodeCount = m_Data->nodes_count;
		std::vector<uint32_t> depths(nodeCount, 0); // 0 until known, OnWalk while the current walk holds the node
		std::vector<size_t> walk;
		// Each walk climbs from a node through parents of unknown depth, marking them, until it meets a root, a node
		// of known depth or a marked node, which closes a cycle; then it numbers the nodes it climbed. Every node is
		// climbed once, so the check is linear in the node count.
		for (size_t first = 0; first < nodeCount; ++first)
		{
			size_t node = first;
			uint32_t depth = 0; // The depth of the node above the walk's top, 0 above a root
			while (true)
			{
				if (depths[node] == OnWalk)
				{
					return MakeGltfError(fmt::format("{}: node {} is its own ancestor: the parent links form a cycle "
													 "that no root of the node forest reaches",
											 m_Source.Path, node),
						AppendJSONPointer("/nodes", node));
				}
				if (depths[node] != 0)
				{
					depth = depths[node];
					break;
				}
				depths[node] = OnWalk;
				walk.push_back(node);
				const cgltf_node* parent = m_Data->nodes[node].parent;
				if (parent == nullptr)
					break;
				node = GetGltfIndex(m_Data->nodes, parent);
			}
			for (auto climbed = walk.rbegin(); climbed != walk.rend(); ++climbed)
				depths[*climbed] = ++depth;
			walk.clear();
		}

		const auto deep = std::ranges::find_if(depths, [](uint32_t depth) { return depth > MaxGltfNodeDepth; });
		if (deep == depths.end())
			return {};
		const auto node = static_cast<size_t>(deep - depths.begin());
		return MakeGltfError(fmt::format("{}: node {} lies at depth {}, deeper than the {} (MaxGltfNodeDepth) that a "
										 "model's node tree may reach",
								 m_Source.Path, node, *deep, MaxGltfNodeDepth),
			AppendJSONPointer("/nodes", node));
	}

	void GltfSource::AppendRequiredExtensionErrors(std::vector<AssetDiagnostic>& diagnostics) const
	{
		for (size_t index = 0; index < m_Data->extensions_required_count; ++index)
		{
			const std::string pointer = AppendJSONPointer("/extensionsRequired", index);
			const Result<std::string> name =
				DecodeGltfString(m_Data->extensions_required[index], m_Source.Path, pointer);
			if (!name.IsOk())
			{
				diagnostics.push_back(MakeErrorDiagnostic(m_Source.Path, name.GetError()));
				continue;
			}
			if (std::ranges::find(SupportedRequiredExtensions, name.GetValue()) != SupportedRequiredExtensions.end())
				continue;
			diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = m_Source.Path,
				.Pointer = pointer,
				.Message = fmt::format("{} requires the extension {}, which Onyx does not implement; a model may "
									   "require only {}",
					m_Source.Path, name.GetValue(), SupportedRequiredExtensionList) });
		}
	}

	Result<void> GltfSource::CheckDataUris() const
	{
		for (size_t index = 0; index < m_Data->buffers_count; ++index)
		{
			const cgltf_buffer& buffer = m_Data->buffers[index];
			if (buffer.uri == nullptr)
				continue;
			const std::string_view uri(buffer.uri);
			if (!uri.starts_with("data:"))
				continue;

			// cgltf_load_buffers decodes base64 data: URIs only, from their first comma on
			const std::string bufferPointer = AppendJSONPointer("/buffers", index);
			const size_t comma = uri.find(',');
			if (comma == std::string_view::npos || comma < Base64Marker.size()
				|| uri.substr(comma - Base64Marker.size(), Base64Marker.size()) != Base64Marker)
			{
				return MakeGltfError(fmt::format("{}: the data: URI of buffer {} is not base64 (';base64,'), the only "
												 "encoding that glTF buffers use",
										 m_Source.Path, index),
					AppendJSONPointer(bufferPointer, "uri"));
			}

			// cgltf allocates byteLength bytes before it decodes, and stops at the first byte outside the alphabet
			const std::string_view text = uri.substr(comma + 1);
			const auto end = std::ranges::find_if_not(text, IsBase64Digit);
			const uint64_t digitCount = static_cast<uint64_t>(end - text.begin());
			const uint64_t decodableSize = digitCount * 6 / 8;
			if (buffer.size > decodableSize)
			{
				return MakeGltfError(fmt::format("{}: buffer {} declares {} bytes (byteLength), but its data: URI "
												 "decodes to {}",
										 m_Source.Path, index, buffer.size, decodableSize),
					AppendJSONPointer(bufferPointer, "byteLength"));
			}
		}
		return {};
	}

	Result<void> GltfSource::LoadBuffers()
	{
		cgltf_data& data = *m_Data;
		// cgltf refuses a BIN chunk shorter than buffer 0 without saying why
		if (data.buffers_count > 0 && data.buffers[0].uri == nullptr && data.bin != nullptr
			&& data.bin_size < data.buffers[0].size)
		{
			return MakeGltfError(fmt::format("{}: the GLB's BIN chunk holds {} bytes, fewer than the {} of buffer 0 "
											 "(byteLength)",
									 m_Source.Path, data.bin_size, data.buffers[0].size),
				"/buffers/0/byteLength");
		}

		m_ReadFailure = ReadFailure::None;
		const cgltf_result result = cgltf_load_buffers(&m_Options, &data, m_Source.Path.c_str());
		if (result == cgltf_result_success)
			return {};

		// cgltf loads the buffers that have a uri in index order and stops at the first that fails
		size_t failed = 0;
		while (failed < data.buffers_count
			&& (data.buffers[failed].data != nullptr || data.buffers[failed].uri == nullptr))
			++failed;
		const std::string bufferPointer = AppendJSONPointer("/buffers", failed);
		const std::string_view dependency =
			m_ReadDependency < m_Dependencies.size() ? std::string_view(m_Dependencies[m_ReadDependency]) : "";
		switch (m_ReadFailure)
		{
			case ReadFailure::NotListed:
				return MakeGltfError(fmt::format("{}: the file of buffer {} is not on the model's dependency list",
										 m_Source.Path, failed),
					AppendJSONPointer(bufferPointer, "uri"));
			case ReadFailure::Missing:
				return MakeGltfError(
					fmt::format("{}: {}, the file of buffer {}, is missing", m_Source.Path, dependency, failed),
					AppendJSONPointer(bufferPointer, "uri"));
			case ReadFailure::TooShort:
				return MakeGltfError(fmt::format("{}: {}, the file of buffer {}, holds {} bytes, fewer than the {} "
												 "that the buffer declares (byteLength)",
										 m_Source.Path, dependency, failed, m_ReadFileSize, m_ReadNeededSize),
					AppendJSONPointer(bufferPointer, "byteLength"));
			case ReadFailure::None:
				break;
		}
		if (result == cgltf_result_out_of_memory)
			return MakeMemoryError(result, fmt::format("loading buffer {}", failed));
		return MakeGltfError(
			fmt::format("{}: buffer {} cannot be loaded: {}", m_Source.Path, failed, DescribeResult(result)),
			bufferPointer);
	}

	Result<std::span<const std::byte>> GltfSource::GetImageBytes(size_t index, Buffer& storage)
	{
		OX_CORE_ASSERT(index < m_Data->images_count, "Image {} of {} does not exist ({} images)", index, m_Source.Path,
			m_Data->images_count);
		const cgltf_image& image = m_Data->images[index];
		const std::string pointer = AppendJSONPointer("/images", index);
		if (image.buffer_view != nullptr)
		{
			// Load checked the view's range against its buffer, which holds data once loaded
			const uint8_t* data = cgltf_buffer_view_data(image.buffer_view);
			if (data == nullptr)
			{
				return MakeGltfError(fmt::format("{}: the buffer view of image {} holds no data", m_Source.Path, index),
					AppendJSONPointer(pointer, "bufferView"));
			}
			return std::span(reinterpret_cast<const std::byte*>(data), image.buffer_view->size);
		}
		if (image.uri == nullptr)
		{
			return MakeGltfError(
				fmt::format("{}: image {} has neither a uri nor a bufferView", m_Source.Path, index), pointer);
		}

		const std::string uriPointer = AppendJSONPointer(pointer, "uri");
		const std::string_view uri(image.uri);
		if (uri.starts_with("data:"))
			return DecodeImageDataUri(index, image.uri, uriPointer, storage);

		// Resolved as cgltf_load_buffer_file resolves a buffer's uri, which Parse has JSON-decoded: percent-decoded,
		// then appended to the source's folder, which gives the entry of FindGltfDependencies' list
		std::string decoded(uri);
		decoded.resize(cgltf_decode_uri(decoded.data()));
		const std::string_view folder = GetParentPath(m_Source.Path);
		const std::string path = folder.empty() ? decoded : fmt::format("{}/{}", folder, decoded);
		if (std::ranges::find(m_Dependencies, path) == m_Dependencies.end())
		{
			return MakeGltfError(
				fmt::format("{}: the file of image {} is not on the model's dependency list", m_Source.Path, index),
				uriPointer);
		}
		const Buffer* bytes = FindFileBytes(m_Source.Files, path);
		if (bytes == nullptr)
		{
			return MakeGltfError(
				fmt::format("{}: {}, the file of image {}, is missing", m_Source.Path, path, index), uriPointer);
		}
		return bytes->GetBytes();
	}

	Result<std::span<const std::byte>> GltfSource::DecodeImageDataUri(
		size_t index, const char* uriText, const std::string& pointer, Buffer& storage)
	{
		const std::string_view uri(uriText);
		const size_t comma = uri.find(',');
		if (comma == std::string_view::npos || comma < Base64Marker.size()
			|| uri.substr(comma - Base64Marker.size(), Base64Marker.size()) != Base64Marker)
		{
			return MakeGltfError(
				fmt::format("{}: the data: URI of image {} is not base64 (';base64,')", m_Source.Path, index), pointer);
		}

		// cgltf_load_buffer_base64 decodes a given byte count and stops at the first byte outside the alphabet, so
		// the count is that of the digits before it, as for a buffer's byteLength; it reads the digits from cgltf's
		// NUL-terminated string
		const char* digits = uriText + comma + 1;
		const std::string_view text(digits);
		const auto end = std::ranges::find_if_not(text, IsBase64Digit);
		const auto size = static_cast<size_t>(end - text.begin()) * 6 / 8;
		if (size == 0)
		{
			return MakeGltfError(
				fmt::format("{}: the data: URI of image {} holds no byte", m_Source.Path, index), pointer);
		}
		void* data = nullptr;
		const cgltf_result result = cgltf_load_buffer_base64(&m_Options, size, digits, &data);
		if (result != cgltf_result_success)
		{
			Error error = MakeMemoryError(result, fmt::format("decoding the data: URI of image {}", index));
			error.Pointer = pointer;
			return error;
		}
		storage = Buffer::Copy(std::span(static_cast<const std::byte*>(data), size));
		m_Options.memory.free_func(m_Options.memory.user_data, data);
		return std::as_const(storage).GetBytes();
	}

	Error GltfSource::MakeMemoryError(cgltf_result result, std::string_view step) const
	{
		if (m_IsAllocationLimitReached)
		{
			return MakeGltfError(fmt::format("{} needs more than the {} bytes that cgltf may allocate for one model "
											 "while {}",
				m_Source.Path, MaxGltfAllocationSize, step));
		}
		return MakeGltfError(fmt::format("{}: {} failed: {}", m_Source.Path, step, DescribeResult(result)));
	}

	void* GltfSource::Allocate(void* user, cgltf_size size) noexcept
	{
		GltfSource& source = *static_cast<GltfSource*>(user);
		// malloc(0) may return nullptr, which cgltf would take for exhausted memory
		const uint64_t bytes = std::max<uint64_t>(size, 1);
		if (bytes > MaxGltfAllocationSize - source.m_AllocatedBytes)
		{
			source.m_IsAllocationLimitReached = true;
			return nullptr;
		}
		void* memory = std::malloc(static_cast<size_t>(bytes));
		if (memory != nullptr)
			source.m_AllocatedBytes += bytes;
		return memory;
	}

	void GltfSource::Free(void*, void* memory) noexcept
	{
		std::free(memory);
	}

	cgltf_result GltfSource::ReadDependencyFile(const cgltf_memory_options*, const cgltf_file_options* fileOptions,
		const char* path, cgltf_size* size, void** data) noexcept
	{
		GltfSource& source = *static_cast<GltfSource*>(fileOptions->user_data);
		const std::string_view requested(path);
		const auto listed = std::ranges::find_if(
			source.m_Dependencies, [requested](const std::string& dependency) { return dependency == requested; });
		if (listed == source.m_Dependencies.end())
		{
			source.m_ReadFailure = ReadFailure::NotListed;
			return cgltf_result_file_not_found;
		}
		source.m_ReadDependency = static_cast<size_t>(listed - source.m_Dependencies.begin());

		const Buffer* fileBytes = FindFileBytes(source.m_Source.Files, requested);
		if (fileBytes == nullptr)
		{
			source.m_ReadFailure = ReadFailure::Missing;
			return cgltf_result_file_not_found;
		}
		// cgltf_validate and the accessor readers trust byteLength, which cgltf passes in size
		const std::span<const std::byte> bytes = fileBytes->GetBytes();
		if (bytes.size() < *size)
		{
			source.m_ReadFailure = ReadFailure::TooShort;
			source.m_ReadFileSize = bytes.size();
			source.m_ReadNeededSize = *size;
			return cgltf_result_data_too_short;
		}

		// cgltf never writes into buffer data, so the file is served in place and ReleaseDependencyFile keeps it
		*data = const_cast<std::byte*>(bytes.data());
		*size = bytes.size();
		return cgltf_result_success;
	}

	void GltfSource::ReleaseDependencyFile(const cgltf_memory_options*, const cgltf_file_options*, void*) noexcept
	{}

	Result<std::string> DecodeGltfString(const char* raw, std::string_view sourcePath, std::string_view pointer)
	{
		if (raw == nullptr)
			return std::string();
		std::optional<std::string> decoded = DecodeJSONString(raw);
		if (!decoded)
		{
			return MakeGltfError(fmt::format("{}: the string at {} holds an invalid JSON escape", sourcePath, pointer),
				std::string(pointer));
		}
		return std::move(*decoded);
	}

}
