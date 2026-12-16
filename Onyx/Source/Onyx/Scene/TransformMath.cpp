#include "oxpch.h"

#include "Onyx/Scene/TransformMath.h"

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

// The transform math of Design/Scene.md §5.1, following TransformMath.h step by step. The decomposition runs in double
// precision on each column divided by its largest absolute entry, so no step overflows and every value it writes is
// finite for a finite matrix. DecomposeTransform and ComputeEulerAngles share one helper (DecomposeLinearPart), so the
// two agree exactly.
namespace Onyx {

	namespace {

		// Normalized columns whose |dot| exceeds this are sheared (TransformMath.h)
		constexpr double ShearTolerance = 1.0e-4;
		// From |R20| = this limit on, β lies within 0.09° of ±90°, where α and γ turn about one axis (gimbal lock), so
		// γ is 0 and α takes the whole turn (TransformMath.h)
		constexpr double GimbalLockLimit = 1.0 - 1.0e-6;
		// The shortest Gram-Schmidt residual of a unit column that still fixes its axis. A shorter one belongs to a
		// column parallel to an earlier axis, whose direction would be rounding noise, so that axis is completed
		// instead.
		constexpr double MinimumResidual = 1.0e-6;
		// A column longer than FLT_MAX has the length FLT_MAX (TransformMath.h)
		constexpr double LargestLength = std::numeric_limits<float>::max();
		// A standard axis whose component along a unit axis exceeds this lies within 41.4 degrees of it; the next
		// standard axis then makes the better perpendicular, since at most one standard axis can lie that close
		constexpr double MaximumPerpendicularSeed = 0.75;

		// One column of a matrix's linear part
		struct MeasuredColumn
		{
			glm::dvec3 Direction = { 0.0, 0.0, 0.0 }; // Unit length; zero for a zero column
			double Length = 0.0;                      // At most LargestLength; zero for a zero column
		};

		// The direction and length of column's xyz, computed without overflow: the entries are divided by the largest
		// absolute one first, and a length above FLT_MAX becomes FLT_MAX
		MeasuredColumn MeasureColumn(const glm::vec4& column)
		{
			const glm::dvec3 entries(column.x, column.y, column.z);
			const double largest = std::max({ std::abs(entries.x), std::abs(entries.y), std::abs(entries.z) });
			if (largest == 0.0)
				return {};
			const glm::dvec3 scaled = entries / largest;
			const double scaledLength = glm::length(scaled); // Within [1, sqrt(3)]
			return MeasuredColumn{ .Direction = scaled / scaledLength,
				.Length = std::min(largest * scaledLength, LargestLength) };
		}

		// The cyclic successor of an axis index: X → Y → Z → X, the order in which a cross product of two axes gives
		// the third of a right-handed basis
		size_t GetNextAxis(size_t axis)
		{
			return (axis + 1) % 3;
		}

		// A unit vector perpendicular to axis, itself a unit vector: the standard axis of index preferred made
		// perpendicular to axis, or the next standard axis when preferred lies too close to axis
		glm::dvec3 MakePerpendicular(const glm::dvec3& axis, size_t preferred)
		{
			const auto preferredIndex = static_cast<glm::length_t>(preferred);
			const size_t seedAxis =
				std::abs(axis[preferredIndex]) > MaximumPerpendicularSeed ? GetNextAxis(preferred) : preferred;
			glm::dvec3 seed(0.0);
			seed[static_cast<glm::length_t>(seedAxis)] = 1.0;
			const glm::dvec3 residual = seed - glm::dot(seed, axis) * axis;
			return residual / glm::length(residual); // At least 0.66 long
		}

		// The rotation's axes, a right-handed orthonormal basis: Gram-Schmidt over directions (unit columns, or zero)
		// in the order X, Y, Z. Once X carries det's sign, Gram-Schmidt's Z is X × Y, which is computed as that cross
		// product, so the basis stays a rotation. An axis whose direction is zero, or parallel to an earlier axis,
		// gets a deterministic orthonormal completion instead: with two axes found, their cross product in cyclic
		// order; with one, the next standard axis in cyclic order made perpendicular to it, then the cross product;
		// with none, the identity.
		std::array<glm::dvec3, 3> Orthonormalize(const std::array<glm::dvec3, 3>& directions)
		{
			std::array<glm::dvec3, 3> axes = { glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0),
				glm::dvec3(0.0, 0.0, 1.0) };
			std::array<bool, 3> isFound = { false, false, false };
			size_t foundCount = 0;
			for (size_t axis = 0; axis < 3; axis++)
			{
				glm::dvec3 residual = directions[axis];
				for (size_t earlier = 0; earlier < axis; earlier++)
				{
					if (isFound[earlier])
						residual -= glm::dot(residual, axes[earlier]) * axes[earlier];
				}
				const double length = glm::length(residual);
				if (length > MinimumResidual)
				{
					axes[axis] = residual / length;
					isFound[axis] = true;
					foundCount++;
				}
			}

