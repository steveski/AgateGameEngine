#pragma once

#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/UUID.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Every component (Arch §10.3, Design/Scene.md §3): the six core components that Scene keeps on its entities and the
// 20 serialized components of AllComponents, each a reflected aggregate whose DescribeType lives in ComponentTypes.cpp.
// Units and ranges are Arch §10.3's and are stated above each struct; every data entry path (documents, merge patches,
// Lua writes, commands) validates them before storing, and engine C++ that writes fields directly keeps them (§3.3).
// Plain data, thread-compatible: the main thread owns every instance through its Scene (Arch §6).
namespace Onyx {

	// CameraProjection, ExposureMode, Tonemapper and TextAlignment come from Onyx/Core/RenderTypes.h (Arch D30).

	// RigidBodyComponent.BodyType: how the physics simulation moves the body
	enum class BodyType : uint8_t
	{
		Static = 0, // Never moves
		Dynamic,    // Simulated
		Kinematic   // Follows its Transform
	};

	// Declared type of a script property (Arch §11.2); shared with the Script module.
	enum class ScriptFieldType : uint8_t
	{
		Unknown = 0, // Undeclared field, or a script that cannot load
		Number,
		Integer,
		Boolean,
		String,
		Vec2,
		Vec3,
		Vec4,
		Color,
		Entity, // An entity reference: a UUID, remapped by Scene::Instantiate (Design/Scene.md §7)
		Asset
	};

	// Declared type of a script field from the script's Properties (Design/Scripting.md §5.4); supplied by the Script
	// module (Phase 9). While it is empty, Script.Fields are neither type-checked nor remapped. Called on the main
	// thread; Unknown for an undeclared field or a script that cannot load.
	using ScriptFieldTypeResolver = std::function<ScriptFieldType(AssetHandle script, std::string_view field)>;

	// Core components: ID, Name, Relationship and WorldTransform are on every entity, Disabled and InactiveInHierarchy
	// only while the entity is inactive (below); documents hold them only as the entity-level keys ID, Name, Parent and
	// Active (§6.1). Only Scene adds, removes and writes them (Entity::SetName for the name), so their invariants
	// (Design/Scene.md §10) always hold.

	// Identity of an entity, unique in its scene
	struct IDComponent
	{
		UUID ID = {}; // Immutable identity; never null.
	};

	// Display name: 1-256 code points of UTF-8 without control characters (Scene::ValidateEntityName)
	struct NameComponent
	{
		std::string Name = "Entity"; // Display name; not unique.
	};

	// Place in the hierarchy; Scene::SetParent is the only mutator (Design/Scene.md §5.1)
	struct RelationshipComponent
	{
		UUID Parent = {};                // Null for roots.
		std::vector<UUID> Children = {}; // Derived; sibling order equals file order.
	};

	// Empty: EnTT stores no instance (Design/Scene.md §2); Scene::SetActive adds and removes it
	struct DisabledComponent
	{}; // Present iff the entity's own Active flag is false.

	// Derived and never serialized (Arch §10.2).
	struct WorldTransformComponent
	{
		glm::mat4 Matrix = glm::mat4(1.0f); // ParentWorld · T · R · S as of the last UpdateWorldTransforms().
	};

	// Empty; maintained by Scene over the affected subtree after every change of active state or parent (§5.2)
	struct InactiveInHierarchyComponent
	{}; // Present iff the entity or an ancestor has DisabledComponent.

	// Position, orientation and size relative to the parent.
	// Translation m; Rotation deg, Euler with R = Rz·Ry·Rx = glm::quat(glm::radians(Rotation)), stored as authored;
	// every |Scale| component >= 1e-6, negative values mirror. Always present; never removable.
	struct TransformComponent
	{
		// The smallest |Scale| component: readers reject smaller ones, decomposition and model instantiation (§8)
		// clamp to it
		static constexpr float MinimumScale = 1.0e-6f;

