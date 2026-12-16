#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfModelBuilder.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/TransformMath.h"
#include "OnyxTools/Import/Internal/GltfCameraBuilder.h"
#include "OnyxTools/Import/Internal/GltfLightBuilder.h"
#include "OnyxTools/Import/Internal/GltfSource.h"
#include "OnyxTools/Import/Internal/GltfWarnings.h"

#include <cgltf.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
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

		// The largest difference between a matrix and its recomposition that is no warning (§3.2 Node row)
		constexpr float RecompositionTolerance = 1.0e-4f;

		// True when recomposed equals matrix within RecompositionTolerance: relative to the largest entry of each
		// column's upper three rows (float rounds a scale of 1000 at 6e-5) and absolute in the bottom row, which an
		// affine matrix holds at (0, 0, 0, 1)
		bool IsRecomposition(const glm::mat4& matrix, const glm::mat4& recomposed)
		{
			for (glm::length_t column = 0; column < 4; ++column)
			{
				float magnitude = 1.0f;
				for (glm::length_t row = 0; row < 3; ++row)
					magnitude = std::max(magnitude, std::abs(matrix[column][row]));
				for (glm::length_t row = 0; row < 4; ++row)
				{
					const float tolerance = row < 3 ? RecompositionTolerance * magnitude : RecompositionTolerance;
					if (!(std::abs(matrix[column][row] - recomposed[column][row]) <= tolerance))
						return false;
				}
			}
			return true;
		}

		bool IsFinite(std::span<const float> values)
		{
			return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
		}

		// The node tree under construction
		class ModelBuilder
		{
		public:
			ModelBuilder(const cgltf_data& data, const GltfSubAssetTable& subAssets,
				const ModelImportSettings& settings, std::string_view sourcePath,
				std::vector<AssetDiagnostic>& diagnostics)
				: m_Data(data),
				  m_SubAssets(subAssets),
				  m_Settings(settings),
				  m_SourcePath(sourcePath),
				  m_Diagnostics(diagnostics),
				  m_Warnings(sourcePath, diagnostics),
				  m_IsMeshNameReported(data.meshes_count, false),
				  m_Lights(data.lights_count),
				  m_IsLightBuilt(data.lights_count, false),
				  m_Cameras(data.cameras_count),
				  m_IsCameraBuilt(data.cameras_count, false)
			{}

			Result<ModelData> Build();

		private:
			// A node waiting on the depth-first stack, with the ModelData index of its parent
			struct PendingNode
			{
				const cgltf_node* Node = nullptr;
				std::optional<uint32_t> Parent = {};
			};

			void Warn(std::string pointer, std::string message) const
			{
				m_Diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
					.Path = std::string(m_SourcePath),
					.Pointer = std::move(pointer),
					.Message = std::move(message) });
			}

			Result<std::vector<const cgltf_node*>> FindRoots(ModelData& model) const;
			Result<ModelNode> MakeNode(const cgltf_node& node, size_t modelIndex);
			Result<std::string> PickName(const cgltf_node& node, size_t modelIndex);
			void SetTransform(const cgltf_node& node, ModelNode& output) const;
			void SetMatrix(const cgltf_node& node, const std::string& pointer, TransformComponent& transform) const;
			void SetTRS(const cgltf_node& node, const std::string& pointer, TransformComponent& transform) const;
			Result<void> SetMesh(const cgltf_node& node, ModelNode& output) const;
			Result<std::optional<ModelLight>> GetLight(const cgltf_light& light);
			std::optional<ModelCamera> GetCamera(const cgltf_camera& camera);
			Result<AssetHandle> FindHandle(AssetType kind, uint32_t index) const;

			const cgltf_data& m_Data;
			const GltfSubAssetTable& m_SubAssets;
			const ModelImportSettings& m_Settings;
			std::string_view m_SourcePath;
			std::vector<AssetDiagnostic>& m_Diagnostics;
			GltfWarnings m_Warnings;
			std::vector<bool> m_IsMeshNameReported; // Per mesh: one warning at its rejected name, however many nodes
			// Per light and camera: the record that every node using it receives, built with its warnings at its
			// first use, so unused ones never warn and shared ones warn once
			std::vector<std::optional<ModelLight>> m_Lights;
			std::vector<bool> m_IsLightBuilt;
			std::vector<std::optional<ModelCamera>> m_Cameras;
			std::vector<bool> m_IsCameraBuilt;
			std::optional<std::vector<bool>> m_LightRanges; // FindGltfLightRanges, parsed at most once
		};

		Result<ModelData> ModelBuilder::Build()
		{
			ModelData model;
			Result<std::vector<const cgltf_node*>> roots = FindRoots(model);
			if (!roots.IsOk())
				return roots.GetError();

			// Depth-first pre-order on an explicit stack: a chain of MaxGltfNodes nodes must not exhaust the call stack
			std::vector<PendingNode> stack;
			const std::vector<const cgltf_node*>& rootNodes = roots.GetValue();
			for (auto root = rootNodes.rbegin(); root != rootNodes.rend(); ++root)
				stack.push_back(PendingNode{ .Node = *root });
			while (!stack.empty())
			{
				const PendingNode pending = stack.back();
				stack.pop_back();
				const auto index = static_cast<uint32_t>(model.Nodes.size());
				Result<ModelNode> node = MakeNode(*pending.Node, index);
				if (!node.IsOk())
					return node.GetError();
				model.Nodes.push_back(std::move(node).GetValue());
				model.Nodes.back().Parent = pending.Parent;
				for (size_t child = pending.Node->children_count; child > 0; --child)
					stack.push_back(PendingNode{ .Node = pending.Node->children[child - 1], .Parent = index });
			}
			return model;
		}

		Result<std::vector<const cgltf_node*>> ModelBuilder::FindRoots(ModelData& model) const
		{
			std::vector<const cgltf_node*> roots;
			const cgltf_scene* scene = m_Data.scene;
			if (scene == nullptr && m_Data.scenes_count > 0)
				scene = &m_Data.scenes[0];
			if (scene == nullptr)
			{
				for (size_t node = 0; node < m_Data.nodes_count; ++node)
				{
					if (m_Data.nodes[node].parent == nullptr)
						roots.push_back(&m_Data.nodes[node]);
				}
				return roots;
			}

			const std::string scenePointer = AppendJSONPointer("/scenes", GetGltfIndex(m_Data.scenes, scene));
			Result<std::string> name =
				DecodeGltfString(scene->name, m_SourcePath, AppendJSONPointer(scenePointer, "name"));
			if (!name.IsOk())
				return name.GetError();
			model.Name = std::move(name).GetValue();

			// A root listed twice would import its subtree twice; glTF requires unique roots
			std::vector<bool> isListed(m_Data.nodes_count, false);
			for (size_t entry = 0; entry < scene->nodes_count; ++entry)
			{
				const size_t node = GetGltfIndex(m_Data.nodes, scene->nodes[entry]);
				if (isListed[node])
				{
					Warn(AppendJSONPointer(AppendJSONPointer(scenePointer, "nodes"), entry),
						fmt::format("node {} is listed again; it imports once", node));
					continue;
				}
				isListed[node] = true;
				roots.push_back(scene->nodes[entry]);
			}
			return roots;
		}

		Result<ModelNode> ModelBuilder::MakeNode(const cgltf_node& node, size_t modelIndex)
		{
			const std::string pointer = AppendJSONPointer("/nodes", GetGltfIndex(m_Data.nodes, &node));
			ModelNode output;
			Result<std::string> name = PickName(node, modelIndex);
			if (!name.IsOk())
				return name.GetError();
			output.Name = std::move(name).GetValue();
			SetTransform(node, output);
			OX_TRY(SetMesh(node, output));
			if (m_Settings.ImportLights && node.light != nullptr)
			{
				Result<std::optional<ModelLight>> light = GetLight(*node.light);
				if (!light.IsOk())
					return light.GetError();
				output.Light = std::move(light).GetValue();
			}
			if (m_Settings.ImportCameras && node.camera != nullptr)
				output.Camera = GetCamera(*node.camera);
			if (node.skin != nullptr)
			{
				Warn(AppendJSONPointer(pointer, "skin"),
					"the skin is ignored: the mesh imports in its bind pose, so its placement may differ");
			}
			if (node.has_mesh_gpu_instancing)
			{
				Warn(AppendJSONPointer(AppendJSONPointer(pointer, "extensions"), "EXT_mesh_gpu_instancing"),
					"EXT_mesh_gpu_instancing is not implemented: the node imports one instance, at its own transform");
			}
			return output;
		}

		Result<std::string> ModelBuilder::PickName(const cgltf_node& node, size_t modelIndex)
		{
			const size_t nodeIndex = GetGltfIndex(m_Data.nodes, &node);
			if (node.name != nullptr)
			{
				const std::string pointer = AppendJSONPointer(AppendJSONPointer("/nodes", nodeIndex), "name");
				Result<std::string> name = DecodeGltfString(node.name, m_SourcePath, pointer);
				if (!name.IsOk())
					return name.GetError();
				const Result<void> valid = Scene::ValidateEntityName(name.GetValue(), pointer, ErrorCode::ParseError);
				if (valid.IsOk())
					return name;
				Warn(pointer,
					fmt::format("node {}'s name cannot name an entity, so its mesh's name or \"Node {}\" names it: {}",
						nodeIndex, modelIndex, valid.GetError().Message));
			}
			if (node.mesh != nullptr && node.mesh->name != nullptr)
			{
				const size_t meshIndex = GetGltfIndex(m_Data.meshes, node.mesh);
				const std::string pointer = AppendJSONPointer(AppendJSONPointer("/meshes", meshIndex), "name");
				Result<std::string> name = DecodeGltfString(node.mesh->name, m_SourcePath, pointer);
				if (!name.IsOk())
					return name.GetError();
				const Result<void> valid = Scene::ValidateEntityName(name.GetValue(), pointer, ErrorCode::ParseError);
				if (valid.IsOk())
					return name;
				if (!m_IsMeshNameReported[meshIndex])
				{
					m_IsMeshNameReported[meshIndex] = true;
					Warn(pointer,
						fmt::format("mesh {}'s name cannot name an entity, so the nodes that it would name are named "
									"\"Node <i>\": {}",
							meshIndex, valid.GetError().Message));
				}
			}
			return fmt::format("Node {}", modelIndex);
		}

		void ModelBuilder::SetTransform(const cgltf_node& node, ModelNode& output) const
		{
			const std::string pointer = AppendJSONPointer("/nodes", GetGltfIndex(m_Data.nodes, &node));
			TransformComponent transform;
			if (node.has_matrix)
				SetMatrix(node, pointer, transform);
			else
				SetTRS(node, pointer, transform);

			// Model Scale is baked into translations (A7); a product beyond the float range keeps its sign at the
			// largest float
			bool isClamped = false;
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				const float scaled = transform.Translation[axis] * m_Settings.Scale;
				if (!std::isfinite(scaled))
				{
					transform.Translation[axis] = std::copysign(std::numeric_limits<float>::max(), scaled);
					isClamped = true;
				}
				else
					transform.Translation[axis] = scaled;
			}
			if (isClamped)
			{
				Warn(AppendJSONPointer(pointer, node.has_matrix ? "matrix" : "translation"),
					fmt::format("the translation times the Scale of {} exceeds the float range and was clamped to it",
						m_Settings.Scale));
			}
			output.Translation = transform.Translation;
			output.Rotation = transform.Rotation;
			output.Scale = transform.Scale;
		}

		void ModelBuilder::SetMatrix(
			const cgltf_node& node, const std::string& pointer, TransformComponent& transform) const
		{
			const std::string matrixPointer = AppendJSONPointer(pointer, "matrix");
			if (!IsFinite(node.matrix))
			{
				Warn(matrixPointer, "the matrix holds a value that is not finite, so the node takes the identity");
				return;
			}

			// cgltf keeps glTF's column-major order, as glm does
			glm::mat4 matrix(1.0f);
			for (glm::length_t column = 0; column < 4; ++column)
			{
				for (glm::length_t row = 0; row < 4; ++row)
					matrix[column][row] = node.matrix[static_cast<size_t>(column) * 4 + static_cast<size_t>(row)];
			}
			const bool isDecomposed = DecomposeTransform(matrix, transform);
			if (!isDecomposed || !IsRecomposition(matrix, ComputeLocalMatrix(transform)))
			{
				Warn(matrixPointer,
					"the matrix is no translation, rotation and scale (it shears, projects or collapses an axis), so "
					"the node takes its nearest decomposition");
			}
		}

		void ModelBuilder::SetTRS(
			const cgltf_node& node, const std::string& pointer, TransformComponent& transform) const
		{
			if (node.has_translation)
			{
				if (IsFinite(node.translation))
					transform.Translation = { node.translation[0], node.translation[1], node.translation[2] };
				else
				{
					Warn(AppendJSONPointer(pointer, "translation"),
						"the translation holds a value that is not finite, so the node takes (0, 0, 0)");
				}
			}
			if (node.has_rotation)
			{
				// glTF's (x, y, z, w), normalized in double; a zero or non-finite quaternion names no rotation
				const double x = node.rotation[0];
				const double y = node.rotation[1];
				const double z = node.rotation[2];
				const double w = node.rotation[3];
				const double length = std::sqrt(x * x + y * y + z * z + w * w);
				if (std::isfinite(length) && length > 0.0)
				{
					const glm::quat rotation(static_cast<float>(w / length), static_cast<float>(x / length),
						static_cast<float>(y / length), static_cast<float>(z / length));
					transform.Rotation = ComputeEulerAngles(rotation);
				}
				else
				{
					Warn(AppendJSONPointer(pointer, "rotation"),
						"the rotation is not finite or has length zero, so the node takes the identity rotation");
				}
			}
			if (node.has_scale)
			{
				if (IsFinite(node.scale))
					transform.Scale = { node.scale[0], node.scale[1], node.scale[2] };
				else
				{
					Warn(AppendJSONPointer(pointer, "scale"),
						"the scale holds a value that is not finite, so the node takes (1, 1, 1)");
				}
			}
		}

		Result<void> ModelBuilder::SetMesh(const cgltf_node& node, ModelNode& output) const
		{
			if (node.mesh == nullptr)
				return {};
			const cgltf_mesh& mesh = *node.mesh;
			Result<AssetHandle> meshHandle =
				FindHandle(AssetType::Mesh, static_cast<uint32_t>(GetGltfIndex(m_Data.meshes, &mesh)));
			if (!meshHandle.IsOk())
				return meshHandle.GetError();
			output.Mesh = meshHandle.GetValue();

			// One material per submesh, which BuildGltfMesh makes of the same primitives in the same order
			for (size_t primitive = 0; primitive < mesh.primitives_count; ++primitive)
			{
				const cgltf_primitive& source = mesh.primitives[primitive];
				if (!IsGltfTrianglePrimitive(source))
					continue;
				const uint32_t material = source.material != nullptr
					? static_cast<uint32_t>(GetGltfIndex(m_Data.materials, source.material))
					: DefaultMaterialIndex;
				Result<AssetHandle> materialHandle = FindHandle(AssetType::Material, material);
				if (!materialHandle.IsOk())
					return materialHandle.GetError();
				output.Materials.push_back(materialHandle.GetValue());
			}
			return {};
		}

		Result<std::optional<ModelLight>> ModelBuilder::GetLight(const cgltf_light& light)
		{
			const size_t index = GetGltfIndex(m_Data.lights, &light);
			if (m_IsLightBuilt[index])
				return m_Lights[index];

			// cgltf stores an absent range as 0, so only a range of 0 needs the document to tell the two apart
			bool isRangePresent = light.range != 0.0f;
			if (!isRangePresent)
			{
				if (!m_LightRanges.has_value())
				{
					Result<std::vector<bool>> ranges = FindGltfLightRanges(m_Data, m_SourcePath);
					if (!ranges.IsOk())
						return ranges.GetError();
					m_LightRanges = std::move(ranges).GetValue();
				}
				isRangePresent = (*m_LightRanges)[index];
			}
			m_Lights[index] = BuildGltfLight(m_Data, index, isRangePresent, m_Settings.Scale, m_Warnings);
			m_IsLightBuilt[index] = true;
			return m_Lights[index];
		}

		std::optional<ModelCamera> ModelBuilder::GetCamera(const cgltf_camera& camera)
		{
			const size_t index = GetGltfIndex(m_Data.cameras, &camera);
			if (!m_IsCameraBuilt[index])
			{
				m_Cameras[index] = BuildGltfCamera(m_Data, index, m_Settings.Scale, m_Warnings);
				m_IsCameraBuilt[index] = true;
			}
			return m_Cameras[index];
		}

		Result<AssetHandle> ModelBuilder::FindHandle(AssetType kind, uint32_t index) const
		{
			const std::optional<AssetHandle> handle = m_SubAssets.Find(kind, index);
			OX_CORE_ASSERT(handle.has_value(), "The sub-asset table lacks ({}, {}), which ListSubAssets lists",
				static_cast<uint32_t>(kind), index);
			if (!handle.has_value())
			{
				return Error{ .Code = ErrorCode::Internal,
					.Message = fmt::format("{}: the sub-asset table lacks ({}, {}), which ListSubAssets lists",
						m_SourcePath, static_cast<uint32_t>(kind), index) };
			}
			return *handle;
		}

	}

	Result<ModelData> BuildGltfModel(const cgltf_data& data, const GltfSubAssetTable& subAssets,
		const ModelImportSettings& settings, std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics)
	{
		ModelBuilder builder(data, subAssets, settings, sourcePath, diagnostics);
		return builder.Build();
	}

}
