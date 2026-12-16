#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/TransformMath.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace Onyx {

	namespace {

		constexpr glm::vec3 AxisX = { 1.0f, 0.0f, 0.0f };
		constexpr glm::vec3 AxisY = { 0.0f, 1.0f, 0.0f };
		constexpr glm::vec3 AxisZ = { 0.0f, 0.0f, 1.0f };

		// Whether every element of actual lies within tolerance of expected, relative to the element's magnitude
		bool IsNear(const glm::mat4& actual, const glm::mat4& expected, float tolerance)
		{
			for (glm::length_t column = 0; column < 4; column++)
			{
				for (glm::length_t row = 0; row < 4; row++)
				{
					const float scale = std::max(1.0f, std::abs(expected[column][row]));
					if (std::abs(actual[column][row] - expected[column][row]) > tolerance * scale)
						return false;
				}
			}
			return true;
		}

		bool IsNear(float actual, float expected, float tolerance)
		{
			return std::abs(actual - expected) <= tolerance * std::max(1.0f, std::abs(expected));
		}

		bool IsNear(const glm::vec3& actual, const glm::vec3& expected, float tolerance)
		{
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				const float scale = std::max(1.0f, std::abs(expected[axis]));
				if (std::abs(actual[axis] - expected[axis]) > tolerance * scale)
					return false;
			}
			return true;
		}

		// Whether every value that transform holds is finite; never throws, so a CHECK may call it
		bool IsFinite(const TransformComponent& transform)
		{
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				if (!std::isfinite(transform.Translation[axis]) || !std::isfinite(transform.Rotation[axis])
					|| !std::isfinite(transform.Scale[axis]))
					return false;
			}
			return true;
		}

		float Draw(Random& random, double minimum, double maximum)
		{
			return static_cast<float>(random.Range(minimum, maximum));
		}

		// Translation within ±100 m, canonical Euler angles (α and γ inside (−180°, 180°), |β| < 89°, away from gimbal
		// lock) and |scale| within [0.1, 10], each axis mirrored with probability mirrorChance
		TransformComponent DrawTransform(Random& random, double mirrorChance)
		{
			TransformComponent transform;
			transform.Translation = { Draw(random, -100.0, 100.0), Draw(random, -100.0, 100.0),
				Draw(random, -100.0, 100.0) };
			transform.Rotation = { Draw(random, -179.0, 179.0), Draw(random, -89.0, 89.0),
				Draw(random, -179.0, 179.0) };
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				const float magnitude = Draw(random, 0.1, 10.0);
				transform.Scale[axis] = random.Value() < mirrorChance ? -magnitude : magnitude;
			}
			return transform;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("TransformMath: rotation equals glm::quat(radians(Rotation)) and Rz times Ry times Rx")
		{
			for (const glm::vec3& rotation : { glm::vec3(30.0f, 45.0f, 60.0f), glm::vec3(-90.0f, 10.0f, 170.0f),
					 glm::vec3(0.0f, 90.0f, 0.0f), glm::vec3(120.0f, -30.0f, -45.0f) })
			{
				CAPTURE(rotation.x);
				CAPTURE(rotation.y);
				CAPTURE(rotation.z);
				const TransformComponent transform = { .Rotation = rotation };
				const glm::mat4 local = ComputeLocalMatrix(transform);
				const glm::mat4 fromQuaternion = glm::mat4_cast(glm::quat(glm::radians(rotation)));
				const glm::mat4 fromAxes = glm::rotate(glm::mat4(1.0f), glm::radians(rotation.z), AxisZ)
					* glm::rotate(glm::mat4(1.0f), glm::radians(rotation.y), AxisY)
					* glm::rotate(glm::mat4(1.0f), glm::radians(rotation.x), AxisX);
				CHECK(IsNear(local, fromQuaternion, 1.0e-6f));
				CHECK(IsNear(local, fromAxes, 1.0e-6f));
			}

			// The local matrix is T · R · S
			const TransformComponent transform = { .Translation = { 1.0f, -2.0f, 3.0f },
				.Rotation = { 30.0f, 45.0f, 60.0f },
				.Scale = { 2.0f, -1.0f, 0.5f } };
			const glm::mat4 expected = glm::translate(glm::mat4(1.0f), transform.Translation)
				* glm::mat4_cast(glm::quat(glm::radians(transform.Rotation)))
				* glm::scale(glm::mat4(1.0f), transform.Scale);
			CHECK(IsNear(ComputeLocalMatrix(transform), expected, 1.0e-6f));
		}

		TEST_CASE("TransformMath: compose then decompose round-trips 10,000 seeded transforms")
		{
			for (uint64_t sample = 0; sample < 10'000; sample++)
			{
				const uint64_t seed = 1234 + sample;
				CAPTURE(seed);
				Random random(seed);
				// Every fourth sample mirrors axes; every tenth sits in gimbal lock (β = ±90°)
				TransformComponent transform = DrawTransform(random, sample % 4 == 0 ? 0.5 : 0.0);
				if (sample % 10 == 0)
					transform.Rotation.y = random.Value() < 0.5 ? -90.0f : 90.0f;
				const glm::mat4 matrix = ComputeLocalMatrix(transform);

				TransformComponent decomposed;
				REQUIRE(DecomposeTransform(matrix, decomposed));
				CHECK(IsNear(ComputeLocalMatrix(decomposed), matrix, 1.0e-5f));
				CHECK(IsNear(decomposed.Translation, transform.Translation, 1.0e-5f));
				const bool isMirrored =
					transform.Scale.x < 0.0f || transform.Scale.y < 0.0f || transform.Scale.z < 0.0f;
				const bool isGimbalLocked = std::abs(transform.Rotation.y) == 90.0f;
				if (!isMirrored && !isGimbalLocked)
				{
					// Canonical angles come back as drawn
					CHECK(IsNear(decomposed.Scale, transform.Scale, 1.0e-5f));
					CHECK(IsNear(decomposed.Rotation, transform.Rotation, 1.0e-3f));
				}
				// In gimbal lock α absorbs γ
				if (isGimbalLocked && !isMirrored)
					CHECK(decomposed.Rotation.z == 0.0f);
			}
		}

		TEST_CASE("TransformMath: ComputeEulerAngles equals DecomposeTransform's rotation")
		{
			for (uint64_t sample = 0; sample < 1000; sample++)
			{
				const uint64_t seed = 1234 + sample;
				CAPTURE(seed);
				Random random(seed);
				glm::quat rotation = { Draw(random, -1.0, 1.0), Draw(random, -1.0, 1.0), Draw(random, -1.0, 1.0),
					Draw(random, -1.0, 1.0) };
				if (glm::length(rotation) < 0.1f)
					continue;
				rotation = glm::normalize(rotation);

				const glm::vec3 angles = ComputeEulerAngles(rotation);
				TransformComponent decomposed;
				REQUIRE(DecomposeTransform(glm::mat4_cast(rotation), decomposed));
				CHECK(IsNear(angles, decomposed.Rotation, 1.0e-4f));
				// The angles rebuild the same rotation
				CHECK(IsNear(glm::mat4_cast(glm::quat(glm::radians(angles))), glm::mat4_cast(rotation), 1.0e-5f));
			}
		}

		TEST_CASE("TransformMath: shear is detected and dropped")
		{
			// A non-uniform scale after a rotation shears: the matrix's columns are no longer orthogonal
			const glm::mat4 rotated = glm::rotate(glm::mat4(1.0f), glm::radians(45.0f), AxisZ);
			const glm::mat4 sheared = glm::translate(glm::mat4(1.0f), glm::vec3(4.0f, 5.0f, 6.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 3.0f, 1.0f)) * rotated;
			TransformComponent decomposed;
			CHECK_FALSE(DecomposeTransform(sheared, decomposed));

			// The result keeps the translation and composes to orthogonal columns
			CHECK(IsNear(decomposed.Translation, glm::vec3(4.0f, 5.0f, 6.0f), 1.0e-6f));
			const glm::mat4 recomposed = ComputeLocalMatrix(decomposed);
			for (glm::length_t first = 0; first < 3; first++)
			{
				for (glm::length_t second = first + 1; second < 3; second++)
				{
					const float cosine = glm::dot(
						glm::normalize(glm::vec3(recomposed[first])), glm::normalize(glm::vec3(recomposed[second])));
					CHECK(std::abs(cosine) < 1.0e-4f);
				}
			}

			// Without the shear the same rotation decomposes cleanly
			CHECK(DecomposeTransform(glm::scale(glm::mat4(1.0f), glm::vec3(3.0f)) * rotated, decomposed));
			CHECK(IsNear(decomposed.Rotation, glm::vec3(0.0f, 0.0f, 45.0f), 1.0e-4f));
			CHECK(IsNear(decomposed.Scale, glm::vec3(3.0f), 1.0e-5f));
		}

		TEST_CASE("TransformMath: a Scale of 1e20 and degenerate matrices decompose to finite values")
		{
			// Column lengths are computed without overflow (Scene.md section 5.1): the square of an entry near 1e20
			// overflows a float, so each column is divided by its largest absolute entry first
			constexpr std::array<glm::vec3, 2> Scales = { glm::vec3(1.0e20f), glm::vec3(1.0e20f, 2.0f, 1.0e20f) };
			for (const glm::vec3& scale : Scales)
			{
				CAPTURE(scale.y);
				TransformComponent original;
				original.Translation = { 1.0f, -2.0f, 3.0f };
				original.Rotation = { 10.0f, 20.0f, 30.0f };
				original.Scale = scale;
				TransformComponent decomposed;
				CHECK(DecomposeTransform(ComputeLocalMatrix(original), decomposed));
				CHECK(IsFinite(decomposed));
				CHECK(IsNear(decomposed.Translation, original.Translation, 1.0e-6f));
				CHECK(IsNear(decomposed.Rotation, original.Rotation, 1.0e-4f));
				CHECK(IsNear(decomposed.Scale, original.Scale, 1.0e-5f));
			}

			// A column longer than FLT_MAX gives FLT_MAX: (FLT_MAX, FLT_MAX, 0) is sqrt(2) times FLT_MAX long
			constexpr float Largest = std::numeric_limits<float>::max();
			glm::mat4 longest(1.0f);
			longest[0] = glm::vec4(Largest, Largest, 0.0f, 0.0f);
			longest[1] = glm::vec4(-1.0f, 1.0f, 0.0f, 0.0f);
			TransformComponent clamped;
			CHECK(DecomposeTransform(longest, clamped));
			CHECK(IsFinite(clamped));
			CHECK(clamped.Scale.x == Largest);
			CHECK(IsNear(clamped.Scale, glm::vec3(Largest, std::sqrt(2.0f), 1.0f), 1.0e-5f));
			CHECK(IsNear(clamped.Rotation, glm::vec3(0.0f, 0.0f, 45.0f), 1.0e-4f));

			// A degenerate matrix, a zero column or two parallel ones, still gives finite values, keeps its translation
			// and returns false
			glm::mat4 zeroColumn(1.0f);
			zeroColumn[0] = glm::vec4(0.0f);
			glm::mat4 parallel(1.0f);
			parallel[1] = glm::vec4(2.0f, 0.0f, 0.0f, 0.0f);
			const glm::mat4 translationOnly(0.0f);
			const std::array<glm::mat4, 3> degenerate = { zeroColumn, parallel, translationOnly };
			for (size_t index = 0; index < degenerate.size(); ++index)
			{
				CAPTURE(index);
				glm::mat4 matrix = degenerate[index];
				matrix[3] = glm::vec4(4.0f, 5.0f, 6.0f, 1.0f);
				TransformComponent transform;
				CHECK_FALSE(DecomposeTransform(matrix, transform));
				CHECK(IsFinite(transform));
				CHECK(transform.Translation == glm::vec3(4.0f, 5.0f, 6.0f));
			}
		}

		TEST_CASE("TransformMath: degenerate and mirrored matrices decompose to finite values")
		{
			// A rotation away from the axes and from gimbal lock, so a completion that ignored the surviving columns
			// would show in the angles
			const TransformComponent original = {
				.Translation = { 4.0f, 5.0f, 6.0f }, .Rotation = { 20.0f, -35.0f, 30.0f }, .Scale = { 2.0f, 3.0f, 4.0f }
			};
			const glm::mat4 matrix = ComputeLocalMatrix(original);

			// One zero column: the two others fix the rotation, the lost axis is their cross product and its scale is
			// MinimumScale
			for (glm::length_t zeroAxis = 0; zeroAxis < 3; zeroAxis++)
			{
				CAPTURE(zeroAxis);
				glm::mat4 degenerate = matrix;
				degenerate[zeroAxis] = glm::vec4(0.0f);
				TransformComponent decomposed;
				CHECK_FALSE(DecomposeTransform(degenerate, decomposed));
				CHECK(IsFinite(decomposed));
				CHECK(decomposed.Translation == original.Translation);
				CHECK(IsNear(decomposed.Rotation, original.Rotation, 1.0e-4f));
				CHECK(decomposed.Scale[zeroAxis] == TransformComponent::MinimumScale);
				const glm::mat4 recomposed = ComputeLocalMatrix(decomposed);
				for (glm::length_t axis = 0; axis < 3; axis++)
				{
					if (axis != zeroAxis)
						CHECK(IsNear(glm::vec3(recomposed[axis]), glm::vec3(degenerate[axis]), 1.0e-5f));
				}
			}

			// One surviving column keeps its direction; the next standard axis in cyclic order, made perpendicular to
			// it, completes the basis, which reproduces a rotation about one standard axis exactly
			struct SingleAxis
			{
				glm::length_t Axis = 0;
				glm::vec3 Rotation = {};
			};
			constexpr std::array<SingleAxis, 3> SingleAxes = {
				SingleAxis{ .Axis = 0, .Rotation = { 0.0f, 0.0f, 30.0f } },
				SingleAxis{ .Axis = 1, .Rotation = { 0.0f, 0.0f, 30.0f } },
				SingleAxis{ .Axis = 2, .Rotation = { 40.0f, 0.0f, 0.0f } },
			};
			for (const SingleAxis& single : SingleAxes)
			{
				CAPTURE(single.Axis);
				const glm::mat4 rotated =
					ComputeLocalMatrix({ .Rotation = single.Rotation, .Scale = { 5.0f, 5.0f, 5.0f } });
				glm::mat4 degenerate(0.0f);
				degenerate[single.Axis] = rotated[single.Axis];
				degenerate[3] = glm::vec4(4.0f, 5.0f, 6.0f, 1.0f);
				TransformComponent decomposed;
				CHECK_FALSE(DecomposeTransform(degenerate, decomposed));
				CHECK(IsFinite(decomposed));
				CHECK(decomposed.Translation == glm::vec3(4.0f, 5.0f, 6.0f));
				CHECK(IsNear(decomposed.Rotation, single.Rotation, 1.0e-4f));
				for (glm::length_t axis = 0; axis < 3; axis++)
				{
					if (axis == single.Axis)
						CHECK(IsNear(decomposed.Scale[axis], 5.0f, 1.0e-5f));
					else
						CHECK(decomposed.Scale[axis] == TransformComponent::MinimumScale);
				}
				CHECK(IsNear(
					glm::vec3(ComputeLocalMatrix(decomposed)[single.Axis]), glm::vec3(rotated[single.Axis]), 1.0e-5f));
			}

			// No column at all: the identity rotation and MinimumScale on every axis
			glm::mat4 empty(0.0f);
			empty[3] = glm::vec4(4.0f, 5.0f, 6.0f, 1.0f);
			TransformComponent emptied;
			CHECK_FALSE(DecomposeTransform(empty, emptied));
			CHECK(emptied.Rotation == glm::vec3(0.0f));
			CHECK(emptied.Scale == glm::vec3(TransformComponent::MinimumScale));

			// Parallel columns: the later one of a parallel pair is lost and completed from the two others, while its
			// length stays its scale with a positive sign (only X carries det's sign)
			struct ParallelPair
			{
				glm::length_t Source = 0; // The column that survives
				glm::length_t Lost = 0;   // The column that becomes Source times Factor
				float Factor = 1.0f;
			};
			constexpr std::array<ParallelPair, 3> ParallelPairs = {
				ParallelPair{ .Source = 0, .Lost = 1, .Factor = -3.0f },
				ParallelPair{ .Source = 0, .Lost = 2, .Factor = 2.0f },
				ParallelPair{ .Source = 1, .Lost = 2, .Factor = 0.5f },
			};
			for (const ParallelPair& pair : ParallelPairs)
			{
				CAPTURE(pair.Source);
				CAPTURE(pair.Lost);
				glm::mat4 parallel = matrix;
				parallel[pair.Lost] = matrix[pair.Source] * pair.Factor;
				TransformComponent decomposed;
				CHECK_FALSE(DecomposeTransform(parallel, decomposed));
				CHECK(IsFinite(decomposed));
				CHECK(decomposed.Translation == original.Translation);
				CHECK(
					IsNear(decomposed.Scale[pair.Lost], std::abs(pair.Factor) * original.Scale[pair.Source], 1.0e-5f));
				const glm::mat4 recomposed = ComputeLocalMatrix(decomposed);
				for (glm::length_t axis = 0; axis < 3; axis++)
				{
					if (axis != pair.Lost)
						CHECK(IsNear(glm::vec3(recomposed[axis]), glm::vec3(parallel[axis]), 1.0e-5f));
				}
			}

			// Mirrored matrices are neither sheared nor degenerate: X carries det's sign whichever axes were negative,
			// and the result recomposes the matrix
			constexpr std::array<glm::vec3, 4> MirroredScales = { glm::vec3(-2.0f, 3.0f, 4.0f),
				glm::vec3(2.0f, -3.0f, 4.0f), glm::vec3(2.0f, 3.0f, -4.0f), glm::vec3(-2.0f, -3.0f, -4.0f) };
			for (const glm::vec3& scale : MirroredScales)
			{
				CAPTURE(scale.x);
				CAPTURE(scale.y);
				CAPTURE(scale.z);
				TransformComponent mirrored = original;
				mirrored.Scale = scale;
				const glm::mat4 mirroredMatrix = ComputeLocalMatrix(mirrored);
				TransformComponent decomposed;
				CHECK(DecomposeTransform(mirroredMatrix, decomposed));
				CHECK(IsNear(decomposed.Scale, glm::vec3(-2.0f, 3.0f, 4.0f), 1.0e-5f));
				CHECK(IsNear(ComputeLocalMatrix(decomposed), mirroredMatrix, 1.0e-5f));
			}
			// An even number of mirrored axes is a rotation by 180 degrees, so no sign remains
			TransformComponent turned = original;
			turned.Scale = { -2.0f, -3.0f, 4.0f };
			const glm::mat4 turnedMatrix = ComputeLocalMatrix(turned);
			TransformComponent unmirrored;
			CHECK(DecomposeTransform(turnedMatrix, unmirrored));
			CHECK(IsNear(unmirrored.Scale, glm::vec3(2.0f, 3.0f, 4.0f), 1.0e-5f));
			CHECK(IsNear(ComputeLocalMatrix(unmirrored), turnedMatrix, 1.0e-5f));

			// ComputeEulerAngles at both gimbal poles: γ is 0 and α absorbs it, as α − γ at β = 90 degrees and α + γ
			// at β = −90 degrees, exactly as DecomposeTransform writes it
			struct Pole
			{
				glm::vec3 Rotation = {};
				glm::vec3 Canonical = {};
			};
			constexpr std::array<Pole, 2> Poles = {
				Pole{ .Rotation = { 30.0f, 90.0f, 20.0f }, .Canonical = { 10.0f, 90.0f, 0.0f } },
				Pole{ .Rotation = { 30.0f, -90.0f, 20.0f }, .Canonical = { 50.0f, -90.0f, 0.0f } },
			};
			for (const Pole& pole : Poles)
			{
				CAPTURE(pole.Rotation.y);
				const glm::quat rotation = glm::quat(glm::radians(pole.Rotation));
				const glm::vec3 angles = ComputeEulerAngles(rotation);
				CHECK(angles.z == 0.0f);
				CHECK(IsNear(angles, pole.Canonical, 1.0e-4f));
				CHECK(IsNear(glm::mat4_cast(glm::quat(glm::radians(angles))), glm::mat4_cast(rotation), 1.0e-5f));
				TransformComponent decomposed;
				CHECK(DecomposeTransform(glm::mat4_cast(rotation), decomposed));
				CHECK(decomposed.Rotation == angles);
			}

			// A matrix without rotation decomposes to +0 angles, never -0 (asin(−R20) is −0 there)
			TransformComponent identity;
			CHECK(DecomposeTransform(glm::mat4(1.0f), identity));
			CHECK(identity.Rotation == glm::vec3(0.0f));
			CHECK_FALSE(std::signbit(identity.Rotation.x));
			CHECK_FALSE(std::signbit(identity.Rotation.y));
			CHECK_FALSE(std::signbit(identity.Rotation.z));
		}
	}

}
