#pragma once

#include "Onyx/Scene/Components.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

// The transform math of Design/Scene.md §5.1, shared by the scene, keep-world reparenting, gizmo drags (Editor.md
// §6.2), the physics post-sync and glTF import (OnyxTools). Pure functions of their arguments; any thread. Results
// may differ in the last bits across environments, because C-library sin and cos do (Arch §14, D94).
namespace Onyx {

	// The local matrix T · R · S of transform, with R = Rz · Ry · Rx = glm::mat4_cast(glm::quat(glm::radians(
	// transform.Rotation))): glm's Euler constructor composes qz · qy · qx. World = ParentWorld · Local.
	glm::mat4 ComputeLocalMatrix(const TransformComponent& transform);

	// The canonical inverse of ComputeLocalMatrix for an affine matrix: translation = column 3; scale = the column
	// lengths, computed without overflow (each column divided by its largest absolute entry first; a length above
	// FLT_MAX becomes FLT_MAX), each at least 1e-6, with X carrying the sign when det < 0 (negative scale mirrors); the
	// columns orthonormalized X, then Y, then Z; Rotation = degrees(α, β, γ) with Rrc = row r, column c (glm
	// m[c][r]): β = asin(clamp(−R20, −1, 1)); if |R20| < 1 − 1e-6 then α = atan2(R21, R22) and γ = atan2(R10, R00),
	// else γ = 0 and α = atan2(−R12, R11). So β lies in [−90, 90] degrees and α, γ in [−180, 180]. Writes all of
	// transform, with finite values for every finite matrix; returns false when normalized columns had |dot| > 1e-4, a
	// shear that the result drops, and for a degenerate matrix (a zero column or two parallel ones).
	bool DecomposeTransform(const glm::mat4& matrix, TransformComponent& transform);

	// The canonical Euler degrees of rotation, a unit quaternion: exactly DecomposeTransform's Rotation for the matrix
	// glm::mat4_cast(rotation)
	glm::vec3 ComputeEulerAngles(const glm::quat& rotation);

}
