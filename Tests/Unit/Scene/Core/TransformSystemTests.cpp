#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Onyx {

	namespace {

		// Whether every element of actual lies within tolerance of expected, relative to the element's magnitude
		bool IsNear(const glm::mat4& actual, const glm::mat4& expected, float tolerance = 1.0e-5f)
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

		float Draw(Random& random, double minimum, double maximum)
		{
			return static_cast<float>(random.Range(minimum, maximum));
		}

		// A local transform whose products stay moderate over deep chains: scale within [0.8, 1.25]
		TransformComponent DrawTransform(Random& random)
		{
			TransformComponent transform;
			transform.Translation = { Draw(random, -10.0, 10.0), Draw(random, -10.0, 10.0), Draw(random, -10.0, 10.0) };
			transform.Rotation = { Draw(random, -180.0, 180.0), Draw(random, -90.0, 90.0),
				Draw(random, -180.0, 180.0) };
			transform.Scale = { Draw(random, 0.8, 1.25), Draw(random, 0.8, 1.25), Draw(random, 0.8, 1.25) };
			return transform;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("TransformSystem: UpdateWorldTransforms equals ComputeWorldTransform" * OX_TEST_PENDING("3.3"))
		{
			Scene scene("Main");
			Random random(1234);
			UUIDGenerator generator(Random(1235).GetState());
			// A seeded forest of 200 entities; each new entity goes under a random earlier one, or becomes a root
			std::vector<Entity> entities;
			for (uint32_t index = 0; index < 200; index++)
			{
				Entity entity = scene.CreateEntity("Node", generator.Next());
				entity.GetComponent<TransformComponent>() = DrawTransform(random);
				if (!entities.empty() && random.Value() < 0.8)
				{
					const auto parentIndex =
						static_cast<size_t>(random.Integer(0, static_cast<int64_t>(entities.size()) - 1));
					REQUIRE(scene.SetParent(entity, entities[parentIndex], false).IsOk());
				}
				entities.push_back(entity);
			}

			scene.UpdateWorldTransforms();
			for (const Entity entity : entities)
				CHECK(
					IsNear(entity.GetComponent<WorldTransformComponent>().Matrix, scene.ComputeWorldTransform(entity)));

			// Updating one subtree recomputes exactly its stored matrices
			Entity subtreeRoot = entities.front();
			subtreeRoot.GetComponent<TransformComponent>().Translation += glm::vec3(1.0f, 2.0f, 3.0f);
			std::vector<glm::mat4> before;
			before.reserve(entities.size());
			for (const Entity entity : entities)
				before.push_back(entity.GetComponent<WorldTransformComponent>().Matrix);
			scene.UpdateWorldTransforms(subtreeRoot);
			for (size_t index = 0; index < entities.size(); index++)
			{
				const Entity entity = entities[index];
				const glm::mat4& stored = entity.GetComponent<WorldTransformComponent>().Matrix;
				if (entity == subtreeRoot || scene.IsDescendantOf(entity, subtreeRoot))
					CHECK(IsNear(stored, scene.ComputeWorldTransform(entity)));
				else
					CHECK(stored == before[index]);
			}
		}
	}

}
