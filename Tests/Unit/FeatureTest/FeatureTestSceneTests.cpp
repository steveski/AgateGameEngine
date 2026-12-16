#include "oxpch.h"

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The unit cases that read the Feature Test project's main scene (Design/Scene.md §15, Design/Testing.md §5.1), which
// WP 3.5 commits under Tests/FeatureTest/
namespace Onyx {

	namespace {

		constexpr std::string_view ProjectFile = "Tests/FeatureTest/Project.oxproj";
		constexpr std::string_view SceneFile = "Tests/FeatureTest/Assets/Scenes/FeatureTest.oxscene";
		constexpr std::string_view ScenePath = "Assets/Scenes/FeatureTest.oxscene";

		// The value of result; an error fails the running case with its text
		template<typename T>
		T RequireValue(Result<T> result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
			return std::move(result).GetValue();
		}

		// The text of the repository file at path
		std::string ReadRepositoryText(std::string_view path)
		{
			const Buffer bytes = RequireValue(FileSystem::ReadFile(JoinPath(Testing::GetRepositoryDirectory(), path)));
			return std::string(bytes.GetText());
		}

		JSON ParseDocument(std::string_view text, std::string_view sourceName)
		{
			return RequireValue(ParseJSON(text, { .SourceName = std::string(sourceName) }));
		}

		// A read context for the scene: without a registry, so handles are read as written, and with the project's
		// physics layers, which its rigid bodies name (Scene.md §9)
		SceneReadContext MakeContext()
		{
			ReadDiagnostics diagnostics;
			const ProjectSettings settings = RequireValue(ProjectSettingsSerializer::Deserialize(
				ParseDocument(ReadRepositoryText(ProjectFile), ProjectFile), nullptr, diagnostics));
			SceneReadContext context;
			context.SourceName = ScenePath;
			context.PhysicsLayers.clear();
			for (const PhysicsLayer& layer : settings.Physics.Layers)
				context.PhysicsLayers.push_back(layer.Name);
			return context;
		}

		Scope<Scene> ReadScene(const JSON& document)
		{
			SceneReadContext context = MakeContext();
			return RequireValue(SceneSerializer::Deserialize(document, context));
		}

		std::string WriteCanonical(const JSON& document)
		{
			return RequireValue(WriteJSON(document));
		}

		// A random JSON value of any type: the values that strict readers must refuse (NaN, infinities, huge and
		// negative integers, malformed handles and paths, wrong containers) and some that they accept
		JSON MakeRandomValue(Random& random)
		{
			switch (random.Integer(0, 9))
			{
				case 0:
					return JSON();
				case 1:
					return JSON(random.Value() < 0.5);
				case 2:
					return JSON(
						random.Integer(std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()));
				case 3:
					return JSON(random.NextUInt64());
				case 4:
				{
					constexpr std::array<double, 6> Specials = { std::numeric_limits<double>::quiet_NaN(),
						std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
						std::numeric_limits<double>::max(), -0.0, 1.0e-320 };
					const int64_t special = random.Integer(0, static_cast<int64_t>(Specials.size()) - 1);
					return JSON(Specials.at(static_cast<size_t>(special)));
				}
				case 5:
					return JSON(random.Range(-1.0e6, 1.0e6));
				case 6:
				{
					constexpr std::array<std::string_view, 9> Texts = { "", "0000000000000000", "0123456789abcdef",
						"0123456789ABCDEF", "not a reference", "Assets/../Escape.oxscene", "$Missing", "Default",
						"\xff\xfe" };
					const int64_t text = random.Integer(0, static_cast<int64_t>(Texts.size()) - 1);
					return JSON(std::string(Texts.at(static_cast<size_t>(text))));
				}
				case 7:
					return JSON::array({ random.Value(), random.Value(), random.Value() });
				case 8:
					return JSON::array();
				default:
					return JSON::object();
			}
		}

