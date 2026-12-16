#include "oxpch.h"

#include "Onyx/Scene/Prefab.h"

#include "Onyx/Scene/SceneSerializer.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with prefabs and duplication (Design/Scene.md §7). The constructor only keeps the scene, Load reports Unsupported,
// and Instantiate and DuplicateEntity create nothing and return an invalid Entity.
namespace Onyx {

	Prefab::Prefab(ConstructionKey, Scope<Scene> templateScene)
		: m_Template(std::move(templateScene))
	{}

	Result<Ref<const Prefab>> Prefab::Load(const JSON&, SceneReadContext&)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "Prefab::Load is unsupported: prefabs are a stub",
			.Hint = "WP 3.4 implements Scene's components and serialization (Arch D109)" };
	}

	size_t Prefab::GetEntityCount() const
	{
		return 0;
	}

	Entity Scene::Instantiate(const Prefab&, Entity, const InstantiateOptions&)
	{
		return {};
	}

	Entity Scene::DuplicateEntity(Entity, const InstantiateOptions&)
	{
		return {};
	}

}
