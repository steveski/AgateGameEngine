#include "oxpch.h"

#include "Support/Scene/NonDefaultValues.h"

#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <string>
#include <vector>

// The values behind GetNonDefaultValues. Numbers stay inside the ranges and cross-field rules of Design/Scene.md
// §3.2-§3.3 and are float32 values that Core writes as their shortest text, so a JSON round trip returns them bit for
// bit; later values cover the enumerators and boundaries that the first one leaves out.
namespace Onyx::Testing {

	namespace {

		// Well-formed handles that name no registered asset: no built-in script or audio clip exists
		constexpr AssetHandle UnregisteredScript = AssetHandle(0x5c0de0000000a001);
		constexpr AssetHandle UnregisteredClip = AssetHandle(0xa0d10c1100000001);

	}

	template<>
	std::vector<TransformComponent> GetNonDefaultValues<TransformComponent>()
	{
		return {
			TransformComponent{ .Translation = { 1.5f, -2.25f, 3.0f },
				.Rotation = { 10.0f, -20.0f, 30.0f },
				.Scale = { 2.0f, 0.5f, -1.5f } },
			// The smallest magnitude that the Scale rule accepts, mirrored on one axis
			TransformComponent{ .Translation = { -1000.0f, 0.125f, 0.0f },
				.Rotation = { 0.0f, 270.0f, -90.0f },
				.Scale = { TransformComponent::MinimumScale, -TransformComponent::MinimumScale, 1000.0f } },
		};
	}

	template<>
	std::vector<CameraComponent> GetNonDefaultValues<CameraComponent>()
	{
		return {
			CameraComponent{ .Projection = CameraProjection::Orthographic,
				.VerticalFieldOfView = 75.0f,
				.OrthographicSize = 4.5f,
				.NearClip = 0.25f,
				.FarClip = 250.0f,
				.Primary = false },
			CameraComponent{ .Projection = CameraProjection::Perspective,
				.VerticalFieldOfView = 179.0f,
				.OrthographicSize = 0.5f,
				.NearClip = 0.5f,
				.FarClip = 0.75f,
				.Primary = true },
		};
	}

	template<>
	std::vector<MeshRendererComponent> GetNonDefaultValues<MeshRendererComponent>()
	{
		return {
			MeshRendererComponent{ .Mesh = BuiltinAssets::SphereMesh,
				.Materials = { BuiltinAssets::RedMaterial, BuiltinAssets::GreenMaterial },
				.Tint = { 0.5f, 0.25f, 0.75f, 0.5f },
				.CastShadows = false,
				.ReceiveShadows = false,
				.Visible = false },
			MeshRendererComponent{ .Mesh = BuiltinAssets::CubeMesh,
				.Materials = { BuiltinAssets::DefaultMaterial },
				.Tint = { 0.0f, 0.0f, 0.0f, 0.0f },
				.CastShadows = true,
				.ReceiveShadows = false,
				.Visible = true },
		};
	}

	template<>
	std::vector<DirectionalLightComponent> GetNonDefaultValues<DirectionalLightComponent>()
	{
		return {
			DirectionalLightComponent{ .Color = { 1.0f, 0.75f, 0.5f },
				.Intensity = 50000.0f,
				.CastShadows = false,
				.ShadowDistance = 250.0f,
				.ShadowDepthBias = 0.5f,
				.ShadowNormalBias = 3.0f },
		};
	}

	template<>
	std::vector<PointLightComponent> GetNonDefaultValues<PointLightComponent>()
	{
		return {
			PointLightComponent{ .Color = { 0.25f, 0.5f, 1.0f }, .Intensity = 2500.0f, .Range = 12.5f },
		};
	}

	template<>
	std::vector<SpotLightComponent> GetNonDefaultValues<SpotLightComponent>()
	{
		return {
			SpotLightComponent{ .Color = { 1.0f, 0.5f, 0.25f },
				.Intensity = 4000.0f,
				.Range = 20.0f,
				.InnerConeAngle = 15.0f,
				.OuterConeAngle = 60.0f,
				.CastShadows = true,
				.ShadowDepthBias = 1.5f,
				.ShadowNormalBias = 0.5f },
			// The widest cone: 0 <= inner < outer <= 89
			SpotLightComponent{ .InnerConeAngle = 0.0f, .OuterConeAngle = 89.0f },
		};
	}

