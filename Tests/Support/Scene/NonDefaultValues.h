#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Scene/Components.h"

#include <string_view>
#include <vector>

// Valid component values for the component law and other tests that need every field exercised (Design/Scene.md §4,
// Design/Testing.md §7.1): the law of WP 3.4, the scene mutation tests and, later, the play copy law (WP 8.1) and the
// scripting (Phase 9) and inspector (Phase 11) tests. A stable API: callers rely on the guarantees below, never on
// particular values, which may change. A new component adds its specialization here and in NonDefaultValues.cpp
// (skill onyx-add-component). Pure functions; any thread.
namespace Onyx::Testing {

	// The physics layer that the first RigidBody value uses. A SceneReadContext knows only "Default" until told
	// otherwise, so a context that reads these values appends this name to its PhysicsLayers.
	inline constexpr std::string_view NonDefaultPhysicsLayer = "Debris";

	namespace Detail {

		// False for every T, so the primary template fails to compile only when it is instantiated
		template<typename T>
		inline constexpr bool HasNonDefaultValues = false;

	}

	// Values of T, a component of AllComponents, that every descriptor read accepts with a SceneReadContext whose
	// PhysicsLayers hold "Default" and NonDefaultPhysicsLayer: at least one; the first differs from T's default in
	// every field (its canonical JSON differs in each key), and together they visit every enumerator of every enum
	// field. Asset handles are built-in assets of the field's type (BuiltinAssets) where one exists; the Script and
	// AudioClip handles name no asset, so a read with a registry keeps them with a warning. Strings, tags and
	// Script.Fields obey the string and shape rules of Design/Scene.md §3.3 and §4. Each call returns fresh values.
	template<typename T>
	std::vector<T> GetNonDefaultValues()
	{
		static_assert(Detail::HasNonDefaultValues<T>, "GetNonDefaultValues takes a component of AllComponents");
		return {};
	}

	template<>
	std::vector<TransformComponent> GetNonDefaultValues<TransformComponent>();
	template<>
	std::vector<CameraComponent> GetNonDefaultValues<CameraComponent>();
	template<>
	std::vector<MeshRendererComponent> GetNonDefaultValues<MeshRendererComponent>();
	template<>
	std::vector<DirectionalLightComponent> GetNonDefaultValues<DirectionalLightComponent>();
	template<>
	std::vector<PointLightComponent> GetNonDefaultValues<PointLightComponent>();
	template<>
	std::vector<SpotLightComponent> GetNonDefaultValues<SpotLightComponent>();
	template<>
	std::vector<EnvironmentComponent> GetNonDefaultValues<EnvironmentComponent>();
	template<>
	std::vector<PostProcessComponent> GetNonDefaultValues<PostProcessComponent>();
	template<>
	std::vector<UITextComponent> GetNonDefaultValues<UITextComponent>();
	template<>
	std::vector<UIImageComponent> GetNonDefaultValues<UIImageComponent>();
	template<>
	std::vector<RigidBodyComponent> GetNonDefaultValues<RigidBodyComponent>();
	template<>
	std::vector<BoxColliderComponent> GetNonDefaultValues<BoxColliderComponent>();
	template<>
	std::vector<SphereColliderComponent> GetNonDefaultValues<SphereColliderComponent>();
	template<>
	std::vector<CapsuleColliderComponent> GetNonDefaultValues<CapsuleColliderComponent>();
	template<>
	std::vector<CylinderColliderComponent> GetNonDefaultValues<CylinderColliderComponent>();
	template<>
	std::vector<MeshColliderComponent> GetNonDefaultValues<MeshColliderComponent>();
	template<>
	std::vector<ScriptComponent> GetNonDefaultValues<ScriptComponent>();
	template<>
	std::vector<AudioSourceComponent> GetNonDefaultValues<AudioSourceComponent>();
	template<>
	std::vector<AudioListenerComponent> GetNonDefaultValues<AudioListenerComponent>();
	template<>
	std::vector<TagComponent> GetNonDefaultValues<TagComponent>();

}
