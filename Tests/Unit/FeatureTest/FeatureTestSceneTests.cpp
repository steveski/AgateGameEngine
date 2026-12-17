#include "oxpch.h"

#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONOrder.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Unit/FeatureTest/FeatureTestAssets.h"
#include "Unit/FeatureTest/FeatureTestProject.h"

#include <doctest/doctest.h>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The unit cases of the Feature Test project's main scene (Design/Scene.md §15; Design/Testing.md §5.1, §5.2; Arch
// §16.4, D54): FeatureTest.oxscene reads without a diagnostic and saves back as its committed bytes; it holds every
// component on an active entity, a non-default value of every field and every enumerator, while the first active
// ones keep their features on; and it is laid out for the final frame, the instantiated Tiny.glb on the floor and in
// the primary camera's view together with the visible UI elements
namespace Onyx {

	namespace {

		// The floor entity, which the Tiny hierarchy and the bodies stand on (Testing.md §5.2)
		constexpr std::string_view FloorName = "Floor";
		// The model whose instantiated hierarchy the scene holds; Scene::InstantiateModel names its root after the
		// file's stem, "Tiny"
		constexpr std::string_view TinyModelPath = "Assets/Models/Tiny.glb";

		// How far the lowest vertex of the Tiny hierarchy may lie from the floor's top surface, in m
		constexpr float FloorContactTolerance = 1.0e-4f;
		// How far inside the view a checked world position must project, as a fraction of the view's half-extent, so
		// the object around it shows too
		constexpr float ViewMargin = 0.1f;
		// The tolerance of the UI rectangle checks, in viewport pixels
		constexpr float PixelTolerance = 0.01f;
		// Upper bounds of a UIText rectangle, in em, per code point of its widest line and per line, standing in for
		// TextLayout::Measure (Renderer.md §16), which needs the Renderer's font library: the built-in fonts advance
		// by at most 1.18 em (Roboto-Medium's hhea advanceWidthMax is 2,411 of 2,048 units; Cousine is monospaced at
		// 0.6 em), kern by at most +0.03 em (Roboto-Medium's largest GPOS pair adjustment is 50 units; Cousine has no
		// kerning), and their lines are 1.17 and 1.13 em high (hhea ascender − descender + lineGap)
		constexpr float MaxAdvanceEm = 1.25f;
		constexpr float MaxLineHeightEm = 1.25f;

		// The value of result; an error fails the case with its text, so call it as a statement (S4)
		template<typename T>
		T RequireValue(Result<T> result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
			return std::move(result).GetValue();
		}

		// The canonical text of document (Core/JSONWriter.h); REQUIREs, so call it as a statement (S4)
		std::string WriteCanonical(const JSON& document)
		{
			return RequireValue(WriteJSON(document));
		}

		// One line per error, the message of a failed check
		std::string DescribeErrors(std::span<const Error> errors)
		{
			std::string text;
			for (const Error& error : errors)
				text += error.ToString() + "\n";
			return text;
		}

		// The lines of text, split at '\n'; a final '\n' ends the last line
		std::vector<std::string_view> SplitLines(std::string_view text)
		{
			std::vector<std::string_view> lines;
			size_t start = 0;
			while (start < text.size())
			{
				const size_t end = std::min(text.find('\n', start), text.size());
				lines.push_back(text.substr(start, end - start));
				start = end + 1;
			}
			return lines;
		}

		// The first line in which actual differs from expected, with both texts: the message of a failed comparison of
		// two documents too long to print whole
		std::string DescribeFirstDifference(std::string_view expected, std::string_view actual)
		{
			const std::vector<std::string_view> expectedLines = SplitLines(expected);
			const std::vector<std::string_view> actualLines = SplitLines(actual);
			const auto [expectedLine, actualLine] = std::ranges::mismatch(expectedLines, actualLines);
			if (expectedLine == expectedLines.end() && actualLine == actualLines.end())
				return "the texts differ only in their final line end";
			constexpr std::string_view EndOfText = "(end of text)";
			return fmt::format("line {}: expected {}, got {}", (expectedLine - expectedLines.begin()) + 1,
				expectedLine == expectedLines.end() ? EndOfText : *expectedLine,
				actualLine == actualLines.end() ? EndOfText : *actualLine);
		}

