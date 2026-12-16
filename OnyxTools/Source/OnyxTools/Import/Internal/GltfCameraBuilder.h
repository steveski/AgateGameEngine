#pragma once

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Base.h"
#include "OnyxTools/Import/Internal/GltfWarnings.h"

#include <cgltf.h>

#include <cstddef>
#include <optional>

// The node cameras of a glTF document (Design/Assets.md §3.2, row Camera). Private to OnyxTools' Import area (Arch
// D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// The ModelCamera of camera index of data, at "/cameras/<index>", with scale, the Model Scale, baked into its
	// distances; a camera that holds neither projection object (cgltf's invalid type) gives nullopt with a warning at
	// it, so the nodes that use it carry none. Perspective: VerticalFieldOfView = yfov in degrees, clamped to [1, 179]
	// with a warning. Orthographic: OrthographicSize = 2 × ymag × scale, a product beyond the float range clamped to
	// FLT_MAX and one that is not positive (an invalid ymag) replaced by CameraComponent's default, 10 m, each with a
	// warning. Both: NearClip = max(znear × scale, 0.001), a product outside [0, 1e30] m (a znear that is not finite
	// included) clamped to 0.001 or 1e30 m with a warning, and a NaN znear replaced by the default, 0.1 m, with a
	// warning; FarClip = zfar × scale when that product is finite and above NearClip, else max(1000, 1000 ×
	// NearClip): quietly for a perspective camera without zfar (an infinite projection), with a warning otherwise.
	// aspectRatio and xmag are ignored, and the fields of the other projection keep ModelCamera's defaults. Every
	// value is one that CameraComponent accepts.
	std::optional<ModelCamera> BuildGltfCamera(
		const cgltf_data& data, size_t index, float scale, const GltfWarnings& warnings);

}
