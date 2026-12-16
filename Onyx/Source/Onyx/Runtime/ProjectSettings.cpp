#include "oxpch.h"

#include "Onyx/Runtime/ProjectSettings.h"

#include "Onyx/Core/Reflection.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with the project settings reflection, writer and reader (Design/Scene.md §9). Every DescribeType describes nothing,
// Serialize returns a null JSON value and Deserialize reports Unsupported.
namespace Onyx {

	template<>
	void DescribeType(TypeBuilder<WindowSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<SimulationSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<PhysicsLayer>&)
	{}

	template<>
	void DescribeType(TypeBuilder<PhysicsSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<RenderingSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<AudioSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<UISettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<PublishingSettings>&)
	{}

	template<>
	void DescribeType(TypeBuilder<ProjectSettings>&)
	{}

	JSON ProjectSettingsSerializer::Serialize(const ProjectSettings&)
	{
		return {};
	}

	Result<ProjectSettings> ProjectSettingsSerializer::Deserialize(
		const JSON&, const AssetRegistry*, ReadDiagnostics&, ErrorCode)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "ProjectSettingsSerializer::Deserialize is unsupported: the project settings reader is a stub",
			.Hint = "WP 3.4 implements Scene's components and serialization (Arch D109)" };
	}

}