		// text, a FeatureTest.oxscene document, read strictly as the player reads it, with project's registry and
		// physics layers (Scene.md §6.1, §9); the read reports no error and no warning. REQUIREs the scene, so call it
		// as a statement (S4).
		Scope<Scene> ReadScene(const Testing::FeatureTestProject& project, std::string_view text)
		{
			const JSON document =
				RequireValue(ParseJSON(text, { .SourceName = std::string(Testing::FeatureTestScenePath) }));
			SceneReadContext context = project.MakeReadContext(Testing::FeatureTestScenePath);
			Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
			if (!scene.IsOk())
			{
				const std::string failure =
					scene.GetError().ToString() + "\n" + DescribeErrors(context.Diagnostics.Errors);
				FAIL(failure);
			}
			CHECK_MESSAGE(context.Diagnostics.Errors.empty(), DescribeErrors(context.Diagnostics.Errors));
			CHECK_MESSAGE(context.Diagnostics.Warnings.empty(), DescribeErrors(context.Diagnostics.Warnings));
			return std::move(scene).GetValue();
		}

		// The committed FeatureTest.oxscene read as ReadScene reads it; REQUIREs, so call it as a statement (S4)
		Scope<Scene> ReadFeatureTestScene(const Testing::FeatureTestProject& project)
		{
			return ReadScene(project, Testing::ReadFeatureTestFile(Testing::FeatureTestScenePath));
		}

		// Whether field is an enumeration, also when wrapped in an Optional
		bool IsEnumField(const FieldInfo& field)
		{
			return field.Kind == FieldKind::Enum
				|| (field.Kind == FieldKind::Optional && field.OptionalKind == FieldKind::Enum);
		}

		// Whether instance, a component's canonical object, holds a value of field that differs exactly from the
		// value in defaults, the canonical object of the component's default instance
		bool HasNonDefault(const JSON& instance, const JSON& defaults, const std::string& field)
		{
			const auto value = instance.find(field);
			const auto defaultValue = defaults.find(field);
			return value != instance.end()
				&& (defaultValue == defaults.end() || Utils::CompareJSON(*value, *defaultValue) != 0);
		}

		// Whether instance, a component's canonical object, holds enumerator as its value of field
		bool HoldsEnumerator(const JSON& instance, const std::string& field, const std::string& enumerator)
		{
			const auto value = instance.find(field);
			return value != instance.end() && value->is_string() && value->get_ref<const std::string&>() == enumerator;
		}

		// The first entity in scene order that has T, active or not, or an invalid Entity
		template<typename T>
		Entity FindFirstWith(std::span<const Entity> order)
		{
			const auto found =
				std::ranges::find_if(order, [](const Entity entity) { return entity.HasComponent<T>(); });
			return found == order.end() ? Entity() : *found;
		}

		// root and its descendants in scene order
		std::vector<Entity> GetSubtree(const Scene& scene, Entity root)
		{
			std::vector<Entity> subtree;
			for (const Entity entity : scene.GetSceneOrder())
			{
				if (entity == root || scene.IsDescendantOf(entity, root))
					subtree.push_back(entity);
			}
			return subtree;
		}

		// The lowest and the highest world height of some vertices, in m; infinitely empty for none
		struct HeightRange
		{
			float Lowest = std::numeric_limits<float>::infinity();
			float Highest = -std::numeric_limits<float>::infinity();
		};

		// The heights of the vertices of every mesh that the MeshRenderers of entities draw, placed by their world
		// transforms in scene; the meshes come from manager. REQUIREs each mesh, so call it as a statement (S4).
		HeightRange MeasureMeshHeights(const Scene& scene, std::span<const Entity> entities, AssetManager& manager)
		{
			HeightRange range;
			for (const Entity entity : entities)
			{
				const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>();
				if (renderer == nullptr)
					continue;
				const Ref<const MeshData> mesh = RequireValue(manager.Get<MeshData>(renderer->Mesh));
				REQUIRE_FALSE(mesh->Positions.empty());
				const glm::mat4 world = scene.ComputeWorldTransform(entity);
				for (const glm::vec3& position : mesh->Positions)
				{
					const float height = (world * glm::vec4(position, 1.0f)).y;
					range.Lowest = std::min(range.Lowest, height);
					range.Highest = std::max(range.Highest, height);
				}
			}
			return range;
		}

