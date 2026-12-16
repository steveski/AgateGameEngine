#include "oxpch.h"

#include "Onyx/Core/Reflection.h"
#include "Onyx/Scene/Components.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with the component reflection (Design/Scene.md §3.5). Every DescribeType describes nothing, so GetTypeInfo of a
// component asserts until then, and the enum name lists are empty.
namespace Onyx {

	template<>
	void DescribeType(TypeBuilder<TransformComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<CameraComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<MeshRendererComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<DirectionalLightComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<PointLightComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<SpotLightComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<EnvironmentComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<PostProcessComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<UITextComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<UIImageComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<RigidBodyComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<BoxColliderComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<SphereColliderComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<CapsuleColliderComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<CylinderColliderComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<MeshColliderComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<ScriptComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<AudioSourceComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<AudioListenerComponent>&)
	{}

	template<>
	void DescribeType(TypeBuilder<TagComponent>&)
	{}

	template<>
	std::span<const std::string_view> GetEnumNames<BodyType>()
	{
		return {};
	}

	template<>
	std::span<const std::string_view> GetEnumNames<ScriptFieldType>()
	{
		return {};
	}

}