		glm::vec3 Translation = { 0.0f, 0.0f, 0.0f }; // Position relative to the parent.
		glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };    // Euler angles, applied about X, then Y, then Z.
		glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };       // Size factor per local axis; negative values mirror.
	};

	// Viewpoint; the first active Primary camera in scene order is the game camera.
	// VerticalFieldOfView deg in [1, 179]; OrthographicSize m, > 0; NearClip m, > 0; FarClip m, > NearClip. The
	// aspect ratio comes from the viewport.
	struct CameraComponent
	{
		CameraProjection Projection = CameraProjection::Perspective; // Perspective or orthographic projection.
		float VerticalFieldOfView = 60.0f;                           // Vertical angle seen by a perspective camera.
		float OrthographicSize = 10.0f; // Full height of the view volume of an orthographic camera.
		float NearClip = 0.1f;          // Distance to the near clipping plane.
		float FarClip = 1000.0f;        // Distance to the far clipping plane; greater than NearClip.
		bool Primary = true;            // Candidate for the game camera.
	};

	// Draws a mesh with per-submesh materials.
	// Mesh is a Mesh asset and Materials are Material assets: Materials[i] overrides submesh i, else the mesh's own
	// material, else Builtin/Materials/Default. Tint is an sRGB color with alpha (Arch D15), channels in [0, 1].
	struct MeshRendererComponent
	{
		AssetHandle Mesh = {};                   // Mesh to draw; null draws nothing.
		std::vector<AssetHandle> Materials = {}; // Material per submesh; a missing or null entry uses the mesh's own.
		glm::vec4 Tint = { 1.0f, 1.0f, 1.0f, 1.0f }; // Multiplies base color and alpha of this instance.
		bool CastShadows = true;                     // Renders into shadow maps.
		bool ReceiveShadows = true;                  // Receives shadows from other objects.
		bool Visible = true;                         // Draws the mesh; false hides it without deactivating the entity.
	};

	// Sun-like light shining along the entity's −Z axis.
	// Color sRGB; Intensity lux in [0, 1e6]; ShadowDistance m in [1, 2000]; ShadowDepthBias slope-scaled in [0, 10];
	// ShadowNormalBias shadow texels in [0, 10]. At most 4 per view; the first with CastShadows gets the cascades.
	struct DirectionalLightComponent
	{
		glm::vec3 Color = { 1.0f, 1.0f, 1.0f }; // Light color.
		float Intensity = 100000.0f;            // Illuminance on surfaces facing the light.
		bool CastShadows = true;       // Casts cascaded shadows; only the first such light in scene order does.
		float ShadowDistance = 100.0f; // Distance from the camera covered by the shadow cascades.
		float ShadowDepthBias = 2.0f;  // Slope-scaled depth bias against shadow acne.
		float ShadowNormalBias = 1.0f; // Offset of shadow lookups along the surface normal.
	};

	// Light emitted equally in all directions from the entity's position.
	// Color sRGB; Intensity cd in [0, 1e7]; Range m, > 0. No shadows in v1.
	struct PointLightComponent
	{
		glm::vec3 Color = { 1.0f, 1.0f, 1.0f }; // Light color.
		float Intensity = 1000.0f;              // Luminous intensity.
		float Range = 10.0f;                    // Distance at which the light's influence ends.
	};

	// Cone of light shining along the entity's −Z axis.
	// Color sRGB; Intensity cd in [0, 1e7]; Range m, > 0; cone half-angles deg with 0 <= InnerConeAngle <
	// OuterConeAngle <= 89; ShadowDepthBias and ShadowNormalBias as DirectionalLightComponent's. At most 16 shadowed
	// spot lights per view.
	struct SpotLightComponent
	{
		glm::vec3 Color = { 1.0f, 1.0f, 1.0f }; // Light color.
		float Intensity = 1000.0f;              // Luminous intensity inside the inner cone.
		float Range = 10.0f;                    // Distance at which the light's influence ends.
		float InnerConeAngle = 30.0f;           // Half-angle of the full-intensity cone.
		float OuterConeAngle = 45.0f;           // Half-angle at which the light has faded out.
		bool CastShadows = false;               // Renders a shadow map for this light.
		float ShadowDepthBias = 2.0f;           // Slope-scaled depth bias against shadow acne.
		float ShadowNormalBias = 1.0f;          // Offset of shadow lookups along the surface normal.
	};

	// Sky and image-based lighting; the first active one in scene order is used.
	// EnvironmentMap is an Environment asset; Intensity cd/m² in [0, 1e6]; Rotation deg about +Y; BackgroundColor and
	// AmbientColor sRGB. Without an active one, the renderer uses these defaults.
	struct EnvironmentComponent
	{
		// Sky and lighting source; null uses AmbientColor.
		AssetHandle EnvironmentMap = BuiltinAssets::StudioEnvironment;
		float Intensity = 30000.0f;                          // Luminance of the environment.
		float Rotation = 0.0f;                               // Rotation of the environment about +Y.
		bool ShowSkybox = true;                              // Draws the environment as the background.
		glm::vec3 BackgroundColor = { 0.05f, 0.05f, 0.05f }; // Background when the skybox is hidden; ignores exposure.
		glm::vec3 AmbientColor = { 0.5f, 0.5f, 0.5f };       // Constant ambient light when EnvironmentMap is null.
	};

	// Exposure, tonemapping, bloom and ambient occlusion of every view; the first active one in scene order is used.
	// EV100 in [−10, 25]; ExposureCompensation EV in [−10, 10]; AutoExposureMinEV100 <= AutoExposureMaxEV100, both in
	// [−10, 25]; BloomIntensity in [0, 1]; AmbientOcclusionRadius m in [0.05, 5]. Without an active one, the renderer
	// uses these defaults.
	struct PostProcessComponent
	{
		Onyx::ExposureMode ExposureMode = Onyx::ExposureMode::Manual; // Fixed exposure or automatic adaptation.
		float EV100 = 15.0f;                // Exposure value of manual exposure; higher is darker.
		float ExposureCompensation = 0.0f;  // Exposure offset in stops; positive values brighten.
		float AutoExposureMinEV100 = 5.0f;  // Lowest exposure value automatic exposure may choose.
		float AutoExposureMaxEV100 = 17.0f; // Highest exposure value automatic exposure may choose.
		Onyx::Tonemapper Tonemapper = Onyx::Tonemapper::PBRNeutral; // Curve that maps HDR values to the display.
		float BloomIntensity = 0.04f;                               // Strength of the glow around bright areas.
		bool AmbientOcclusion = true;                               // Darkens creases and contact areas.
		float AmbientOcclusionRadius = 0.5f;                        // World-space radius of the occlusion search.
	};

	// Screen-space text; Transform is ignored.
	// Text is UTF-8 without control characters other than \n; Font is a Font asset; FontSize reference pixels in
	// [1, 1000]; Color and OutlineColor sRGB with alpha; OutlineWidth em in [0, 0.12]. Layout (also UIImageComponent):
	// pixels = reference pixels × viewport height / ProjectSettings UI.ReferenceHeight; Anchor and Pivot are fractions;
	// elements draw sorted by (SortOrder, scene order).
	struct UITextComponent
	{
		// Text to draw; \n starts a new line, and no other control character (U+0000-U+001F, U+007F-U+009F) is allowed.
		std::string Text = {};
		AssetHandle Font = BuiltinAssets::DefaultFont;       // Font used to render the text.
		float FontSize = 32.0f;                              // Em size in reference pixels.
		glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f };        // Text color and opacity.
		TextAlignment Alignment = TextAlignment::Left;       // Horizontal alignment of the lines.
		float OutlineWidth = 0.0f;                           // Outline thickness; 0 disables the outline.
		glm::vec4 OutlineColor = { 0.0f, 0.0f, 0.0f, 1.0f }; // Outline color and opacity.

		// Viewport point the element is attached to, as a fraction from the top-left.
		glm::vec2 Anchor = { 0.0f, 0.0f };
		glm::vec2 Pivot = { 0.0f, 0.0f }; // Point of the element's own rectangle placed at the anchor, as a fraction.
		glm::vec2 Position = { 0.0f, 0.0f }; // Offset from the anchor; +x right, +y down.
		int32_t SortOrder = 0;               // Draw order; higher draws on top, ties in scene order.
		bool Visible = true;                 // Draws the element.
	};

	// Screen-space image or solid rectangle; Transform is ignored.
	// Texture is a Texture asset; Color sRGB with alpha; Size reference pixels, >= 0; layout as UITextComponent's.
	struct UIImageComponent
	{
		AssetHandle Texture = {};                     // Image to draw; null draws a solid rectangle.
		glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f }; // Multiplies the image, or fills the rectangle without one.
		glm::vec2 Size = { 100.0f, 100.0f };          // Width and height in reference pixels.

		// Viewport point the element is attached to, as a fraction from the top-left.
		glm::vec2 Anchor = { 0.0f, 0.0f };
		glm::vec2 Pivot = { 0.0f, 0.0f }; // Point of the element's own rectangle placed at the anchor, as a fraction.
		glm::vec2 Position = { 0.0f, 0.0f }; // Offset from the anchor; +x right, +y down.
		int32_t SortOrder = 0;               // Draw order; higher draws on top, ties in scene order.
		bool Visible = true;                 // Draws the element.
	};

	// Simulated body; colliders on this entity and its children give it a shape.
	// Mass kg in [0.001, 1e6]; Friction in [0, 10]; Restitution in [0, 1]; LinearDamping and AngularDamping in
	// [0, 100]; GravityFactor in [−100, 100]; Layer names a layer of ProjectSettings Physics.Layers; the locks are
	// world axes and apply to Dynamic bodies only, and a Dynamic body keeps at least one free axis.
	struct RigidBodyComponent
	{
		// Static never moves; Dynamic is simulated; Kinematic follows its Transform.
		Onyx::BodyType BodyType = Onyx::BodyType::Dynamic;
		float Mass = 1.0f;            // Mass of a dynamic body.
		float Friction = 0.5f;        // Friction coefficient of the body's surfaces.
		float Restitution = 0.0f;     // Bounciness: 0 absorbs impacts, 1 keeps all energy.
		float LinearDamping = 0.05f;  // Linear velocity damping c in dv/dt = −c·v.
		float AngularDamping = 0.05f; // Angular velocity damping c in dω/dt = −c·ω.
		float GravityFactor = 1.0f;   // Multiplier on the project gravity.
		// Physics layer name from ProjectSettings; no control characters (U+0000-U+001F, U+007F-U+009F).
		std::string Layer = "Default";
		glm::bvec3 LockTranslation = { false, false, false }; // Prevents motion along the world X, Y and Z axes.
		glm::bvec3 LockRotation = { false, false, false };    // Prevents rotation about the world X, Y and Z axes.
		bool ContinuousCollision = false; // Sweeps fast bodies so they cannot tunnel through thin geometry.
		bool AllowSleeping = true;        // Lets a resting body sleep until something wakes it.
	};

	// Box collision shape.
	// HalfExtents m, > 0; Offset m. At most one collider component per entity (Arch §10.4).
	struct BoxColliderComponent
	{
		glm::vec3 HalfExtents = { 0.5f, 0.5f, 0.5f }; // Half the box size along each local axis.

		glm::vec3 Offset = { 0.0f, 0.0f, 0.0f }; // Shape center relative to the entity origin.
		bool IsTrigger = false;                  // Reports overlaps through trigger callbacks instead of colliding.
	};

	// Sphere collision shape; needs uniform scale.
	// Radius m, > 0; Offset m; non-uniform scale warns once (Sim §1.4).
	struct SphereColliderComponent
	{
		float Radius = 0.5f; // Sphere radius.

		glm::vec3 Offset = { 0.0f, 0.0f, 0.0f }; // Shape center relative to the entity origin.
		bool IsTrigger = false;                  // Reports overlaps through trigger callbacks instead of colliding.
	};

	// Capsule collision shape along local Y; needs uniform scale.
	// Radius m, > 0; HalfHeight m, >= 0, where 0 makes a sphere; Offset m.
	struct CapsuleColliderComponent
	{
		float Radius = 0.5f;     // Radius of the cylinder and its hemispherical caps.
		float HalfHeight = 0.5f; // Half the height of the cylindrical part.

		glm::vec3 Offset = { 0.0f, 0.0f, 0.0f }; // Shape center relative to the entity origin.
		bool IsTrigger = false;                  // Reports overlaps through trigger callbacks instead of colliding.
	};

	// Cylinder collision shape along local Y; X and Z scale must match.
	// Radius m, > 0; HalfHeight m, > 0; Offset m.
	struct CylinderColliderComponent
	{
		float Radius = 0.5f;     // Cylinder radius.
		float HalfHeight = 0.5f; // Half the cylinder height.

		glm::vec3 Offset = { 0.0f, 0.0f, 0.0f }; // Shape center relative to the entity origin.
		bool IsTrigger = false;                  // Reports overlaps through trigger callbacks instead of colliding.
	};

	// Collision shape from a mesh asset.
	// Mesh is a Mesh asset; IsTrigger requires Convex; a non-convex collider in a Dynamic body is treated as convex
	// with a warning.
	struct MeshColliderComponent
	{
		AssetHandle Mesh = {}; // Mesh to collide with; null uses the MeshRenderer's mesh.
		bool Convex = false; // Uses the convex hull (at most 256 points); non-convex suits static and kinematic bodies.
		bool IsTrigger = false; // Reports overlaps through trigger callbacks; requires Convex.
	};

	// Runs a Lua script class on this entity.
	// Script is a Script asset; each Fields value is null, a boolean, a finite number, a string or an array of 2-4
	// finite numbers, typed by the script's Properties (Design/Scripting.md §5.2); unknown names are kept with a
	// warning.
	struct ScriptComponent
	{
		AssetHandle Script = {};      // Lua script asset; null runs nothing.
		JSON Fields = JSON::object(); // Values of the script's Properties by name; undeclared names are kept.
	};

	// Plays an audio clip, positioned at the entity when Spatial.
	// Clip is an AudioClip asset; Volume linear gain in [0, 4]; Pitch in [0.1, 4]; MinDistance m, > 0; MaxDistance m,
	// >= MinDistance; Rolloff in [0, 10]; inverse-distance-clamped attenuation.
	struct AudioSourceComponent
	{
		AssetHandle Clip = {};     // Audio clip to play.
		float Volume = 1.0f;       // Linear gain.
		float Pitch = 1.0f;        // Playback speed and pitch multiplier.
		bool Loop = false;         // Restarts the clip when it ends.
		bool PlayOnStart = false;  // Starts playing when the entity starts in a runtime scene.
		bool Spatial = true;       // Attenuates and pans by position; false plays unattenuated in 2D.
		float MinDistance = 1.0f;  // Distance up to which the sound is not attenuated.
		float MaxDistance = 50.0f; // Distance beyond which the sound gets no quieter.
		float Rolloff = 1.0f;      // Steepness of the inverse-distance attenuation.
	};

	// Where the game hears from; the first active listener in scene order, else the primary camera.
	// Empty: EnTT stores no instance, so Entity::HasComponent tests it and GetComponent does not compile (§2).
	struct AudioListenerComponent
	{};

	// Labels for lookups.
	// Each tag is 1-64 code points of UTF-8 without control characters (Scene::ValidateTag).
	struct TagComponent
	{
		// Labels found by Scene.FindAllWithTag and scene.query; unique per entity, without control characters
		// (U+0000-U+001F, U+007F-U+009F).
		std::vector<std::string> Tags = {};
	};

	// A compile-time list of component types
	template<typename... Component>
	struct ComponentList
	{};

	// Every serialized component, in Arch §10.3 order. A new component = struct + DescribeType + entry here.
	using AllComponents = ComponentList<TransformComponent, CameraComponent, MeshRendererComponent,
		DirectionalLightComponent, PointLightComponent, SpotLightComponent, EnvironmentComponent, PostProcessComponent,
		UITextComponent, UIImageComponent, RigidBodyComponent, BoxColliderComponent, SphereColliderComponent,
		CapsuleColliderComponent, CylinderColliderComponent, MeshColliderComponent, ScriptComponent,
		AudioSourceComponent, AudioListenerComponent, TagComponent>;

	// The core components, which only Scene adds, removes and maintains: ID, Name, Relationship and WorldTransform on
	// every entity it creates, Disabled and InactiveInHierarchy while the entity is inactive. Never in documents as
	// components, never added or removed through Entity.
	using CoreComponents = ComponentList<IDComponent, NameComponent, RelationshipComponent, DisabledComponent,
		WorldTransformComponent, InactiveInHierarchyComponent>;

	// The collider components, of which an entity holds at most one (Arch §10.4)
	using ColliderComponents = ComponentList<BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent,
		CylinderColliderComponent, MeshColliderComponent>;

	// Whether T is one of the components of the list
	template<typename T, typename... Component>
	constexpr bool ContainsComponent(ComponentList<Component...>)
	{
		return (std::is_same_v<T, Component> || ...);
	}

	// The number of components in the list
	template<typename... Component>
	constexpr size_t GetComponentCount(ComponentList<Component...>)
	{
		return sizeof...(Component);
	}

	// The position of T in the list, or the list's size when T is not in it
	template<typename T, typename... Component>
	constexpr size_t GetComponentIndex(ComponentList<Component...>)
	{
		constexpr std::array<bool, sizeof...(Component)> Matches = { std::is_same_v<T, Component>... };
		for (size_t index = 0; index < Matches.size(); index++)
		{
			if (Matches[index])
				return index;
		}
		return Matches.size();
	}

	// Whether an Entity may hold T: a component of AllComponents or of CoreComponents
	template<typename T>
	constexpr bool IsSceneComponent()
	{
		return ContainsComponent<T>(AllComponents{}) || ContainsComponent<T>(CoreComponents{});
	}

	// Reflection of every serialized component (Design/Scene.md §3.5), defined in ComponentTypes.cpp. The Core enums
	// that components use take Core's own GetEnumNames (Core/RenderTypes.h).
	template<>
	void DescribeType(TypeBuilder<TransformComponent>& type);
	template<>
	void DescribeType(TypeBuilder<CameraComponent>& type);
	template<>
	void DescribeType(TypeBuilder<MeshRendererComponent>& type);
	template<>
	void DescribeType(TypeBuilder<DirectionalLightComponent>& type);
	template<>
	void DescribeType(TypeBuilder<PointLightComponent>& type);
	template<>
	void DescribeType(TypeBuilder<SpotLightComponent>& type);
	template<>
	void DescribeType(TypeBuilder<EnvironmentComponent>& type);
	template<>
	void DescribeType(TypeBuilder<PostProcessComponent>& type);
	template<>
	void DescribeType(TypeBuilder<UITextComponent>& type);
	template<>
	void DescribeType(TypeBuilder<UIImageComponent>& type);
	template<>
	void DescribeType(TypeBuilder<RigidBodyComponent>& type);
	template<>
	void DescribeType(TypeBuilder<BoxColliderComponent>& type);
	template<>
	void DescribeType(TypeBuilder<SphereColliderComponent>& type);
	template<>
	void DescribeType(TypeBuilder<CapsuleColliderComponent>& type);
	template<>
	void DescribeType(TypeBuilder<CylinderColliderComponent>& type);
	template<>
	void DescribeType(TypeBuilder<MeshColliderComponent>& type);
	template<>
	void DescribeType(TypeBuilder<ScriptComponent>& type);
	template<>
	void DescribeType(TypeBuilder<AudioSourceComponent>& type);
	template<>
	void DescribeType(TypeBuilder<AudioListenerComponent>& type);
	template<>
	void DescribeType(TypeBuilder<TagComponent>& type);

	// The enumerator names, index = value (Core.md §2.6): the JSON and Lua names
	template<>
	std::span<const std::string_view> GetEnumNames<BodyType>();
	template<>
	std::span<const std::string_view> GetEnumNames<ScriptFieldType>();

}