		// Replaces one value of document, chosen by a random walk from the root, with a random value, or removes it
		// from its parent; the root itself is never replaced
		void MutateOneValue(JSON& document, Random& random)
		{
			JSON* parent = nullptr;
			JSON* node = &document;
			std::string key;
			size_t index = 0;
			while ((node->is_object() || node->is_array()) && !node->empty()
				&& (parent == nullptr || random.Value() < 0.75))
			{
				parent = node;
				const auto child = static_cast<size_t>(random.Integer(0, static_cast<int64_t>(node->size()) - 1));
				if (node->is_object())
				{
					auto entry = node->begin();
					std::advance(entry, static_cast<std::ptrdiff_t>(child));
					key = entry.key();
					node = &entry.value();
				}
				else
				{
					index = child;
					node = &(*node)[index];
				}
			}
			if (parent == nullptr)
				return; // An empty root: nothing to mutate

			if (random.Value() < 0.2)
			{
				if (parent->is_object())
					parent->erase(key);
				else
					parent->erase(index);
				return;
			}
			*node = MakeRandomValue(random);
		}

		// True when instance holds a value of field other than the default's
		bool HasNonDefault(const JSON& instance, const JSON& defaults, const std::string& field)
		{
			const auto value = instance.find(field);
			const auto defaultValue = defaults.find(field);
			return value != instance.end() && (defaultValue == defaults.end() || *value != *defaultValue);
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("SceneSerializer: FeatureTest.oxscene save, load, save is byte-identical" * OX_TEST_PENDING("3.5"))
		{
			// The committed scene is canonical (Arch §8.2), so the first save reproduces its bytes, and a load of that
			// save saves the same bytes again (compared as flags, since a failure would print the whole scene)
			const std::string text = ReadRepositoryText(SceneFile);
			const Scope<Scene> scene = ReadScene(ParseDocument(text, ScenePath));
			const std::string saved = WriteCanonical(SceneSerializer::Serialize(*scene));
			const bool isCanonical = saved == text;
			CHECK(isCanonical);

			const Scope<Scene> reloaded = ReadScene(ParseDocument(saved, ScenePath));
			CHECK(reloaded->GetEntityCount() == scene->GetEntityCount());
			const std::string savedAgain = WriteCanonical(SceneSerializer::Serialize(*reloaded));
			const bool isByteIdentical = savedAgain == saved;
			CHECK(isByteIdentical);
		}

		TEST_CASE(
			"Robustness: 10,000 seeded mutations of FeatureTest.oxscene fail without crashing" * OX_TEST_PENDING("3.5"))
		{
			// Arch Q2, run under ASan by the phase gate: one changed value per document. The strict reader returns a
			// scene that keeps its invariants, or no scene, a document error and at most MaxErrors collected errors.
			const JSON original = ParseDocument(ReadRepositoryText(SceneFile), ScenePath);
			const SceneReadContext baseContext = MakeContext();
			for (uint32_t mutation = 0; mutation < 10'000; mutation++)
			{
				// One seed per mutation, so a failure's captured seed alone reproduces its document
				const uint64_t seed = 20261215 + uint64_t{ mutation };
				CAPTURE(seed);
				Random random(seed);
				JSON document = original;
				MutateOneValue(document, random);
				SceneReadContext context = baseContext;
				const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
				if (scene.IsOk())
				{
					std::string failure;
					REQUIRE_MESSAGE(scene.GetValue()->CheckInvariants(failure), failure);
					continue;
				}
				const ErrorCode code = scene.GetError().Code;
				const bool isDocumentError =
					code == ErrorCode::ParseError || code == ErrorCode::NotFound || code == ErrorCode::VersionTooNew;
				CHECK(isDocumentError);
				CHECK_FALSE(context.Diagnostics.Errors.empty());
				CHECK(context.Diagnostics.Errors.size() <= ReadDiagnostics::MaxErrors);
			}
		}

		TEST_CASE(
			"FeatureTest: every component appears on an active entity, every field is non-default on some instance "
			"and every enumerator appears"
			* OX_TEST_PENDING("3.5"))
		{
			// Presence per (component, field), Arch D54 and section 16.4: inactive entities may carry the extra copies
			const Scope<Scene> scene = ReadScene(ParseDocument(ReadRepositoryText(SceneFile), ScenePath));
			const std::vector<Entity> order = scene->GetSceneOrder();
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				CAPTURE(descriptor.Name);
				REQUIRE(descriptor.Type != nullptr);
				std::vector<JSON> instances;
				bool isOnActiveEntity = false;
				for (const Entity entity : order)
				{
					if (!descriptor.Has(entity))
						continue;
					instances.push_back(descriptor.ToJSON(entity));
					isOnActiveEntity = isOnActiveEntity || entity.IsActiveInHierarchy();
				}
				CHECK(isOnActiveEntity);

				const JSON defaults = ToJSON(*descriptor.Type, descriptor.Type->GetDefaultInstance());
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					CAPTURE(field.Name);
					CHECK(std::ranges::any_of(instances,
						[&](const JSON& instance) { return HasNonDefault(instance, defaults, field.Name); }));
					const bool isEnum = field.Kind == FieldKind::Enum
						|| (field.Kind == FieldKind::Optional && field.OptionalKind == FieldKind::Enum);
					if (!isEnum)
						continue;
					for (const std::string& enumerator : field.EnumNames)
					{
						CAPTURE(enumerator);
						CHECK(std::ranges::any_of(instances, [&](const JSON& instance) {
							const auto value = instance.find(field.Name);
							return value != instance.end() && *value == enumerator;
						}));
					}
				}
			}

			// The game camera and the first active Environment, PostProcess and AudioListener in scene order keep their
			// features on; the inactive copies carry the off values (Primary, ShowSkybox and AmbientOcclusion false)
			CHECK(std::ranges::any_of(order, [](const Entity entity) {
				const CameraComponent* camera = entity.TryGetComponent<CameraComponent>();
				return entity.IsActiveInHierarchy() && camera != nullptr && camera->Primary;
			}));
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				if (!descriptor.FirstActiveWins)
					continue;
				CAPTURE(descriptor.Name);
				const auto first = std::ranges::find_if(
					order, [&](const Entity entity) { return entity.IsActiveInHierarchy() && descriptor.Has(entity); });
				REQUIRE(first != order.end());
				const JSON value = descriptor.ToJSON(*first);
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					if (field.Kind != FieldKind::Bool)
						continue;
					CAPTURE(field.Name);
					const auto found = value.find(field.Name);
					CHECK((found != value.end() && *found == true));
				}
			}