		// A world position as a camera sees it: Depth along the view direction (m), and NDC, the position on the view
		// from -1 to 1 across it (+x right, +y up), as the renderer's projection places it from the camera's rigid
		// world transform (Renderer.md §16); a position behind a perspective camera is infinitely far outside the view
		struct ViewPosition
		{
			float Depth = 0.0f;
			glm::vec2 NDC = { 0.0f, 0.0f };
		};

		ViewPosition ProjectPosition(
			const glm::mat4& cameraWorld, const CameraComponent& camera, float aspectRatio, const glm::vec3& position)
		{
			const glm::vec3 offset = position - glm::vec3(cameraWorld[3]);
			const float x = glm::dot(offset, glm::normalize(glm::vec3(cameraWorld[0])));
			const float y = glm::dot(offset, glm::normalize(glm::vec3(cameraWorld[1])));
			// Cameras look along their −Z axis (Arch §13.1)
			const float depth = -glm::dot(offset, glm::normalize(glm::vec3(cameraWorld[2])));
			if (camera.Projection == CameraProjection::Orthographic)
			{
				const float halfHeight = camera.OrthographicSize * 0.5f;
				return { .Depth = depth, .NDC = { x / (halfHeight * aspectRatio), y / halfHeight } };
			}
			if (depth <= 0.0f)
				return { .Depth = depth, .NDC = glm::vec2(std::numeric_limits<float>::infinity()) };
			const float halfHeight = depth * std::tan(glm::radians(camera.VerticalFieldOfView) * 0.5f);
			return { .Depth = depth, .NDC = { x / (halfHeight * aspectRatio), y / halfHeight } };
		}

		// A UI element's rectangle in viewport pixels, origin top-left
		struct ScreenRect
		{
			glm::vec2 Min = { 0.0f, 0.0f };
			glm::vec2 Max = { 0.0f, 0.0f };
		};

		// The rectangle of a UI element of size pixels (Renderer.md §16 step 7): its top-left corner is Anchor ⊙
		// viewport + Position · scale − Pivot ⊙ size, scale being the viewport height over UI.ReferenceHeight
		ScreenRect PlaceRect(
			glm::vec2 viewport, float scale, glm::vec2 anchor, glm::vec2 pivot, glm::vec2 position, glm::vec2 size)
		{
			const glm::vec2 topLeft = anchor * viewport + position * scale - pivot * size;
			return { .Min = topLeft, .Max = topLeft + size };
		}

		// Whether rect lies inside a viewport of size viewport, within PixelTolerance
		bool IsInside(const ScreenRect& rect, glm::vec2 viewport)
		{
			return rect.Min.x >= -PixelTolerance && rect.Min.y >= -PixelTolerance
				&& rect.Max.x <= viewport.x + PixelTolerance && rect.Max.y <= viewport.y + PixelTolerance;
		}

		// The message of a failed IsInside check: the rectangle's corners and the viewport's size
		std::string DescribeRect(const ScreenRect& rect, glm::vec2 viewport)
		{
			return fmt::format("the rectangle from ({}, {}) to ({}, {}) leaves the {} by {} viewport", rect.Min.x,
				rect.Min.y, rect.Max.x, rect.Max.y, viewport.x, viewport.y);
		}

		// An upper bound of the size in pixels of text laid out at pixelSize (TextLayout::Measure: the widest line by
		// the line count; '\n' starts a line): MaxAdvanceEm per code point of the widest line and MaxLineHeightEm per
		// line. With a Pivot inside the rectangle, the measured rectangle lies inside the one that PlaceRect places
		// for this bound.
		glm::vec2 BoundTextSize(std::string_view text, float pixelSize)
		{
			size_t lineCount = 1;
			size_t widest = 0;
			size_t codePoints = 0;
			for (const char character : text)
			{
				if (character == '\n')
				{
					lineCount++;
					codePoints = 0;
					continue;
				}
				// Every byte but a UTF-8 continuation byte (10xxxxxx) starts a code point
				if ((static_cast<unsigned char>(character) & 0xC0u) != 0x80u)
					widest = std::max(widest, ++codePoints);
			}
			return { static_cast<float>(widest) * MaxAdvanceEm * pixelSize,
				static_cast<float>(lineCount) * MaxLineHeightEm * pixelSize };
		}

