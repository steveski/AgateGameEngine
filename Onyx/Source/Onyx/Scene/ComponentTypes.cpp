#include "oxpch.h"

#include "Onyx/Core/Reflection.h"
#include "Onyx/Scene/Components.h"

#include <glm/vector_relational.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string_view>

// The reflection of every serialized component (Design/Scene.md §3.1-§3.5, Arch §10.1, §10.3): one DescribeType per
// component of AllComponents, fields in declaration order with the documentation sentences of Scene.md §3.4, the units,
// ranges, colors, asset types and synonyms of §3.1-§3.3, and each cross-field rule of §3.3 as one Constraint. String
// fields state the string rule in their documentation, since the JSON Schema subset has no pattern (Arch D39); the
// descriptors of ComponentRegistry.cpp check it, with the rules that need project data (§4).
namespace Onyx {

	namespace {

		// The open upper bound of a Range: "> 0" and ">= 0" fields have no maximum
		constexpr double Unbounded = std::numeric_limits<double>::infinity();

		// Every |Scale| component is at least TransformComponent::MinimumScale; negative values mirror
		bool HasValidScale(const TransformComponent& transform)
		{
			for (glm::length_t axis = 0; axis < 3; axis++)
			{
				if (!(std::abs(transform.Scale[axis]) >= TransformComponent::MinimumScale))
					return false;
			}
			return true;
		}

	}

	template<>
	std::span<const std::string_view> GetEnumNames<BodyType>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Static", "Dynamic", "Kinematic" };
		static_assert(static_cast<size_t>(BodyType::Kinematic) + 1 == Names.size(), "One name per BodyType");
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<ScriptFieldType>()
	{
		static constexpr std::array<std::string_view, 11> Names = { "Unknown", "Number", "Integer", "Boolean", "String",
			"Vec2", "Vec3", "Vec4", "Color", "Entity", "Asset" };
		static_assert(static_cast<size_t>(ScriptFieldType::Asset) + 1 == Names.size(), "One name per ScriptFieldType");
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<TransformComponent>& type)
	{
		type.Name("Transform").Documentation("Position, orientation and size relative to the parent.");
		type.Field("Translation", &TransformComponent::Translation, "Position relative to the parent.")
			.Units("m")
			.Synonyms({ "Position", "Location" });
		type.Field("Rotation", &TransformComponent::Rotation, "Euler angles, applied about X, then Y, then Z.")
			.Units("deg")
			.Synonyms({ "Orientation", "EulerAngles" });
		type.Field("Scale", &TransformComponent::Scale, "Size factor per local axis; negative values mirror.")
			.Synonyms({ "Size" });
		type.Constraint("Every Scale component must have a magnitude of at least 1e-6.", { "Scale" }, &HasValidScale);
	}

