#include "oxpch.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneObserver.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"
#include "Unit/Scene/Core/ComponentLabels.h"

#include <doctest/doctest.h>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		std::vector<std::string> GetNames(const std::vector<Entity>& entities)
		{
			std::vector<std::string> names;
			names.reserve(entities.size());
			for (const Entity entity : entities)
				names.push_back(entity.GetName());
			return names;
		}

		// "OK", "InvalidArgument" or "Other error": the outcome of a SetParent call
		std::string DescribeOutcome(const Result<void>& result)
		{
			if (result.IsOk())
				return "OK";
			return result.GetError().Code == ErrorCode::InvalidArgument ? "InvalidArgument" : "Other error";
		}

		// Records OnActiveInHierarchyChanged and OnParentChanged as lines in the order received, and inside
		// OnEntitiesDestroying tries to move each dying entity under bystander and bystander under it, recording each
		// outcome
		class ReparentingObserver final : public SceneObserver
		{
		public:
			ReparentingObserver(Scene& scene, Entity bystander)
				: m_Scene(scene), m_Bystander(bystander)
			{}

			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				for (const Entity entity : entities)
				{
					m_Outcomes.push_back(DescribeOutcome(m_Scene.SetParent(entity, m_Bystander, false)));
					m_Outcomes.push_back(DescribeOutcome(m_Scene.SetParent(m_Bystander, entity, true)));
				}
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity entity) override { m_Events.push_back("Parent " + entity.GetName()); }
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				for (const Entity entity : entities)
					m_Events.push_back("Active " + entity.GetName());
			}

			std::vector<std::string> TakeEvents() { return std::exchange(m_Events, {}); }
			const std::vector<std::string>& GetOutcomes() const { return m_Outcomes; }
		private:
			Scene& m_Scene;
			Entity m_Bystander;
			std::vector<std::string> m_Events;
			std::vector<std::string> m_Outcomes;
		};

		// Records every notification as one line: the callback, then the names of its entities in the order received
		class EventRecorder final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity> entities) override { Record("Created", entities); }
			void OnComponentAdded(Entity entity, const ComponentDescriptor& component) override
			{
				m_Events.push_back("Added " + entity.GetName() + " " + Testing::GetComponentLabel(component));
			}
			void OnEntitiesDestroying(std::span<const Entity> entities) override { Record("Destroying", entities); }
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

		// Keeps the entities of each OnActiveInHierarchyChanged and OnEntitiesDestroying call as handles, one list per
		// call, and ignores the other callbacks. It reads no names, so a call with 100,000 entities stays cheap.
		class BatchObserver final : public SceneObserver
		{
		public:
			void OnEntitiesCreated(std::span<const Entity>) override {}
			void OnComponentAdded(Entity, const ComponentDescriptor&) override {}
			void OnEntitiesDestroying(std::span<const Entity> entities) override
			{
				m_Destroyed.emplace_back(entities.begin(), entities.end());
			}
			void OnComponentRemoving(Entity, const ComponentDescriptor&) override {}
			void OnParentChanged(Entity) override {}
			void OnActiveInHierarchyChanged(std::span<const Entity> entities) override
			{
				m_Flipped.emplace_back(entities.begin(), entities.end());
			}

			// The entities of each call so far, one list per call in call order
			std::vector<std::vector<Entity>> TakeFlipped() { return std::exchange(m_Flipped, {}); }
			std::vector<std::vector<Entity>> TakeDestroyed() { return std::exchange(m_Destroyed, {}); }
		private:
			std::vector<std::vector<Entity>> m_Flipped;
			std::vector<std::vector<Entity>> m_Destroyed;
		};

		// Whether two transforms hold bitwise-equal values
		bool IsSameTransform(const TransformComponent& actual, const TransformComponent& expected)
		{
			return actual.Translation == expected.Translation && actual.Rotation == expected.Rotation
				&& actual.Scale == expected.Scale;
		}

		// Whether every element of actual lies within tolerance of expected, relative to the element's magnitude
		bool IsNear(const glm::mat4& actual, const glm::mat4& expected, float tolerance = 1.0e-5f)
		{
			for (glm::length_t column = 0; column < 4; column++)
			{
				for (glm::length_t row = 0; row < 4; row++)
				{
					const float scale = std::max(1.0f, std::abs(expected[column][row]));
					if (std::abs(actual[column][row] - expected[column][row]) > tolerance * scale)
						return false;
				}
			}
			return true;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Hierarchy: SetParent rejects cycles and foreign entities, and inserts and reorders by sibling index")
		{
			Scene scene("Main");
			Scene other("Other");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity parent = scene.CreateEntity("Parent", generator.Next());
			const Entity a = scene.CreateEntity("A", generator.Next());
			const Entity b = scene.CreateEntity("B", generator.Next());
			const Entity c = scene.CreateEntity("C", generator.Next());

			REQUIRE(scene.SetParent(a, parent, false).IsOk());
			REQUIRE(scene.SetParent(b, parent, false).IsOk());
			REQUIRE(scene.SetParent(c, parent, false, 0).IsOk());
			CHECK(scene.GetChildren(parent) == std::vector<Entity>{ c, a, b });
			CHECK(scene.GetSiblingIndex(a) == 1);
			CHECK(a.GetParent() == parent);
			CHECK(a.GetComponent<RelationshipComponent>().Parent == parent.GetUUID());
			CHECK(parent.GetComponent<RelationshipComponent>().Children
				== std::vector<UUID>{ c.GetUUID(), a.GetUUID(), b.GetUUID() });

			// Within one parent the index is the one after the removal, and too large an index appends
			REQUIRE(scene.SetParent(c, parent, false, 2).IsOk());
			CHECK(scene.GetChildren(parent) == std::vector<Entity>{ a, b, c });
			REQUIRE(scene.SetParent(a, parent, false, 100).IsOk());
			CHECK(scene.GetChildren(parent) == std::vector<Entity>{ b, c, a });

			// A cycle fails and changes nothing
			const Result<void> ownParent = scene.SetParent(parent, parent, false);
			REQUIRE_FALSE(ownParent.IsOk());
			CHECK(ownParent.GetError().Code == ErrorCode::InvalidArgument);
			const Result<void> cycle = scene.SetParent(parent, a, false);
			REQUIRE_FALSE(cycle.IsOk());
			CHECK(cycle.GetError().Code == ErrorCode::InvalidArgument);
			CHECK_FALSE(parent.GetParent().IsValid());
			CHECK(scene.GetChildren(parent) == std::vector<Entity>{ b, c, a });

			// An entity of another scene is no parent
			const Entity foreign = other.CreateEntity("Foreign", generator.Next());
			const Result<void> foreignParent = scene.SetParent(a, foreign, false);
			REQUIRE_FALSE(foreignParent.IsOk());
			CHECK(foreignParent.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(a.GetParent() == parent);

			// An invalid parent makes a root at the sibling index among the roots
			REQUIRE(scene.SetParent(b, Entity(), false, 0).IsOk());
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ b, parent });
			CHECK(scene.GetChildren(parent) == std::vector<Entity>{ c, a });
			CHECK(b.GetComponent<RelationshipComponent>().Parent.IsNull());
			CHECK(scene.IsDescendantOf(a, parent));
			CHECK_FALSE(scene.IsDescendantOf(parent, parent));
			CHECK_FALSE(scene.IsDescendantOf(b, parent));

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Hierarchy: scene order is depth-first pre-order in sibling order")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			// Created in an order unlike the hierarchy's, so scene order cannot follow EnTT ids or creation
			Entity c = scene.CreateEntity("C", generator.Next());
			Entity a2 = scene.CreateEntity("A2", generator.Next());
			Entity r2 = scene.CreateEntity("R2", generator.Next());
			Entity a = scene.CreateEntity("A", generator.Next());
			Entity b = scene.CreateEntity("B", generator.Next());
			Entity a1 = scene.CreateEntity("A1", generator.Next());
			Entity r1 = scene.CreateEntity("R1", generator.Next());
			REQUIRE(scene.SetParent(r1, Entity(), false, 0).IsOk());
			REQUIRE(scene.SetParent(c, r2, false).IsOk());
			REQUIRE(scene.SetParent(b, r1, false).IsOk());
			REQUIRE(scene.SetParent(a, r1, false, 0).IsOk());
			REQUIRE(scene.SetParent(a2, a, false).IsOk());
			REQUIRE(scene.SetParent(a1, a, false, 0).IsOk());

			const std::vector<std::string> order = { "R1", "A", "A1", "A2", "B", "R2", "C" };
			CHECK(GetNames(scene.GetSceneOrder()) == order);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ r1, r2 });
			CHECK(scene.GetChildren(a) == std::vector<Entity>{ a1, a2 });
			std::vector<std::string> visited;
			scene.ForEachInSceneOrder<>([&visited](Entity visit) { visited.push_back(visit.GetName()); });
			CHECK(visited == order);

			// Filtered walks, tags and names follow the same order
			c.AddComponent<BoxColliderComponent>();
			b.AddComponent<BoxColliderComponent>();
			a1.AddComponent<BoxColliderComponent>();
			std::vector<std::string> withCollider;
			scene.ForEachInSceneOrder<BoxColliderComponent>(
				[&withCollider](Entity visit) { withCollider.push_back(visit.GetName()); });
			CHECK(withCollider == std::vector<std::string>{ "A1", "B", "C" });
			CHECK(c.AddTag("Crate"));
			CHECK(a1.AddTag("Crate"));
			CHECK(scene.FindAllWithTag("Crate") == std::vector<Entity>{ a1, c });
			const Entity laterTwin = scene.CreateEntity("Twin", generator.Next());
			const Entity earlierTwin = scene.CreateEntity("Twin", generator.Next());
			REQUIRE(scene.SetParent(laterTwin, r2, false).IsOk());
			REQUIRE(scene.SetParent(earlierTwin, b, false).IsOk());
			CHECK(scene.FindEntityByName("Twin") == earlierTwin);

			// "First active" lookups take the first active-in-hierarchy match in scene order
			c.AddComponent<CameraComponent>();
			a2.AddComponent<CameraComponent>();
			r2.AddComponent<EnvironmentComponent>();
			a1.AddComponent<EnvironmentComponent>();
			CHECK(scene.FindPrimaryCamera() == a2);
			CHECK(scene.FindFirstActive<EnvironmentComponent>() == a1);
			a.SetActive(false);
			CHECK(scene.FindPrimaryCamera() == c);
			CHECK(scene.FindFirstActive<EnvironmentComponent>() == r2);
			// Inactive entities stay in lookups and in scene order
			CHECK(scene.FindEntityByName("A2") == a2);
			CHECK(GetNames(scene.GetSceneOrder())
				== std::vector<std::string>{ "R1", "A", "A1", "A2", "B", "Twin", "R2", "C", "Twin" });

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Hierarchy: SetParent keeps the world transform")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity parent = scene.CreateEntity("Parent", generator.Next());
			Entity child = scene.CreateEntity("Child", generator.Next());
			parent.GetComponent<TransformComponent>() = TransformComponent{
				.Translation = { 1.0f, 2.0f, 3.0f }, .Rotation = { 0.0f, 90.0f, 0.0f }, .Scale = { 2.0f, 2.0f, 2.0f }
			};
			const TransformComponent childLocal = {
				.Translation = { 5.0f, 0.0f, -1.0f }, .Rotation = { 10.0f, 20.0f, 30.0f }, .Scale = { 1.0f, 0.5f, 1.0f }
			};
			child.GetComponent<TransformComponent>() = childLocal;
			const glm::mat4 childWorld = scene.ComputeWorldTransform(child);

			// Keeping the world transform rewrites the local one: Decompose(inverse(newParentWorld) · oldWorld)
			REQUIRE(scene.SetParent(child, parent, true).IsOk());
			CHECK(child.GetParent() == parent);
			CHECK(IsNear(scene.ComputeWorldTransform(child), childWorld));

			// Without it the local transform stays and the world one follows the new parent
			child.GetComponent<TransformComponent>() = childLocal;
			REQUIRE(scene.SetParent(child, Entity(), false).IsOk());
			CHECK(IsNear(scene.ComputeWorldTransform(child), childWorld));
			REQUIRE(scene.SetParent(child, parent, false).IsOk());
			CHECK(child.GetComponent<TransformComponent>().Translation == childLocal.Translation);
			CHECK(IsNear(scene.ComputeWorldTransform(child), scene.ComputeWorldTransform(parent) * childWorld));

			// Under a non-uniformly scaled parent a rotated child would need shear: dropped with one warning that
			// names the child and the nearest non-uniformly scaled ancestor (the new parent's chain first), and the
			// call still succeeds
			Entity stretched = scene.CreateEntity("StretchedParent", generator.Next());
			stretched.GetComponent<TransformComponent>().Scale = { 1.0f, 3.0f, 1.0f };
			Entity sheared = scene.CreateEntity("ShearedChild", generator.Next());
			sheared.GetComponent<TransformComponent>().Rotation = { 0.0f, 0.0f, 45.0f };
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "ShearedChild");
				capture.Expect(LogLevel::Warning, "StretchedParent");
				CHECK(scene.SetParent(sheared, stretched, true).IsOk());
				const std::vector<LogEntry> warnings = capture.GetEntries(LogLevel::Warning);
				CHECK(std::ranges::any_of(warnings, [](const LogEntry& entry) {
					return entry.Message.find("ShearedChild") != std::string::npos
						&& entry.Message.find("StretchedParent") != std::string::npos;
				}));
			}
			CHECK(sheared.GetParent() == stretched);

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Hierarchy: SetParent refreshes active state, reports flips before OnParentChanged and ignores an "
				  "identical call")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			Entity shelf = scene.CreateEntity("Shelf", generator.Next());
			const Entity book = scene.CreateEntity("Book", generator.Next());
			Entity box = scene.CreateEntity("Box", generator.Next());
			const Entity lid = scene.CreateEntity("Lid", generator.Next());
			const Entity hinge = scene.CreateEntity("Hinge", generator.Next());
			const Entity latch = scene.CreateEntity("Latch", generator.Next());
			Entity hidden = scene.CreateEntity("Hidden", generator.Next());
			REQUIRE(scene.SetParent(book, shelf, false).IsOk());
			REQUIRE(scene.SetParent(lid, box, false).IsOk());
			REQUIRE(scene.SetParent(hinge, lid, false).IsOk());
			REQUIRE(scene.SetParent(latch, box, false).IsOk());
			REQUIRE(scene.SetParent(hidden, box, false).IsOk());
			hidden.SetActive(false);
			shelf.SetActive(false);
			shelf.GetComponent<TransformComponent>() = TransformComponent{
				.Translation = { 1.0f, 2.0f, 3.0f }, .Rotation = { 0.0f, 30.0f, 0.0f }, .Scale = { 2.0f, 1.0f, 1.0f }
			};
			const TransformComponent boxLocal = {
				.Translation = { 4.0f, 0.5f, -2.0f }, .Rotation = { 10.0f, 20.0f, 30.0f }, .Scale = { 1.0f, 1.5f, 1.0f }
			};
			box.GetComponent<TransformComponent>() = boxLocal;
			EventRecorder recorder;
			scene.SetObserver(&recorder);

			// An active subtree moved under an inactive parent flips in one callback in scene order, without Hidden,
			// which was inactive already; the move itself is reported after the flips
			REQUIRE(scene.SetParent(box, shelf, false).IsOk());
			CHECK(recorder.TakeEvents() == std::vector<std::string>{ "Active Box Lid Hinge Latch", "Parent Box" });
			CHECK(scene.GetChildren(shelf) == std::vector<Entity>{ book, box });
			for (const Entity moved : { box, lid, hinge, latch, hidden })
				CHECK_FALSE(moved.IsActiveInHierarchy());
			CHECK(box.IsActive());
			CHECK(IsSameTransform(box.GetComponent<TransformComponent>(), boxLocal));

			// A move within the same parent only reorders: no flip, and no keep-world decomposition even when asked
			// for, so the local transform stays as it was
			REQUIRE(scene.SetParent(box, shelf, true, 0).IsOk());
			CHECK(recorder.TakeEvents() == std::vector<std::string>{ "Parent Box" });
			CHECK(scene.GetChildren(shelf) == std::vector<Entity>{ box, book });
			CHECK(IsSameTransform(box.GetComponent<TransformComponent>(), boxLocal));

			// An identical call, the same parent and the same index after the removal, changes and reports nothing:
			// the first child at 0, the last child appended, and the only root at 0 or appended
			REQUIRE(scene.SetParent(box, shelf, true, 0).IsOk());
			REQUIRE(scene.SetParent(book, shelf, true).IsOk());
			REQUIRE(scene.SetParent(book, shelf, false, 7).IsOk());
			REQUIRE(scene.SetParent(shelf, Entity(), true, 0).IsOk());
			REQUIRE(scene.SetParent(shelf, Entity(), false).IsOk());
			CHECK(recorder.TakeEvents().empty());
			CHECK(scene.GetChildren(shelf) == std::vector<Entity>{ box, book });
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ shelf });
			CHECK(IsSameTransform(box.GetComponent<TransformComponent>(), boxLocal));
			CHECK_FALSE(box.IsActiveInHierarchy());

			// Back under an active parent, here the roots, the same entities flip back, Hidden still excluded
			REQUIRE(scene.SetParent(box, Entity(), false).IsOk());
			CHECK(recorder.TakeEvents() == std::vector<std::string>{ "Active Box Lid Hinge Latch", "Parent Box" });
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ shelf, box });
			CHECK(hinge.IsActiveInHierarchy());
			CHECK_FALSE(hidden.IsActiveInHierarchy());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			scene.SetObserver(nullptr);
		}

		TEST_CASE("Hierarchy: SetParent keeps the local transform with a warning when a world matrix is not finite")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			// Two scales of 1e20 multiply beyond float: the world matrix of Outer, and so of all below it, is infinite
			Entity huge = scene.CreateEntity("Huge", generator.Next());
			huge.GetComponent<TransformComponent>().Scale = { 1.0e20f, 1.0e20f, 1.0e20f };
			Entity outer = scene.CreateEntity("Outer", generator.Next());
			outer.GetComponent<TransformComponent>().Scale = { 1.0e20f, 1.0e20f, 1.0e20f };
			REQUIRE(scene.SetParent(outer, huge, false).IsOk());
			Entity crate = scene.CreateEntity("Crate", generator.Next());
			const TransformComponent crateLocal = {
				.Translation = { 1.0f, 2.0f, 3.0f }, .Rotation = { 0.0f, 45.0f, 0.0f }, .Scale = { 1.0f, 1.0f, 1.0f }
			};
			crate.GetComponent<TransformComponent>() = crateLocal;
			REQUIRE_FALSE(std::isfinite(scene.ComputeWorldTransform(outer)[0][0]));

			// Into the infinite chain and back out: each move succeeds and keeps the local transform, with one warning
			// that names the child
			for (const Entity newParent : { outer, Entity() })
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "'Crate'");
				CHECK(scene.SetParent(crate, newParent, true).IsOk());
				CHECK(crate.GetParent() == newParent);
				CHECK(IsSameTransform(crate.GetComponent<TransformComponent>(), crateLocal));
			}

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Hierarchy: a 100,000-deep chain is built, updated and destroyed without recursion")
		{
			// Every traversal must be iterative (Design/Scene.md §11). The chain is built bottom-up: each new entity
			// becomes the parent of the chain built so far, a root under a root, so every SetParent is O(1).
			constexpr uint32_t Depth = 100'000;
			Scene scene("Deep");
			UUIDGenerator generator(Random(1234).GetState());
			Entity deepest = scene.CreateEntity("Link", generator.Next());
			deepest.GetComponent<TransformComponent>().Translation = { 0.0f, 1.0f, 0.0f };
			Entity top = deepest;
			for (uint32_t link = 1; link < Depth; link++)
			{
				Entity parent = scene.CreateEntity("Link", generator.Next());
				parent.GetComponent<TransformComponent>().Translation = { 0.0f, 1.0f, 0.0f };
				REQUIRE(scene.SetParent(top, parent, false).IsOk());
				top = parent;
			}
			REQUIRE(scene.GetEntityCount() == Depth);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ top });
			CHECK(scene.IsDescendantOf(deepest, top));

			// Scene order runs from the top to the deepest link; each link is one metre above its parent
			const std::vector<Entity> order = scene.GetSceneOrder();
			REQUIRE(order.size() == Depth);
			CHECK(order.front() == top);
			CHECK(order.back() == deepest);
			scene.UpdateWorldTransforms();
			CHECK(deepest.GetComponent<WorldTransformComponent>().Matrix[3][1] == static_cast<float>(Depth));
			CHECK(scene.ComputeWorldTransform(deepest)[3][1] == static_cast<float>(Depth));

			// Deactivating the top flips the whole chain, and reactivating it flips it back
			top.SetActive(false);
			CHECK_FALSE(deepest.IsActiveInHierarchy());
			top.SetActive(true);
			CHECK(deepest.IsActiveInHierarchy());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);

			// Destroying the top destroys the chain, children first
			scene.DestroyEntity(top);
			CHECK(scene.GetEntityCount() == 0);
			CHECK_FALSE(deepest.IsValid());
		}

		TEST_CASE("Hierarchy: a 100,000-deep chain and a 100,000-child fan are walked, updated and destroyed")
		{
			// Every walk is iterative (Design/Scene.md §11), so no depth depends on the stack, and the lockstep cycle
			// check keeps each top-down SetParent O(1) however deep the new parent lies. The observer keeps handles
			// only and listens only while a check needs it, so the case times the scene and not the test.
			constexpr uint32_t Size = 100'000;
			Scene scene("Large");
			UUIDGenerator generator(Random(1234).GetState());
			BatchObserver observer;

			// The chain, built top-down: each new link goes under the link before it, one metre above it
			Entity top = scene.CreateEntity("Link", generator.Next());
			top.GetComponent<TransformComponent>().Translation = { 0.0f, 1.0f, 0.0f };
			Entity leaf = top;
			uint32_t failedMoveCount = 0;
			for (uint32_t link = 1; link < Size; link++)
			{
				Entity next = scene.CreateEntity("Link", generator.Next());
				next.GetComponent<TransformComponent>().Translation = { 0.0f, 1.0f, 0.0f };
				if (!scene.SetParent(next, leaf, false).IsOk())
					failedMoveCount++;
				leaf = next;
			}
			// Then re-rooted under a fresh root at the origin
			const Entity root = scene.CreateEntity("Root", generator.Next());
			if (!scene.SetParent(top, root, false).IsOk())
				failedMoveCount++;
			REQUIRE(failedMoveCount == 0);
			REQUIRE(scene.GetEntityCount() == Size + 1);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ root });

			// Scene order runs from the root down the chain, each entity the parent of the next
			const std::vector<Entity> order = scene.GetSceneOrder();
			REQUIRE(order.size() == Size + 1);
			CHECK(order.front() == root);
			CHECK(order[1] == top);
			CHECK(order.back() == leaf);
			size_t brokenLinkCount = 0;
			for (size_t index = 1; index < order.size(); index++)
			{
				if (order[index].GetParent() != order[index - 1])
					brokenLinkCount++;
			}
			CHECK(brokenLinkCount == 0);
			size_t visitCount = 0;
			scene.ForEachInSceneOrder<>([&visitCount](Entity) { visitCount++; });
			CHECK(visitCount == order.size());
			CHECK(scene.IsDescendantOf(leaf, root));
			CHECK_FALSE(scene.IsDescendantOf(root, leaf));

			// Unit steps add up exactly in float: the leaf's stored matrix lies exactly 100,000 m up and equals the
			// computed one
			scene.UpdateWorldTransforms();
			const glm::mat4 leafWorld = leaf.GetComponent<WorldTransformComponent>().Matrix;
			CHECK(leafWorld[3][1] == static_cast<float>(Size));
			CHECK(leafWorld == scene.ComputeWorldTransform(leaf));

			// The root under its own leaf is a cycle, which the lockstep walk finds, and the call changes nothing
			const Result<void> cycle = scene.SetParent(root, leaf, false);
			REQUIRE_FALSE(cycle.IsOk());
			CHECK(cycle.GetError().Code == ErrorCode::InvalidArgument);
			CHECK_FALSE(root.GetParent().IsValid());
			CHECK(scene.GetChildren(leaf).empty());
			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);

			// Deactivating the root flips every entity once, in one call in scene order
			scene.SetObserver(&observer);
			scene.SetActive(root, false);
			const std::vector<std::vector<Entity>> flipped = observer.TakeFlipped();
			REQUIRE(flipped.size() == 1);
			CHECK(flipped.front() == order);
			CHECK_FALSE(leaf.IsActiveInHierarchy());
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);

			// Destroying the root sends one post-order batch, the leaf first and the root last, and empties the scene
			scene.DestroyEntity(root);
			const std::vector<std::vector<Entity>> destroyed = observer.TakeDestroyed();
			scene.SetObserver(nullptr);
			REQUIRE(destroyed.size() == 1);
			CHECK(destroyed.front() == std::vector<Entity>(order.rbegin(), order.rend()));
			CHECK_FALSE(leaf.IsValid());
			CHECK(scene.GetEntityCount() == 0);
			CHECK(scene.GetRootEntities().empty());

			// The fan: 100,000 children appended under one parent, which moves them all
			Entity hub = scene.CreateEntity("Hub", generator.Next());
			hub.GetComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
			std::vector<Entity> spokes;
			spokes.reserve(Size);
			for (uint32_t index = 0; index < Size; index++)
			{
				const Entity spoke = scene.CreateEntity("Spoke", generator.Next());
				if (!scene.SetParent(spoke, hub, false).IsOk())
					failedMoveCount++;
				spokes.push_back(spoke);
			}
			REQUIRE(failedMoveCount == 0);
			CHECK(scene.GetSiblingIndex(spokes.front()) == 0);
			CHECK(scene.GetSiblingIndex(spokes.back()) == Size - 1);
			CHECK(scene.GetChildren(hub) == spokes);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ hub });

			// Scene order is the hub, then its children in sibling order; each child's world matrix follows the hub's
			std::vector<Entity> fanOrder = { hub };
			fanOrder.insert(fanOrder.end(), spokes.begin(), spokes.end());
			CHECK(scene.GetSceneOrder() == fanOrder);
			scene.UpdateWorldTransforms();
			const glm::mat4 lastWorld = spokes.back().GetComponent<WorldTransformComponent>().Matrix;
			CHECK(glm::vec3(lastWorld[3]) == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(lastWorld == scene.ComputeWorldTransform(spokes.back()));
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);

			// Destroying the hub sends its children in sibling order, then the hub, in one batch
			scene.SetObserver(&observer);
			scene.DestroyEntity(hub);
			const std::vector<std::vector<Entity>> destroyedFan = observer.TakeDestroyed();
			scene.SetObserver(nullptr);
			std::vector<Entity> fanPostOrder = spokes;
			fanPostOrder.push_back(hub);
			REQUIRE(destroyedFan.size() == 1);
			CHECK(destroyedFan.front() == fanPostOrder);
			CHECK(observer.TakeFlipped().empty());
			CHECK(scene.GetEntityCount() == 0);
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}

		TEST_CASE("Hierarchy: SetParent refuses a dying child or parent and keeps an unchanged call silent")
		{
			Scene scene("Main");
			UUIDGenerator generator(Random(1234).GetState());
			const Entity doomed = scene.CreateEntity("Doomed", generator.Next());
			const Entity first = scene.CreateEntity("First", generator.Next());
			const Entity second = scene.CreateEntity("Second", generator.Next());
			const Entity bystander = scene.CreateEntity("Bystander", generator.Next());
			Entity shelf = scene.CreateEntity("Shelf", generator.Next());
			REQUIRE(scene.SetParent(first, doomed, false).IsOk());
			REQUIRE(scene.SetParent(second, doomed, false).IsOk());
			shelf.SetActive(false);
			ReparentingObserver observer(scene, bystander);
			scene.SetObserver(&observer);

			// A call that changes nothing, the same parent and position, sends no callback: within one parent the
			// index is the one after the removal, so appending the last child and moving the first to 0 keep both
			REQUIRE(scene.SetParent(second, doomed, false).IsOk());
			REQUIRE(scene.SetParent(first, doomed, true, 0).IsOk());
			REQUIRE(scene.SetParent(bystander, Entity(), false, 1).IsOk());
			CHECK(observer.TakeEvents().empty());
			CHECK(scene.GetChildren(doomed) == std::vector<Entity>{ first, second });
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ doomed, bystander, shelf });

			// A move within one parent only reorders, and is reported
			REQUIRE(scene.SetParent(second, doomed, false, 0).IsOk());
			CHECK(scene.GetChildren(doomed) == std::vector<Entity>{ second, first });
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Parent Second" });

			// Flips are reported before OnParentChanged
			REQUIRE(scene.SetParent(first, shelf, false).IsOk());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Active First", "Parent First" });
			REQUIRE(scene.SetParent(first, doomed, false).IsOk());
			CHECK(observer.TakeEvents() == std::vector<std::string>{ "Active First", "Parent First" });

			// Inside OnEntitiesDestroying each dying entity is refused as the child and as the parent, so nothing is
			// attached to an entity about to go and nothing dying is moved out of its subtree
			scene.DestroyEntity(doomed);
			CHECK(observer.GetOutcomes() == std::vector<std::string>(6, "InvalidArgument"));
			CHECK(observer.TakeEvents().empty());
			scene.SetObserver(nullptr);
			CHECK_FALSE(doomed.IsValid());
			CHECK_FALSE(first.IsValid());
			CHECK_FALSE(second.IsValid());
			CHECK(scene.GetEntityCount() == 2);
			CHECK(scene.GetRootEntities() == std::vector<Entity>{ bystander, shelf });
			CHECK(scene.GetChildren(bystander).empty());

			std::string failure;
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
		}
	}

}
