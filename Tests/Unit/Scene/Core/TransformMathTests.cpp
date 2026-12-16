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
		TEST_CASE("TransformMath: rotation equals glm::quat(radians(Rotation)) and Rz times Ry times Rx"
			* OX_TEST_PENDING("3.3"))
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

		TEST_CASE("TransformMath: compose then decompose round-trips 10,000 seeded transforms" * OX_TEST_PENDING("3.3"))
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

		TEST_CASE("TransformMath: ComputeEulerAngles equals DecomposeTransform's rotation" * OX_TEST_PENDING("3.3"))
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

		TEST_CASE("TransformMath: shear is detected and dropped" * OX_TEST_PENDING("3.3"))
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

		TEST_CASE("TransformMath: a Scale of 1e20 and degenerate matrices decompose to finite values"
			* OX_TEST_PENDING("3.3"))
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
	}

}