	template<>
	std::vector<EnvironmentComponent> GetNonDefaultValues<EnvironmentComponent>()
	{
		return {
			EnvironmentComponent{ .EnvironmentMap = BuiltinAssets::OutdoorEnvironment,
				.Intensity = 20000.0f,
				.Rotation = 90.0f,
				.ShowSkybox = false,
				.BackgroundColor = { 0.125f, 0.25f, 0.375f },
				.AmbientColor = { 0.25f, 0.25f, 0.75f } },
			// No environment map: the constant AmbientColor lights the scene
			EnvironmentComponent{ .EnvironmentMap = AssetHandle(), .Intensity = 0.0f, .Rotation = -45.0f },
		};
	}

	template<>
	std::vector<PostProcessComponent> GetNonDefaultValues<PostProcessComponent>()
	{
		return {
			PostProcessComponent{ .ExposureMode = ExposureMode::Automatic,
				.EV100 = 12.0f,
				.ExposureCompensation = 1.5f,
				.AutoExposureMinEV100 = -2.0f,
				.AutoExposureMaxEV100 = 20.0f,
				.Tonemapper = Tonemapper::AgX,
				.BloomIntensity = 0.25f,
				.AmbientOcclusion = false,
				.AmbientOcclusionRadius = 1.25f },
			PostProcessComponent{ .ExposureMode = ExposureMode::Manual, .Tonemapper = Tonemapper::None },
			// Equal auto-exposure bounds are allowed (min <= max)
			PostProcessComponent{
				.AutoExposureMinEV100 = 8.0f, .AutoExposureMaxEV100 = 8.0f, .Tonemapper = Tonemapper::PBRNeutral },
		};
	}

	template<>
	std::vector<UITextComponent> GetNonDefaultValues<UITextComponent>()
	{
		return {
			UITextComponent{ .Text = "Score: 42\nLives: 3",
				.Font = BuiltinAssets::MonoFont,
				.FontSize = 24.0f,
				.Color = { 1.0f, 0.75f, 0.25f, 0.5f },
				.Alignment = TextAlignment::Center,
				.OutlineWidth = 0.0625f,
				.OutlineColor = { 0.125f, 0.125f, 0.125f, 0.5f },
				.Anchor = { 0.5f, 0.0f },
				.Pivot = { 0.5f, 0.25f },
				.Position = { 16.0f, -8.0f },
				.SortOrder = 3,
				.Visible = false },
			UITextComponent{ .Text = "Grüße ✓", .Alignment = TextAlignment::Right, .SortOrder = -7 },
			UITextComponent{ .Text = "Left", .Alignment = TextAlignment::Left },
		};
	}

	template<>
	std::vector<UIImageComponent> GetNonDefaultValues<UIImageComponent>()
	{
		return {
			UIImageComponent{ .Texture = BuiltinAssets::CheckerTexture,
				.Color = { 0.5f, 0.5f, 1.0f, 0.75f },
				.Size = { 64.0f, 32.0f },
				.Anchor = { 1.0f, 1.0f },
				.Pivot = { 1.0f, 1.0f },
				.Position = { -10.0f, -10.0f },
				.SortOrder = -2,
				.Visible = false },
		};
	}

	template<>
	std::vector<RigidBodyComponent> GetNonDefaultValues<RigidBodyComponent>()
	{
		return {
			RigidBodyComponent{ .BodyType = BodyType::Kinematic,
				.Mass = 2.5f,
				.Friction = 0.75f,
				.Restitution = 0.25f,
				.LinearDamping = 0.125f,
				.AngularDamping = 0.25f,
				.GravityFactor = -0.5f,
				.Layer = std::string(NonDefaultPhysicsLayer),
				.LockTranslation = { true, false, true },
				.LockRotation = { false, true, false },
				.ContinuousCollision = true,
				.AllowSleeping = false },
			RigidBodyComponent{ .BodyType = BodyType::Static, .Mass = 1000000.0f, .Friction = 10.0f },
			// A Dynamic body keeps at least one free axis
			RigidBodyComponent{ .BodyType = BodyType::Dynamic,
				.Restitution = 1.0f,
				.LockTranslation = { true, true, true },
				.LockRotation = { true, true, false } },
		};
	}

