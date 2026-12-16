#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfRanges.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "OnyxTools/Import/Internal/CheckedMath.h"
#include "OnyxTools/Import/Internal/GltfSource.h"

#include <cgltf.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx::Utils {

	namespace {

		Error MakeRangeError(std::string_view sourcePath, std::string_view message, std::string pointer)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: {}", sourcePath, message),
				.Pointer = std::move(pointer) };
		}

		// count elements of ElementSize bytes, Stride bytes apart, from byte Offset of a buffer view, each component
		// read at a multiple of Alignment bytes
		struct ElementRun
		{
			uint64_t Offset = 0;
			uint64_t Stride = 0;
			uint64_t Count = 0; // At least 1
			uint64_t ElementSize = 0;
			uint64_t Alignment = 1;
		};

		// What reads run, for messages ("accessor 3", "the sparse indices of accessor 3")
		struct RunOwner
		{
			std::string_view SourcePath = {};
			std::string Name = {};
			std::string Pointer = {};       // The JSON object that declares the run
			std::string OffsetPointer = {}; // Its byteOffset
		};

		Result<void> CheckRun(
			const cgltf_data& data, const cgltf_buffer_view& view, const ElementRun& run, const RunOwner& owner)
		{
			const size_t viewIndex = GetGltfIndex(data.buffer_views, &view);
			const std::optional<uint64_t> span = MultiplyAddChecked(run.Stride, run.Count - 1, run.ElementSize);
			const std::optional<uint64_t> end = span ? AddChecked(run.Offset, *span) : std::nullopt;
			if (!end || *end > view.size)
			{
				return MakeRangeError(owner.SourcePath,
					fmt::format("{} reads {} elements of {} bytes, {} bytes apart, from byte {} of buffer view {}, "
								"beyond its {} bytes",
						owner.Name, run.Count, run.ElementSize, run.Stride, run.Offset, viewIndex, view.size),
					owner.Pointer);
			}

			// cgltf reads components through typed pointers, which must be aligned (glTF requires it, §3.6.2.4)
			const uint64_t address = reinterpret_cast<uintptr_t>(cgltf_buffer_view_data(&view)) + run.Offset;
			if (address % run.Alignment != 0 || run.Stride % run.Alignment != 0)
			{
				return MakeRangeError(owner.SourcePath,
					fmt::format("{} is not aligned to its {}-byte components: it starts at byte {} of buffer {} with "
								"a stride of {} bytes",
						owner.Name, run.Alignment, view.offset + run.Offset, GetGltfIndex(data.buffers, view.buffer),
						run.Stride),
					owner.OffsetPointer);
			}
			return {};
		}

		Result<void> CheckBufferView(const cgltf_data& data, size_t index, std::string_view sourcePath)
		{
			const cgltf_buffer_view& view = data.buffer_views[index];
			const size_t bufferIndex = GetGltfIndex(data.buffers, view.buffer);
			const std::string pointer = AppendJSONPointer("/bufferViews", index);
			const std::optional<uint64_t> end = AddChecked(view.offset, view.size);
			if (!end || *end > view.buffer->size)
			{
				return MakeRangeError(sourcePath,
					fmt::format("buffer view {} spans {} bytes from byte {} of buffer {}, beyond its {} bytes", index,
						view.size, view.offset, bufferIndex, view.buffer->size),
					AppendJSONPointer(pointer, "byteLength"));
			}
			if (view.buffer->data == nullptr)
			{
				return MakeRangeError(sourcePath,
					fmt::format("buffer {} of buffer view {} has no data: it has no uri and is not a GLB's BIN chunk",
						bufferIndex, index),
					AppendJSONPointer(pointer, "buffer"));
			}
			return {};
		}

		bool IsIndexComponentType(cgltf_component_type type)
		{
			return type == cgltf_component_type_r_8u || type == cgltf_component_type_r_16u
				|| type == cgltf_component_type_r_32u;
		}

		Result<void> CheckSparse(const cgltf_data& data, size_t index, std::string_view sourcePath)
		{
			const cgltf_accessor& accessor = data.accessors[index];
			const cgltf_accessor_sparse& sparse = accessor.sparse;
			const std::string pointer = AppendJSONPointer(AppendJSONPointer("/accessors", index), "sparse");
			if (sparse.count == 0 || sparse.count > accessor.count)
			{
				return MakeRangeError(sourcePath,
					fmt::format("accessor {} has {} sparse substitutions; it may have 1 to its count of {}", index,
						sparse.count, accessor.count),
					AppendJSONPointer(pointer, "count"));
			}

			const std::string indicesPointer = AppendJSONPointer(pointer, "indices");
			if (!IsIndexComponentType(sparse.indices_component_type))
			{
				return MakeRangeError(sourcePath,
					fmt::format("the sparse indices of accessor {} must be UNSIGNED_BYTE, UNSIGNED_SHORT or "
								"UNSIGNED_INT",
						index),
					AppendJSONPointer(indicesPointer, "componentType"));
			}
			const uint64_t indexSize = cgltf_component_size(sparse.indices_component_type);
			const ElementRun indices = { .Offset = sparse.indices_byte_offset,
				.Stride = indexSize,
				.Count = sparse.count,
				.ElementSize = indexSize,
				.Alignment = indexSize };
			OX_TRY(CheckRun(data, *sparse.indices_buffer_view, indices,
				RunOwner{ .SourcePath = sourcePath,
					.Name = fmt::format("the sparse indices of accessor {}", index),
					.Pointer = indicesPointer,
					.OffsetPointer = AppendJSONPointer(indicesPointer, "byteOffset") }));

			// Sparse values are tightly packed, whatever the stride of the accessor's own buffer view
			const std::string valuesPointer = AppendJSONPointer(pointer, "values");
			const uint64_t elementSize = cgltf_calc_size(accessor.type, accessor.component_type);
			const ElementRun values = { .Offset = sparse.values_byte_offset,
				.Stride = elementSize,
				.Count = sparse.count,
				.ElementSize = elementSize,
				.Alignment = cgltf_component_size(accessor.component_type) };
			return CheckRun(data, *sparse.values_buffer_view, values,
				RunOwner{ .SourcePath = sourcePath,
					.Name = fmt::format("the sparse values of accessor {}", index),
					.Pointer = valuesPointer,
					.OffsetPointer = AppendJSONPointer(valuesPointer, "byteOffset") });
		}

		Result<void> CheckAccessor(const cgltf_data& data, size_t index, std::string_view sourcePath)
		{
			const cgltf_accessor& accessor = data.accessors[index];
			const std::string pointer = AppendJSONPointer("/accessors", index);
			const uint64_t componentSize = cgltf_component_size(accessor.component_type);
			if (componentSize == 0)
			{
				return MakeRangeError(sourcePath, fmt::format("accessor {} has an unknown componentType", index),
					AppendJSONPointer(pointer, "componentType"));
			}
			if (accessor.type == cgltf_type_invalid)
			{
				return MakeRangeError(sourcePath, fmt::format("accessor {} has an unknown type", index),
					AppendJSONPointer(pointer, "type"));
			}
			if (accessor.count == 0)
			{
				return MakeRangeError(sourcePath,
					fmt::format("accessor {} has a count of 0; glTF requires at least 1", index),
					AppendJSONPointer(pointer, "count"));
			}

			if (accessor.buffer_view == nullptr)
			{
				// Zeros that no view bounds: the count must fit the mesh product's u32 counts before anything is
				// allocated for it (§3.2 step 4)
				if (accessor.count > std::numeric_limits<uint32_t>::max())
				{
					return MakeRangeError(sourcePath,
						fmt::format("accessor {} has no bufferView and a count of {}, more than the {} elements that "
									"a mesh can hold",
							index, accessor.count, std::numeric_limits<uint32_t>::max()),
						AppendJSONPointer(pointer, "count"));
				}
			}
			else
			{
				const ElementRun elements = { .Offset = accessor.offset,
					.Stride = accessor.stride,
					.Count = accessor.count,
					.ElementSize = cgltf_calc_size(accessor.type, accessor.component_type),
					.Alignment = componentSize };
				OX_TRY(CheckRun(data, *accessor.buffer_view, elements,
					RunOwner{ .SourcePath = sourcePath,
						.Name = fmt::format("accessor {}", index),
						.Pointer = pointer,
						.OffsetPointer = AppendJSONPointer(pointer, "byteOffset") }));
			}

			if (accessor.is_sparse)
				return CheckSparse(data, index, sourcePath);
			return {};
		}

	}

	Result<void> CheckGltfRanges(const cgltf_data& data, std::string_view sourcePath)
	{
		for (size_t index = 0; index < data.buffer_views_count; ++index)
			OX_TRY(CheckBufferView(data, index, sourcePath));
		for (size_t index = 0; index < data.accessors_count; ++index)
			OX_TRY(CheckAccessor(data, index, sourcePath));
		return {};
	}

}
