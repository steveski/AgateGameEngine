#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Records component additions and removals, one line each
		class ComponentObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnEntitiesDestroying(std::span<const Entity>) override {}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + std::string(component.Name));
			}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
		private:
			std::vector<std::string> m_Events;
		};

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		// Whether diagnostics hold an entry at pointer; never throws, so a CHECK may call it
		bool HasDiagnosticAt(const std::vector<Error>& diagnostics, std::string_view pointer)
		{
			for (const Error& diagnostic : diagnostics)
			{
				if (diagnostic.Pointer == pointer)
					return true;
			}
			return false;
		}

		// Whether diagnostics hold an entry at pointer with code; never throws
		bool HasDiagnosticAt(const std::vector<Error>& diagnostics, std::string_view pointer, ErrorCode code)
		{
			for (const Error& diagnostic : diagnostics)
			{
				if (diagnostic.Pointer == pointer && diagnostic.Code == code)
					return true;
			}
			return false;
		}

		// Destroys the entity whose component it hears being removed, as a runtime callback may (Scene.md section 5.3)
		class DestroyingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor& component) override
			{
				m_Added.emplace_back(component.Name);
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				m_DestroyedCount += entities.size();
			}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor&) override
			{
				entity.GetScene()->DestroyEntity(entity);
			}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity>) override {}

			const std::vector<std::string>& GetAdded() const { return m_Added; }
			size_t GetDestroyedCount() const { return m_DestroyedCount; }
		private:
			std::vector<std::string> m_Added;
			size_t m_DestroyedCount = 0;
		};

		void RequireOk(const Result<void>& result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
		}

		constexpr AssetHandle CrateModel = AssetHandle(0x7a1e000000000001);
		constexpr AssetHandle HullMesh = AssetHandle(0x7a1e000000000002);
		constexpr AssetHandle WoodMaterial = AssetHandle(0x7a1e000000000003);
		constexpr AssetHandle GridTexture = AssetHandle(0x7a1e000000000004);
		constexpr AssetHandle PlayerScript = AssetHandle(0x7a1e000000000005);

		// The built-ins, Assets/Models/Crate.glb with the mesh Hull and the material Wood, Assets/Textures/Grid.png and
		// Assets/Scripts/Player.lua
		void RegisterTestAssets(AssetRegistry& registry)
		{
			BuiltinAssets::Register(registry);
			RequireOk(registry.Add(AssetMetadata{ .Handle = CrateModel,
				.Type = AssetType::Model,
				.Path = "Assets/Models/Crate.glb",
				.Settings = GetDefaultImportSettings(AssetType::Model) }));
			RequireOk(registry.Add(AssetMetadata{ .Handle = HullMesh,
				.Type = AssetType::Mesh,
				.Path = "Assets/Models/Crate.glb",
				.Parent = CrateModel,
				.SubAssetIndex = 0,
				.Name = "Hull" }));
			RequireOk(registry.Add(AssetMetadata{ .Handle = WoodMaterial,
				.Type = AssetType::Material,
				.Path = "Assets/Models/Crate.glb",
				.Parent = CrateModel,
				.SubAssetIndex = 0,
				.Name = "Wood" }));
			RequireOk(registry.Add(AssetMetadata{ .Handle = GridTexture,
				.Type = AssetType::Texture,
				.Path = "Assets/Textures/Grid.png",
				.Settings = GetDefaultImportSettings(AssetType::Texture) }));
			RequireOk(registry.Add(AssetMetadata{
				.Handle = PlayerScript, .Type = AssetType::Script, .Path = "Assets/Scripts/Player.lua" }));
		}

		// The Properties that Assets/Scripts/Player.lua declares (Design/Scripting.md section 5.2); every other script
		// and name is Unknown
		ScriptFieldType ResolvePlayerField(AssetHandle script, std::string_view field)
		{
			static constexpr std::array<std::pair<std::string_view, ScriptFieldType>, 10> Properties = { {
				{ "Ammo", ScriptFieldType::Integer },
				{ "Bounds", ScriptFieldType::Vec4 },
				{ "Glow", ScriptFieldType::Color },
				{ "Greeting", ScriptFieldType::String },
				{ "Homing", ScriptFieldType::Boolean },
				{ "Offset", ScriptFieldType::Vec2 },
				{ "Prefab", ScriptFieldType::Asset },
				{ "Speed", ScriptFieldType::Number },
				{ "Spin", ScriptFieldType::Vec3 },
				{ "Target", ScriptFieldType::Entity },
			} };
			if (script != PlayerScript)
				return ScriptFieldType::Unknown;
			for (const auto& [name, type] : Properties)
			{
				if (name == field)
					return type;
			}
			return ScriptFieldType::Unknown;
		}

		// {"Script": script, "Fields": {name: value}}, a whole Script component
		JSON MakeScriptObject(AssetHandle script, std::string_view name, const JSON& value)
		{
			JSON fields = JSON::object();
			fields[std::string(name)] = value;
			JSON object = JSON::object();
			object["Fields"] = std::move(fields);
			object["Script"] = script.IsValid() ? JSON(script.ToString()) : JSON();
			return object;
		}

		// One Script.Fields value, as JSON text, and whether the rule under test accepts it
		struct ScriptFieldCase
		{
			std::string_view Name;
			std::string_view Value;
			bool IsAccepted;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ComponentRegistry: Transform cannot be removed and a second collider is rejected")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity entity = scene.CreateEntity("Crate", generator.Next());

			const ComponentDescriptor& transform = ComponentRegistry::Get<TransformComponent>();
			CHECK(transform.Name == "Transform");
			CHECK_FALSE(transform.Removable);
			const Result<void> removed = transform.Remove(entity);
			REQUIRE_FALSE(removed.IsOk());
			CHECK(removed.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(entity.HasComponent<TransformComponent>());

			const ComponentDescriptor& box = ComponentRegistry::Get<BoxColliderComponent>();
			const ComponentDescriptor& sphere = ComponentRegistry::Get<SphereColliderComponent>();
			CHECK(box.IsCollider);
			CHECK(sphere.IsCollider);
			CHECK_FALSE(transform.IsCollider);
			const Result<void> firstCollider = box.Add(entity);
			REQUIRE(firstCollider.IsOk());
			const Result<void> secondCollider = sphere.Add(entity);
			REQUIRE_FALSE(secondCollider.IsOk());
			CHECK(secondCollider.GetError().Code == ErrorCode::InvalidArgument);
			CHECK_FALSE(entity.HasComponent<SphereColliderComponent>());
			const Result<void> again = box.Add(entity);
			REQUIRE_FALSE(again.IsOk());
			CHECK(again.GetError().Code == ErrorCode::InvalidArgument);

			// The read path reports the second collider at its pointer
			SceneReadContext context;
			const bool isStored = sphere.FromJSON(entity, JSON::object(), "/Components/SphereCollider", context);
			CHECK_FALSE(isStored);
			REQUIRE(context.Diagnostics.Errors.size() == 1);
			CHECK(context.Diagnostics.Errors[0].Pointer == "/Components/SphereCollider");
			CHECK_FALSE(entity.HasComponent<SphereColliderComponent>());

			// Removing an absent component through a descriptor is a no-op, like an RFC 7396 null
			const Result<void> absentRemoved = sphere.Remove(entity);
			CHECK(absentRemoved.IsOk());
			const Result<void> boxRemoved = box.Remove(entity);
			CHECK(boxRemoved.IsOk());
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());

			// The first active one wins only for Environment, PostProcess and AudioListener
			CHECK(ComponentRegistry::Get<EnvironmentComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Get<PostProcessComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Get<AudioListenerComponent>().FirstActiveWins);
			CHECK_FALSE(ComponentRegistry::Get<CameraComponent>().FirstActiveWins);
			CHECK(ComponentRegistry::Find("RigidBody") == &ComponentRegistry::Get<RigidBodyComponent>());
			CHECK(ComponentRegistry::Find("Rigidbody") == nullptr);
		}

		TEST_CASE("ComponentRegistry: ApplyComponentsPatch swaps collider types and is all-or-nothing")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<BoxColliderComponent>(glm::vec3(1.0f, 2.0f, 3.0f));
			entity.AddComponent<CameraComponent>();
			ComponentObserver observer;
			scene.SetObserver(&observer);

			// Removals apply before additions, so one patch swaps the collider type
			const JSON swapPatch = ParseDocument(R"({"BoxCollider": null, "SphereCollider": {"Radius": 2}})");
			SceneReadContext swap;
			const bool isSwapped = ComponentRegistry::ApplyComponentsPatch(entity, swapPatch, "/Components", swap);
			REQUIRE(isSwapped);
			CHECK(swap.Diagnostics.Errors.empty());
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());
			CHECK(entity.GetComponent<SphereColliderComponent>().Radius == 2.0f);
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Removing Crate BoxCollider", "Added Crate SphereCollider" });

			// A merge patch of a present component: null resets a field, the rest stays
			entity.GetComponent<CameraComponent>().NearClip = 0.5f;
			const JSON mergePatch = ParseDocument(R"({"Camera": {"FarClip": 2000, "NearClip": null}})");
			SceneReadContext merge;
			const bool isMerged = ComponentRegistry::ApplyComponentsPatch(entity, mergePatch, "/Components", merge);
			REQUIRE(isMerged);
			CHECK(entity.GetComponent<CameraComponent>().FarClip == 2000.0f);
			CHECK(entity.GetComponent<CameraComponent>().NearClip == 0.1f);
			CHECK(observer.TakeEvents().empty());

			// One invalid part rejects the whole patch: nothing changes and the observer hears nothing
			const JSON invalidPatch =
				ParseDocument(R"({"Camera": {"FarClip": 3000}, "PointLight": {"Range": -1}, "SphereCollider": null})");
			SceneReadContext invalid;
			const bool isInvalidApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, invalidPatch, "/Components", invalid);
			CHECK_FALSE(isInvalidApplied);
			REQUIRE(invalid.Diagnostics.Errors.size() == 1);
			CHECK(invalid.Diagnostics.Errors[0].Pointer == "/Components/PointLight/Range");
			CHECK(entity.GetComponent<CameraComponent>().FarClip == 2000.0f);
			CHECK_FALSE(entity.HasComponent<PointLightComponent>());
			CHECK(entity.HasComponent<SphereColliderComponent>());
			CHECK(observer.TakeEvents().empty());

			// Transform is never removed, and an unknown component fails with a suggestion (Core.md C8: within an
			// optimal-string-alignment distance of 2, so the transposed "PointLigth" finds PointLight)
			const JSON transformPatch = ParseDocument(R"({"Transform": null})");
			SceneReadContext transform;
			const bool isTransformRemoved =
				ComponentRegistry::ApplyComponentsPatch(entity, transformPatch, "/Components", transform);
			CHECK_FALSE(isTransformRemoved);
			REQUIRE(transform.Diagnostics.Errors.size() == 1);
			CHECK(transform.Diagnostics.Errors[0].Pointer == "/Components/Transform");
			const JSON unknownPatch = ParseDocument(R"({"PointLigth": {}})");
			SceneReadContext unknown;
			const bool isUnknownApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, unknownPatch, "/Components", unknown);
			CHECK_FALSE(isUnknownApplied);
			REQUIRE(unknown.Diagnostics.Errors.size() == 1);
			CHECK(unknown.Diagnostics.Errors[0].Pointer == "/Components/PointLigth");
			CHECK(unknown.Diagnostics.Errors[0].Message.find("did you mean 'PointLight'?") != std::string::npos);
			CHECK(entity.HasComponent<TransformComponent>());

			scene.SetObserver(nullptr);
		}

		TEST_CASE("ComponentRegistry: with InvalidArgument a patch reports NotFound only for the handles it sets")
		{
			// Commands read with InvalidArgument (Scene.md section 4): a well-formed handle that names no registered
			// asset is NotFound only where the patch supplies it, so a handle that the component already held keeps its
			// warning and never fails an unrelated patch
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			constexpr AssetHandle HeldMesh = AssetHandle(0x6d6d6d6d6d6d6d6d);
			entity.AddComponent<MeshRendererComponent>().Mesh = HeldMesh;
			const auto makeContext = [&registry](ErrorCode code) {
				SceneReadContext context;
				context.Assets = &registry;
				context.Code = code;
				return context;
			};
			constexpr std::string_view MeshPointer = "/Components/MeshRenderer/Mesh";

			// A patch that sets another field applies, and the held handle only warns
			const JSON tintPatch = ParseDocument(R"({"MeshRenderer": {"Tint": [1, 0, 0, 1]}})");
			SceneReadContext tint = makeContext(ErrorCode::InvalidArgument);
			const bool isTinted = ComponentRegistry::ApplyComponentsPatch(entity, tintPatch, "/Components", tint);
			REQUIRE(isTinted);
			CHECK(tint.Diagnostics.Errors.empty());
			CHECK(HasDiagnosticAt(tint.Diagnostics.Warnings, MeshPointer));
			CHECK(entity.GetComponent<MeshRendererComponent>().Tint == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HeldMesh);

			// A patch that sets an unknown handle fails with NotFound at its pointer and changes nothing
			const JSON meshPatch = ParseDocument(R"({"MeshRenderer": {"Mesh": "0123456789abcdef"}})");
			SceneReadContext mesh = makeContext(ErrorCode::InvalidArgument);
			const bool isMeshSet = ComponentRegistry::ApplyComponentsPatch(entity, meshPatch, "/Components", mesh);
			CHECK_FALSE(isMeshSet);
			REQUIRE(mesh.Diagnostics.Errors.size() == 1);
			CHECK(mesh.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(mesh.Diagnostics.Errors[0].Pointer == MeshPointer);
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HeldMesh);

			// A component that the patch adds supplies every reference it holds
			const JSON clipPatch = ParseDocument(R"({"AudioSource": {"Clip": "0123456789abcdef"}})");
			SceneReadContext clip = makeContext(ErrorCode::InvalidArgument);
			const bool isClipAdded = ComponentRegistry::ApplyComponentsPatch(entity, clipPatch, "/Components", clip);
			CHECK_FALSE(isClipAdded);
			REQUIRE(clip.Diagnostics.Errors.size() == 1);
			CHECK(clip.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(clip.Diagnostics.Errors[0].Pointer == "/Components/AudioSource/Clip");
			CHECK_FALSE(entity.HasComponent<AudioSourceComponent>());

			// A path that names no registered asset is NotFound under either code
			const JSON pathPatch =
				ParseDocument(R"({"MeshRenderer": {"Mesh": "Assets/Models/Missing.gltf/Mesh/Hull"}})");
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				SceneReadContext path = makeContext(code);
				const bool isPathSet = ComponentRegistry::ApplyComponentsPatch(entity, pathPatch, "/Components", path);
				CHECK_FALSE(isPathSet);
				REQUIRE(path.Diagnostics.Errors.size() == 1);
				CHECK(path.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			}

			// With ParseError, the code of documents and undo restores, the unknown handle is kept with a warning
			SceneReadContext restore = makeContext(ErrorCode::ParseError);
			const bool isRestored = ComponentRegistry::ApplyComponentsPatch(entity, meshPatch, "/Components", restore);
			REQUIRE(isRestored);
			CHECK(restore.Diagnostics.Errors.empty());
			CHECK(HasDiagnosticAt(restore.Diagnostics.Warnings, MeshPointer));
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == AssetHandle(0x0123456789abcdef));

			// Validate reports an unknown handle as NotFound whatever the code
			SceneReadContext validation = makeContext(ErrorCode::ParseError);
			ComponentRegistry::Validate(entity, validation);
			REQUIRE(validation.Diagnostics.Errors.size() == 1);
			CHECK(validation.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(validation.Diagnostics.Errors[0].Pointer == MeshPointer);
		}

		TEST_CASE(
			"ComponentRegistry: ApplyMergePatch resets null fields, merges Script.Fields by key and replaces arrays")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Turret", generator.Next());
			entity.AddComponent<PointLightComponent>(
				PointLightComponent{ .Color = { 0.25f, 0.5f, 1.0f }, .Intensity = 2500.0f, .Range = 12.5f });
			entity.AddComponent<MeshRendererComponent>(MeshRendererComponent{ .Mesh = BuiltinAssets::SphereMesh,
				.Materials = { BuiltinAssets::RedMaterial, BuiltinAssets::GreenMaterial } });
			entity.AddComponent<ScriptComponent>(ScriptComponent{
				.Script = PlayerScript, .Fields = ParseDocument(R"({"Ammo": 12, "Greeting": "Hi"})") });
			entity.AddComponent<TagComponent>(TagComponent{ .Tags = { "Enemy", "Boss" } });
			ComponentObserver observer;
			scene.SetObserver(&observer);
			SceneReadContext context;

			// null resets a field to its default; the fields that the patch leaves out keep their values
			const JSON lightPatch = ParseDocument(R"({"Intensity": 100, "Range": null})");
			const bool isLightPatched = ComponentRegistry::Get<PointLightComponent>().ApplyMergePatch(
				entity, lightPatch, "/Components/PointLight", context);
			REQUIRE(isLightPatched);
			const PointLightComponent& light = entity.GetComponent<PointLightComponent>();
			CHECK(light.Range == PointLightComponent{}.Range);
			CHECK(light.Intensity == 100.0f);
			CHECK(light.Color == glm::vec3(0.25f, 0.5f, 1.0f));

			// Script.Fields merges by key: a value replaces, null removes the name, a new name joins
			const JSON scriptPatch = ParseDocument(R"({"Fields": {"Ammo": 6, "Greeting": null, "Homing": true}})");
			const bool isScriptPatched = ComponentRegistry::Get<ScriptComponent>().ApplyMergePatch(
				entity, scriptPatch, "/Components/Script", context);
			REQUIRE(isScriptPatched);
			const JSON mergedFields = ParseDocument(R"({"Ammo": 6, "Homing": true})");
			CHECK(entity.GetComponent<ScriptComponent>().Fields == mergedFields);
			CHECK(entity.GetComponent<ScriptComponent>().Script == PlayerScript);

			// Arrays are replaced whole, never merged by index
			const JSON materialsPatch = ParseDocument(R"({"Materials": ["0000000000000016"]})");
			const bool isMaterialsPatched = ComponentRegistry::Get<MeshRendererComponent>().ApplyMergePatch(
				entity, materialsPatch, "/Components/MeshRenderer", context);
			REQUIRE(isMaterialsPatched);
			CHECK(entity.GetComponent<MeshRendererComponent>().Materials
				== std::vector<AssetHandle>{ BuiltinAssets::BlueMaterial });
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == BuiltinAssets::SphereMesh);
			const JSON tagsPatch = ParseDocument(R"({"Tags": ["Pickup"]})");
			const bool isTagged =
				ComponentRegistry::Get<TagComponent>().ApplyMergePatch(entity, tagsPatch, "/Components/Tag", context);
			REQUIRE(isTagged);
			CHECK(entity.GetComponent<TagComponent>().Tags == std::vector<std::string>{ "Pickup" });

			// An empty patch changes nothing; patches of present components notify nobody
			const JSON before = SceneSerializer::SerializeEntity(entity);
			const bool isEmptyApplied = ComponentRegistry::Get<TagComponent>().ApplyMergePatch(
				entity, JSON::object(), "/Components/Tag", context);
			CHECK(isEmptyApplied);
			CHECK(SceneSerializer::SerializeEntity(entity) == before);
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(context.Diagnostics.Warnings.empty());
			CHECK(observer.TakeEvents().empty());
			scene.SetObserver(nullptr);
		}

		TEST_CASE("ComponentRegistry: an invalid merge patch changes nothing and reports every error")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Lamp", generator.Next());
			entity.AddComponent<PointLightComponent>(PointLightComponent{ .Intensity = 2500.0f, .Range = 12.5f });
			const ComponentDescriptor& pointLight = ComponentRegistry::Get<PointLightComponent>();
			const JSON before = pointLight.ToJSON(entity);

			// Core's strict read reports each bad field and each unknown key, not only the first
			const JSON patch = ParseDocument(R"({"Colour": [1, 1, 1], "Intensity": -5, "Range": -1})");
			SceneReadContext context;
			context.SourceName = "Assets/Scenes/Main.oxscene";
			const bool isPatched = pointLight.ApplyMergePatch(entity, patch, "/Components/PointLight", context);
			CHECK_FALSE(isPatched);
			CHECK(context.Diagnostics.Errors.size() == 3);
			CHECK(HasDiagnosticAt(context.Diagnostics.Errors, "/Components/PointLight/Colour", ErrorCode::ParseError));
			CHECK(
				HasDiagnosticAt(context.Diagnostics.Errors, "/Components/PointLight/Intensity", ErrorCode::ParseError));
			CHECK(HasDiagnosticAt(context.Diagnostics.Errors, "/Components/PointLight/Range", ErrorCode::ParseError));
			for (const Error& error : context.Diagnostics.Errors)
			{
				CAPTURE(error.Message);
				CHECK(error.Message.starts_with("Assets/Scenes/Main.oxscene: "));
			}
			CHECK(pointLight.ToJSON(entity) == before);

			// A merge patch needs a present component
			const ComponentDescriptor& spotLight = ComponentRegistry::Get<SpotLightComponent>();
			SceneReadContext absent;
			absent.Code = ErrorCode::InvalidArgument;
			const bool isAbsentPatched =
				spotLight.ApplyMergePatch(entity, JSON::object(), "/Components/SpotLight", absent);
			CHECK_FALSE(isAbsentPatched);
			REQUIRE(absent.Diagnostics.Errors.size() == 1);
			CHECK(absent.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			CHECK(absent.Diagnostics.Errors[0].Pointer == "/Components/SpotLight");
			CHECK_FALSE(spotLight.Has(entity));
		}

		TEST_CASE("ComponentRegistry: FromJSON reads a whole object and stores only a valid one")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Lamp", generator.Next());
			const ComponentDescriptor& pointLight = ComponentRegistry::Get<PointLightComponent>();
			const std::string pointer = "/Entities/3/Components/PointLight";

			// An invalid object leaves an absent component absent
			const JSON invalid = ParseDocument(R"({"Intensity": 50, "Range": -1})");
			SceneReadContext absent;
			const bool isAbsentStored = pointLight.FromJSON(entity, invalid, pointer, absent);
			CHECK_FALSE(isAbsentStored);
			REQUIRE(absent.Diagnostics.Errors.size() == 1);
			CHECK(absent.Diagnostics.Errors[0].Pointer == "/Entities/3/Components/PointLight/Range");
			CHECK_FALSE(pointLight.Has(entity));

			// ... and a present one unchanged
			entity.AddComponent<PointLightComponent>(PointLightComponent{ .Intensity = 5.0f, .Range = 7.0f });
			SceneReadContext present;
			const bool isPresentStored = pointLight.FromJSON(entity, invalid, pointer, present);
			CHECK_FALSE(isPresentStored);
			CHECK(present.Diagnostics.Errors.size() == 1);
			CHECK(entity.GetComponent<PointLightComponent>().Intensity == 5.0f);
			CHECK(entity.GetComponent<PointLightComponent>().Range == 7.0f);

			// A valid object replaces the whole value: the fields that it leaves out take their defaults
			SceneReadContext whole;
			const bool isWholeStored =
				pointLight.FromJSON(entity, ParseDocument(R"({"Intensity": 50})"), pointer, whole);
			REQUIRE(isWholeStored);
			CHECK(entity.GetComponent<PointLightComponent>().Intensity == 50.0f);
			CHECK(entity.GetComponent<PointLightComponent>().Range == PointLightComponent{}.Range);
			CHECK(whole.Diagnostics.Errors.empty());

			// A value that is no object fails with the context's code at the component's pointer
			SceneReadContext array;
			array.Code = ErrorCode::InvalidArgument;
			const bool isArrayStored = pointLight.FromJSON(entity, JSON::array(), pointer, array);
			CHECK_FALSE(isArrayStored);
			REQUIRE(array.Diagnostics.Errors.size() == 1);
			CHECK(array.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			CHECK(array.Diagnostics.Errors[0].Pointer == pointer);
			CHECK(entity.GetComponent<PointLightComponent>().Intensity == 50.0f);
		}

		TEST_CASE("ComponentRegistry: Validate reports at the field pointer and changes nothing")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Broken", generator.Next());
			entity.AddComponent<CameraComponent>();

			// A valid entity has nothing to report
			SceneReadContext valid;
			ComponentRegistry::Validate(entity, valid);
			CHECK(valid.Diagnostics.Errors.empty());
			CHECK(valid.Diagnostics.Warnings.empty());

			// Engine C++ that writes fields directly can break the rules; Validate finds every such field
			entity.AddComponent<PointLightComponent>(PointLightComponent{ .Range = -1.0f });
			entity.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Layer = "Ghost" });
			entity.AddComponent<UITextComponent>(UITextComponent{ .Text = "Tab\there" });
			const JSON before = SceneSerializer::SerializeEntity(entity);
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				SceneReadContext context;
				context.Code = code;
				ComponentRegistry::Validate(entity, context);
				CHECK(context.Diagnostics.Errors.size() == 3);
				CHECK(HasDiagnosticAt(context.Diagnostics.Errors, "/Components/PointLight/Range", code));
				CHECK(HasDiagnosticAt(context.Diagnostics.Errors, "/Components/RigidBody/Layer", code));
				CHECK(HasDiagnosticAt(context.Diagnostics.Errors, "/Components/UIText/Text", code));
				CHECK(SceneSerializer::SerializeEntity(entity) == before);
			}
		}

		TEST_CASE("ComponentRegistry: Script.Fields values are null, booleans, finite numbers, strings or 2-4 numbers")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Player", generator.Next());
			const ComponentDescriptor& script = ComponentRegistry::Get<ScriptComponent>();
			constexpr std::string_view ValuePointer = "/Components/Script/Fields/Value";

			// Without a resolver only the shape is checked
			constexpr std::array<ScriptFieldCase, 22> Cases = { {
				{ "Value", "null", true },
				{ "Value", "true", true },
				{ "Value", "false", true },
				{ "Value", "0", true },
				{ "Value", "-3", true },
				{ "Value", "2.5", true },
				{ "Value", "1e300", true },
				{ "Value", "\"text\"", true },
				{ "Value", "\"\"", true },
				{ "Value", "[1, 2]", true },
				{ "Value", "[1, 2, 3]", true },
				{ "Value", "[0.5, 1, 1.5, 2]", true },
				{ "Value", "{}", false },
				{ "Value", "{\"X\": 1}", false },
				{ "Value", "[]", false },
				{ "Value", "[1]", false },
				{ "Value", "[1, 2, 3, 4, 5]", false },
				{ "Value", "[\"a\", \"b\"]", false },
				{ "Value", "[1, \"x\"]", false },
				{ "Value", "[true, false]", false },
				{ "Value", "[[1, 2], [3, 4]]", false },
				{ "Value", "[null, 1]", false },
			} };
			for (const ScriptFieldCase& fieldCase : Cases)
			{
				CAPTURE(fieldCase.Value);
				const JSON value = ParseDocument(fieldCase.Value);
				SceneReadContext context;
				const bool isStored =
					script.FromJSON(entity, MakeScriptObject({}, fieldCase.Name, value), "/Components/Script", context);
				CHECK(isStored == fieldCase.IsAccepted);
				if (fieldCase.IsAccepted)
				{
					CHECK(context.Diagnostics.Errors.empty());
					CHECK(entity.GetComponent<ScriptComponent>().Fields.value("Value", JSON("missing")) == value);
				}
				else
				{
					REQUIRE(context.Diagnostics.Errors.size() == 1);
					CHECK(context.Diagnostics.Errors[0].Pointer == ValuePointer);
					CHECK(context.Diagnostics.Errors[0].Code == ErrorCode::ParseError);
				}
			}

			// Non-finite numbers, which no JSON text holds but C++ and Lua callers can build
			constexpr double Infinity = std::numeric_limits<double>::infinity();
			for (const JSON& value : { JSON(std::numeric_limits<double>::quiet_NaN()), JSON(Infinity), JSON(-Infinity),
					 JSON::array({ 1.0, Infinity }) })
			{
				SceneReadContext context;
				context.Code = ErrorCode::InvalidArgument;
				const bool isStored =
					script.FromJSON(entity, MakeScriptObject({}, "Value", value), "/Components/Script", context);
				CHECK_FALSE(isStored);
				REQUIRE(context.Diagnostics.Errors.size() == 1);
				CHECK(context.Diagnostics.Errors[0].Pointer == ValuePointer);
				CHECK(context.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			}

			// Names and strings follow the string rule; a name's pointer is escaped, and a name that breaks the rule is
			// reported at Fields
			SceneReadContext names;
			const bool isEscapedStored =
				script.FromJSON(entity, MakeScriptObject({}, "a/b", JSON::object()), "/Components/Script", names);
			CHECK_FALSE(isEscapedStored);
			CHECK(HasDiagnosticAt(names.Diagnostics.Errors, "/Components/Script/Fields/a~1b"));
			for (const std::string_view name : { std::string_view(""), std::string_view("Bad\x01Name") })
			{
				SceneReadContext context;
				const bool isStored =
					script.FromJSON(entity, MakeScriptObject({}, name, JSON(1)), "/Components/Script", context);
				CHECK_FALSE(isStored);
				REQUIRE(context.Diagnostics.Errors.size() == 1);
				CHECK(context.Diagnostics.Errors[0].Pointer == "/Components/Script/Fields");
			}
			SceneReadContext text;
			const bool isTabStored =
				script.FromJSON(entity, MakeScriptObject({}, "Note", JSON("Tab\there")), "/Components/Script", text);
			CHECK_FALSE(isTabStored);
			REQUIRE(text.Diagnostics.Errors.size() == 1);
			CHECK(text.Diagnostics.Errors[0].Pointer == "/Components/Script/Fields/Note");
		}

		TEST_CASE("ComponentRegistry: with a resolver Script.Fields values match their declared types")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Player", generator.Next());
			const ComponentDescriptor& script = ComponentRegistry::Get<ScriptComponent>();

			// The JSON forms of Design/Scripting.md section 5.2; without a registry an Asset field takes only handles
			constexpr std::array<ScriptFieldCase, 42> Cases = { {
				{ "Speed", "4.5", true },
				{ "Speed", "3", true },
				{ "Speed", "\"fast\"", false },
				{ "Speed", "true", false },
				{ "Speed", "null", false },
				{ "Ammo", "12", true },
				{ "Ammo", "12.0", true },
				{ "Ammo", "-9007199254740991", true },
				{ "Ammo", "1.5", false },
				{ "Ammo", "9007199254740992", false },
				{ "Homing", "true", true },
				{ "Homing", "1", false },
				{ "Greeting", "\"Hi\"", true },
				{ "Greeting", "3", false },
				{ "Offset", "[1, 2]", true },
				{ "Offset", "[1, 2, 3]", false },
				{ "Spin", "[0, 90, 0]", true },
				{ "Spin", "[1, 2]", false },
				{ "Bounds", "[1, 2, 3, 4]", true },
				{ "Bounds", "[1, 2, 3]", false },
				{ "Glow", "[1, 0.5, 0, 1]", true },
				{ "Glow", "\"#FF8000\"", true },
				{ "Glow", "\"#ff800080\"", true },
				{ "Glow", "[1, 2, 0, 1]", false },
				{ "Glow", "[1, 0, 0]", false },
				{ "Glow", "\"#FF80\"", false },
				{ "Glow", "\"FF8000\"", false },
				{ "Glow", "\"#GG8000\"", false },
				{ "Target", "\"0123456789abcdef\"", true },
				{ "Target", "null", true },
				{ "Target", "\"Enemy\"", false },
				{ "Target", "\"0000000000000000\"", false },
				{ "Target", "5", false },
				{ "Prefab", "null", true },
				{ "Prefab", "\"0123456789abcdef\"", true },
				{ "Prefab", "5", false },
				{ "Prefab", "\"Assets/Textures/Grid.png\"", false },
				{ "Prefab", "[1, 2]", false },
				{ "Greeting", "[1, 2]", false },
				{ "Homing", "null", false },
				{ "Offset", "\"1 2\"", false },
				{ "Ammo", "true", false },
			} };
			for (const ScriptFieldCase& fieldCase : Cases)
			{
				CAPTURE(fieldCase.Name);
				CAPTURE(fieldCase.Value);
				const JSON object = MakeScriptObject(PlayerScript, fieldCase.Name, ParseDocument(fieldCase.Value));
				SceneReadContext context;
				context.Code = ErrorCode::InvalidArgument;
				context.ResolveScriptFieldType = &ResolvePlayerField;
				const bool isStored = script.FromJSON(entity, object, "/Components/Script", context);
				CHECK(isStored == fieldCase.IsAccepted);
				CHECK(context.Diagnostics.Warnings.empty());
				if (!fieldCase.IsAccepted)
				{
					REQUIRE(context.Diagnostics.Errors.size() == 1);
					CHECK(context.Diagnostics.Errors[0].Pointer
						== "/Components/Script/Fields/" + std::string(fieldCase.Name));
					CHECK(context.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
				}

				// Without a resolver every one of these values has a valid shape
				SceneReadContext unresolved;
				const bool isUnresolvedStored = script.FromJSON(entity, object, "/Components/Script", unresolved);
				CHECK(isUnresolvedStored);
			}

			// A mismatch names the declared type
			SceneReadContext mismatch;
			mismatch.ResolveScriptFieldType = &ResolvePlayerField;
			const bool isMismatchStored = script.FromJSON(
				entity, MakeScriptObject(PlayerScript, "Ammo", JSON(1.5)), "/Components/Script", mismatch);
			CHECK_FALSE(isMismatchStored);
			REQUIRE(mismatch.Diagnostics.Errors.size() == 1);
			CHECK(mismatch.Diagnostics.Errors[0].Message.find("declares it Integer") != std::string::npos);

			// An undeclared name is kept with a NotFound warning that names the script
			SceneReadContext extra;
			extra.Code = ErrorCode::InvalidArgument;
			extra.ResolveScriptFieldType = &ResolvePlayerField;
			const bool isExtraStored =
				script.FromJSON(entity, MakeScriptObject(PlayerScript, "Extra", JSON(7)), "/Components/Script", extra);
			REQUIRE(isExtraStored);
			CHECK(extra.Diagnostics.Errors.empty());
			REQUIRE(extra.Diagnostics.Warnings.size() == 1);
			CHECK(extra.Diagnostics.Warnings[0].Code == ErrorCode::NotFound);
			CHECK(extra.Diagnostics.Warnings[0].Pointer == "/Components/Script/Fields/Extra");
			CHECK(extra.Diagnostics.Warnings[0].Message.find(PlayerScript.ToString()) != std::string::npos);
			CHECK(entity.GetComponent<ScriptComponent>().Fields.value("Extra", JSON()) == JSON(7));

			// Without a script every name is undeclared
			SceneReadContext scriptless;
			scriptless.ResolveScriptFieldType = &ResolvePlayerField;
			const bool isScriptlessStored =
				script.FromJSON(entity, MakeScriptObject({}, "Ammo", JSON(1.5)), "/Components/Script", scriptless);
			CHECK(isScriptlessStored);
			CHECK(scriptless.Diagnostics.Warnings.size() == 1);
		}

		TEST_CASE("ComponentRegistry: RigidBody.Layer must name a layer of the context")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			const ComponentDescriptor& rigidBody = ComponentRegistry::Get<RigidBodyComponent>();
			constexpr std::string_view LayerPointer = "/Components/RigidBody/Layer";

			// The default context knows only "Default"
			SceneReadContext defaults;
			const bool isDefaultStored =
				rigidBody.FromJSON(entity, ParseDocument(R"({"Layer": "Default"})"), "/Components/RigidBody", defaults);
			CHECK(isDefaultStored);
			SceneReadContext unknown;
			unknown.Code = ErrorCode::InvalidArgument;
			const bool isUnknownStored =
				rigidBody.FromJSON(entity, ParseDocument(R"({"Layer": "Debris"})"), "/Components/RigidBody", unknown);
			CHECK_FALSE(isUnknownStored);
			REQUIRE(unknown.Diagnostics.Errors.size() == 1);
			CHECK(unknown.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			CHECK(unknown.Diagnostics.Errors[0].Pointer == LayerPointer);
			CHECK(unknown.Diagnostics.Errors[0].Message.find("'Debris'") != std::string::npos);
			CHECK(unknown.Diagnostics.Errors[0].Hint.find("Default") != std::string::npos);
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Default");

			// A near miss gets a suggestion
			SceneReadContext typo;
			const bool isTypoStored =
				rigidBody.FromJSON(entity, ParseDocument(R"({"Layer": "Defualt"})"), "/Components/RigidBody", typo);
			CHECK_FALSE(isTypoStored);
			REQUIRE(typo.Diagnostics.Errors.size() == 1);
			CHECK(typo.Diagnostics.Errors[0].Message.find("did you mean 'Default'?") != std::string::npos);

			// The project's layers come from ProjectSettings
			SceneReadContext project;
			project.PhysicsLayers = { "Default", "Debris", "Player" };
			const bool isProjectStored =
				rigidBody.FromJSON(entity, ParseDocument(R"({"Layer": "Debris"})"), "/Components/RigidBody", project);
			REQUIRE(isProjectStored);
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Debris");

			// A layer that the component already held: a command's patch that does not set Layer applies with one
			// warning (InvalidArgument), while a document or undo restore (ParseError) and Validate still fail on it
			SceneReadContext command;
			command.Code = ErrorCode::InvalidArgument;
			const bool isCommandPatched =
				rigidBody.ApplyMergePatch(entity, ParseDocument(R"({"Mass": 2})"), "/Components/RigidBody", command);
			REQUIRE(isCommandPatched);
			CHECK(command.Diagnostics.Errors.empty());
			REQUIRE(command.Diagnostics.Warnings.size() == 1);
			CHECK(command.Diagnostics.Warnings[0].Code == ErrorCode::NotFound);
			CHECK(command.Diagnostics.Warnings[0].Pointer == LayerPointer);
			CHECK(command.Diagnostics.Warnings[0].Message.find("'Debris'") != std::string::npos);
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Debris");
			SceneReadContext restore;
			const bool isRestored =
				rigidBody.ApplyMergePatch(entity, ParseDocument(R"({"Mass": 3})"), "/Components/RigidBody", restore);
			CHECK_FALSE(isRestored);
			CHECK(HasDiagnosticAt(restore.Diagnostics.Errors, LayerPointer, ErrorCode::ParseError));
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			SceneReadContext validation;
			ComponentRegistry::Validate(entity, validation);
			CHECK(HasDiagnosticAt(validation.Diagnostics.Errors, LayerPointer));
			ComponentRegistry::Validate(entity, project);
			CHECK(project.Diagnostics.Errors.empty());
		}

		TEST_CASE(
			"ComponentRegistry: with InvalidArgument an unknown RigidBody.Layer fails only where the input supplies "
			"it")
		{
			// Commands and Lua read with InvalidArgument (Scene.md section 4, as decision Q-n treats asset handles): a
			// layer that the context's PhysicsLayers lack fails where the caller's input supplies Layer, which every
			// FromJSON payload does and a patch does when it sets Layer, null included; a layer that the component
			// already held only warns, so it never fails an unrelated patch
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Layer = "Debris" });
			const auto makeContext = [](ErrorCode code, std::vector<std::string> layers) {
				SceneReadContext context;
				context.PhysicsLayers = std::move(layers);
				context.Code = code;
				return context;
			};
			const std::vector<std::string> projectLayers = { "Default", "Player" };
			constexpr std::string_view LayerPointer = "/Components/RigidBody/Layer";

			// A components patch that leaves Layer out applies, and the held layer only warns
			const JSON massPatch = ParseDocument(R"({"RigidBody": {"Mass": 2}})");
			SceneReadContext mass = makeContext(ErrorCode::InvalidArgument, projectLayers);
			const bool isMassApplied = ComponentRegistry::ApplyComponentsPatch(entity, massPatch, "/Components", mass);
			REQUIRE(isMassApplied);
			CHECK(mass.Diagnostics.Errors.empty());
			REQUIRE(mass.Diagnostics.Warnings.size() == 1);
			CHECK(mass.Diagnostics.Warnings[0].Code == ErrorCode::NotFound);
			CHECK(mass.Diagnostics.Warnings[0].Pointer == LayerPointer);
			CHECK(mass.Diagnostics.Warnings[0].Hint.find("Default and Player") != std::string::npos);
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Debris");

			// A patch that sets an unknown layer fails at its pointer with a suggestion and changes nothing
			const JSON typoPatch = ParseDocument(R"({"RigidBody": {"Layer": "Plyer", "Mass": 3}})");
			SceneReadContext typo = makeContext(ErrorCode::InvalidArgument, projectLayers);
			const bool isTypoApplied = ComponentRegistry::ApplyComponentsPatch(entity, typoPatch, "/Components", typo);
			CHECK_FALSE(isTypoApplied);
			REQUIRE(typo.Diagnostics.Errors.size() == 1);
			CHECK(typo.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			CHECK(typo.Diagnostics.Errors[0].Pointer == LayerPointer);
			CHECK(typo.Diagnostics.Errors[0].Message.find("did you mean 'Player'?") != std::string::npos);
			CHECK(typo.Diagnostics.Warnings.empty());
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Debris");

			// Documents and undo restores (ParseError) and Validate under either code still fail on the held layer
			SceneReadContext restore = makeContext(ErrorCode::ParseError, projectLayers);
			const bool isRestored = ComponentRegistry::ApplyComponentsPatch(entity, massPatch, "/Components", restore);
			CHECK_FALSE(isRestored);
			REQUIRE(restore.Diagnostics.Errors.size() == 1);
			CHECK(restore.Diagnostics.Errors[0].Code == ErrorCode::ParseError);
			CHECK(restore.Diagnostics.Errors[0].Pointer == LayerPointer);
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				SceneReadContext validation = makeContext(code, projectLayers);
				ComponentRegistry::Validate(entity, validation);
				REQUIRE(validation.Diagnostics.Errors.size() == 1);
				CHECK(validation.Diagnostics.Errors[0].Code == code);
				CHECK(validation.Diagnostics.Errors[0].Pointer == LayerPointer);
			}

			// null resets Layer to Default, so such a patch sets Layer: it fails where the context lacks Default
			const JSON resetPatch = ParseDocument(R"({"RigidBody": {"Layer": null}})");
			SceneReadContext reset = makeContext(ErrorCode::InvalidArgument, { "Debris" });
			const bool isReset = ComponentRegistry::ApplyComponentsPatch(entity, resetPatch, "/Components", reset);
			CHECK_FALSE(isReset);
			CHECK(HasDiagnosticAt(reset.Diagnostics.Errors, LayerPointer, ErrorCode::InvalidArgument));
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Debris");

			// A component that a patch adds supplies its whole value, a Layer left at its default included
			Entity barrel = scene.CreateEntity("Barrel", generator.Next());
			const JSON addPatch = ParseDocument(R"({"RigidBody": {"Mass": 5}})");
			SceneReadContext added = makeContext(ErrorCode::InvalidArgument, { "Player" });
			const bool isAdded = ComponentRegistry::ApplyComponentsPatch(barrel, addPatch, "/Components", added);
			CHECK_FALSE(isAdded);
			REQUIRE(added.Diagnostics.Errors.size() == 1);
			CHECK(added.Diagnostics.Errors[0].Pointer == LayerPointer);
			CHECK(added.Diagnostics.Errors[0].Message.find("'Default'") != std::string::npos);
			CHECK_FALSE(barrel.HasComponent<RigidBodyComponent>());

			// A patch that sets a known layer applies without a warning, and later patches find nothing to report
			const JSON playerPatch = ParseDocument(R"({"RigidBody": {"Layer": "Player"}})");
			SceneReadContext player = makeContext(ErrorCode::InvalidArgument, projectLayers);
			const bool isPlayerSet =
				ComponentRegistry::ApplyComponentsPatch(entity, playerPatch, "/Components", player);
			REQUIRE(isPlayerSet);
			CHECK(player.Diagnostics.Errors.empty());
			CHECK(player.Diagnostics.Warnings.empty());
			CHECK(entity.GetComponent<RigidBodyComponent>().Layer == "Player");
			SceneReadContext after = makeContext(ErrorCode::InvalidArgument, projectLayers);
			const bool isAfterApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, massPatch, "/Components", after);
			REQUIRE(isAfterApplied);
			CHECK(after.Diagnostics.Warnings.empty());
		}

		TEST_CASE("ComponentRegistry: paths become handles, wrong types fail and only handles pass without a registry")
		{
			AssetRegistry registry;
			RegisterTestAssets(registry);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			const ComponentDescriptor& meshRenderer = ComponentRegistry::Get<MeshRendererComponent>();
			constexpr std::string_view MeshPointer = "/Components/MeshRenderer/Mesh";

			// Paths become their handles, which the writer stores
			const JSON paths = ParseDocument(R"({"Mesh": "Assets/Models/Crate.glb/Mesh/Hull",
				"Materials": ["Builtin/Materials/Red", "Assets/Models/Crate.glb/Material/Wood"]})");
			SceneReadContext resolved;
			resolved.Assets = &registry;
			const bool isResolvedStored = meshRenderer.FromJSON(entity, paths, "/Components/MeshRenderer", resolved);
			REQUIRE(isResolvedStored);
			CHECK(resolved.Diagnostics.Errors.empty());
			CHECK(resolved.Diagnostics.Warnings.empty());
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HullMesh);
			CHECK(entity.GetComponent<MeshRendererComponent>().Materials
				== std::vector<AssetHandle>{ BuiltinAssets::RedMaterial, WoodMaterial });
			CHECK(meshRenderer.ToJSON(entity).value("Mesh", JSON()) == JSON(HullMesh.ToString()));
			SceneReadContext texture;
			texture.Assets = &registry;
			const bool isTextureStored = ComponentRegistry::Get<UIImageComponent>().FromJSON(
				entity, ParseDocument(R"({"Texture": "Assets/Textures/Grid.png"})"), "/Components/UIImage", texture);
			REQUIRE(isTextureStored);
			CHECK(entity.GetComponent<UIImageComponent>().Texture == GridTexture);

			// A path or a handle of another type fails with the context's code at its pointer
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				for (const std::string_view text :
					{ R"({"Mesh": "Builtin/Materials/Red"})", R"({"Mesh": "0000000000000014"})" })
				{
					CAPTURE(text);
					SceneReadContext context;
					context.Assets = &registry;
					context.Code = code;
					const bool isStored =
						meshRenderer.FromJSON(entity, ParseDocument(text), "/Components/MeshRenderer", context);
					CHECK_FALSE(isStored);
					REQUIRE(context.Diagnostics.Errors.size() == 1);
					CHECK(context.Diagnostics.Errors[0].Code == code);
					CHECK(context.Diagnostics.Errors[0].Pointer == MeshPointer);
				}
				SceneReadContext list;
				list.Assets = &registry;
				list.Code = code;
				const bool isListStored = meshRenderer.FromJSON(entity,
					ParseDocument(R"({"Materials": ["Builtin/Materials/Red", "Builtin/Meshes/Cube"]})"),
					"/Components/MeshRenderer", list);
				CHECK_FALSE(isListStored);
				REQUIRE(list.Diagnostics.Errors.size() == 1);
				CHECK(list.Diagnostics.Errors[0].Code == code);
				CHECK(list.Diagnostics.Errors[0].Pointer == "/Components/MeshRenderer/Materials/1");
			}
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HullMesh);

			// Without a registry a handle is kept unchecked and a path fails
			SceneReadContext handleOnly;
			const bool isHandleStored = meshRenderer.FromJSON(
				entity, ParseDocument(R"({"Mesh": "0000000000000099"})"), "/Components/MeshRenderer", handleOnly);
			REQUIRE(isHandleStored);
			CHECK(handleOnly.Diagnostics.Warnings.empty());
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == AssetHandle(0x99));
			SceneReadContext pathOnly;
			pathOnly.Code = ErrorCode::InvalidArgument;
			const bool isPathStored = meshRenderer.FromJSON(
				entity, ParseDocument(R"({"Mesh": "Builtin/Meshes/Cube"})"), "/Components/MeshRenderer", pathOnly);
			CHECK_FALSE(isPathStored);
			REQUIRE(pathOnly.Diagnostics.Errors.size() == 1);
			CHECK(pathOnly.Diagnostics.Errors[0].Code == ErrorCode::InvalidArgument);
			CHECK(pathOnly.Diagnostics.Errors[0].Pointer == MeshPointer);

			// A Script.Fields value of a declared Asset field follows the same rule
			const ComponentDescriptor& script = ComponentRegistry::Get<ScriptComponent>();
			SceneReadContext fieldPath;
			fieldPath.Assets = &registry;
			fieldPath.ResolveScriptFieldType = &ResolvePlayerField;
			const bool isFieldPathStored =
				script.FromJSON(entity, MakeScriptObject(PlayerScript, "Prefab", JSON("Assets/Textures/Grid.png")),
					"/Components/Script", fieldPath);
			REQUIRE(isFieldPathStored);
			CHECK(
				entity.GetComponent<ScriptComponent>().Fields.value("Prefab", JSON()) == JSON(GridTexture.ToString()));
			SceneReadContext fieldMissing;
			fieldMissing.Assets = &registry;
			fieldMissing.ResolveScriptFieldType = &ResolvePlayerField;
			const bool isFieldMissingStored =
				script.FromJSON(entity, MakeScriptObject(PlayerScript, "Prefab", JSON("Assets/Textures/Missing.png")),
					"/Components/Script", fieldMissing);
			CHECK_FALSE(isFieldMissingStored);
			REQUIRE(fieldMissing.Diagnostics.Errors.size() == 1);
			CHECK(fieldMissing.Diagnostics.Errors[0].Code == ErrorCode::NotFound);
			CHECK(fieldMissing.Diagnostics.Errors[0].Pointer == "/Components/Script/Fields/Prefab");
		}

		TEST_CASE("ComponentRegistry: every content error carries the context code")
		{
			AssetRegistry registry;
			RegisterTestAssets(registry);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Holder", generator.Next());
			entity.AddComponent<SphereColliderComponent>();
			entity.AddComponent<CameraComponent>();
			const JSON before = SceneSerializer::SerializeEntity(entity);

			// Each patch has one error, at the pointer named
			struct ErrorPath
			{
				std::string_view Patch;
				std::string_view Pointer;
			};
			constexpr std::array<ErrorPath, 13> Paths = { {
				{ R"([])", "/Components" },
				{ R"({"PointLigth": {}})", "/Components/PointLigth" },
				{ R"({"Transform": null})", "/Components/Transform" },
				{ R"({"Transform": {"Scale": [0, 1, 1]}})", "/Components/Transform/Scale" },
				{ R"({"Camera": {"FarClip": 0.05}})", "/Components/Camera/FarClip" },
				{ R"({"PointLight": {"Range": -1}})", "/Components/PointLight/Range" },
				{ R"({"RigidBody": {"Layer": "Ghost"}})", "/Components/RigidBody/Layer" },
				{ R"({"UIText": {"Text": "Tab\there"}})", "/Components/UIText/Text" },
				{ R"({"Tag": {"Tags": ["Fine", "Bad\u0001"]}})", "/Components/Tag/Tags/1" },
				{ R"({"Script": {"Fields": {"Bad": {}}}})", "/Components/Script/Fields/Bad" },
				{ R"({"BoxCollider": {}})", "/Components/BoxCollider" },
				{ R"({"MeshRenderer": {"Mesh": "Builtin/Materials/Red"}})", "/Components/MeshRenderer/Mesh" },
				{ R"({"MeshRenderer": {"Mesh": "0000000000000014"}})", "/Components/MeshRenderer/Mesh" },
			} };
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				INFO("code: ", GetErrorCodeName(code));
				for (const ErrorPath& path : Paths)
				{
					CAPTURE(path.Patch);
					const JSON patch = ParseDocument(path.Patch);
					SceneReadContext context;
					context.Assets = &registry;
					context.Code = code;
					const bool isApplied =
						ComponentRegistry::ApplyComponentsPatch(entity, patch, "/Components", context);
					CHECK_FALSE(isApplied);
					REQUIRE(context.Diagnostics.Errors.size() == 1);
					CHECK(context.Diagnostics.Errors[0].Code == code);
					CHECK(context.Diagnostics.Errors[0].Pointer == path.Pointer);
					CHECK_FALSE(context.Diagnostics.Errors[0].Message.empty());
				}
			}
			CHECK(SceneSerializer::SerializeEntity(entity) == before);

			// Messages name the entity itself, never the scratch copy that a patch is validated on
			const JSON colliderPatch = ParseDocument(R"({"BoxCollider": {}})");
			SceneReadContext collider;
			const bool isColliderAdded =
				ComponentRegistry::ApplyComponentsPatch(entity, colliderPatch, "/Components", collider);
			CHECK_FALSE(isColliderAdded);
			REQUIRE(collider.Diagnostics.Errors.size() == 1);
			CHECK(collider.Diagnostics.Errors[0].Message.find(entity.GetUUID().ToString()) != std::string::npos);
			CHECK(collider.Diagnostics.Errors[0].Message.find("SphereCollider") != std::string::npos);

			// The descriptors' own operations are commands: InvalidArgument
			const Result<void> second = ComponentRegistry::Get<BoxColliderComponent>().Add(entity);
			REQUIRE_FALSE(second.IsOk());
			CHECK(second.GetError().Code == ErrorCode::InvalidArgument);
			const Result<void> again = ComponentRegistry::Get<CameraComponent>().Add(entity);
			REQUIRE_FALSE(again.IsOk());
			CHECK(again.GetError().Code == ErrorCode::InvalidArgument);
		}

		TEST_CASE("ComponentRegistry: ApplyComponentsPatch notifies removals, then additions, and patches silently")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<BoxColliderComponent>();
			entity.AddComponent<CameraComponent>();
			entity.AddComponent<TagComponent>(TagComponent{ .Tags = { "Crate" } });
			ComponentObserver observer;
			scene.SetObserver(&observer);

			// Removals in name order, then additions in name order; Camera is patched without a callback, and
			// removing the absent Environment is a no-op
			const JSON patch = ParseDocument(R"({"AudioListener": {}, "BoxCollider": null, "Camera": {"Primary": false},
				"Environment": null, "PointLight": {"Range": 5}, "SphereCollider": {"Radius": 2}, "Tag": null})");
			SceneReadContext context;
			const bool isApplied = ComponentRegistry::ApplyComponentsPatch(entity, patch, "/Components", context);
			REQUIRE(isApplied);
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(observer.TakeEvents()
				== std::vector<std::string>{ "Removing Crate BoxCollider", "Removing Crate Tag",
					"Added Crate AudioListener", "Added Crate PointLight", "Added Crate SphereCollider" });
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());
			CHECK_FALSE(entity.HasComponent<TagComponent>());
			CHECK_FALSE(entity.HasComponent<EnvironmentComponent>());
			CHECK(entity.HasComponent<AudioListenerComponent>());
			CHECK_FALSE(entity.GetComponent<CameraComponent>().Primary);
			CHECK(entity.GetComponent<PointLightComponent>().Range == 5.0f);
			CHECK(entity.GetComponent<SphereColliderComponent>().Radius == 2.0f);

			// A present component in a patch is merge-patched: the fields that it leaves out keep their values
			const JSON again = ParseDocument(R"({"PointLight": {"Intensity": 40}})");
			SceneReadContext repeat;
			const bool isRepeated = ComponentRegistry::ApplyComponentsPatch(entity, again, "/Components", repeat);
			REQUIRE(isRepeated);
			CHECK(entity.GetComponent<PointLightComponent>().Range == 5.0f);
			CHECK(entity.GetComponent<PointLightComponent>().Intensity == 40.0f);
			CHECK(observer.TakeEvents().empty());
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("ComponentRegistry: ApplyComponentsPatch stops when an observer destroys the entity")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<TagComponent>(TagComponent{ .Tags = { "Crate" } });
			DestroyingObserver observer;
			scene.SetObserver(&observer);

			// The removal's callback destroys the entity, so nothing is left to add the light to
			const JSON patch = ParseDocument(R"({"PointLight": {}, "Tag": null})");
			SceneReadContext context;
			const bool isApplied = ComponentRegistry::ApplyComponentsPatch(entity, patch, "/Components", context);
			CHECK(isApplied);
			CHECK(context.Diagnostics.Errors.empty());
			CHECK_FALSE(entity.IsValid());
			CHECK(observer.GetDestroyedCount() == 1);
			CHECK(observer.GetAdded().empty());
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("ComponentRegistry: an undo restore under ParseError brings back a component whose asset was deleted")
		{
			AssetRegistry registry;
			RegisterTestAssets(registry);
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity entity = scene.CreateEntity("Crate", generator.Next());
			entity.AddComponent<MeshRendererComponent>(
				MeshRendererComponent{ .Mesh = HullMesh, .Materials = { WoodMaterial } });
			ComponentObserver observer;
			scene.SetObserver(&observer);
			constexpr std::string_view MeshPointer = "/Components/MeshRenderer/Mesh";
			constexpr std::string_view MaterialPointer = "/Components/MeshRenderer/Materials/0";

			// A command removes the component, keeping its snapshot for undo; then the model file is deleted
			JSON snapshot = JSON::object();
			snapshot["MeshRenderer"] = ComponentRegistry::Get<MeshRendererComponent>().ToJSON(entity);
			SceneReadContext removal;
			removal.Assets = &registry;
			removal.Code = ErrorCode::InvalidArgument;
			const bool isRemoved = ComponentRegistry::ApplyComponentsPatch(
				entity, ParseDocument(R"({"MeshRenderer": null})"), "/Components", removal);
			REQUIRE(isRemoved);
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Removing Crate MeshRenderer" });
			registry.Remove(CrateModel);
			REQUIRE(registry.Find(HullMesh) == nullptr);

			// A command that supplies the deleted handles fails with NotFound
			SceneReadContext command;
			command.Assets = &registry;
			command.Code = ErrorCode::InvalidArgument;
			const bool isCommandApplied =
				ComponentRegistry::ApplyComponentsPatch(entity, snapshot, "/Components", command);
			CHECK_FALSE(isCommandApplied);
			CHECK(command.Diagnostics.Errors.size() == 2);
			CHECK(HasDiagnosticAt(command.Diagnostics.Errors, MeshPointer, ErrorCode::NotFound));
			CHECK(HasDiagnosticAt(command.Diagnostics.Errors, MaterialPointer, ErrorCode::NotFound));
			CHECK_FALSE(entity.HasComponent<MeshRendererComponent>());
			CHECK(observer.TakeEvents().empty());

			// The undo restore keeps them with warnings, so the deleted file never blocks undo
			SceneReadContext undo;
			undo.Assets = &registry;
			undo.Code = ErrorCode::ParseError;
			const bool isRestored = ComponentRegistry::ApplyComponentsPatch(entity, snapshot, "/Components", undo);
			REQUIRE(isRestored);
			CHECK(undo.Diagnostics.Errors.empty());
			CHECK(undo.Diagnostics.Warnings.size() == 2);
			CHECK(HasDiagnosticAt(undo.Diagnostics.Warnings, MeshPointer, ErrorCode::NotFound));
			CHECK(HasDiagnosticAt(undo.Diagnostics.Warnings, MaterialPointer, ErrorCode::NotFound));
			CHECK(entity.GetComponent<MeshRendererComponent>().Mesh == HullMesh);
			CHECK(entity.GetComponent<MeshRendererComponent>().Materials == std::vector<AssetHandle>{ WoodMaterial });
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Added Crate MeshRenderer" });

			// project.validate still reports them
			SceneReadContext validation;
			validation.Assets = &registry;
			ComponentRegistry::Validate(entity, validation);
			CHECK(validation.Diagnostics.Errors.size() == 2);
			CHECK(HasDiagnosticAt(validation.Diagnostics.Errors, MeshPointer, ErrorCode::NotFound));
			scene.SetObserver(nullptr);
		}
	}

}
