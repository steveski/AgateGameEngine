#pragma once

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Scene/Components.h"

// The per-record mapping of Scene::InstantiateModel (Design/Scene.md §8). ModelData arrives converted to Onyx units and
// conventions at import (Arch D35, Assets.md §4), so each record maps one to one and these functions only copy and
// clamp; InstantiateModel adds the root, names, hierarchy, UUIDs and notification. Its UUIDs follow the redraw rule of
// Scene::Instantiate (§7): a drawn UUID that is in use in the scene or equals InstantiateOptions::RootID is drawn
// again. Pure functions of their arguments; any thread.
namespace Onyx {

	// The Transform of node: Translation and Rotation as stored, and each Scale component whose magnitude is below
	// TransformComponent::MinimumScale clamped to that magnitude with its sign kept (zero becomes positive)
	TransformComponent MapModelTransform(const ModelNode& node);
	// Whether MapModelTransform clamps a Scale component of node; InstantiateModel then logs one warning naming the
	// node
	bool IsModelScaleClamped(const ModelNode& node);
	// MeshRenderer {Mesh, Materials} of a node that has a mesh (asserted); every other field keeps its default
	MeshRendererComponent MapModelMeshRenderer(const ModelNode& node);

	// The light component that light.Type selects (asserted per function): Color and Intensity, plus Range for Point
	// and Spot and the cone half-angles for Spot, as stored; every other field keeps its component default
	DirectionalLightComponent MapModelDirectionalLight(const ModelLight& light);
	PointLightComponent MapModelPointLight(const ModelLight& light);
	SpotLightComponent MapModelSpotLight(const ModelLight& light);

	// The Camera of a node camera: its fields as stored and Primary = false, so an import never takes over the game
	// camera
	CameraComponent MapModelCamera(const ModelCamera& camera);

}
