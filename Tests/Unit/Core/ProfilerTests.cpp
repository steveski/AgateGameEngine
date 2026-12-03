#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Profiler.h"
#include "Onyx/Core/Reflection.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Onyx {

	namespace {

		// The name, parent and call count of a recorded node
		struct ExpectedNode
		{
			std::string_view Name = {};
			uint32_t Parent = ProfileNode::NoParent;
			uint32_t CallCount = 0;
		};

		void CheckNodes(const ProfileFrame& frame, const std::vector<ExpectedNode>& expected)
		{
			REQUIRE(frame.Nodes.size() == expected.size());
			for (size_t index = 0; index < expected.size(); ++index)
			{
				CAPTURE(index);
				CHECK(frame.Nodes[index].Name == expected[index].Name);
				CHECK(frame.Nodes[index].Parent == expected[index].Parent);
				CHECK(frame.Nodes[index].CallCount == expected[index].CallCount);
				CHECK(frame.Nodes[index].TotalMs >= 0.0);
			}
		}

		// Distinct scope names with static storage duration, as BeginScope requires
		const std::vector<std::string>& GetDistinctNames()
		{
			static const std::vector<std::string> Names = [] {
				std::vector<std::string> names;
				names.reserve(Profiler::MaxNodesPerFrame + 6);
				for (uint32_t index = 0; index < Profiler::MaxNodesPerFrame + 6; ++index)
					names.push_back(fmt::format("Scope{}", index));
				return names;
			}();
			return Names;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Profiler: nested scopes form a tree, siblings aggregate, 300 frames kept")
		{
			Profiler::Init();
			{
				const ProfileScope update("Update");
				{
					const ProfileScope physics("Physics");
				}
				{
					const ProfileScope physics("Physics");
				}
				const ProfileScope scripts("Scripts");
				const ProfileScope lua("Lua");
			}
			{
				const ProfileScope render("Render");
			}
			{
				// A later call of a root scope aggregates with the first, and its new child joins the same subtree
				const ProfileScope update("Update");
				const ProfileScope audio("Audio");
			}
			Profiler::EndFrame(0);

			std::vector<ProfileFrame> frames = Profiler::GetFrames(10);
			REQUIRE(frames.size() == 1);
			CHECK(frames[0].Frame == 0);
			CHECK(frames[0].DroppedScopes == 0);
			// Depth-first: a node's subtree follows it, siblings in first-call order
			CheckNodes(frames[0],
				{
					{ .Name = "Update", .Parent = ProfileNode::NoParent, .CallCount = 2 },
					{ .Name = "Physics", .Parent = 0, .CallCount = 2 },
					{ .Name = "Scripts", .Parent = 0, .CallCount = 1 },
					{ .Name = "Lua", .Parent = 2, .CallCount = 1 },
					{ .Name = "Audio", .Parent = 0, .CallCount = 1 },
					{ .Name = "Render", .Parent = ProfileNode::NoParent, .CallCount = 1 },
				});

			// Summaries name every scope path, sorted
			std::vector<ProfileScopeSummary> summaries = Profiler::Summarize(1);
			std::vector<std::string> paths;
			for (const ProfileScopeSummary& summary : summaries)
			{
				paths.push_back(summary.Path);
				CHECK(summary.MeanMs >= 0.0f);
				CHECK(summary.MaxMs == summary.MeanMs);
			}
			CHECK(paths
				== std::vector<std::string>{
					"Render", "Update", "Update/Audio", "Update/Physics", "Update/Scripts", "Update/Scripts/Lua" });

			// Scopes of other threads are ignored
			std::thread worker([] { const ProfileScope scope("Worker"); });
			worker.join();
			Profiler::EndFrame(1);
			frames = Profiler::GetFrames(1);
			REQUIRE(frames.size() == 1);
			CHECK(frames[0].Frame == 1);
			CHECK(frames[0].Nodes.empty());

			// A frame without a path counts as 0 in its mean, and the maximum is the largest single frame. The expected
			// values come from the recorded totals, never from the clock: each path is one node of frame 0, and frame 1
			// is empty, so the mean is half the node's total and the maximum the total itself.
			frames = Profiler::GetFrames(2);
			REQUIRE(frames.size() == 2);
			REQUIRE(frames[1].Nodes.empty());
			std::map<std::string, double> totals;
			std::vector<std::string> nodePaths;
			for (const ProfileNode& node : frames[0].Nodes)
			{
				const std::string path = node.Parent == ProfileNode::NoParent
					? std::string(node.Name)
					: nodePaths[node.Parent] + "/" + std::string(node.Name);
				nodePaths.push_back(path);
				totals[path] += node.TotalMs;
			}
			summaries = Profiler::Summarize(2);
			REQUIRE(summaries.size() == 6);
			REQUIRE(totals.size() == 6);
			for (const ProfileScopeSummary& summary : summaries)
			{
				CAPTURE(summary.Path);
				REQUIRE(totals.contains(summary.Path));
				const double total = totals[summary.Path];
				CHECK(summary.MeanMs == static_cast<float>(total / 2.0));
				CHECK(summary.MaxMs == static_cast<float>(total));
			}

			// The last 300 frames are kept, oldest first
			for (uint64_t frame = 2; frame < 310; ++frame)
			{
				{
					const ProfileScope scope("Step");
				}
				Profiler::EndFrame(frame);
			}
			frames = Profiler::GetFrames(1000);
			REQUIRE(frames.size() == Profiler::MaxFrames);
			CHECK(frames.front().Frame == 10);
			CHECK(frames.back().Frame == 309);
			frames = Profiler::GetFrames(2);
			REQUIRE(frames.size() == 2);
			CHECK(frames[0].Frame == 308);
			CHECK(frames[1].Frame == 309);
			summaries = Profiler::Summarize(1000);
			REQUIRE(summaries.size() == 1);
			CHECK(summaries[0].Path == "Step");

			// Init clears the recorded frames
			Profiler::Init();
			CHECK(Profiler::GetFrames(10).empty());
			CHECK(Profiler::Summarize(10).empty());
		}

		TEST_CASE("Profiler: scopes beyond MaxNodesPerFrame are dropped and counted")
		{
			Profiler::Init();
			const std::vector<std::string>& names = GetDistinctNames();
			for (const std::string& name : names)
			{
				const ProfileScope scope(name.c_str());
				// A scope inside a dropped one is dropped too
				if (&name == &names.back())
				{
					const ProfileScope child("Child");
				}
			}
			Profiler::EndFrame(7);

			const std::vector<ProfileFrame> frames = Profiler::GetFrames(1);
			REQUIRE(frames.size() == 1);
			CHECK(frames[0].Nodes.size() == Profiler::MaxNodesPerFrame);
			CHECK(frames[0].DroppedScopes == 7);
			CHECK(frames[0].Nodes.back().Name == names[Profiler::MaxNodesPerFrame - 1]);

			// The next frame starts empty
			{
				const ProfileScope scope(names.front().c_str());
			}
			Profiler::EndFrame(8);
			CHECK(Profiler::GetFrames(1)[0].Nodes.size() == 1);
			CHECK(Profiler::GetFrames(1)[0].DroppedScopes == 0);
		}

		TEST_CASE("Profiler: EndFrame asserts that no scope is open")
		{
			Profiler::Init();
			Profiler::BeginScope("Open");
			CHECK_THROWS_AS(Profiler::EndFrame(0), Testing::AssertionFailure);
			Profiler::EndScope();
			Profiler::EndFrame(0);
			const std::vector<ProfileFrame> frames = Profiler::GetFrames(1);
			REQUIRE(frames.size() == 1);
			REQUIRE(frames[0].Nodes.size() == 1);
			CHECK(frames[0].Nodes[0].Name == "Open");
			CHECK(frames[0].Nodes[0].CallCount == 1);
		}

		TEST_CASE("Profiler: the scope summary is reflected for editor.get_stats")
		{
			const TypeInfo& type = GetTypeInfo<ProfileScopeSummary>();
			CHECK(type.GetName() == "ProfileScopeSummary");
			REQUIRE(type.GetFields().size() == 3);
			CHECK(type.GetFields()[0].Name == "Path");
			CHECK(type.GetFields()[0].Kind == FieldKind::String);
			CHECK(type.GetFields()[1].Name == "MeanMs");
			CHECK(type.GetFields()[1].Kind == FieldKind::Float);
			CHECK(type.GetFields()[2].Name == "MaxMs");
			CHECK(type.GetFields()[2].Kind == FieldKind::Float);

			const ProfileScopeSummary summary = { .Path = "Update/Physics", .MeanMs = 0.5f, .MaxMs = 1.25f };
			const JSON json = ToJSON(type, &summary);
			CHECK(json["Path"] == "Update/Physics");
			CHECK(json["MeanMs"] == 0.5);
			CHECK(json["MaxMs"] == 1.25);
		}
	}

}
