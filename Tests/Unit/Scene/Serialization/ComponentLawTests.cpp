#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>
#include <tuple>
#include <type_traits>

// The component law runs once per component of AllComponents (Design/Scene.md §4, Design/Testing.md §7.1). Template
// cases take their types as macro arguments, so OX_LAW_COMPONENTS spells the list once and the static_assert below
// keeps it equal to AllComponents; each instantiation is named after its component on every compiler.
#define OX_LAW_COMPONENTS                                                                                              \
	Onyx::TransformComponent, Onyx::CameraComponent, Onyx::MeshRendererComponent, Onyx::DirectionalLightComponent,     \
		Onyx::PointLightComponent, Onyx::SpotLightComponent, Onyx::EnvironmentComponent, Onyx::PostProcessComponent,   \
		Onyx::UITextComponent, Onyx::UIImageComponent, Onyx::RigidBodyComponent, Onyx::BoxColliderComponent,           \
		Onyx::SphereColliderComponent, Onyx::CapsuleColliderComponent, Onyx::CylinderColliderComponent,                \
		Onyx::MeshColliderComponent, Onyx::ScriptComponent, Onyx::AudioSourceComponent, Onyx::AudioListenerComponent,  \
		Onyx::TagComponent

static_assert(std::is_same_v<Onyx::AllComponents, Onyx::ComponentList<OX_LAW_COMPONENTS>>,
	"OX_LAW_COMPONENTS must list AllComponents in order");

TYPE_TO_STRING_AS("Transform", Onyx::TransformComponent);
TYPE_TO_STRING_AS("Camera", Onyx::CameraComponent);
TYPE_TO_STRING_AS("MeshRenderer", Onyx::MeshRendererComponent);
TYPE_TO_STRING_AS("DirectionalLight", Onyx::DirectionalLightComponent);
TYPE_TO_STRING_AS("PointLight", Onyx::PointLightComponent);
TYPE_TO_STRING_AS("SpotLight", Onyx::SpotLightComponent);
TYPE_TO_STRING_AS("Environment", Onyx::EnvironmentComponent);
TYPE_TO_STRING_AS("PostProcess", Onyx::PostProcessComponent);
TYPE_TO_STRING_AS("UIText", Onyx::UITextComponent);
TYPE_TO_STRING_AS("UIImage", Onyx::UIImageComponent);
TYPE_TO_STRING_AS("RigidBody", Onyx::RigidBodyComponent);
TYPE_TO_STRING_AS("BoxCollider", Onyx::BoxColliderComponent);
TYPE_TO_STRING_AS("SphereCollider", Onyx::SphereColliderComponent);
TYPE_TO_STRING_AS("CapsuleCollider", Onyx::CapsuleColliderComponent);
TYPE_TO_STRING_AS("CylinderCollider", Onyx::CylinderColliderComponent);
TYPE_TO_STRING_AS("MeshCollider", Onyx::MeshColliderComponent);
TYPE_TO_STRING_AS("Script", Onyx::ScriptComponent);
TYPE_TO_STRING_AS("AudioSource", Onyx::AudioSourceComponent);
TYPE_TO_STRING_AS("AudioListener", Onyx::AudioListenerComponent);
TYPE_TO_STRING_AS("Tag", Onyx::TagComponent);

namespace Onyx {

	namespace {

		// The value under the law. WP 3.4's Tests/Support/Scene/NonDefaultValues.h supplies one whose every field
		// differs from its default, every enumerator visited across its values (Design/Testing.md §7.1); until then
		// the default instance stands in, which the laws' first check rejects
		template<typename T>
		T MakeLawValue()
		{
			return T{};
		}

		// Every field of json differs from the default instance's, so no field the writer or reader drops goes unseen
		void CheckEveryFieldNonDefault(const TypeInfo& type, const JSON& json)
		{
			const JSON defaults = ToJSON(type, type.GetDefaultInstance());
			for (const FieldInfo& field : type.GetFields())
			{
				CAPTURE(field.Name);
				CHECK(json.value(field.Name, JSON()) != defaults.value(field.Name, JSON()));
			}
		}

		std::string GetComponentPointer(const ComponentDescriptor& descriptor)
		{
			return "/Components/" + std::string(descriptor.Name);
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE_TEMPLATE("ComponentLaw: non-default values survive JSON and validate against the generated schema"
				* OX_TEST_PENDING("3.4"),
			T, OX_LAW_COMPONENTS)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			REQUIRE(descriptor.Type == &type);
			const T value = MakeLawValue<T>();
			const JSON json = ToJSON(type, &value);
			CheckEveryFieldNonDefault(type, json);

			// The reader accepts what the writer wrote, and the generated schema describes exactly the written keys.
			// Hand-off to WP 3.4 (docs/Decisions.md L-x): it adds Testing::JSONSchemaValidator and checks json against
			// schema here as well, expecting no violation, since the key comparison below does not check the values.
			CHECK(ValidateJSON(type, json).empty());
			const JSON schema = GenerateJSONSchema(type);
			CHECK(schema.value("additionalProperties", JSON()) == false);
			const JSON properties = schema.value("properties", JSON::object());
			CHECK(properties.size() == json.size());
			for (const auto& member : json.items())
			{
				CAPTURE(member.key());
				CHECK(properties.contains(member.key()));
			}

			// Through an entity: the descriptor stores the value and writes the same object
			Scene scene("Law");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity entity = scene.CreateEntity("Holder", generator.Next());
			SceneReadContext context;
			const bool isStored = descriptor.FromJSON(entity, json, GetComponentPointer(descriptor), context);
			REQUIRE(isStored);
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(descriptor.Has(entity));
			CHECK(descriptor.ToJSON(entity) == json);
			if constexpr (!std::is_empty_v<T>)
			{
				CHECK(ToJSON(type, &entity.GetComponent<T>()) == json);
			}
		}

		TEST_CASE_TEMPLATE("ComponentLaw: Copy equals a JSON round trip" * OX_TEST_PENDING("3.4"), T, OX_LAW_COMPONENTS)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			const T value = MakeLawValue<T>();
			const JSON json = ToJSON(type, &value);
			CheckEveryFieldNonDefault(type, json);

			Scene source("Source");
			Scene destination("Destination");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity original = source.CreateEntity("Original", generator.Next());
			SceneReadContext context;
			const bool isStored = descriptor.FromJSON(original, json, GetComponentPointer(descriptor), context);
			REQUIRE(isStored);

			// Copy into another scene adds the component when absent and equals reading the written JSON
			const Entity copy = destination.CreateEntity("Copy", generator.Next());
			descriptor.Copy(original, copy);
			REQUIRE(descriptor.Has(copy));
			const Entity roundTrip = destination.CreateEntity("RoundTrip", generator.Next());
			const JSON written = descriptor.ToJSON(original);
			const bool isRoundTripStored =
				descriptor.FromJSON(roundTrip, written, GetComponentPointer(descriptor), context);
			REQUIRE(isRoundTripStored);
			CHECK(descriptor.ToJSON(copy) == descriptor.ToJSON(roundTrip));
			CHECK(descriptor.ToJSON(copy) == json);

			// Copy over a present component (a default one, or the core Transform) replaces it
			const Entity existing = destination.CreateEntity("Existing", generator.Next());
			if (!descriptor.Has(existing))
			{
				const Result<void> added = descriptor.Add(existing);
				REQUIRE(added.IsOk());
			}
			descriptor.Copy(original, existing);
			CHECK(descriptor.ToJSON(existing) == json);
			CHECK(context.Diagnostics.Errors.empty());
		}
	}

}
