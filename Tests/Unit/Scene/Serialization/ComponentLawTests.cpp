#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/JSONSchemaValidator.h"
#include "Support/Scene/NonDefaultValues.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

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

		// The canonical JSON of each value under the law (Tests/Support/Scene/NonDefaultValues.h)
		template<typename T>
		std::vector<JSON> WriteLawValues(const std::vector<T>& values)
		{
			std::vector<JSON> written;
			written.reserve(values.size());
			for (const T& value : values)
				written.push_back(ToJSON(GetTypeInfo<T>(), &value));
			return written;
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

		// Together the values visit every enumerator of every enum field, so no enumerator name goes unread
		void CheckEveryEnumeratorVisited(const TypeInfo& type, const std::vector<JSON>& values)
		{
			for (const FieldInfo& field : type.GetFields())
			{
				if (field.Kind != FieldKind::Enum)
					continue;
				CAPTURE(field.Name);
				std::set<std::string> visited;
				for (const JSON& value : values)
				{
					if (const auto found = value.find(field.Name); found != value.end() && found->is_string())
						visited.insert(found->get<std::string>());
				}
				CHECK(visited == std::set<std::string>(field.EnumNames.begin(), field.EnumNames.end()));
			}
		}

		std::string GetComponentPointer(const ComponentDescriptor& descriptor)
		{
			return "/Components/" + std::string(descriptor.Name);
		}

		// What the canonical text of json (Arch §8.2) reads back as: the value as a scene file holds it. It REQUIREs,
		// so a case calls it as a statement, never inside a CHECK (Design/Testing.md §3, S4).
		JSON ReadCanonicalText(const JSON& json)
		{
			const Result<std::string> text = WriteJSON(json);
			REQUIRE_MESSAGE(text.IsOk(), Testing::DescribeError(text));
			Result<JSON> parsed = ParseJSON(text.GetValue());
			REQUIRE_MESSAGE(parsed.IsOk(), Testing::DescribeError(parsed));
			return std::move(parsed).GetValue();
		}

		// Every violation on a line of its own, for the message of a failed CHECK
		std::string DescribeViolations(const std::vector<Testing::JSONSchemaViolation>& violations)
		{
			std::string text;
			for (const Testing::JSONSchemaViolation& violation : violations)
			{
				text += violation.ToString();
				text += '\n';
			}
			return text;
		}

		// The default context knows only the "Default" layer; the RigidBody values also use NonDefaultPhysicsLayer.
		// The list is assigned whole: GCC 16's -O3 array-bounds analysis misreads an append to the one-string default.
		SceneReadContext MakeLawContext()
		{
			SceneReadContext context;
			context.PhysicsLayers = { "Default", std::string(Testing::NonDefaultPhysicsLayer) };
			return context;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE_TEMPLATE("ComponentLaw: non-default values survive JSON and validate against the generated schema", T,
			OX_LAW_COMPONENTS)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			REQUIRE(descriptor.Type == &type);
			const std::vector<T> values = Testing::GetNonDefaultValues<T>();
			REQUIRE_FALSE(values.empty());
			const std::vector<JSON> written = WriteLawValues(values);
			CheckEveryFieldNonDefault(type, written.front());
			CheckEveryEnumeratorVisited(type, written);

			const JSON schema = GenerateJSONSchema(type);
			CHECK(schema.value("additionalProperties", JSON()) == false);
			const JSON properties = schema.value("properties", JSON::object());
			const Result<Testing::JSONSchemaValidator> created = Testing::JSONSchemaValidator::Create(schema);
			REQUIRE_MESSAGE(created.IsOk(), Testing::DescribeError(created));
			const Testing::JSONSchemaValidator& validator = created.GetValue();
			Scene scene("Law");
			UUIDGenerator generator(Random(1234).GetState());
			SceneReadContext context = MakeLawContext();
			for (size_t index = 0; index < written.size(); index++)
			{
				CAPTURE(index);
				const JSON& json = written[index];

				// The reader accepts what the writer wrote, and the generated schema accepts every value and describes
				// exactly the written keys (docs/Decisions.md L-x). The schema judges the canonical text that files and
				// agents see, since it compares a number as written while the reader rounds a float to float32 first
				// (KI-2.2-1).
				CHECK(ValidateJSON(type, json).empty());
				const JSON canonical = ReadCanonicalText(json);
				const std::vector<Testing::JSONSchemaViolation> violations = validator.Validate(canonical);
				CHECK_MESSAGE(violations.empty(), DescribeViolations(violations));
				CHECK(properties.size() == json.size());
				for (const auto& member : json.items())
				{
					CAPTURE(member.key());
					CHECK(properties.contains(member.key()));
				}

				// Through an entity: the descriptor stores the value and writes the same object
				const Entity entity = scene.CreateEntity("Holder", generator.Next());
				const bool isStored = descriptor.FromJSON(entity, json, GetComponentPointer(descriptor), context);
				REQUIRE(isStored);
				CHECK(descriptor.Has(entity));
				CHECK(descriptor.ToJSON(entity) == json);
				if constexpr (!std::is_empty_v<T>)
				{
					CHECK(ToJSON(type, &entity.GetComponent<T>()) == json);
				}
			}
			CHECK(context.Diagnostics.Errors.empty());
			CHECK(context.Diagnostics.Warnings.empty());
		}

		TEST_CASE_TEMPLATE("ComponentLaw: Copy equals a JSON round trip", T, OX_LAW_COMPONENTS)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			const std::vector<T> values = Testing::GetNonDefaultValues<T>();
			REQUIRE_FALSE(values.empty());
			const std::vector<JSON> written = WriteLawValues(values);
			CheckEveryFieldNonDefault(type, written.front());

			Scene source("Source");
			Scene destination("Destination");
			UUIDGenerator generator(Random(1234).GetState());
			SceneReadContext context = MakeLawContext();
			for (size_t index = 0; index < written.size(); index++)
			{
				CAPTURE(index);
				const JSON& json = written[index];
				const Entity original = source.CreateEntity("Original", generator.Next());
				const bool isStored = descriptor.FromJSON(original, json, GetComponentPointer(descriptor), context);
				REQUIRE(isStored);

				// Copy into another scene adds the component when absent and equals reading the written JSON
				const Entity copy = destination.CreateEntity("Copy", generator.Next());
				descriptor.Copy(original, copy);
				REQUIRE(descriptor.Has(copy));
				const Entity roundTrip = destination.CreateEntity("RoundTrip", generator.Next());
				const JSON rewritten = descriptor.ToJSON(original);
				const bool isRoundTripStored =
					descriptor.FromJSON(roundTrip, rewritten, GetComponentPointer(descriptor), context);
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
			}
			CHECK(context.Diagnostics.Errors.empty());
		}
	}

}
