#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the world-transform system. The updates do nothing and ComputeWorldTransform returns the identity.
namespace Onyx {

	void Scene::UpdateWorldTransforms()
	{}

	void Scene::UpdateWorldTransforms(Entity)
	{}

	glm::mat4 Scene::ComputeWorldTransform(Entity) const
	{
		return glm::mat4(1.0f);
	}

}
