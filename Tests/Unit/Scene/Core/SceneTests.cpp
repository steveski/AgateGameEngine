#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"
#include "Unit/Scene/Core/ComponentLabels.h"

#include <doctest/doctest.h>
#include <glm/mat4x4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Records every notification as one line: the callback, then the names of its entities in the order received
		class RecordingObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override { Record("Created", entities); }
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				// Still valid while the observer sees them
				for (const Entity entity : entities)
					CHECK(entity.IsValid());
				Record("Destroying", entities);
			}
			void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Removing " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnParentChanged(Entity entity) override { m_Events.push_back("Parent " + entity.GetName()); }
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override { Record("Active", entities); }

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
		private:
			void Record(std::string_view callback, std::span<const Entity> entities)
			{
				std::string event(callback);
				for (const Entity entity : entities)
				{
					event += ' ';
					event += entity.GetName();
				}
				m_Events.push_back(std::move(event));
			}
		private:
			std::vector<std::string> m_Events;
		};

		// One of entities, drawn from random; entities is not empty
		Entity PickEntity(Random& random, const std::vector<Entity>& entities)
		{
			return entities[static_cast<size_t>(random.Integer(0, static_cast<int64_t>(entities.size()) - 1))];
		}

		std::string Repeat(std::string_view text, size_t count)
		{
			std::string repeated;
			for (size_t index = 0; index < count; index++)
				repeated += text;
			return repeated;
		}

		// Whether text contains part; never throws, so a CHECK may call it
		bool Contains(std::string_view text, std::string_view part)
		{
			return text.find(part) != std::string_view::npos;
		}

		// The small scene that the CheckInvariants case corrupts: Root holds Arm, which holds Hand, and Leg; Lone is a
		// second root
		struct Figure
		{
			Entity Root = {};
			Entity Arm = {};
			Entity Hand = {};
			Entity Leg = {};
			Entity Lone = {};
		};

		// Builds a Figure in scene, creating its entities in member order with UUIDs from generator; false when a
		// SetParent failed
		bool BuildFigure(Scene& scene, UUIDGenerator& generator, Figure& figure)
		{
			figure.Root = scene.CreateEntity("Root", generator.Next());
			figure.Arm = scene.CreateEntity("Arm", generator.Next());
			figure.Hand = scene.CreateEntity("Hand", generator.Next());
			figure.Leg = scene.CreateEntity("Leg", generator.Next());
			figure.Lone = scene.CreateEntity("Lone", generator.Next());
			return scene.SetParent(figure.Arm, figure.Root, false).IsOk()
				&& scene.SetParent(figure.Hand, figure.Arm, false).IsOk()
				&& scene.SetParent(figure.Leg, figure.Root, false).IsOk();
		}

		// How a CheckInvariants failure names entity: "'Name' (0123456789abcdef)", or the name quoted and escaped by
		// fmt's debug format when ValidateEntityName rejects it
		std::string DescribeForInvariants(Entity entity)
		{
			const std::string& name = entity.GetName();
			if (!Scene::ValidateEntityName(name).IsOk())
				return fmt::format("{:?} ({})", name, entity.GetUUID().ToString());
			return fmt::format("'{}' ({})", name, entity.GetUUID().ToString());
		}

		// One corruption of a Figure through public component access, and what CheckInvariants reports for it
		struct Corruption
		{
			std::string_view Label = {};  // What is broken
			std::string_view Rule = {};   // The rule that the failure names
			std::string_view Detail = {}; // The part of the failure that says how the rule is broken
			// Breaks figure and returns the entity that the failure names
			Entity (*Corrupt)(Scene& scene, Figure& figure, UUIDGenerator& generator) = nullptr;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Scene: CreateEntity adds the core components and appends a root")
		{
			Scene scene("Main");
			CHECK(scene.GetName() == "Main");
			RecordingObserver observer;
			scene.SetObserver(&observer);
			UUIDGenerator generator(Random(1234).GetState());
			const UUID boardID = generator.Next();

			const Entity board = scene.CreateEntity("Board", boardID);
			REQUIRE(board.IsValid());
			CHECK(board.GetScene() == &scene);
			CHECK(board.HasComponent<IDComponent>());
			CHECK(board.HasComponent<NameComponent>());
			CHECK(board.HasComponent<RelationshipComponent>());
			CHECK(board.HasComponent<TransformComponent>());
			CHECK(board.HasComponent<WorldTransformComponent>());
			CHECK_FALSE(board.HasComponent<DisabledComponent>());
			CHECK_FALSE(board.HasComponent<InactiveInHierarchyComponent>());
			CHECK(board.GetUUID() == boardID);
			CHECK(board.GetComponent<IDComponent>().ID == boardID);
			CHECK(board.GetName() == "Board");
			CHECK(board.GetComponent<RelationshipComponent>().Parent.IsNull());
			CHECK(board.GetComponent<RelationshipComponent>().Children.empty());
			CHECK_FALSE(board.GetParent().IsValid());
			CHECK(board.IsActive());
			CHECK(board.IsActiveInHierarchy());
			CHECK(board.GetComponent<WorldTransformComponent>().Matrix == glm::mat4(1.0f));

			// Creation is immediate even while the scene defers, and each new entity is a root after the last one
			Entity block;
			{
				const DeferralScope deferral(scene);
				block = scene.CreateEntity("Block", generator.Next());
				CHECK(block.IsValid());
			}
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ board, block });
			CHECK(scene.GetSceneOrder() == std::vector<Entity>{ board, block });
			CHECK(scene.GetSiblingIndex(block) == 1);
			CHECK(scene.GetEntityCount() == 2);
			CHECK(scene.FindEntityByUUID(boardID) == board);
			CHECK(scene.FindEntityByName("Block") == block);
			CHECK(scene.Resolve(board.GetEntityHandle()) == board);
			// One notification per creating call
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Created Board", "Created Block" });

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("Scene: DestroyEntity destroys the subtree children first")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity root = scene.CreateEntity("Root", generator.Next());
			const Entity arm = scene.CreateEntity("Arm", generator.Next());
			const Entity hand = scene.CreateEntity("Hand", generator.Next());
			const Entity finger = scene.CreateEntity("Finger", generator.Next());
			const Entity leg = scene.CreateEntity("Leg", generator.Next());
			const Entity other = scene.CreateEntity("Other", generator.Next());
			REQUIRE(scene.SetParent(arm, root, false).IsOk());
			REQUIRE(scene.SetParent(hand, arm, false).IsOk());
			REQUIRE(scene.SetParent(finger, arm, false).IsOk());
			REQUIRE(scene.SetParent(leg, root, false).IsOk());
			const UUID handID = hand.GetUUID();
			RecordingObserver observer;
			scene.SetObserver(&observer);

			scene.DestroyEntity(root);

			// One notification with the subtree in post-order while it is still valid, then the destruction
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Destroying Hand Finger Arm Leg Root" });
			for (const Entity destroyed : { root, arm, hand, finger, leg })
				CHECK_FALSE(destroyed.IsValid());
			CHECK(other.IsValid());
			CHECK(scene.GetEntityCount() == 1);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ other });
			CHECK_FALSE(scene.FindEntityByUUID(handID).IsValid());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("Scene: FindEntityByIndex returns the live entity of GetEntityIndex and nothing for a freed slot")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity first = scene.CreateEntity("First", generator.Next());
			const Entity second = scene.CreateEntity("Second", generator.Next());
			const uint32_t firstIndex = scene.GetEntityIndex(first);

			CHECK(firstIndex == entt::to_entity(static_cast<entt::entity>(first)));
			CHECK(scene.FindEntityByIndex(firstIndex) == first);
			CHECK(scene.FindEntityByIndex(scene.GetEntityIndex(second)) == second);
			CHECK_FALSE(scene.FindEntityByIndex(Scene::MaxEntities).IsValid());

			scene.DestroyEntity(first);
			CHECK_FALSE(scene.FindEntityByIndex(firstIndex).IsValid());

			// EnTT recycles the freed slot with a new version: the index finds the new entity, never the old one
			const Entity third = scene.CreateEntity("Third", generator.Next());
			CHECK(scene.GetEntityIndex(third) == firstIndex);
			CHECK(scene.FindEntityByIndex(firstIndex) == third);
			CHECK(third != first);
		}

		TEST_CASE("Scene: FindEntityByIndex finds nothing at EnTT's null index or beyond")
		{
			using Traits = entt::entt_traits<entt::entity>;
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity entity = scene.CreateEntity("Only", generator.Next());
			CHECK(scene.FindEntityByIndex(scene.GetEntityIndex(entity)) == entity);
			CHECK_FALSE(scene.FindEntityByIndex(Traits::entity_mask).IsValid());
			CHECK_FALSE(scene.FindEntityByIndex(Traits::entity_mask + 1).IsValid());
			CHECK_FALSE(scene.FindEntityByIndex(std::numeric_limits<uint32_t>::max()).IsValid());
		}

		TEST_CASE("Scene: programmer errors assert before anything changes")
		{
			Scene scene("Main");
			Scene other("Other");
			UUIDGenerator generator(Random(1234).GetState());
			Entity first = scene.CreateEntity("First", generator.Next());
			const Entity second = scene.CreateEntity("Second", generator.Next());
			REQUIRE(scene.SetParent(second, first, false).IsOk());
			const Entity foreign = other.CreateEntity("Foreign", generator.Next());
			const Entity gone = scene.CreateEntity("Gone", generator.Next());
			scene.DestroyEntity(gone);
			REQUIRE_FALSE(gone.IsValid());

			// Creation: a null UUID, one in use and names that ValidateEntityName rejects
			CHECK_THROWS_AS(scene.CreateEntity("Null", UUID()), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.CreateEntity("Twin", first.GetUUID()), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.CreateEntity("", generator.Next()), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.CreateEntity("Tab\tName", generator.Next()), Testing::AssertionFailure);

			// Reparenting: a stale or foreign child and a stale parent (a parent of another scene is a data error)
			CHECK_THROWS_AS(static_cast<void>(scene.SetParent(gone, first, false)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(scene.SetParent(foreign, first, false)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(scene.SetParent(second, gone, false)), Testing::AssertionFailure);

			// Other members given an entity that is not a live one of this scene
			CHECK_THROWS_AS(scene.DestroyEntity(gone), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.SetActive(foreign, false), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.GetChildren(foreign), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.GetSiblingIndex(gone), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.IsDescendantOf(second, gone), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.GetEntityIndex(Entity()), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.ComputeWorldTransform(foreign), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.UpdateWorldTransforms(foreign), Testing::AssertionFailure);

			// Names and tags from C++ must pass the validators
			CHECK_THROWS_AS(first.SetName(""), Testing::AssertionFailure);
			CHECK_THROWS_AS(first.AddTag("Tab\tTag"), Testing::AssertionFailure);
			CHECK_THROWS_AS(first.AddTag(std::string(65, 'x')), Testing::AssertionFailure);

			CHECK(scene.GetEntityCount() == 2);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ first });
			CHECK(scene.GetChildren(first) == std::vector<Entity>{ second });
			CHECK(first.GetName() == "First");
			CHECK_FALSE(first.HasComponent<TagComponent>());
			CHECK(first.IsActive());
			CHECK(other.GetEntityCount() == 1);
			CHECK(foreign.IsActive());
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			CHECK_MESSAGE(other.CheckInvariants(failure), failure);
		}

		TEST_CASE("Scene: ForEachInSceneOrder asserts when the callback creates, destroys or reparents")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity root = scene.CreateEntity("Root", generator.Next());
			const Entity left = scene.CreateEntity("Left", generator.Next());
			const Entity right = scene.CreateEntity("Right", generator.Next());
			REQUIRE(scene.SetParent(left, root, false).IsOk());
			REQUIRE(scene.SetParent(right, root, false).IsOk());
			const std::vector<Entity> order = { root, left, right };

			// Each structural change asserts at the first entity, before anything changes
			uint32_t visitCount = 0;
			const auto create = [&scene, &generator, &visitCount](Entity) {
				visitCount++;
				scene.CreateEntity("Spawned", generator.Next());
			};
			const auto destroy = [&scene, &visitCount](Entity entity) {
				visitCount++;
				scene.DestroyEntity(entity);
			};
			const auto reparent = [&scene, &visitCount](Entity entity) {
				visitCount++;
				static_cast<void>(scene.SetParent(entity, Entity(), false));
			};
			CHECK_THROWS_AS(scene.ForEachInSceneOrder<>(create), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.ForEachInSceneOrder<>(destroy), Testing::AssertionFailure);
			CHECK_THROWS_AS(scene.ForEachInSceneOrder<>(reparent), Testing::AssertionFailure);
			CHECK(visitCount == 3);
			CHECK(scene.GetEntityCount() == 3);
			CHECK(scene.GetSceneOrder() == order);
			CHECK(scene.GetChildren(root) == std::vector<Entity>{ left, right });

			// A queued destruction that a flush would apply inside the walk asserts too, and stays queued: here the
			// walk's immediate SetActive flushes the FIFO, whose first request destroys Right
			{
				const DeferralScope deferral(scene);
				scene.DestroyEntity(right);
			}
			const auto activate = [&scene](Entity entity) { scene.SetActive(entity, true); };
			CHECK_THROWS_AS(scene.ForEachInSceneOrder<>(activate), Testing::AssertionFailure);
			CHECK(right.IsValid());
			CHECK_FALSE(scene.IsDeferring());
			scene.FlushStructuralChanges();
			CHECK_FALSE(right.IsValid());

			// A deferring scene only queues, so the walk visits every entity, and the flush applies the requests after
			std::vector<Entity> visited;
			{
				const DeferralScope deferral(scene);
				scene.ForEachInSceneOrder<>([&scene, &visited](Entity entity) {
					visited.push_back(entity);
					scene.DestroyEntity(entity);
				});
				CHECK(scene.GetEntityCount() == 2);
			}
			CHECK(visited == std::vector<Entity>{ root, left });
			scene.FlushStructuralChanges();
			CHECK(scene.GetEntityCount() == 0);

			// The guard ended with each walk: creating and reparenting work again
			const Entity parent = scene.CreateEntity("Parent", generator.Next());
			const Entity child = scene.CreateEntity("Child", generator.Next());
			CHECK(scene.SetParent(child, parent, false).IsOk());
			CHECK(scene.GetSceneOrder() == std::vector<Entity>{ parent, child });
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Scene: ValidateEntityName and ValidateTag accept 1-256 and 1-64 code points without control "
				  "characters")
		{
			CHECK(Scene::ValidateEntityName("Board").IsOk());
			CHECK(Scene::ValidateEntityName("Grüne Kiste ✓").IsOk());
			CHECK(Scene::ValidateEntityName(Repeat("é", 256)).IsOk());
			CHECK_FALSE(Scene::ValidateEntityName(Repeat("é", 257)).IsOk());
			CHECK_FALSE(Scene::ValidateEntityName("Line\nBreak").IsOk());
			CHECK_FALSE(Scene::ValidateEntityName("\xff").IsOk());

			// Failures carry the caller's code and pointer
			const Result<void> empty = Scene::ValidateEntityName("", "/Entities/3/Name", ErrorCode::ParseError);
			REQUIRE_FALSE(empty.IsOk());
			CHECK(empty.GetError().Code == ErrorCode::ParseError);
			CHECK(empty.GetError().Pointer == "/Entities/3/Name");
			const Result<void> control = Scene::ValidateEntityName("Tab\tbed");
			REQUIRE_FALSE(control.IsOk());
			CHECK(control.GetError().Code == ErrorCode::InvalidArgument);

			CHECK(Scene::ValidateTag("Enemy").IsOk());
			CHECK(Scene::ValidateTag(Repeat("é", 64)).IsOk());
			CHECK_FALSE(Scene::ValidateTag(Repeat("a", 65)).IsOk());
			CHECK_FALSE(Scene::ValidateTag("").IsOk());
			const Result<void> tag = Scene::ValidateTag("Bell\a", "/Tags/0", ErrorCode::ParseError);
			REQUIRE_FALSE(tag.IsOk());
			CHECK(tag.GetError().Code == ErrorCode::ParseError);
			CHECK(tag.GetError().Pointer == "/Tags/0");
		}

		TEST_CASE("Scene: ValidateEntityName and ValidateTag reject ill-formed UTF-8, surrogates, overlongs and C1 "
				  "controls")
		{
			// Ill-formed UTF-8 (RFC 3629) fails names and tags alike, and the message names the offset of the first
			// byte that starts no well-formed sequence
			struct IllFormedText
			{
				std::string_view Text = {};
				size_t Offset = 0;
			};
			constexpr std::array<IllFormedText, 13> IllFormedTexts = {
				IllFormedText{ .Text = "Name\xC3", .Offset = 4 },         // A two-byte sequence cut off at the end
				IllFormedText{ .Text = "\xE2\x9C", .Offset = 0 },         // A three-byte sequence cut short
				IllFormedText{ .Text = "A\xF0\x9F\x98", .Offset = 1 },    // A four-byte sequence cut short
				IllFormedText{ .Text = "\xC3(", .Offset = 0 },            // A lead byte without its continuation
				IllFormedText{ .Text = "ab\x80", .Offset = 2 },           // A continuation byte without a lead
				IllFormedText{ .Text = "\xED\xA0\x80", .Offset = 0 },     // U+D800, a surrogate
				IllFormedText{ .Text = "x\xED\xBF\xBF", .Offset = 1 },    // U+DFFF, a surrogate
				IllFormedText{ .Text = "\xC0\xAF", .Offset = 0 },         // '/' as an overlong two-byte sequence
				IllFormedText{ .Text = "\xE0\x80\xAF", .Offset = 0 },     // '/' as an overlong three-byte sequence
				IllFormedText{ .Text = "\xF0\x80\x80\xAF", .Offset = 0 }, // '/' as an overlong four-byte sequence
				IllFormedText{ .Text = "\xF4\x90\x80\x80", .Offset = 0 }, // U+110000, above U+10FFFF
				IllFormedText{ .Text = "\xF5\x80\x80\x80", .Offset = 0 }, // A lead byte of no Unicode value
				IllFormedText{ .Text = "\xFF", .Offset = 0 },             // A byte that UTF-8 never uses
			};
			for (size_t index = 0; index < IllFormedTexts.size(); index++)
			{
				CAPTURE(index);
				const IllFormedText& illFormed = IllFormedTexts[index];
				const std::string place = fmt::format("at offset {} ", illFormed.Offset);
				const Result<void> name = Scene::ValidateEntityName(illFormed.Text);
				REQUIRE_FALSE(name.IsOk());
				CHECK(Contains(name.GetError().Message, "is not valid UTF-8"));
				CHECK(Contains(name.GetError().Message, place));
				const Result<void> tag = Scene::ValidateTag(illFormed.Text);
				REQUIRE_FALSE(tag.IsOk());
				CHECK(Contains(tag.GetError().Message, place));
			}

			// Unicode's Cc controls, C0, DEL and C1 alike, fail with their U+XXXX and byte offset
			struct ControlText
			{
				std::string_view Text = {};
				std::string_view CodePoint = {};
				size_t Offset = 0;
			};
			constexpr std::array<ControlText, 6> ControlTexts = {
				ControlText{ .Text = std::string_view("Nul\0Byte", 8), .CodePoint = "U+0000", .Offset = 3 },
				ControlText{ .Text = "Unit\x1F", .CodePoint = "U+001F", .Offset = 4 },
				ControlText{ .Text = "Del\x7F", .CodePoint = "U+007F", .Offset = 3 },
				ControlText{ .Text = "\xC2\x80", .CodePoint = "U+0080", .Offset = 0 },
				ControlText{ .Text = "Next\xC2\x85Line", .CodePoint = "U+0085", .Offset = 4 },
				ControlText{ .Text = "\xC2\x9F", .CodePoint = "U+009F", .Offset = 0 },
			};
			for (const ControlText& control : ControlTexts)
			{
				CAPTURE(control.CodePoint);
				const std::string place = fmt::format("{} at offset {}", control.CodePoint, control.Offset);
				const Result<void> name = Scene::ValidateEntityName(control.Text);
				REQUIRE_FALSE(name.IsOk());
				CHECK(Contains(name.GetError().Message, place));
				const Result<void> tag = Scene::ValidateTag(control.Text);
				REQUIRE_FALSE(tag.IsOk());
				CHECK(Contains(tag.GetError().Message, place));
			}

			// Their neighbours pass: U+0020, U+007E and U+00A0 beside the controls, U+D7FF and U+E000 beside the
			// surrogates, and the last code points of the three- and four-byte forms, U+FFFF and U+10FFFF
			constexpr std::array<std::string_view, 7> Neighbours = { " ", "~", "\xC2\xA0", "\xED\x9F\xBF",
				"\xEE\x80\x80", "\xEF\xBF\xBF", "\xF4\x8F\xBF\xBF" };
			for (size_t index = 0; index < Neighbours.size(); index++)
			{
				CAPTURE(index);
				const std::string_view neighbour = Neighbours[index];
				CHECK(Scene::ValidateEntityName(neighbour).IsOk());
				CHECK(Scene::ValidateTag(neighbour).IsOk());
			}

			// Lengths count code points, not bytes: 256 four-byte code points (1,024 bytes) are a name and 257 are
			// not, as 64 and 65 are for tags
			const std::string grinning = "\xF0\x9F\x98\x80"; // U+1F600
			CHECK(Scene::ValidateEntityName(Repeat(grinning, 256)).IsOk());
			const Result<void> longName = Scene::ValidateEntityName(Repeat(grinning, 257));
			REQUIRE_FALSE(longName.IsOk());
			CHECK(Contains(longName.GetError().Message, "has 257 code points; at most 256"));
			CHECK(Scene::ValidateTag(Repeat(grinning, 64)).IsOk());
			const Result<void> longTag = Scene::ValidateTag(Repeat(grinning, 65));
			REQUIRE_FALSE(longTag.IsOk());
			CHECK(Contains(longTag.GetError().Message, "has 65 code points; at most 64"));

			// The first problem in text order is reported: a control before an ill-formed byte, either before a length
			const Result<void> controlFirst = Scene::ValidateEntityName("\x7F\xFF");
			REQUIRE_FALSE(controlFirst.IsOk());
			CHECK(Contains(controlFirst.GetError().Message, "U+007F at offset 0"));
			const Result<void> encodingFirst = Scene::ValidateEntityName(Repeat("a", 300) + "\xFF");
			REQUIRE_FALSE(encodingFirst.IsOk());
			CHECK(Contains(encodingFirst.GetError().Message, "at offset 300 "));

			// The caller's code and pointer pass through; the message starts with the subject and the hint states the
			// rule
			const Result<void> surrogate =
				Scene::ValidateEntityName("\xED\xA0\x80", "/Entities/7/Name", ErrorCode::ParseError);
			REQUIRE_FALSE(surrogate.IsOk());
			CHECK(surrogate.GetError().Code == ErrorCode::ParseError);
			CHECK(surrogate.GetError().Pointer == "/Entities/7/Name");
			CHECK(surrogate.GetError().Message.starts_with("The entity name "));
			CHECK(Contains(surrogate.GetError().Hint, "1 to 256 Unicode code points"));
			const Result<void> nextLine = Scene::ValidateTag("Bell\xC2\x85", "/Entities/7/Components/Tag/Tags/2");
			REQUIRE_FALSE(nextLine.IsOk());
			CHECK(nextLine.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(nextLine.GetError().Pointer == "/Entities/7/Components/Tag/Tags/2");
			CHECK(nextLine.GetError().Message.starts_with("The tag "));
			CHECK(Contains(nextLine.GetError().Hint, "1 to 64 Unicode code points"));
			const Result<void> overlong = Scene::ValidateTag("\xC0\xAF", {}, ErrorCode::ParseError);
			REQUIRE_FALSE(overlong.IsOk());
			CHECK(overlong.GetError().Code == ErrorCode::ParseError);
			CHECK(overlong.GetError().Pointer.empty());
		}

		TEST_CASE("Scene: invariants hold after 1,000 seeded random operations")
		{
			constexpr uint64_t Seed = 1234;
			CAPTURE(Seed);
			Random random(Seed);
			UUIDGenerator generator(Random(Seed + 1).GetState());
			Scene scene("Property");

			for (uint32_t operation = 0; operation < 1000; operation++)
			{
				CAPTURE(operation);
				const std::vector<Entity> entities = scene.GetSceneOrder();
				const int64_t kind = entities.empty() ? 0 : random.Integer(0, 6);
				if (kind == 0)
				{
					// Create, as a root or under a random entity
					const bool isRoot = entities.empty() || random.Value() < 0.3;
					const Entity parent = isRoot ? Entity() : PickEntity(random, entities);
					const Entity created = scene.CreateEntity("Node", generator.Next());
					REQUIRE(created.IsValid());
					if (parent.IsValid())
						CHECK(scene.SetParent(created, parent, false).IsOk());
				}
				else if (kind == 1)
				{
					scene.DestroyEntity(PickEntity(random, entities));
				}
				else if (kind == 2)
				{
					// Reparent anywhere: cycles fail and change nothing
					const Entity child = PickEntity(random, entities);
					const Entity parent = random.Value() < 0.2 ? Entity() : PickEntity(random, entities);
					const bool isCycle = parent.IsValid() && (parent == child || scene.IsDescendantOf(parent, child));
					const auto siblingIndex = static_cast<uint32_t>(random.Integer(0, 4));
					const bool keepWorldTransform = random.Value() < 0.5;
					CHECK(scene.SetParent(child, parent, keepWorldTransform, siblingIndex).IsOk() == !isCycle);
				}
				else if (kind == 3)
				{
					Entity entity = PickEntity(random, entities);
					entity.SetActive(!entity.IsActive());
				}
				else if (kind == 4)
				{
					// At most one collider per entity
					Entity entity = PickEntity(random, entities);
					if (entity.HasComponent<BoxColliderComponent>())
						entity.RemoveComponent<BoxColliderComponent>();
					else
						entity.AddComponent<BoxColliderComponent>();
				}
				else if (kind == 5)
				{
					Entity entity = PickEntity(random, entities);
					const std::string tag = random.Value() < 0.5 ? "Red" : "Blue";
					if (!entity.AddTag(tag))
						CHECK(entity.RemoveTag(tag));
				}
				else
				{
					// Deferred requests change nothing until the flush (invariant 4)
					Entity target = PickEntity(random, entities);
					const bool wasActive = target.IsActive();
					const size_t count = scene.GetEntityCount();
					{
						const DeferralScope deferral(scene);
						target.SetActive(!wasActive);
						scene.DestroyEntity(PickEntity(random, entities));
						CHECK(target.IsActive() == wasActive);
						CHECK(scene.GetEntityCount() == count);
					}
					scene.FlushStructuralChanges();
				}

				std::string failure;
				REQUIRE_MESSAGE(scene.CheckInvariants(failure), failure);
			}
		}

		TEST_CASE("Scene: CreateEntity fails cleanly at MaxEntities")
		{
			// The million-entity case of WP 3.3; Instantiate's is WP 3.4's (Scene: Instantiate fails cleanly at
			// MaxEntities)
			Scene scene("Capacity");
			UUIDGenerator generator(Random(1234).GetState());
			for (uint32_t index = 0; index + 1 < Scene::MaxEntities; index++)
				scene.CreateEntity("Filler", generator.Next());
			REQUIRE(scene.GetEntityCount() == Scene::MaxEntities - 1);

			// The last slot fills; the next creation is refused with one error log and changes nothing
			const Entity last = scene.CreateEntity("Last", generator.Next());
			REQUIRE(last.IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			const UUID refusedID = generator.Next();
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxEntities");
				CHECK_FALSE(scene.CreateEntity("Overflow", refusedID).IsValid());
			}
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			CHECK_FALSE(scene.FindEntityByUUID(refusedID).IsValid());

			// A destroyed entity frees its slot for the next creation
			scene.DestroyEntity(last);
			CHECK(scene.GetEntityCount() == Scene::MaxEntities - 1);
			const Entity replacement = scene.CreateEntity("Replacement", refusedID);
			CHECK(replacement.IsValid());
			CHECK(scene.FindEntityByUUID(refusedID) == replacement);
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Scene: CreateEntity at MaxEntities returns an invalid Entity with one error log")
		{
			// The capacity proof by index, beside the case above. No observer listens, so the case times the scene
			// alone. A fresh scene hands out the indices 0, 1, 2 and so on, so the last of MaxEntities entities holds
			// the highest.
			constexpr uint32_t HighestIndex = Scene::MaxEntities - 1;
			Scene scene("Full");
			UUIDGenerator generator(Random(1234).GetState());
			Entity middle;
			Entity last;
			for (uint32_t index = 0; index < Scene::MaxEntities; index++)
			{
				const Entity entity = scene.CreateEntity("Filler", generator.Next());
				if (index == Scene::MaxEntities / 2)
					middle = entity;
				last = entity;
			}
			REQUIRE(scene.GetEntityCount() == Scene::MaxEntities);
			REQUIRE(last.IsValid());
			CHECK(scene.GetEntityIndex(last) == HighestIndex);
			CHECK(scene.FindEntityByIndex(HighestIndex) == last);
			CHECK_FALSE(scene.FindEntityByIndex(Scene::MaxEntities).IsValid());

			// One more is refused with an invalid Entity and one error log that names the cap and the refused entity
			const UUID refusedID = generator.Next();
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "MaxEntities", 1);
				const Entity refused = scene.CreateEntity("Overflow", refusedID);
				CHECK_FALSE(refused.IsValid());
				CHECK(refused.GetScene() == nullptr);
				const std::vector<LogEntry> errors = capture.GetEntries(LogLevel::Error);
				REQUIRE(errors.size() == 1);
				CHECK(Contains(errors.front().Message, "'Overflow'"));
				CHECK(Contains(errors.front().Message, refusedID.ToString()));
			}
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);
			CHECK_FALSE(scene.FindEntityByUUID(refusedID).IsValid());
			CHECK(scene.FindEntityByIndex(HighestIndex) == last);

			// Destroying an entity frees its slot. The next creation recycles that slot with a new version, while scene
			// order still appends the new entity as the last root.
			const uint32_t freedIndex = scene.GetEntityIndex(middle);
			scene.DestroyEntity(middle);
			CHECK_FALSE(middle.IsValid());
			CHECK(scene.GetEntityCount() == Scene::MaxEntities - 1);
			CHECK_FALSE(scene.FindEntityByIndex(freedIndex).IsValid());
			const Entity recreated = scene.CreateEntity("Recreated", refusedID);
			REQUIRE(recreated.IsValid());
			CHECK(recreated != middle);
			CHECK(scene.GetEntityIndex(recreated) == freedIndex);
			CHECK(scene.FindEntityByIndex(freedIndex) == recreated);
			CHECK(scene.FindEntityByUUID(refusedID) == recreated);
			CHECK(scene.GetSiblingIndex(recreated) == HighestIndex);
			CHECK(scene.GetEntityCount() == Scene::MaxEntities);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Scene: CheckInvariants names each corrupted rule")
		{
			// Each corruption breaks a fresh Figure through public component access: the components themselves, or a
			// view's storage for the rules that only Scene maintains (core components, active state, one collider).
			// CheckInvariants must return false without asserting or hanging, and name the rule and the entity.
			const std::array<Corruption, 19> corruptions = {
				Corruption{ .Label = "a null ID",
					.Rule = "Invariant 1 (identity)",
					.Detail = "has a null ID",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Arm.GetComponent<IDComponent>().ID = UUID();
							return figure.Arm;
						} },
				Corruption{ .Label = "a duplicate ID",
					.Rule = "Invariant 1 (identity)",
					.Detail = "has the ID of",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Hand.GetComponent<IDComponent>().ID = figure.Arm.GetUUID();
							return figure.Hand;
						} },
				Corruption{ .Label = "an ID that the UUID map does not hold",
					.Rule = "Invariant 1 (UUID map)",
					.Detail = "is not in the UUID map",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator& generator) {
							figure.Leg.GetComponent<IDComponent>().ID = generator.Next();
							return figure.Leg;
						} },
				Corruption{ .Label = "a missing core component",
					.Rule = "Invariant 1 (core components)",
					.Detail = "has no WorldTransformComponent",
					.Corrupt =
						[](Scene& scene, Figure& figure, UUIDGenerator&) {
							static_cast<void>(
								scene.GetAllEntitiesWith<WorldTransformComponent>().storage()->remove(figure.Leg));
							return figure.Leg;
						} },
				Corruption{ .Label = "a Parent without the matching Children entry",
					.Rule = "Invariant 2 (forest)",
					.Detail = "but is not in its Children",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Lone.GetComponent<RelationshipComponent>().Parent = figure.Root.GetUUID();
							return figure.Lone;
						} },
				Corruption{ .Label = "a Children entry without the matching Parent",
					.Rule = "Invariant 2 (forest)",
					.Detail = "but it has no parent",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Root.GetComponent<RelationshipComponent>().Children.push_back(figure.Lone.GetUUID());
							return figure.Lone;
						} },
				Corruption{ .Label = "a child listed twice",
					.Rule = "Invariant 2 (forest)",
					.Detail = "is listed twice in the Children of",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Arm.GetComponent<RelationshipComponent>().Children.push_back(figure.Hand.GetUUID());
							return figure.Hand;
						} },
				Corruption{ .Label = "a Children UUID with no entity",
					.Rule = "Invariant 2 (forest)",
					.Detail = "which is no live entity",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator& generator) {
							figure.Leg.GetComponent<RelationshipComponent>().Children.push_back(generator.Next());
							return figure.Leg;
						} },
				Corruption{ .Label = "an entity without a parent outside the root list",
					.Rule = "Invariant 2 (roots)",
					.Detail = "has no parent, but is not in the root list",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							std::erase(
								figure.Root.GetComponent<RelationshipComponent>().Children, figure.Leg.GetUUID());
							figure.Leg.GetComponent<RelationshipComponent>().Parent = UUID();
							return figure.Leg;
						} },
				Corruption{ .Label = "a root with a parent",
					.Rule = "Invariant 2 (roots)",
					.Detail = "is in the root list, but has the parent",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Lone.GetComponent<RelationshipComponent>().Parent = figure.Leg.GetUUID();
							figure.Leg.GetComponent<RelationshipComponent>().Children.push_back(figure.Lone.GetUUID());
							return figure.Lone;
						} },
				Corruption{ .Label = "a detached two-entity parent cycle",
					.Rule = "Invariant 2 (no cycles)",
					.Detail = "is not reached from the roots",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							// Arm and Hand become each other's parent, and Root no longer lists Arm
							std::erase(
								figure.Root.GetComponent<RelationshipComponent>().Children, figure.Arm.GetUUID());
							figure.Arm.GetComponent<RelationshipComponent>().Parent = figure.Hand.GetUUID();
							figure.Hand.GetComponent<RelationshipComponent>().Children.push_back(figure.Arm.GetUUID());
							return figure.Arm;
						} },
				Corruption{ .Label = "a missing InactiveInHierarchy below a disabled entity",
					.Rule = "Invariant 3 (active state)",
					.Detail = "lacks InactiveInHierarchy",
					.Corrupt =
						[](Scene& scene, Figure& figure, UUIDGenerator&) {
							figure.Root.SetActive(false);
							static_cast<void>(
								scene.GetAllEntitiesWith<InactiveInHierarchyComponent>().storage()->remove(
									figure.Hand));
							return figure.Hand;
						} },
				Corruption{ .Label = "InactiveInHierarchy on an active entity",
					.Rule = "Invariant 3 (active state)",
					.Detail = "has InactiveInHierarchy, but neither it nor an ancestor is disabled",
					.Corrupt =
						[](Scene& scene, Figure& figure, UUIDGenerator&) {
							scene.GetAllEntitiesWith<InactiveInHierarchyComponent>().storage()->emplace(figure.Leg);
							return figure.Leg;
						} },
				Corruption{ .Label = "two colliders",
					.Rule = "Invariant 3 (colliders)",
					.Detail = "holds 2 colliders",
					.Corrupt =
						[](Scene& scene, Figure& figure, UUIDGenerator&) {
							figure.Arm.AddComponent<BoxColliderComponent>();
							static_cast<void>(
								scene.GetAllEntitiesWith<SphereColliderComponent>().storage()->emplace(figure.Arm));
							return figure.Arm;
						} },
				Corruption{ .Label = "an invalid name",
					.Rule = "Invariant 3 (name)",
					.Detail = "the control character U+000A at offset 4",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Hand.GetComponent<NameComponent>().Name = "Line\nBreak";
							return figure.Hand;
						} },
				Corruption{ .Label = "a Scale below MinimumScale",
					.Rule = "Invariant 3 (transform)",
					.Detail = "has a Scale component below MinimumScale",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Leg.GetComponent<TransformComponent>().Scale = { 1.0f, 1.0e-7f, 1.0f };
							return figure.Leg;
						} },
				Corruption{ .Label = "a NaN translation",
					.Rule = "Invariant 3 (transform)",
					.Detail = "has a Transform that is not finite",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							figure.Arm.GetComponent<TransformComponent>().Translation.x =
								std::numeric_limits<float>::quiet_NaN();
							return figure.Arm;
						} },
				Corruption{ .Label = "a duplicate tag",
					.Rule = "Invariant 3 (tags)",
					.Detail = "lists the tag 'Red' twice",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							static_cast<void>(figure.Lone.AddTag("Red"));
							figure.Lone.GetComponent<TagComponent>().Tags.push_back("Red");
							return figure.Lone;
						} },
				Corruption{ .Label = "an invalid tag",
					.Rule = "Invariant 3 (tags)",
					.Detail = "has an invalid tag",
					.Corrupt =
						[](Scene&, Figure& figure, UUIDGenerator&) {
							static_cast<void>(figure.Lone.AddTag("Red"));
							figure.Lone.GetComponent<TagComponent>().Tags.front().clear();
							return figure.Lone;
						} },
			};

			for (const Corruption& corruption : corruptions)
			{
				CAPTURE(corruption.Label);
				Scene scene("Corrupted");
				UUIDGenerator generator(Random(1234).GetState());
				Figure figure;
				REQUIRE(BuildFigure(scene, generator, figure));
				std::string failure;
				REQUIRE_MESSAGE(scene.CheckInvariants(failure), failure);

				const Entity named = corruption.Corrupt(scene, figure, generator);
				const std::string description = DescribeForInvariants(named);
				CHECK_FALSE(scene.CheckInvariants(failure));
				CAPTURE(failure);
				CHECK(Contains(failure, corruption.Rule));
				CHECK(Contains(failure, corruption.Detail));
				CHECK(Contains(failure, description));
			}
		}
	}

}
