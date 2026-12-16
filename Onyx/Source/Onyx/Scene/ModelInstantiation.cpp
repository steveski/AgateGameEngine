#include "oxpch.h"

#include "Onyx/Scene/ModelInstantiation.h"

#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with model instantiation (Design/Scene.md §8). The mappings return default components, nothing is clamped, and
// InstantiateModel creates nothing and returns an invalid Entity.
namespace Onyx {

	TransformComponent MapModelTransform(const ModelNode&)
	{
		return {};
	}

	bool IsModelScaleClamped(const ModelNode&)
	{
		return false;
	}

	MeshRendererComponent MapModelMeshRenderer(const ModelNode&)
	{
		return {};
	}

	DirectionalLightComponent MapModelDirectionalLight(const ModelLight&)
	{
		return {};
	}

	PointLightComponent MapModelPointLight(const ModelLight&)
	{
		return {};
	}

	SpotLightComponent MapModelSpotLight(const ModelLight&)
	{
		return {};
	}

	bool IsModelLightClamped(const ModelLight&)
	{
		return false;
	}

	CameraComponent MapModelCamera(const ModelCamera&)
	{
		return {};
	}

	bool IsModelCameraClamped(const ModelCamera&)
	{
		return false;
	}

	Entity Scene::InstantiateModel(const ModelData&, const std::string&, Entity, const InstantiateOptions&)
	{
		return {};
	}

}