		// Whether point lies in the unit square, as a Pivot inside its rectangle does
		bool IsInUnitSquare(glm::vec2 point)
		{
			return point.x >= 0.0f && point.x <= 1.0f && point.y >= 0.0f && point.y <= 1.0f;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("SceneSerializer: FeatureTest.oxscene save, load, save is byte-identical")
		{
			// The committed scene is canonical (Arch §8.2): read strictly with the project's context, it saves back as
			// its committed bytes, and a read of that save saves the same bytes again. A mismatch names its first
			// differing line, since the scene is too long to print whole.
			const Testing::FeatureTestProject project;
			const std::string committed = Testing::ReadFeatureTestFile(Testing::FeatureTestScenePath);
			const Scope<Scene> scene = ReadScene(project, committed);
			CHECK(scene->GetName() == "FeatureTest");
			const std::string saved = WriteCanonical(SceneSerializer::Serialize(*scene));
			const bool isCanonical = saved == committed;
			CHECK_MESSAGE(isCanonical, DescribeFirstDifference(committed, saved));

			const Scope<Scene> reloaded = ReadScene(project, saved);
			CHECK(reloaded->GetEntityCount() == scene->GetEntityCount());
			const std::string savedAgain = WriteCanonical(SceneSerializer::Serialize(*reloaded));
			const bool isByteIdentical = savedAgain == saved;
			CHECK_MESSAGE(isByteIdentical, DescribeFirstDifference(saved, savedAgain));
		}

		TEST_CASE(
			"FeatureTest: every component appears on an active entity, every field is non-default on some instance "
			"and every enumerator appears")
		{
			// Presence per (component, field), Arch D54 and §16.4, over the universe that the engine reports: every
			// registered component and each field and enumerator of its reflection. Inactive entities may carry the
			// extra copies, which count for fields and enumerators only.
			const Testing::FeatureTestProject project;
			const Scope<Scene> scene = ReadFeatureTestScene(project);
			const std::vector<Entity> order = scene->GetSceneOrder();
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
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
				CHECK_MESSAGE(isOnActiveEntity,
					fmt::format("{} is on no entity that is active in the hierarchy", descriptor.Name));

				const JSON defaults = ToJSON(*descriptor.Type, descriptor.Type->GetDefaultInstance());
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					const bool hasNonDefault = std::ranges::any_of(
						instances, [&](const JSON& instance) { return HasNonDefault(instance, defaults, field.Name); });
					CHECK_MESSAGE(hasNonDefault,
						fmt::format("{}.{} holds its default value on every instance", descriptor.Name, field.Name));
					if (!IsEnumField(field))
						continue;
					for (const std::string& enumerator : field.EnumNames)
					{
						const bool appears = std::ranges::any_of(instances,
							[&](const JSON& instance) { return HoldsEnumerator(instance, field.Name, enumerator); });
						CHECK_MESSAGE(appears,
							fmt::format("{}.{} = {} is on no instance", descriptor.Name, field.Name, enumerator));
					}
				}
			}

			// The copies never take over (Arch §16.4): the game camera, and the first Environment, PostProcess and
			// AudioListener in scene order, which are the first active ones, keep their features on
			const Entity camera = scene->FindPrimaryCamera();
			CHECK_MESSAGE(camera.IsValid(), "no active camera is Primary");

			const Entity environment = scene->FindFirstActive<EnvironmentComponent>();
			REQUIRE(environment.IsValid());
			CHECK(FindFirstWith<EnvironmentComponent>(order) == environment);
			const EnvironmentComponent& sky = environment.GetComponent<EnvironmentComponent>();
			CHECK(sky.ShowSkybox);
			CHECK(sky.EnvironmentMap == Testing::TinyEnvironmentHandle);

