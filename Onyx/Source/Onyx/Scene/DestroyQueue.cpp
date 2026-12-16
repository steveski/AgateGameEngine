#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the structural-change queue. Requests, deferral and the observer do nothing, and no scene ever defers.
namespace Onyx {

	void Scene::DestroyEntity(Entity)
	{}

	void Scene::BeginDeferral()
	{}

	void Scene::EndDeferral()
	{}

	bool Scene::IsDeferring() const
	{
		return false;
	}

	void Scene::FlushStructuralChanges()
	{}

	void Scene::SetObserver(SceneObserver*)
	{}

}
