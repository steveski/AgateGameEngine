#include "oxpch.h"

#include "Onyx/Scene/SceneSerializer.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with the scene writer and reader. The writers return a null JSON value and Deserialize reports Unsupported.
namespace Onyx {

	JSON SceneSerializer::Serialize(const Scene&)
	{
		return {};
	}

	JSON SceneSerializer::SerializeEntity(Entity)
	{
		return {};
	}

	JSON SceneSerializer::SerializeSubtree(Entity)
	{
		return {};
	}

	Result<Scope<Scene>> SceneSerializer::Deserialize(const JSON&, SceneReadContext&)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "SceneSerializer::Deserialize is unsupported: the scene reader is a stub",
			.Hint = "WP 3.4 implements Scene's components and serialization (Arch D109)" };
	}

}