	template<>
	void DescribeType(TypeBuilder<CameraComponent>& type)
	{
		type.Name("Camera").Documentation(
			"Viewpoint; the first active Primary camera in scene order is the game camera.");
		type.Field("Projection", &CameraComponent::Projection, "Perspective or orthographic projection.");
		type.Field("VerticalFieldOfView", &CameraComponent::VerticalFieldOfView,
				"Vertical angle seen by a perspective camera.")
			.Units("deg")
			.Range(1.0, 179.0)
			.Synonyms({ "FieldOfView", "Fov" });
		type.Field("OrthographicSize", &CameraComponent::OrthographicSize,
				"Full height of the view volume of an orthographic camera.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("NearClip", &CameraComponent::NearClip, "Distance to the near clipping plane.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive()
			.Synonyms({ "Near", "NearPlane" });
		type.Field("FarClip", &CameraComponent::FarClip, "Distance to the far clipping plane; greater than NearClip.")
			.Units("m")
			.Synonyms({ "Far", "FarPlane" });
		type.Field("Primary", &CameraComponent::Primary, "Candidate for the game camera.");
		type.Constraint("FarClip must be greater than NearClip.", { "FarClip", "NearClip" },
			[](const CameraComponent& camera) { return camera.FarClip > camera.NearClip; });
	}

	template<>
	void DescribeType(TypeBuilder<MeshRendererComponent>& type)
	{
		type.Name("MeshRenderer").Documentation("Draws a mesh with per-submesh materials.");
		type.Field("Mesh", &MeshRendererComponent::Mesh, "Mesh to draw; null draws nothing.").AssetType("Mesh");
		type.Field("Materials", &MeshRendererComponent::Materials,
				"Material per submesh; a missing or null entry uses the mesh's own.")
			.AssetType("Material");
		type.Field("Tint", &MeshRendererComponent::Tint, "Multiplies base color and alpha of this instance.").Color();
		type.Field("CastShadows", &MeshRendererComponent::CastShadows, "Renders into shadow maps.");
		type.Field("ReceiveShadows", &MeshRendererComponent::ReceiveShadows, "Receives shadows from other objects.");
		type.Field("Visible", &MeshRendererComponent::Visible,
			"Draws the mesh; false hides it without deactivating the entity.");
	}

	template<>
	void DescribeType(TypeBuilder<DirectionalLightComponent>& type)
	{
		type.Name("DirectionalLight").Documentation("Sun-like light shining along the entity's −Z axis.");
		type.Field("Color", &DirectionalLightComponent::Color, "Light color.").Color();
		type.Field("Intensity", &DirectionalLightComponent::Intensity, "Illuminance on surfaces facing the light.")
			.Units("lux")
			.Range(0.0, 1.0e6);
		type.Field("CastShadows", &DirectionalLightComponent::CastShadows,
			"Casts cascaded shadows; only the first such light in scene order does.");
		type.Field("ShadowDistance", &DirectionalLightComponent::ShadowDistance,
				"Distance from the camera covered by the shadow cascades.")
			.Units("m")
			.Range(1.0, 2000.0);
		type.Field("ShadowDepthBias", &DirectionalLightComponent::ShadowDepthBias,
				"Slope-scaled depth bias against shadow acne.")
			.Range(0.0, 10.0);
		type.Field("ShadowNormalBias", &DirectionalLightComponent::ShadowNormalBias,
				"Offset of shadow lookups along the surface normal.")
			.Units("texels")
			.Range(0.0, 10.0);
	}

	template<>
	void DescribeType(TypeBuilder<PointLightComponent>& type)
	{
		type.Name("PointLight").Documentation("Light emitted equally in all directions from the entity's position.");
		type.Field("Color", &PointLightComponent::Color, "Light color.").Color();
		type.Field("Intensity", &PointLightComponent::Intensity, "Luminous intensity.").Units("cd").Range(0.0, 1.0e7);
		type.Field("Range", &PointLightComponent::Range, "Distance at which the light's influence ends.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
	}

	template<>
	void DescribeType(TypeBuilder<SpotLightComponent>& type)
	{
		type.Name("SpotLight").Documentation("Cone of light shining along the entity's −Z axis.");
		type.Field("Color", &SpotLightComponent::Color, "Light color.").Color();
		type.Field("Intensity", &SpotLightComponent::Intensity, "Luminous intensity inside the inner cone.")
			.Units("cd")
			.Range(0.0, 1.0e7);
		type.Field("Range", &SpotLightComponent::Range, "Distance at which the light's influence ends.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("InnerConeAngle", &SpotLightComponent::InnerConeAngle, "Half-angle of the full-intensity cone.")
			.Units("deg")
			.Range(0.0, 89.0);
		type.Field(
				"OuterConeAngle", &SpotLightComponent::OuterConeAngle, "Half-angle at which the light has faded out.")
			.Units("deg")
			.Range(0.0, 89.0);
		type.Field("CastShadows", &SpotLightComponent::CastShadows, "Renders a shadow map for this light.");
		type.Field(
				"ShadowDepthBias", &SpotLightComponent::ShadowDepthBias, "Slope-scaled depth bias against shadow acne.")
			.Range(0.0, 10.0);
		type.Field("ShadowNormalBias", &SpotLightComponent::ShadowNormalBias,
				"Offset of shadow lookups along the surface normal.")
			.Units("texels")
			.Range(0.0, 10.0);
		type.Constraint("InnerConeAngle must be less than OuterConeAngle.", { "InnerConeAngle", "OuterConeAngle" },
			[](const SpotLightComponent& light) { return light.InnerConeAngle < light.OuterConeAngle; });
	}

	template<>
	void DescribeType(TypeBuilder<EnvironmentComponent>& type)
	{
		type.Name("Environment")
			.Documentation("Sky and image-based lighting; the first active one in scene order is used.");
		type.Field("EnvironmentMap", &EnvironmentComponent::EnvironmentMap,
				"Sky and lighting source; null uses AmbientColor.")
			.AssetType("Environment");
		type.Field("Intensity", &EnvironmentComponent::Intensity, "Luminance of the environment.")
			.Units("cd/m²")
			.Range(0.0, 1.0e6);
		type.Field("Rotation", &EnvironmentComponent::Rotation, "Rotation of the environment about +Y.").Units("deg");
		type.Field("ShowSkybox", &EnvironmentComponent::ShowSkybox, "Draws the environment as the background.");
		type.Field("BackgroundColor", &EnvironmentComponent::BackgroundColor,
				"Background when the skybox is hidden; ignores exposure.")
			.Color();
		type.Field("AmbientColor", &EnvironmentComponent::AmbientColor,
				"Constant ambient light when EnvironmentMap is null.")
			.Color();
	}

	template<>
	void DescribeType(TypeBuilder<PostProcessComponent>& type)
	{
		type.Name("PostProcess")
			.Documentation("Exposure, tonemapping, bloom and ambient occlusion of every view; the first active one in "
						   "scene order is used.");
		type.Field("ExposureMode", &PostProcessComponent::ExposureMode, "Fixed exposure or automatic adaptation.");
		type.Field("EV100", &PostProcessComponent::EV100, "Exposure value of manual exposure; higher is darker.")
			.Range(-10.0, 25.0);
		type.Field("ExposureCompensation", &PostProcessComponent::ExposureCompensation,
				"Exposure offset in stops; positive values brighten.")
			.Units("EV")
			.Range(-10.0, 10.0);
		type.Field("AutoExposureMinEV100", &PostProcessComponent::AutoExposureMinEV100,
				"Lowest exposure value automatic exposure may choose.")
			.Range(-10.0, 25.0);
		type.Field("AutoExposureMaxEV100", &PostProcessComponent::AutoExposureMaxEV100,
				"Highest exposure value automatic exposure may choose.")
			.Range(-10.0, 25.0);
		type.Field("Tonemapper", &PostProcessComponent::Tonemapper, "Curve that maps HDR values to the display.");
		type.Field("BloomIntensity", &PostProcessComponent::BloomIntensity, "Strength of the glow around bright areas.")
			.Range(0.0, 1.0);
		type.Field("AmbientOcclusion", &PostProcessComponent::AmbientOcclusion, "Darkens creases and contact areas.");
		type.Field("AmbientOcclusionRadius", &PostProcessComponent::AmbientOcclusionRadius,
				"World-space radius of the occlusion search.")
			.Units("m")
			.Range(0.05, 5.0);
		type.Constraint("AutoExposureMinEV100 must not exceed AutoExposureMaxEV100.",
			{ "AutoExposureMinEV100", "AutoExposureMaxEV100" }, [](const PostProcessComponent& postProcess) {
				return postProcess.AutoExposureMinEV100 <= postProcess.AutoExposureMaxEV100;
			});
	}

	template<>
	void DescribeType(TypeBuilder<UITextComponent>& type)
	{
		type.Name("UIText").Documentation("Screen-space text; Transform is ignored.");
		type.Field("Text", &UITextComponent::Text,
			"Text to draw; \\n starts a new line, and no other control character (U+0000-U+001F, U+007F-U+009F) is "
			"allowed.");
		type.Field("Font", &UITextComponent::Font, "Font used to render the text.").AssetType("Font");
		type.Field("FontSize", &UITextComponent::FontSize, "Em size in reference pixels.")
			.Units("px")
			.Range(1.0, 1000.0)
			.Synonyms({ "Size" });
		type.Field("Color", &UITextComponent::Color, "Text color and opacity.").Color();
		type.Field("Alignment", &UITextComponent::Alignment, "Horizontal alignment of the lines.");
		type.Field("OutlineWidth", &UITextComponent::OutlineWidth, "Outline thickness; 0 disables the outline.")
			.Units("em")
			.Range(0.0, 0.12);
		type.Field("OutlineColor", &UITextComponent::OutlineColor, "Outline color and opacity.").Color();
		type.Field("Anchor", &UITextComponent::Anchor,
			"Viewport point the element is attached to, as a fraction from the top-left.");
		type.Field("Pivot", &UITextComponent::Pivot,
			"Point of the element's own rectangle placed at the anchor, as a fraction.");
		type.Field("Position", &UITextComponent::Position, "Offset from the anchor; +x right, +y down.").Units("px");
		type.Field("SortOrder", &UITextComponent::SortOrder, "Draw order; higher draws on top, ties in scene order.");
		type.Field("Visible", &UITextComponent::Visible, "Draws the element.");
	}

	template<>
	void DescribeType(TypeBuilder<UIImageComponent>& type)
	{
		type.Name("UIImage").Documentation("Screen-space image or solid rectangle; Transform is ignored.");
		type.Field("Texture", &UIImageComponent::Texture, "Image to draw; null draws a solid rectangle.")
			.AssetType("Texture");
		type.Field("Color", &UIImageComponent::Color, "Multiplies the image, or fills the rectangle without one.")
			.Color();
		type.Field("Size", &UIImageComponent::Size, "Width and height in reference pixels.")
			.Units("px")
			.Range(0.0, Unbounded);
		type.Field("Anchor", &UIImageComponent::Anchor,
			"Viewport point the element is attached to, as a fraction from the top-left.");
		type.Field("Pivot", &UIImageComponent::Pivot,
			"Point of the element's own rectangle placed at the anchor, as a fraction.");
		type.Field("Position", &UIImageComponent::Position, "Offset from the anchor; +x right, +y down.").Units("px");
		type.Field("SortOrder", &UIImageComponent::SortOrder, "Draw order; higher draws on top, ties in scene order.");
		type.Field("Visible", &UIImageComponent::Visible, "Draws the element.");
	}

	template<>
	void DescribeType(TypeBuilder<RigidBodyComponent>& type)
	{
		type.Name("RigidBody")
			.Documentation("Simulated body; colliders on this entity and its children give it a shape.");
		type.Field("BodyType", &RigidBodyComponent::BodyType,
				"Static never moves; Dynamic is simulated; Kinematic follows its Transform.")
			.Synonyms({ "Type", "MotionType" });
		type.Field("Mass", &RigidBodyComponent::Mass, "Mass of a dynamic body.").Units("kg").Range(0.001, 1.0e6);
		type.Field("Friction", &RigidBodyComponent::Friction, "Friction coefficient of the body's surfaces.")
			.Range(0.0, 10.0);
		type.Field(
				"Restitution", &RigidBodyComponent::Restitution, "Bounciness: 0 absorbs impacts, 1 keeps all energy.")
			.Range(0.0, 1.0);
		type.Field("LinearDamping", &RigidBodyComponent::LinearDamping, "Linear velocity damping c in dv/dt = −c·v.")
			.Range(0.0, 100.0);
		type.Field("AngularDamping", &RigidBodyComponent::AngularDamping, "Angular velocity damping c in dω/dt = −c·ω.")
			.Range(0.0, 100.0);
		type.Field("GravityFactor", &RigidBodyComponent::GravityFactor, "Multiplier on the project gravity.")
			.Range(-100.0, 100.0);
		type.Field("Layer", &RigidBodyComponent::Layer,
				"Physics layer name from ProjectSettings; no control characters (U+0000-U+001F, U+007F-U+009F).")
			.Length(1, 32);
		type.Field("LockTranslation", &RigidBodyComponent::LockTranslation,
			"Prevents motion along the world X, Y and Z axes.");
		type.Field(
			"LockRotation", &RigidBodyComponent::LockRotation, "Prevents rotation about the world X, Y and Z axes.");
		type.Field("ContinuousCollision", &RigidBodyComponent::ContinuousCollision,
			"Sweeps fast bodies so they cannot tunnel through thin geometry.");
		type.Field(
			"AllowSleeping", &RigidBodyComponent::AllowSleeping, "Lets a resting body sleep until something wakes it.");
		type.Constraint("A Dynamic body needs at least one unlocked axis.",
			{ "LockRotation", "LockTranslation", "BodyType" }, [](const RigidBodyComponent& body) {
				return body.BodyType != BodyType::Dynamic || !glm::all(body.LockTranslation)
					|| !glm::all(body.LockRotation);
			});
	}

	template<>
	void DescribeType(TypeBuilder<BoxColliderComponent>& type)
	{
		type.Name("BoxCollider").Documentation("Box collision shape.");
		type.Field("HalfExtents", &BoxColliderComponent::HalfExtents, "Half the box size along each local axis.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("Offset", &BoxColliderComponent::Offset, "Shape center relative to the entity origin.").Units("m");
		type.Field("IsTrigger", &BoxColliderComponent::IsTrigger,
			"Reports overlaps through trigger callbacks instead of colliding.");
	}

	template<>
	void DescribeType(TypeBuilder<SphereColliderComponent>& type)
	{
		type.Name("SphereCollider").Documentation("Sphere collision shape; needs uniform scale.");
		type.Field("Radius", &SphereColliderComponent::Radius, "Sphere radius.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("Offset", &SphereColliderComponent::Offset, "Shape center relative to the entity origin.")
			.Units("m");
		type.Field("IsTrigger", &SphereColliderComponent::IsTrigger,
			"Reports overlaps through trigger callbacks instead of colliding.");
	}

	template<>
	void DescribeType(TypeBuilder<CapsuleColliderComponent>& type)
	{
		type.Name("CapsuleCollider").Documentation("Capsule collision shape along local Y; needs uniform scale.");
		type.Field("Radius", &CapsuleColliderComponent::Radius, "Radius of the cylinder and its hemispherical caps.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("HalfHeight", &CapsuleColliderComponent::HalfHeight, "Half the height of the cylindrical part.")
			.Units("m")
			.Range(0.0, Unbounded);
		type.Field("Offset", &CapsuleColliderComponent::Offset, "Shape center relative to the entity origin.")
			.Units("m");
		type.Field("IsTrigger", &CapsuleColliderComponent::IsTrigger,
			"Reports overlaps through trigger callbacks instead of colliding.");
	}

	template<>
	void DescribeType(TypeBuilder<CylinderColliderComponent>& type)
	{
		type.Name("CylinderCollider")
			.Documentation("Cylinder collision shape along local Y; X and Z scale must match.");
		type.Field("Radius", &CylinderColliderComponent::Radius, "Cylinder radius.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("HalfHeight", &CylinderColliderComponent::HalfHeight, "Half the cylinder height.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field("Offset", &CylinderColliderComponent::Offset, "Shape center relative to the entity origin.")
			.Units("m");
		type.Field("IsTrigger", &CylinderColliderComponent::IsTrigger,
			"Reports overlaps through trigger callbacks instead of colliding.");
	}

	template<>
	void DescribeType(TypeBuilder<MeshColliderComponent>& type)
	{
		type.Name("MeshCollider").Documentation("Collision shape from a mesh asset.");
		type.Field("Mesh", &MeshColliderComponent::Mesh, "Mesh to collide with; null uses the MeshRenderer's mesh.")
			.AssetType("Mesh");
		type.Field("Convex", &MeshColliderComponent::Convex,
			"Uses the convex hull (at most 256 points); non-convex suits static and kinematic bodies.");
		type.Field("IsTrigger", &MeshColliderComponent::IsTrigger,
			"Reports overlaps through trigger callbacks; requires Convex.");
		type.Constraint("IsTrigger requires Convex.", { "IsTrigger", "Convex" },
			[](const MeshColliderComponent& collider) { return !collider.IsTrigger || collider.Convex; });
	}

	template<>
	void DescribeType(TypeBuilder<ScriptComponent>& type)
	{
		type.Name("Script").Documentation("Runs a Lua script class on this entity.");
		type.Field("Script", &ScriptComponent::Script, "Lua script asset; null runs nothing.").AssetType("Script");
		type.Field("Fields", &ScriptComponent::Fields,
			"Values of the script's Properties by name; undeclared names are kept.");
	}

	template<>
	void DescribeType(TypeBuilder<AudioSourceComponent>& type)
	{
		type.Name("AudioSource").Documentation("Plays an audio clip, positioned at the entity when Spatial.");
		type.Field("Clip", &AudioSourceComponent::Clip, "Audio clip to play.")
			.AssetType("AudioClip")
			.Synonyms({ "Sound" });
		type.Field("Volume", &AudioSourceComponent::Volume, "Linear gain.").Range(0.0, 4.0);
		type.Field("Pitch", &AudioSourceComponent::Pitch, "Playback speed and pitch multiplier.").Range(0.1, 4.0);
		type.Field("Loop", &AudioSourceComponent::Loop, "Restarts the clip when it ends.");
		type.Field("PlayOnStart", &AudioSourceComponent::PlayOnStart,
			"Starts playing when the entity starts in a runtime scene.");
		type.Field("Spatial", &AudioSourceComponent::Spatial,
			"Attenuates and pans by position; false plays unattenuated in 2D.");
		type.Field(
				"MinDistance", &AudioSourceComponent::MinDistance, "Distance up to which the sound is not attenuated.")
			.Units("m")
			.Range(0.0, Unbounded)
			.MinimumExclusive();
		type.Field(
				"MaxDistance", &AudioSourceComponent::MaxDistance, "Distance beyond which the sound gets no quieter.")
			.Units("m");
		type.Field("Rolloff", &AudioSourceComponent::Rolloff, "Steepness of the inverse-distance attenuation.")
			.Range(0.0, 10.0);
		type.Constraint("MaxDistance must be at least MinDistance.", { "MaxDistance", "MinDistance" },
			[](const AudioSourceComponent& source) { return source.MaxDistance >= source.MinDistance; });
	}

	template<>
	void DescribeType(TypeBuilder<AudioListenerComponent>& type)
	{
		type.Name("AudioListener")
			.Documentation(
				"Where the game hears from; the first active listener in scene order, else the primary camera.");
	}

	template<>
	void DescribeType(TypeBuilder<TagComponent>& type)
	{
		type.Name("Tag").Documentation("Labels for lookups.");
		type.Field("Tags", &TagComponent::Tags,
				"Labels found by Scene.FindAllWithTag and scene.query; unique per entity, without control characters "
				"(U+0000-U+001F, U+007F-U+009F).")
			.Length(1, 64)
			.Unique();
	}

}
