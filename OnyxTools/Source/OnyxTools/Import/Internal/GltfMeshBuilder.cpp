#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfMeshBuilder.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "OnyxTools/Import/Internal/GltfSource.h"
#include "OnyxTools/Import/Internal/GltfSubAssets.h"
#include "OnyxTools/Import/Internal/Tangents.h"

#include <cgltf.h>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The normal of a triangle whose area is zero, which has no face normal: MeshVertexAttributes' default
		constexpr glm::vec3 FallbackNormal = { 0.0f, 1.0f, 0.0f };

		Error MakeMeshError(std::string_view sourcePath, std::string_view message, std::string pointer)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: {}", sourcePath, message),
				.Pointer = std::move(pointer) };
		}

		// The count × component floats of accessor as cgltf_accessor_unpack_floats converts them (normalized and
		// KHR_mesh_quantization components included). The sparse substitutions are applied here: cgltf v1.15 steps
		// through the sparse values with the base accessor's stride instead of their tightly packed element size, so
		// for an interleaved accessor it would read the wrong bytes, and beyond the values' buffer view.
		Result<std::vector<float>> UnpackFloats(
			const cgltf_data& data, const cgltf_accessor& accessor, std::string_view sourcePath)
		{
			const size_t accessorIndex = GetGltfIndex(data.accessors, &accessor);
			const std::string pointer = AppendJSONPointer("/accessors", accessorIndex);
			const size_t componentCount = cgltf_num_components(accessor.type);
			std::vector<float> values(static_cast<size_t>(accessor.count) * componentCount);
			cgltf_accessor base = accessor;
			base.is_sparse = 0;
			if (cgltf_accessor_unpack_floats(&base, values.data(), values.size()) != values.size())
				return MakeMeshError(sourcePath, fmt::format("accessor {} cannot be read", accessorIndex), pointer);
			if (!accessor.is_sparse)
				return values;

			const cgltf_accessor_sparse& sparse = accessor.sparse;
			cgltf_accessor substitutes = {};
			substitutes.component_type = accessor.component_type;
			substitutes.normalized = accessor.normalized;
			substitutes.type = accessor.type;
			substitutes.offset = sparse.values_byte_offset;
			substitutes.count = sparse.count;
			substitutes.stride = cgltf_calc_size(accessor.type, accessor.component_type);
			substitutes.buffer_view = sparse.values_buffer_view;
			std::vector<float> substituteValues(static_cast<size_t>(sparse.count) * componentCount);
			cgltf_accessor targets = {};
			targets.component_type = sparse.indices_component_type;
			targets.type = cgltf_type_scalar;
			targets.offset = sparse.indices_byte_offset;
			targets.count = sparse.count;
			targets.stride = cgltf_component_size(sparse.indices_component_type);
			targets.buffer_view = sparse.indices_buffer_view;
			std::vector<uint32_t> targetIndices(static_cast<size_t>(sparse.count));
			const bool isRead =
				cgltf_accessor_unpack_floats(&substitutes, substituteValues.data(), substituteValues.size())
					== substituteValues.size()
				&& cgltf_accessor_unpack_indices(&targets, targetIndices.data(), sizeof(uint32_t), targetIndices.size())
					== targetIndices.size();
			if (!isRead)
			{
				return MakeMeshError(sourcePath,
					fmt::format("the sparse values of accessor {} cannot be read", accessorIndex),
					AppendJSONPointer(pointer, "sparse"));
			}

			float* const destination = values.data();
			const float* const source = substituteValues.data();
			for (size_t substitution = 0; substitution < targetIndices.size(); ++substitution)
			{
				const uint32_t target = targetIndices[substitution];
				if (target >= accessor.count)
				{
					return MakeMeshError(sourcePath,
						fmt::format("sparse substitution {} of accessor {} names element {} of {}", substitution,
							accessorIndex, target, accessor.count),
						AppendJSONPointer(AppendJSONPointer(pointer, "sparse"), "indices"));
				}
				std::copy_n(
					source + substitution * componentCount, componentCount, destination + target * componentCount);
			}
			return values;
		}

		// Renormalizes each 3-component normal in double; false when one is not finite or has length zero, and the
		// primitive gets flat normals instead (§3.2 Normals row)
		bool NormalizeNormals(std::span<float> normals)
		{
			for (size_t offset = 0; offset + 2 < normals.size(); offset += 3)
			{
				const glm::dvec3 normal(normals[offset], normals[offset + 1], normals[offset + 2]);
				const double length = glm::length(normal);
				if (!std::isfinite(length) || !(length > 0.0))
					return false;
				const glm::dvec3 unit = normal / length;
				normals[offset] = static_cast<float>(unit.x);
				normals[offset + 1] = static_cast<float>(unit.y);
				normals[offset + 2] = static_cast<float>(unit.z);
			}
			return true;
		}

		// Renormalizes each tangent's xyz in double and snaps its w to ±1; false when one has a non-finite component or
		// a zero-length xyz, and the primitive's tangents are generated instead
		bool NormalizeTangents(std::span<float> tangents)
		{
			for (size_t offset = 0; offset + 3 < tangents.size(); offset += 4)
			{
				const glm::dvec3 tangent(tangents[offset], tangents[offset + 1], tangents[offset + 2]);
				const double length = glm::length(tangent);
				if (!std::isfinite(length) || !(length > 0.0) || !std::isfinite(tangents[offset + 3]))
					return false;
				const glm::dvec3 unit = tangent / length;
				tangents[offset] = static_cast<float>(unit.x);
				tangents[offset + 1] = static_cast<float>(unit.y);
				tangents[offset + 2] = static_cast<float>(unit.z);
				tangents[offset + 3] = tangents[offset + 3] < 0.0f ? -1.0f : 1.0f;
			}
			return true;
		}

		// Replaces each non-finite value with 0, the default of a field without a range; true when one was replaced
		bool ReplaceNonFinite(std::span<float> values)
		{
			bool isReplaced = false;
			for (float& value : values)
			{
				if (!std::isfinite(value))
				{
					value = 0.0f;
					isReplaced = true;
				}
			}
			return isReplaced;
		}

		// COLOR_0 as linear RGBA16 UNORM, alpha 1 for VEC3: each channel clamped to [0, 1] (±Inf to the nearer bound)
		// and NaN replaced by 1, the default white; true when a value was clamped or replaced
		bool ConvertColors(std::span<const float> values, size_t componentCount, std::vector<glm::u16vec4>& colors)
		{
			bool isChanged = false;
			const size_t vertexCount = values.size() / componentCount;
			colors.resize(vertexCount);
			for (size_t vertex = 0; vertex < vertexCount; ++vertex)
			{
				for (size_t channel = 0; channel < 4; ++channel)
				{
					const float value = channel < componentCount ? values[vertex * componentCount + channel] : 1.0f;
					const float clamped = std::isnan(value) ? 1.0f : std::clamp(value, 0.0f, 1.0f);
					// A NaN compares unequal to itself, so it counts as changed too
					isChanged = isChanged || !(clamped == value);
					colors[vertex][static_cast<glm::length_t>(channel)] =
						static_cast<uint16_t>(std::lround(clamped * 65535.0f));
				}
			}
			return isChanged;
		}

		// The unit normal of the counter-clockwise triangle (first, second, third), computed in double so that no
		// finite positions overflow; FallbackNormal when its area is zero
		glm::vec3 ComputeFaceNormal(const glm::vec3& first, const glm::vec3& second, const glm::vec3& third)
		{
			const glm::dvec3 origin(first);
			const glm::dvec3 normal = glm::cross(glm::dvec3(second) - origin, glm::dvec3(third) - origin);
			const double length = glm::length(normal);
			if (!(length > 0.0) || !std::isfinite(length))
				return FallbackNormal;
			return glm::vec3(normal / length);
		}

		// One primitive of a mesh while it becomes a submesh
		class PrimitiveBuilder
		{
		public:
			PrimitiveBuilder(const cgltf_data& data, size_t meshIndex, size_t primitiveIndex,
				const ModelImportSettings& settings, std::string_view sourcePath,
				std::vector<AssetDiagnostic>& diagnostics)
				: m_Data(data),
				  m_Primitive(data.meshes[meshIndex].primitives[primitiveIndex]),
				  m_Settings(settings),
				  m_SourcePath(sourcePath),
				  m_Diagnostics(diagnostics),
				  m_Pointer(AppendJSONPointer(
					  AppendJSONPointer(AppendJSONPointer("/meshes", meshIndex), "primitives"), primitiveIndex))
			{}

			// Appends the primitive's welded vertices, its indices and its submesh to mesh
			Result<void> AppendTo(MeshData& mesh);

		private:
			// The attributes that Onyx keeps (§3.2 Attributes row); nullptr when absent or of the wrong type
			struct Attributes
			{
				const cgltf_attribute* Position = nullptr;
				const cgltf_attribute* Normal = nullptr;
				const cgltf_attribute* Tangent = nullptr;
				std::array<const cgltf_attribute*, 2> TexCoords = {};
				const cgltf_attribute* Color = nullptr;
			};

			void Warn(std::string pointer, std::string message) const
			{
				m_Diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
					.Path = std::string(m_SourcePath),
					.Pointer = std::move(pointer),
					.Message = std::move(message) });
			}

			std::string GetAttributePointer(const cgltf_attribute& attribute) const
			{
				const Result<std::string> name = DecodeGltfString(attribute.name, m_SourcePath, m_Pointer);
				return AppendJSONPointer(
					AppendJSONPointer(m_Pointer, "attributes"), name.IsOk() ? std::string_view(name.GetValue()) : "");
			}

			Result<Attributes> FindAttributes() const;
			Result<std::vector<uint32_t>> ReadTriangleCorners(size_t vertexCount) const;
			uint32_t PickTexCoordSet(const Attributes& attributes) const;

			const cgltf_data& m_Data;
			const cgltf_primitive& m_Primitive;
			const ModelImportSettings& m_Settings;
			std::string_view m_SourcePath;
			std::vector<AssetDiagnostic>& m_Diagnostics;
			std::string m_Pointer; // "/meshes/<m>/primitives/<p>"
		};

		Result<PrimitiveBuilder::Attributes> PrimitiveBuilder::FindAttributes() const
		{
			Attributes found;
			const auto accept = [this](const cgltf_attribute& attribute, std::initializer_list<cgltf_type> types,
									std::string_view typeNames) {
				if (std::ranges::find(types, attribute.data->type) != types.end())
					return true;
				Warn(GetAttributePointer(attribute),
					fmt::format("the attribute is ignored: its accessor must be {}", typeNames));
				return false;
			};
			for (size_t index = 0; index < m_Primitive.attributes_count; ++index)
			{
				const cgltf_attribute& attribute = m_Primitive.attributes[index];
				switch (attribute.type)
				{
					case cgltf_attribute_type_position:
						if (attribute.data->type != cgltf_type_vec3)
						{
							return MakeMeshError(
								m_SourcePath, "the POSITION accessor must be VEC3", GetAttributePointer(attribute));
						}
						found.Position = &attribute;
						break;
					case cgltf_attribute_type_normal:
						if (accept(attribute, { cgltf_type_vec3 }, "VEC3"))
							found.Normal = &attribute;
						break;
					case cgltf_attribute_type_tangent:
						if (accept(attribute, { cgltf_type_vec4 }, "VEC4"))
							found.Tangent = &attribute;
						break;
					case cgltf_attribute_type_texcoord:
						if (attribute.index >= 0 && attribute.index < 2
							&& accept(attribute, { cgltf_type_vec2 }, "VEC2"))
							found.TexCoords[static_cast<size_t>(attribute.index)] = &attribute;
						break;
					case cgltf_attribute_type_color:
						if (attribute.index == 0
							&& accept(attribute, { cgltf_type_vec3, cgltf_type_vec4 }, "VEC3 or VEC4"))
							found.Color = &attribute;
						break;
					case cgltf_attribute_type_invalid:
					case cgltf_attribute_type_joints:
					case cgltf_attribute_type_weights:
					case cgltf_attribute_type_custom:
					case cgltf_attribute_type_max_enum:
						break;
				}
			}
			return found;
		}

		Result<std::vector<uint32_t>> PrimitiveBuilder::ReadTriangleCorners(size_t vertexCount) const
		{
			// The primitive's indices; empty when they are generated (0, 1, 2, ...)
			std::vector<uint32_t> indices;
			size_t indexCount = vertexCount;
			const std::string indicesPointer = AppendJSONPointer(m_Pointer, "indices");
			if (m_Primitive.indices != nullptr)
			{
				const cgltf_accessor& accessor = *m_Primitive.indices;
				if (accessor.is_sparse)
				{
					return MakeMeshError(
						m_SourcePath, "the indices accessor is sparse, which Onyx does not read", indicesPointer);
				}
				if (accessor.buffer_view == nullptr)
				{
					return MakeMeshError(m_SourcePath,
						"the indices accessor has no bufferView, which Onyx does not read", indicesPointer);
				}
				indexCount = static_cast<size_t>(accessor.count);
			}

			const bool isList = m_Primitive.type == cgltf_primitive_type_triangles;
			const size_t triangleCount = isList ? indexCount / 3 : (indexCount >= 3 ? indexCount - 2 : 0);
			if (triangleCount > MaxMeshIndices / 3)
			{
				return MakeMeshError(m_SourcePath,
					fmt::format("the primitive makes {} triangles, more than the {} indices of a mesh allow",
						triangleCount, MaxMeshIndices),
					m_Primitive.indices != nullptr ? indicesPointer : m_Pointer);
			}
			if (isList && indexCount % 3 != 0)
			{
				Warn(m_Primitive.indices != nullptr ? indicesPointer : m_Pointer,
					fmt::format(
						"the last {} of its {} vertices form no triangle and are ignored", indexCount % 3, indexCount));
			}

			if (m_Primitive.indices != nullptr)
			{
				indices.resize(indexCount);
				const size_t read =
					cgltf_accessor_unpack_indices(m_Primitive.indices, indices.data(), sizeof(uint32_t), indexCount);
				if (read != indexCount)
					return MakeMeshError(m_SourcePath, "the indices cannot be read", indicesPointer);
				const auto beyond =
					std::ranges::find_if(indices, [vertexCount](uint32_t index) { return index >= vertexCount; });
				if (beyond != indices.end())
				{
					return MakeMeshError(m_SourcePath,
						fmt::format("index {} names vertex {} of {}", beyond - indices.begin(), *beyond, vertexCount),
						indicesPointer);
				}
			}

			// Strip triangle i is {v_i, v_(i+1+i%2), v_(i+2-i%2)} and fan triangle i is {v_(i+1), v_(i+2), v_0}, which
			// keeps every triangle counter-clockwise (glTF §3.7.2.1)
			const uint32_t* const source = indices.data();
			const bool isGenerated = indices.empty();
			const auto getVertex = [source, isGenerated](size_t corner) {
				return isGenerated ? static_cast<uint32_t>(corner) : source[corner];
			};
			std::vector<uint32_t> corners;
			corners.reserve(triangleCount * 3);
			for (size_t triangle = 0; triangle < triangleCount; ++triangle)
			{
				std::array<uint32_t, 3> vertices = {};
				if (isList)
					vertices = { getVertex(3 * triangle), getVertex(3 * triangle + 1), getVertex(3 * triangle + 2) };
				else if (m_Primitive.type == cgltf_primitive_type_triangle_strip)
				{
					const size_t odd = triangle % 2;
					vertices = { getVertex(triangle), getVertex(triangle + 1 + odd), getVertex(triangle + 2 - odd) };
				}
				else
					vertices = { getVertex(triangle + 1), getVertex(triangle + 2), getVertex(0) };

				// Index-degenerate triangles cover no area and are removed (§3.2 Primitive row)
				if (vertices[0] == vertices[1] || vertices[1] == vertices[2] || vertices[0] == vertices[2])
					continue;
				corners.insert(corners.end(), vertices.begin(), vertices.end());
			}
			return corners;
		}

		uint32_t PrimitiveBuilder::PickTexCoordSet(const Attributes& attributes) const
		{
			// The UV set of the material's normal texture, whose KHR_texture_transform texCoord wins; UV0 without one
			int set = 0;
			const cgltf_material* material = m_Primitive.material;
			if (material != nullptr && material->normal_texture.texture != nullptr)
			{
				const cgltf_texture_view& view = material->normal_texture;
				set = view.has_transform && view.transform.has_texcoord ? view.transform.texcoord : view.texcoord;
			}
			// Set 2 or above reads set 0 (§3.2 Texture slot row); a set that the primitive lacks reads the other one
			uint32_t picked = set == 1 ? 1u : 0u;
			if (attributes.TexCoords[picked] == nullptr)
				picked = 1u - picked;
			return picked;
		}

		Result<void> PrimitiveBuilder::AppendTo(MeshData& mesh)
		{
			const Result<Attributes> found = FindAttributes();
			if (!found.IsOk())
				return found.GetError();
			const Attributes& attributes = found.GetValue();
			OX_CORE_ASSERT(
				attributes.Position != nullptr, "IsGltfTrianglePrimitive admitted a primitive without POSITION");
			if (m_Primitive.targets_count > 0)
			{
				Warn(AppendJSONPointer(m_Pointer, "targets"),
					fmt::format("its {} morph targets are ignored: the mesh imports in its base shape",
						m_Primitive.targets_count));
			}

			// Positions, Scale applied; cgltf_validate made every attribute count equal to this one
			const std::string positionPointer = GetAttributePointer(*attributes.Position);
			const size_t vertexCount = static_cast<size_t>(attributes.Position->data->count);
			if (vertexCount > MaxMeshVertices)
			{
				return MakeMeshError(m_SourcePath,
					fmt::format(
						"the primitive has {} vertices, more than the {} of a mesh", vertexCount, MaxMeshVertices),
					positionPointer);
			}
			Result<std::vector<float>> positionValues = UnpackFloats(m_Data, *attributes.Position->data, m_SourcePath);
			if (!positionValues.IsOk())
				return positionValues.GetError();
			std::vector<float> positions = std::move(positionValues).GetValue();
			for (size_t component = 0; component < positions.size(); ++component)
			{
				const float value = positions[component] * m_Settings.Scale;
				if (!std::isfinite(value))
				{
					return MakeMeshError(m_SourcePath,
						fmt::format("vertex {} has a position that is not finite{}", component / 3,
							std::isfinite(positions[component]) ? " once Scale multiplies it" : ""),
						positionPointer);
				}
				positions[component] = value;
			}

			Result<std::vector<uint32_t>> triangleCorners = ReadTriangleCorners(vertexCount);
			if (!triangleCorners.IsOk())
				return triangleCorners.GetError();
			const std::vector<uint32_t>& cornerSources = triangleCorners.GetValue();

			// Normals: valid ones renormalized, else flat face normals and no supplied tangents (§3.2 Normals row)
			std::vector<float> normals;
			bool hasVertexNormals = false;
			if (attributes.Normal != nullptr)
			{
				Result<std::vector<float>> values = UnpackFloats(m_Data, *attributes.Normal->data, m_SourcePath);
				if (!values.IsOk())
					return values.GetError();
				normals = std::move(values).GetValue();
				hasVertexNormals = NormalizeNormals(normals);
				if (!hasVertexNormals)
				{
					Warn(GetAttributePointer(*attributes.Normal),
						"a normal is not finite or has length zero, so the primitive gets flat normals and its "
						"TANGENTs are ignored");
				}
			}

			std::array<std::vector<float>, 2> texCoords;
			for (size_t set = 0; set < texCoords.size(); ++set)
			{
				if (attributes.TexCoords[set] == nullptr)
					continue;
				Result<std::vector<float>> values =
					UnpackFloats(m_Data, *attributes.TexCoords[set]->data, m_SourcePath);
				if (!values.IsOk())
					return values.GetError();
				texCoords[set] = std::move(values).GetValue();
				if (ReplaceNonFinite(texCoords[set]))
				{
					Warn(GetAttributePointer(*attributes.TexCoords[set]),
						"texture coordinates that are not finite became 0");
				}
			}

			std::vector<glm::u16vec4> colors;
			if (attributes.Color != nullptr)
			{
				Result<std::vector<float>> values = UnpackFloats(m_Data, *attributes.Color->data, m_SourcePath);
				if (!values.IsOk())
					return values.GetError();
				const size_t componentCount = cgltf_num_components(attributes.Color->data->type);
				if (ConvertColors(values.GetValue(), componentCount, colors))
				{
					Warn(GetAttributePointer(*attributes.Color),
						"colors outside [0, 1] were clamped, and channels that are not a number became 1");
				}
			}

			// A valid TANGENT is kept under IfMissing (§3.2 Tangents row)
			std::vector<float> tangents;
			const bool mayKeepTangents =
				hasVertexNormals && m_Settings.GenerateTangents == TangentGeneration::IfMissing;
			if (mayKeepTangents && attributes.Tangent != nullptr)
			{
				Result<std::vector<float>> values = UnpackFloats(m_Data, *attributes.Tangent->data, m_SourcePath);
				if (!values.IsOk())
					return values.GetError();
				tangents = std::move(values).GetValue();
				if (!NormalizeTangents(tangents))
				{
					tangents.clear();
					Warn(GetAttributePointer(*attributes.Tangent),
						"a tangent is not finite or has length zero, so the primitive's tangents are generated");
				}
			}

			// The corners, unwelded
			std::vector<CornerVertex> corners(cornerSources.size());
			const bool hasTexCoord0 = !texCoords[0].empty();
			const bool hasTexCoord1 = !texCoords[1].empty();
			for (size_t corner = 0; corner < corners.size(); ++corner)
			{
				const size_t vertex = cornerSources[corner];
				CornerVertex& output = corners[corner];
				output.Position =
					glm::vec3(positions[3 * vertex], positions[3 * vertex + 1], positions[3 * vertex + 2]);
				MeshVertexAttributes& outputAttributes = output.Attributes;
				if (hasVertexNormals)
					outputAttributes.Normal =
						glm::vec3(normals[3 * vertex], normals[3 * vertex + 1], normals[3 * vertex + 2]);
				if (!tangents.empty())
				{
					outputAttributes.Tangent = glm::vec4(tangents[4 * vertex], tangents[4 * vertex + 1],
						tangents[4 * vertex + 2], tangents[4 * vertex + 3]);
				}
				if (hasTexCoord0)
					outputAttributes.TexCoord0 = glm::vec2(texCoords[0][2 * vertex], texCoords[0][2 * vertex + 1]);
				outputAttributes.TexCoord1 = hasTexCoord1
					? glm::vec2(texCoords[1][2 * vertex], texCoords[1][2 * vertex + 1])
					: outputAttributes.TexCoord0;
				if (!colors.empty())
					outputAttributes.Color = colors[vertex];
			}
			if (!hasVertexNormals)
			{
				for (size_t corner = 0; corner < corners.size(); corner += 3)
				{
					const glm::vec3 normal = ComputeFaceNormal(
						corners[corner].Position, corners[corner + 1].Position, corners[corner + 2].Position);
					for (size_t vertex = corner; vertex < corner + 3; ++vertex)
						corners[vertex].Attributes.Normal = normal;
				}
			}

			if (tangents.empty())
			{
				if (hasTexCoord0 || hasTexCoord1)
				{
					if (!GenerateMikkTSpaceTangents(corners, PickTexCoordSet(attributes)))
						return MakeMeshError(
							m_SourcePath, "MikkTSpace could not generate the primitive's tangents", m_Pointer);
				}
				else
				{
					for (CornerVertex& corner : corners)
						corner.Attributes.Tangent = ComputeOrthonormalTangent(corner.Attributes.Normal);
				}
			}

			const auto indexOffset = static_cast<uint32_t>(mesh.Indices.size());
			WeldCorners(corners, mesh.Positions, mesh.Attributes, mesh.Indices);
			mesh.Submeshes.push_back(Submesh{ .IndexOffset = indexOffset,
				.IndexCount = static_cast<uint32_t>(corners.size()),
				.MaterialIndex = m_Primitive.material != nullptr
					? static_cast<uint32_t>(GetGltfIndex(m_Data.materials, m_Primitive.material))
					: DefaultMaterialIndex });
			return {};
		}

		// The positions' AABB and the sphere about its center through the farthest vertex (§4), computed so that no
		// finite positions overflow, the radius rounded up so that the sphere holds every vertex
		Result<void> ComputeBounds(MeshData& mesh, std::string_view sourcePath, const std::string& meshPointer)
		{
			if (mesh.Positions.empty())
				return {};
			glm::vec3 minimum(std::numeric_limits<float>::max());
			glm::vec3 maximum(std::numeric_limits<float>::lowest());
			for (const glm::vec3& position : mesh.Positions)
			{
				minimum = glm::min(minimum, position);
				maximum = glm::max(maximum, position);
			}
			const glm::vec3 center((glm::dvec3(minimum) + glm::dvec3(maximum)) * 0.5);
			double radius = 0.0;
			for (const glm::vec3& position : mesh.Positions)
				radius = std::max(radius, glm::length(glm::dvec3(position) - glm::dvec3(center)));
			float sphereRadius = static_cast<float>(radius);
			if (static_cast<double>(sphereRadius) < radius)
				sphereRadius = std::nextafter(sphereRadius, std::numeric_limits<float>::infinity());
			if (!std::isfinite(sphereRadius))
			{
				return MakeMeshError(sourcePath,
					fmt::format("the positions lie {} m apart, too far for a bounding sphere in float", radius * 2.0),
					meshPointer);
			}
			mesh.BoundsMin = minimum;
			mesh.BoundsMax = maximum;
			mesh.SphereCenter = center;
			mesh.SphereRadius = sphereRadius;
			return {};
		}

	}

	Result<MeshData> BuildGltfMesh(const cgltf_data& data, size_t meshIndex, const ModelImportSettings& settings,
		std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics)
	{
		const cgltf_mesh& source = data.meshes[meshIndex];
		const std::string meshPointer = AppendJSONPointer("/meshes", meshIndex);
		MeshData mesh;
		for (size_t primitive = 0; primitive < source.primitives_count; ++primitive)
		{
			const cgltf_primitive& candidate = source.primitives[primitive];
			if (!IsGltfTrianglePrimitive(candidate))
			{
				const bool isTriangles = candidate.type == cgltf_primitive_type_triangles
					|| candidate.type == cgltf_primitive_type_triangle_strip
					|| candidate.type == cgltf_primitive_type_triangle_fan;
				diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
					.Path = std::string(sourcePath),
					.Pointer = AppendJSONPointer(AppendJSONPointer(meshPointer, "primitives"), primitive),
					.Message = isTriangles ? "the primitive has no POSITION attribute and is skipped"
										   : "the primitive draws points or lines, which Onyx does not import" });
				continue;
			}

			PrimitiveBuilder builder(data, meshIndex, primitive, settings, sourcePath, diagnostics);
			OX_TRY(builder.AppendTo(mesh));
			if (mesh.Positions.size() > MaxMeshVertices || mesh.Indices.size() > MaxMeshIndices)
			{
				return MakeMeshError(sourcePath,
					fmt::format("mesh {} has {} vertices and {} indices; a mesh may have {} and {}", meshIndex,
						mesh.Positions.size(), mesh.Indices.size(), MaxMeshVertices, MaxMeshIndices),
					meshPointer);
			}
		}
		OX_TRY(ComputeBounds(mesh, sourcePath, meshPointer));
		return mesh;
	}

}
