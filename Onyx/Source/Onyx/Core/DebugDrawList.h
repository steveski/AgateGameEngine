#pragma once

#include "Onyx/Core/Base.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <span>
#include <vector>

// Debug primitives in world space (metres) with sRGB colors (D15), drawn by the Renderer's DebugRenderer (pass 15,
// overlays) and filled by Lua's Debug.Draw*, Physics' DrawDebug and the editor's collider overlay (Core.md §2.7).
namespace Onyx {

	// A line segment
	struct DebugLine
	{
		glm::vec3 From = { 0.0f, 0.0f, 0.0f };
		glm::vec3 To = { 0.0f, 0.0f, 0.0f };
		glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f }; // sRGB, linear alpha
		double RemainingDuration = 0.0;               // Scaled seconds left; Advance removes it at <= 0
		bool XRay = false;                            // Also drawn where occluded (30 % opacity, Renderer.md §14)
	};

	// An oriented box
	struct DebugBox
	{
		glm::vec3 Center = { 0.0f, 0.0f, 0.0f };
		glm::vec3 HalfExtents = { 0.5f, 0.5f, 0.5f };
		glm::quat Rotation = { 1.0f, 0.0f, 0.0f, 0.0f }; // (w, x, y, z): identity, axis-aligned
		glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f };    // sRGB, linear alpha
		double RemainingDuration = 0.0;                  // Scaled seconds left; Advance removes it at <= 0
		bool XRay = false;                               // Also drawn where occluded
	};

	// A sphere
	struct DebugSphere
	{
		glm::vec3 Center = { 0.0f, 0.0f, 0.0f };
		float Radius = 0.5f;
		glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f }; // sRGB, linear alpha
		double RemainingDuration = 0.0;               // Scaled seconds left; Advance removes it at <= 0
		bool XRay = false;                            // Also drawn where occluded
	};

	// The debug primitives of one scene or frame (Arch D57). A primitive added with duration d stays until an Advance
	// brings its remaining duration to <= 0, so duration 0 means one rendered frame: the runtime calls Advance at step
	// 1 of the next frame with the previous frame's scaled delta, after that frame rendered, and never Clear()s during
	// play. Input with a NaN, and primitives beyond MaxPrimitives live ones, are dropped and counted. A copyable value
	// (RenderScene copies it). Main thread.
	class DebugDrawList
	{
	public:
		static constexpr uint32_t MaxPrimitives = 65536; // Live lines, boxes and spheres together

		// Each adds one primitive that lives duration scaled seconds (0 = one rendered frame); xRay also draws it where
		// occluded. Input with a NaN, or a list already holding MaxPrimitives, drops the primitive and counts it.
		void AddLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color, double duration = 0.0,
			bool xRay = false);
		void AddBox(const glm::vec3& center, const glm::vec3& halfExtents, const glm::quat& rotation,
			const glm::vec4& color, double duration = 0.0, bool xRay = false);
		void AddSphere(
			const glm::vec3& center, float radius, const glm::vec4& color, double duration = 0.0, bool xRay = false);
		// Subtracts seconds from every remaining duration (in double) and removes the primitives at <= 0
		void Advance(double seconds);

		std::span<const DebugLine> GetLines() const { return m_Lines; }
		std::span<const DebugBox> GetBoxes() const { return m_Boxes; }
		std::span<const DebugSphere> GetSpheres() const { return m_Spheres; }
		// Primitives dropped (NaN input or over MaxPrimitives) since construction or the last Clear()
		uint64_t GetDroppedCount() const { return m_DroppedCount; }
		// Removes every primitive and resets the dropped count
		void Clear();
	private:
		std::vector<DebugLine> m_Lines;
		std::vector<DebugBox> m_Boxes;
		std::vector<DebugSphere> m_Spheres;
		uint64_t m_DroppedCount = 0;
	};

}