			// The first active PostProcess keeps bloom too, and the visible meshes and the lights of active entities
			// keep their shadows on (Arch section 16.4; point lights cast none in v1)
			const auto postProcess = std::ranges::find_if(order, [](const Entity entity) {
				return entity.IsActiveInHierarchy() && entity.HasComponent<PostProcessComponent>();
			});
			REQUIRE(postProcess != order.end());
			CHECK(postProcess->GetComponent<PostProcessComponent>().BloomIntensity > 0.0f);
			for (const Entity entity : order)
			{
				if (!entity.IsActiveInHierarchy())
					continue;
				const std::string entityID = entity.GetUUID().ToString();
				CAPTURE(entityID);
				const MeshRendererComponent* mesh = entity.TryGetComponent<MeshRendererComponent>();
				if (mesh != nullptr && mesh->Visible)
					CHECK((mesh->CastShadows && mesh->ReceiveShadows));
				const DirectionalLightComponent* directionalLight = entity.TryGetComponent<DirectionalLightComponent>();
				if (directionalLight != nullptr)
					CHECK(directionalLight->CastShadows);
				const SpotLightComponent* spotLight = entity.TryGetComponent<SpotLightComponent>();
				if (spotLight != nullptr)
					CHECK(spotLight->CastShadows);
			}
		}
	}

}
