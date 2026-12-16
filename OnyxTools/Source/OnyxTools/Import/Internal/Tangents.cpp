#include "oxpch.h"

#include "OnyxTools/Import/Internal/Tangents.h"

#include "Onyx/Core/Assert.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <mikktspace.h>

#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The corners that MikkTSpace reads and writes through its callbacks: raw pointers, so Debug builds with
		// checked iterators stay fast in its millions of calls
		struct MikkTSpaceCorners
		{
			CornerVertex* Corners = nullptr;
			size_t CornerCount = 0;
			uint32_t TexCoordSet = 0;
		};

		MikkTSpaceCorners& GetCorners(const SMikkTSpaceContext* context)
		{
			return *static_cast<MikkTSpaceCorners*>(context->m_pUserData);
		}

		CornerVertex& GetCorner(const SMikkTSpaceContext* context, int face, int vertex)
		{
			return GetCorners(context).Corners[static_cast<size_t>(face) * 3 + static_cast<size_t>(vertex)];
		}

		int GetFaceCount(const SMikkTSpaceContext* context)
		{
			return static_cast<int>(GetCorners(context).CornerCount / 3);
		}

		int GetFaceVertexCount(const SMikkTSpaceContext*, int)
		{
			return 3;
		}

		void GetPosition(const SMikkTSpaceContext* context, float* position, int face, int vertex)
		{
			const glm::vec3& value = GetCorner(context, face, vertex).Position;
			position[0] = value.x;
			position[1] = value.y;
			position[2] = value.z;
		}

		void GetNormal(const SMikkTSpaceContext* context, float* normal, int face, int vertex)
		{
			const glm::vec3& value = GetCorner(context, face, vertex).Attributes.Normal;
			normal[0] = value.x;
			normal[1] = value.y;
			normal[2] = value.z;
		}

		void GetTexCoord(const SMikkTSpaceContext* context, float* texCoord, int face, int vertex)
		{
			const MeshVertexAttributes& attributes = GetCorner(context, face, vertex).Attributes;
			const glm::vec2& value = GetCorners(context).TexCoordSet == 0 ? attributes.TexCoord0 : attributes.TexCoord1;
			texCoord[0] = value.x;
			texCoord[1] = 1.0f - value.y; // glTF's v runs down
		}

		void SetTangent(const SMikkTSpaceContext* context, const float* tangent, float sign, int face, int vertex)
		{
			GetCorner(context, face, vertex).Attributes.Tangent = glm::vec4(tangent[0], tangent[1], tangent[2], sign);
		}

		// The 64 bytes of a vertex as 16 words, compared bit for bit: -0 and +0 differ, as the re-weld requires
		using VertexKey = std::array<uint32_t, 16>;

		VertexKey MakeVertexKey(const glm::vec3& position, const MeshVertexAttributes& attributes)
		{
			const glm::u16vec4& color = attributes.Color;
			return { std::bit_cast<uint32_t>(position.x), std::bit_cast<uint32_t>(position.y),
				std::bit_cast<uint32_t>(position.z), std::bit_cast<uint32_t>(attributes.Normal.x),
				std::bit_cast<uint32_t>(attributes.Normal.y), std::bit_cast<uint32_t>(attributes.Normal.z),
				std::bit_cast<uint32_t>(attributes.Tangent.x), std::bit_cast<uint32_t>(attributes.Tangent.y),
				std::bit_cast<uint32_t>(attributes.Tangent.z), std::bit_cast<uint32_t>(attributes.Tangent.w),
				std::bit_cast<uint32_t>(attributes.TexCoord0.x), std::bit_cast<uint32_t>(attributes.TexCoord0.y),
				std::bit_cast<uint32_t>(attributes.TexCoord1.x), std::bit_cast<uint32_t>(attributes.TexCoord1.y),
				static_cast<uint32_t>(color.r) | (static_cast<uint32_t>(color.g) << 16u),
				static_cast<uint32_t>(color.b) | (static_cast<uint32_t>(color.a) << 16u) };
		}

		// FNV-1a over the words, then a 64-bit finalizer, so every bit of the key reaches the table's index bits
		uint64_t HashVertexKey(const VertexKey& key)
		{
			uint64_t hash = 0xcbf29ce484222325ull;
			for (const uint32_t word : key)
			{
				hash ^= word;
				hash *= 0x100000001b3ull;
			}
			hash ^= hash >> 33u;
			hash *= 0xff51afd7ed558ccdull;
			hash ^= hash >> 33u;
			return hash;
		}

		constexpr uint32_t EmptySlot = std::numeric_limits<uint32_t>::max();

	}

	bool GenerateMikkTSpaceTangents(std::span<CornerVertex> corners, uint32_t texCoordSet)
	{
		OX_CORE_ASSERT(corners.size() % 3 == 0, "{} corners do not form whole triangles", corners.size());
		if (corners.empty())
			return true;
		// MikkTSpace counts corners in an int
		if (corners.size() > static_cast<size_t>(INT_MAX))
			return false;

		MikkTSpaceCorners mesh = {
			.Corners = corners.data(), .CornerCount = corners.size(), .TexCoordSet = texCoordSet
		};
		SMikkTSpaceInterface callbacks = {};
		callbacks.m_getNumFaces = &GetFaceCount;
		callbacks.m_getNumVerticesOfFace = &GetFaceVertexCount;
		callbacks.m_getPosition = &GetPosition;
		callbacks.m_getNormal = &GetNormal;
		callbacks.m_getTexCoord = &GetTexCoord;
		callbacks.m_setTSpaceBasic = &SetTangent;
		SMikkTSpaceContext context = {};
		context.m_pInterface = &callbacks;
		context.m_pUserData = &mesh;
		return genTangSpaceDefault(&context) != 0;
	}

	glm::vec4 ComputeOrthonormalTangent(const glm::vec3& normal)
	{
		// Listing 3 of the paper, in double so that the result is a unit vector to float precision
		const double x = normal.x;
		const double y = normal.y;
		const double z = normal.z;
		const double sign = std::copysign(1.0, z);
		const double a = -1.0 / (sign + z);
		const double b = x * y * a;
		return { static_cast<float>(1.0 + sign * x * x * a), static_cast<float>(sign * b),
			static_cast<float>(-sign * x), 1.0f };
	}

	void WeldCorners(std::span<const CornerVertex> corners, std::vector<glm::vec3>& positions,
		std::vector<MeshVertexAttributes>& attributes, std::vector<uint32_t>& indices)
	{
		OX_CORE_ASSERT(positions.size() == attributes.size(), "The position and attribute streams differ in length");
		const size_t firstVertex = positions.size();
		positions.reserve(firstVertex + corners.size());
		attributes.reserve(firstVertex + corners.size());
		indices.reserve(indices.size() + corners.size());

		// Open addressing at a load of at most one half; a slot holds a welded vertex's number relative to firstVertex
		size_t capacity = 16;
		while (capacity < corners.size() * 2)
			capacity *= 2;
		std::vector<uint32_t> slots(capacity, EmptySlot);
		const size_t mask = capacity - 1;
		uint32_t weldedCount = 0;
		for (const CornerVertex& corner : corners)
		{
			const VertexKey key = MakeVertexKey(corner.Position, corner.Attributes);
			size_t slot = static_cast<size_t>(HashVertexKey(key)) & mask;
			for (;;)
			{
				const uint32_t welded = slots[slot];
				if (welded == EmptySlot)
				{
					slots[slot] = weldedCount;
					positions.push_back(corner.Position);
					attributes.push_back(corner.Attributes);
					indices.push_back(static_cast<uint32_t>(firstVertex) + weldedCount);
					++weldedCount;
					break;
				}
				const size_t vertex = firstVertex + welded;
				if (MakeVertexKey(positions[vertex], attributes[vertex]) == key)
				{
					indices.push_back(static_cast<uint32_t>(vertex));
					break;
				}
				slot = (slot + 1) & mask;
			}
		}
	}

}