			const Entity postProcessEntity = scene->FindFirstActive<PostProcessComponent>();
			REQUIRE(postProcessEntity.IsValid());
			CHECK(FindFirstWith<PostProcessComponent>(order) == postProcessEntity);
			const PostProcessComponent& postProcess = postProcessEntity.GetComponent<PostProcessComponent>();
			CHECK(postProcess.AmbientOcclusion);
			CHECK(postProcess.BloomIntensity > 0.0f);
			CHECK(postProcess.ExposureMode == ExposureMode::Manual); // The goldens' exposure

			const Entity listener = scene->FindFirstActive<AudioListenerComponent>();
			CHECK(listener.IsValid());
			CHECK(FindFirstWith<AudioListenerComponent>(order) == listener);

			// The visible meshes cast and receive shadows, and the directional and spot lights cast them (point
			// lights cast none in v1, Scene.md §3.4); the copies without shadows are inactive
			for (const Entity entity : order)
			{
				if (!entity.IsActiveInHierarchy())
					continue;
				CAPTURE(entity.GetName());
				const MeshRendererComponent* mesh = entity.TryGetComponent<MeshRendererComponent>();
				if (mesh != nullptr && mesh->Visible)
				{
					CHECK(mesh->CastShadows);
					CHECK(mesh->ReceiveShadows);
				}
				const DirectionalLightComponent* directionalLight = entity.TryGetComponent<DirectionalLightComponent>();
				if (directionalLight != nullptr)
					CHECK(directionalLight->CastShadows);
				const SpotLightComponent* spotLight = entity.TryGetComponent<SpotLightComponent>();
				if (spotLight != nullptr)
					CHECK(spotLight->CastShadows);
			}
		}

