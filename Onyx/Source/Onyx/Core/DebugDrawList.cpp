#include "oxpch.h"

#include "Onyx/Core/DebugDrawList.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cmath>
#include <cstddef>
#include <vector>

namespace Onyx {

	namespace {

		// MaxPrimitives live lines, boxes and spheres together
		bool IsFull(const DebugDrawList& list)
		{
			return list.GetLines().size() + list.GetBoxes().size() + list.GetSpheres().size()
				>= DebugDrawList::MaxPrimitives;
		}

		bool HasNaN(const glm::vec3& value)
		{
			return std::isnan(value.x) || std::isnan(value.y) || std::isnan(value.z);
		}

		bool HasNaN(const glm::vec4& value)
		{
			return std::isnan(value.x) || std::isnan(value.y) || std::isnan(value.z) || std::isnan(value.w);
		}

		bool HasNaN(const glm::quat& value)
		{
			return std::isnan(value.w) || std::isnan(value.x) || std::isnan(value.y) || std::isnan(value.z);
		}

		// Subtracts seconds from every remaining duration and removes the primitives whose duration reached 0, keeping
		// the order of the others
		template<typename T>
		void AdvancePrimitives(std::vector<T>& primitives, double seconds)
		{
			for (T& primitive : primitives)
				primitive.RemainingDuration -= seconds;
			std::erase_if(primitives, [](const T& primitive) { return primitive.RemainingDuration <= 0.0; });
		}

	}

	void DebugDrawList::AddLine(
		const glm::vec3& from, const glm::vec3& to, const glm::vec4& color, double duration, bool xRay)
	{
		if (IsFull(*this) || HasNaN(from) || HasNaN(to) || HasNaN(color) || std::isnan(duration))
		{
			++m_DroppedCount;
			return;
		}
		m_Lines.push_back(
			DebugLine{ .From = from, .To = to, .Color = color, .RemainingDuration = duration, .XRay = xRay });
	}

	void DebugDrawList::AddBox(const glm::vec3& center, const glm::vec3& halfExtents, const glm::quat& rotation,
		const glm::vec4& color, double duration, bool xRay)
	{
		if (IsFull(*this) || HasNaN(center) || HasNaN(halfExtents) || HasNaN(rotation) || HasNaN(color)
			|| std::isnan(duration))
		{
			++m_DroppedCount;
			return;
		}
		m_Boxes.push_back(DebugBox{ .Center = center,
			.HalfExtents = halfExtents,
			.Rotation = rotation,
			.Color = color,
			.RemainingDuration = duration,
			.XRay = xRay });
	}

	void DebugDrawList::AddSphere(
		const glm::vec3& center, float radius, const glm::vec4& color, double duration, bool xRay)
	{
		if (IsFull(*this) || HasNaN(center) || std::isnan(radius) || HasNaN(color) || std::isnan(duration))
		{
			++m_DroppedCount;
			return;
		}
		m_Spheres.push_back(DebugSphere{
			.Center = center, .Radius = radius, .Color = color, .RemainingDuration = duration, .XRay = xRay });
	}

	void DebugDrawList::Advance(double seconds)
	{
		// A NaN would keep every primitive alive forever, since no comparison with NaN holds
		OX_CORE_ASSERT(!std::isnan(seconds), "DebugDrawList::Advance needs a number of seconds, not NaN");
		AdvancePrimitives(m_Lines, seconds);
		AdvancePrimitives(m_Boxes, seconds);
		AdvancePrimitives(m_Spheres, seconds);
	}

	void DebugDrawList::Clear()
	{
		m_Lines.clear();
		m_Boxes.clear();
		m_Spheres.clear();
		m_DroppedCount = 0;
	}

}
