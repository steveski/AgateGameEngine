#include "oxpch.h"

#include "Onyx/Scene/TransformMath.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the transform math. ComputeLocalMatrix returns the identity, DecomposeTransform leaves its output unchanged and
// returns false, and ComputeEulerAngles returns zero angles.
namespace Onyx {

	glm::mat4 ComputeLocalMatrix(const TransformComponent&)
	{
		return glm::mat4(1.0f);
	}

	bool DecomposeTransform(const glm::mat4&, TransformComponent&)
	{
		return false;
	}

	glm::vec3 ComputeEulerAngles(const glm::quat&)
	{
		return glm::vec3(0.0f);
	}

}