		TEST_CASE("FeatureTest: the Tiny entities match the instantiated cooked Tiny.glb")
		{
			// Tiny.glb as the editor cooks it, and the hierarchy that Scene::InstantiateModel builds from its node tree
			// (Scene.md §8): a root named after the file's stem with an identity transform, then one entity per node
			Testing::CookedFeatureTestProject cooked;
			AssetManager& manager = cooked.GetAssetManager();
			const Buffer modelBytes = RequireValue(manager.ReadRuntimeData(Testing::TinyModelHandle));
			const ModelData model = RequireValue(ReadCookedModel(modelBytes));
			const std::string rootName(GetStem(TinyModelPath));
			Scene instantiated(rootName);
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			const Entity expectedRoot = instantiated.InstantiateModel(model, rootName, Entity(), options);
			REQUIRE(expectedRoot.IsValid());
			REQUIRE(instantiated.GetEntityCount() == model.Nodes.size() + 1);

			// The scene's subtree of that name is the same hierarchy apart from its UUIDs, which map in scene order,
			// and the root's Transform
			const Testing::FeatureTestProject project;
			const Scope<Scene> scene = ReadFeatureTestScene(project);
			const Entity root = scene->FindEntityByName(rootName);
			REQUIRE(root.IsValid());
			JSON expected = SceneSerializer::SerializeSubtree(expectedRoot);
			JSON actual = Testing::ReplaceEntityIDs(SceneSerializer::SerializeSubtree(root), expected);
			for (JSON* document : { &expected, &actual })
			{
				JSON& components = (*document)["Entities"][0]["Components"];
				REQUIRE(components.is_object());
				CHECK(components.erase("Transform") == 1);
			}
			const std::string expectedText = WriteCanonical(expected);
			const std::string actualText = WriteCanonical(actual);
			CHECK(actualText == expectedText);

			// The root only moves the model onto the floor: it neither turns nor scales it, and the lowest vertex of
			// the model's meshes lies on the top of the floor's mesh
			const TransformComponent& transform = root.GetComponent<TransformComponent>();
			CHECK(transform.Rotation == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(transform.Scale == glm::vec3(1.0f, 1.0f, 1.0f));
			const Entity floor = scene->FindEntityByName(FloorName);
			REQUIRE(floor.IsValid());
			const std::vector<Entity> tinyEntities = GetSubtree(*scene, root);
			const HeightRange tinyHeights = MeasureMeshHeights(*scene, tinyEntities, manager);
			const std::array<Entity, 1> floorEntities = { floor };
			const HeightRange floorHeights = MeasureMeshHeights(*scene, floorEntities, manager);
			CAPTURE(tinyHeights.Lowest);
			CAPTURE(floorHeights.Highest);
			CHECK(std::abs(tinyHeights.Lowest - floorHeights.Highest) <= FloorContactTolerance);
		}

		TEST_CASE("FeatureTest: the primary camera sees the floor, the Tiny hierarchy and the visible UI elements")
		{
			// The final frame (Testing.md §5.2) in the session viewport, the project's Window (Arch D50)
			const Testing::FeatureTestProject project;
			const Scope<Scene> scene = ReadFeatureTestScene(project);
			const ProjectSettings& settings = project.GetSettings();
			const glm::vec2 viewport(
				static_cast<float>(settings.Window.Width), static_cast<float>(settings.Window.Height));
			REQUIRE(viewport.y > 0.0f);
			const Entity cameraEntity = scene->FindPrimaryCamera();
			REQUIRE(cameraEntity.IsValid());
			const CameraComponent& camera = cameraEntity.GetComponent<CameraComponent>();
			const glm::mat4 cameraWorld = scene->ComputeWorldTransform(cameraEntity);

			// The floor and every entity of the Tiny hierarchy lie in front of the camera, between its clip planes,
			// and inside the view by ViewMargin
			const Entity floor = scene->FindEntityByName(FloorName);
			REQUIRE(floor.IsValid());
			const Entity tiny = scene->FindEntityByName(GetStem(TinyModelPath));
			REQUIRE(tiny.IsValid());
			std::vector<Entity> seen = GetSubtree(*scene, tiny);
			CHECK(seen.size() > 1);
			seen.push_back(floor);
			for (const Entity entity : seen)
			{
				CAPTURE(entity.GetName());
				const glm::vec3 position(scene->ComputeWorldTransform(entity)[3]);
				const ViewPosition view = ProjectPosition(cameraWorld, camera, viewport.x / viewport.y, position);
				CAPTURE(view.Depth);
				CAPTURE(view.NDC.x);
				CAPTURE(view.NDC.y);
				CHECK(entity.IsActiveInHierarchy());
				CHECK(view.Depth > camera.NearClip);
				CHECK(view.Depth < camera.FarClip);
				CHECK(std::abs(view.NDC.x) <= 1.0f - ViewMargin);
				CHECK(std::abs(view.NDC.y) <= 1.0f - ViewMargin);
			}

			// Every visible UI element of an active entity lies inside the viewport, its reference pixels scaled by the
			// viewport height over UI.ReferenceHeight; a UIText by the bound of BoundTextSize
			const float scale = viewport.y / static_cast<float>(settings.UI.ReferenceHeight);
			size_t imageCount = 0;
			size_t textCount = 0;
			for (const Entity entity : scene->GetSceneOrder())
			{
				if (!entity.IsActiveInHierarchy())
					continue;
				CAPTURE(entity.GetName());
				const UIImageComponent* image = entity.TryGetComponent<UIImageComponent>();
				if (image != nullptr && image->Visible)
				{
					imageCount++;
					const ScreenRect rect =
						PlaceRect(viewport, scale, image->Anchor, image->Pivot, image->Position, image->Size * scale);
					CHECK_MESSAGE(IsInside(rect, viewport), DescribeRect(rect, viewport));
				}
				const UITextComponent* text = entity.TryGetComponent<UITextComponent>();
				if (text != nullptr && text->Visible)
				{
					textCount++;
					CHECK(IsInUnitSquare(text->Pivot));
					// TODO(Tests): KI-3-3 measure each UIText with TextLayout::Measure (WP 6.4)
					const glm::vec2 size = BoundTextSize(text->Text, text->FontSize * scale);
					const ScreenRect rect = PlaceRect(viewport, scale, text->Anchor, text->Pivot, text->Position, size);
					CHECK_MESSAGE(IsInside(rect, viewport), DescribeRect(rect, viewport));
				}
			}
			CHECK(imageCount > 0);
			CHECK(textCount > 0);
		}
	}

}