			if (foundCount == 0)
				return axes; // The identity
			if (foundCount == 1)
			{
				const auto found =
					static_cast<size_t>(std::find(isFound.begin(), isFound.end(), true) - isFound.begin());
				const size_t second = GetNextAxis(found);
				axes[second] = MakePerpendicular(axes[found], second);
				axes[GetNextAxis(second)] = glm::cross(axes[found], axes[second]);
				return axes;
			}
			// Two or three axes: derive Z from X and Y when both were found, else the one that is missing
			size_t derived = 2;
			if (!isFound[0])
				derived = 0;
			else if (!isFound[1])
				derived = 1;
			axes[derived] = glm::cross(axes[GetNextAxis(derived)], axes[GetNextAxis(GetNextAxis(derived))]);
			return axes;
		}

		// Radians as float degrees, a zero angle as +0: asin(−R20) is −0 for every matrix without rotation, which a
		// document would otherwise hold as "-0"
		float ToDegrees(double radians)
		{
			const double degrees = glm::degrees(radians);
			return static_cast<float>(degrees == 0.0 ? 0.0 : degrees);
		}

		// The canonical Euler degrees of the rotation whose columns are axes (TransformMath.h), with Rrc = row r,
		// column c = axes[c][r]: β = asin(clamp(−R20, −1, 1)); if |R20| < 1 − 1e-6 then α = atan2(R21, R22) and
		// γ = atan2(R10, R00), else γ = 0 and α = atan2(−R12, R11). Rotation = (α, β, γ) in degrees.
		glm::vec3 ExtractEulerAngles(const std::array<glm::dvec3, 3>& axes)
		{
			const double r20 = axes[0].z;
			const double beta = std::asin(std::clamp(-r20, -1.0, 1.0));
			double alpha = 0.0;
			double gamma = 0.0;
			if (std::abs(r20) < GimbalLockLimit)
			{
				alpha = std::atan2(axes[1].z, axes[2].z); // R21, R22
				gamma = std::atan2(axes[0].y, axes[0].x); // R10, R00
			}
			else
			{
				alpha = std::atan2(-axes[2].y, axes[1].y); // −R12, R11
			}
			return glm::vec3(ToDegrees(alpha), ToDegrees(beta), ToDegrees(gamma));
		}

		// The decomposition of a matrix's linear part (columns 0-2, rows 0-2)
		struct LinearPart
		{
			glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f }; // Canonical Euler degrees
			glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };    // Every |component| at least MinimumScale
			bool IsClean = false;                      // No shear and no degenerate column
		};

		// DecomposeTransform's scale and rotation (TransformMath.h), shared with ComputeEulerAngles
		LinearPart DecomposeLinearPart(const glm::mat4& matrix)
		{
			const std::array<MeasuredColumn, 3> columns = { MeasureColumn(matrix[0]), MeasureColumn(matrix[1]),
				MeasureColumn(matrix[2]) };
			// det's sign from the directions, whose product cannot overflow; a zero column makes it zero
			const double determinant =
				glm::dot(columns[0].Direction, glm::cross(columns[1].Direction, columns[2].Direction));
			const bool isMirrored = determinant < 0.0;

			// A zero column is degenerate, and parallel columns have |dot| = 1, the extreme of shear
			bool isClean = true;
			for (size_t first = 0; first < 3; first++)
			{
				if (columns[first].Length == 0.0)
					isClean = false;
				for (size_t second = first + 1; second < 3; second++)
				{
					if (std::abs(glm::dot(columns[first].Direction, columns[second].Direction)) > ShearTolerance)
						isClean = false;
				}
			}

			LinearPart result;
			result.IsClean = isClean;
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				const float length = static_cast<float>(columns[static_cast<size_t>(axis)].Length);
				result.Scale[axis] = std::max(length, TransformComponent::MinimumScale);
			}
			if (isMirrored)
				result.Scale.x = -result.Scale.x;

			const std::array<glm::dvec3, 3> directions = { isMirrored ? -columns[0].Direction : columns[0].Direction,
				columns[1].Direction, columns[2].Direction };
			result.Rotation = ExtractEulerAngles(Orthonormalize(directions));
			return result;
		}

	}

	glm::mat4 ComputeLocalMatrix(const TransformComponent& transform)
	{
		// T · R · S written out: S scales R's columns and T fills column 3. For finite values this is exactly
		// glm::translate(I, Translation) · glm::mat4_cast(rotation) · glm::scale(I, Scale), whose products only
		// multiply by 1 and add 0, at a fraction of their cost (UpdateWorldTransforms calls this for every entity).
		const glm::mat3 rotation = glm::mat3_cast(glm::quat(glm::radians(transform.Rotation)));
		return glm::mat4(glm::vec4(rotation[0] * transform.Scale.x, 0.0f),
			glm::vec4(rotation[1] * transform.Scale.y, 0.0f), glm::vec4(rotation[2] * transform.Scale.z, 0.0f),
			glm::vec4(transform.Translation, 1.0f));
	}

	bool DecomposeTransform(const glm::mat4& matrix, TransformComponent& transform)
	{
		const LinearPart linearPart = DecomposeLinearPart(matrix);
		transform.Translation = glm::vec3(matrix[3]);
		transform.Rotation = linearPart.Rotation;
		transform.Scale = linearPart.Scale;
		return linearPart.IsClean;
	}

	glm::vec3 ComputeEulerAngles(const glm::quat& rotation)
	{
		return DecomposeLinearPart(glm::mat4_cast(rotation)).Rotation;
	}

}
