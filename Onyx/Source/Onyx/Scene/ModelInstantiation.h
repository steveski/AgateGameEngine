#pragma once

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Scene/Components.h"

// The per-record mapping of Scene::InstantiateModel (Design/Scene.md §8). ModelData arrives converted to Onyx units and
// conventions at import (Arch D35, Assets.md §4), so each record maps one to one and these functions only copy and
// clamp; InstantiateModel adds the root, names, hierarchy, UUIDs and notification. An .oxmodel is data, and its reader
// checks structure only (Asset cannot call Scene), so InstantiateModel checks each record again and never asserts on
// it: a name that Scene::ValidateEntityName rejects becomes "Node <i>", i being the node's index in ModelData, and
// values outside the component rules are clamped as Assets.md §3.2 clamps them at import, with one warning per clamped
// record naming the node (the Is...Clamped predicates). Its UUIDs follow the redraw rule of Scene::Instantiate (§7): a
// drawn UUID that is in use in the scene, equals InstantiateOptions::RootID or was drawn earlier in the same call is
// drawn again. The node tree is structure, which the reader guarantees, so a Parent that is no earlier node is a
// programmer's ModelData, which InstantiateModel asserts. Pure functions of their arguments; any thread.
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
	// and Spot and the cone half-angles for Spot, each clamped to the component's rules as Assets.md §3.2 clamps it at
	// import: Color per channel to [0, 1], Intensity to the type's range (Arch §10.3), a Range that is not positive
	// and finite replaced by max(sqrt(Intensity / 0.01 lx), 0.1) m, OuterConeAngle to [1, 89] deg and InnerConeAngle
	// to [0, OuterConeAngle - 1] deg; every other field keeps its component default
	DirectionalLightComponent MapModelDirectionalLight(const ModelLight& light);
	PointLightComponent MapModelPointLight(const ModelLight& light);
	SpotLightComponent MapModelSpotLight(const ModelLight& light);
	// Whether the mapping that light.Type selects clamps or replaces a value of light; InstantiateModel then logs one
	// warning naming the node
	bool IsModelLightClamped(const ModelLight& light);

	// The Camera of a node camera, with Primary = false, so an import never takes over the game camera, and its fields
	// clamped to the component's rules as Assets.md §3.2 clamps them at import: VerticalFieldOfView and
	// OrthographicSize to their component ranges, NearClip to [0.001, 1e30] m, and a FarClip that is not above
	// NearClip replaced by max(1000, 1000 × NearClip) m
	CameraComponent MapModelCamera(const ModelCamera& camera);
	// Whether MapModelCamera clamps or replaces a value of camera; InstantiateModel then logs one warning naming the
	// node
	bool IsModelCameraClamped(const ModelCamera& camera);

}