	template<>
	std::vector<BoxColliderComponent> GetNonDefaultValues<BoxColliderComponent>()
	{
		return {
			BoxColliderComponent{
				.HalfExtents = { 1.0f, 2.0f, 0.25f }, .Offset = { 0.0f, 0.5f, -1.0f }, .IsTrigger = true },
		};
	}

	template<>
	std::vector<SphereColliderComponent> GetNonDefaultValues<SphereColliderComponent>()
	{
		return {
			SphereColliderComponent{ .Radius = 1.5f, .Offset = { 0.25f, 0.0f, 0.0f }, .IsTrigger = true },
		};
	}

	template<>
	std::vector<CapsuleColliderComponent> GetNonDefaultValues<CapsuleColliderComponent>()
	{
		return {
			CapsuleColliderComponent{
				.Radius = 0.25f, .HalfHeight = 0.75f, .Offset = { 0.0f, 1.0f, 0.0f }, .IsTrigger = true },
			// HalfHeight 0 makes a sphere
			CapsuleColliderComponent{ .HalfHeight = 0.0f },
		};
	}

	template<>
	std::vector<CylinderColliderComponent> GetNonDefaultValues<CylinderColliderComponent>()
	{
		return {
			CylinderColliderComponent{
				.Radius = 0.75f, .HalfHeight = 1.25f, .Offset = { 0.0f, -0.5f, 0.0f }, .IsTrigger = true },
		};
	}

	template<>
	std::vector<MeshColliderComponent> GetNonDefaultValues<MeshColliderComponent>()
	{
		return {
			MeshColliderComponent{ .Mesh = BuiltinAssets::CapsuleMesh, .Convex = true, .IsTrigger = true },
			MeshColliderComponent{ .Mesh = BuiltinAssets::CylinderMesh, .Convex = true, .IsTrigger = false },
		};
	}

	template<>
	std::vector<ScriptComponent> GetNonDefaultValues<ScriptComponent>()
	{
		// Every shape of Script.Fields: null, booleans, integers, numbers, strings and arrays of 2, 3 and 4 numbers
		JSON fields = JSON::object();
		fields["Ammo"] = 12;
		fields["Glow"] = JSON::array({ 1.0, 0.5, 0.0, 1.0 });
		fields["Greeting"] = "Hello";
		fields["Homing"] = true;
		fields["Offset"] = JSON::array({ 0.5, -1.0 });
		fields["Speed"] = 4.5;
		fields["Spin"] = JSON::array({ 0.0, 90.0, 0.0 });
		fields["Target"] = nullptr;
		return {
			ScriptComponent{ .Script = UnregisteredScript, .Fields = std::move(fields) },
		};
	}

	template<>
	std::vector<AudioSourceComponent> GetNonDefaultValues<AudioSourceComponent>()
	{
		return {
			AudioSourceComponent{ .Clip = UnregisteredClip,
				.Volume = 0.5f,
				.Pitch = 1.25f,
				.Loop = true,
				.PlayOnStart = true,
				.Spatial = false,
				.MinDistance = 2.0f,
				.MaxDistance = 30.0f,
				.Rolloff = 2.0f },
			// MaxDistance may equal MinDistance
			AudioSourceComponent{ .MinDistance = 5.0f, .MaxDistance = 5.0f },
		};
	}

	template<>
	std::vector<AudioListenerComponent> GetNonDefaultValues<AudioListenerComponent>()
	{
		// No fields: the empty value is the only one
		return { AudioListenerComponent{} };
	}

	template<>
	std::vector<TagComponent> GetNonDefaultValues<TagComponent>()
	{
		return {
			TagComponent{ .Tags = { "Enemy", "Boss" } },
			TagComponent{ .Tags = { "Grüße", std::string(64, 'x') } },
		};
	}

}
