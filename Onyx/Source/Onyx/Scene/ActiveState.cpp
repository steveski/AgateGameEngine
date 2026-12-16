#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the active-state maintenance. SetActive does nothing.
namespace Onyx {

	void Scene::SetActive(Entity, bool)
	{}

}
