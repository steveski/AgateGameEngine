#include "oxpch.h"

#include "Onyx/Core/Profiler.h"

#include "Onyx/Core/Reflection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Onyx {

	namespace {

		using SteadyClock = std::chrono::steady_clock;

		// No node: the link value of a node without a first child or next sibling, and the open scope of a dropped one
		constexpr uint32_t NoNode = 0xFFFFFFFFu;

		// One scope that BeginScope opened and EndScope has not closed yet
		struct OpenScope
		{
			uint32_t Node = NoNode; // NoNode when the scope was dropped (MaxNodesPerFrame reached, or a dropped parent)
			SteadyClock::time_point Start = {};
		};

		// The tree links of a node of the frame being recorded, parallel to its nodes
		struct NodeLinks
		{
			uint32_t FirstChild = NoNode;
			uint32_t LastChild = NoNode;
			uint32_t NextSibling = NoNode;
		};

		// The profiler of the profiled thread. Only ProfiledThread is read by other threads (BeginScope and EndScope
		// return at once there); everything else belongs to the profiled thread.
		struct ProfilerState
		{
			std::atomic<std::thread::id> ProfiledThread = std::thread::id(); // None before Init
			std::vector<ProfileNode> Nodes = {}; // The frame being recorded, in creation order
			std::vector<NodeLinks> Links = {};   // Parallel to Nodes
			uint32_t FirstRoot = NoNode;         // The root scopes are siblings below no parent
			uint32_t LastRoot = NoNode;
			std::vector<OpenScope> OpenScopes = {}; // Innermost last
			uint32_t DroppedScopes = 0;
			std::deque<ProfileFrame> Frames = {}; // The last MaxFrames recorded frames, oldest first
		};

		ProfilerState& GetState()
		{
			// Never destroyed, so a scope that a static destructor opens at exit finds a live state. Placement new into
			// static storage keeps the state out of the destruction order, and its allocations stay reachable.
			alignas(ProfilerState) static std::array<std::byte, sizeof(ProfilerState)> s_Storage;
			static ProfilerState* const State = new (s_Storage.data()) ProfilerState();
			return *State;
		}

		// True on the thread that called Init; false everywhere before it
		bool IsProfiledThread(const ProfilerState& state)
		{
			return state.ProfiledThread.load(std::memory_order_relaxed) == std::this_thread::get_id();
		}

		// Asserts the threading contract of the functions that only the profiled thread may call; before Init they
		// have nothing to do, so they return at once (false). Only the assertion names function, and Dist compiles
		// assertions out.
		bool CheckProfiledThread(const ProfilerState& state, [[maybe_unused]] std::string_view function)
		{
			if (state.ProfiledThread.load(std::memory_order_relaxed) == std::thread::id())
				return false;
			OX_CORE_ASSERT(
				IsProfiledThread(state), "Profiler::{} runs on the thread that called Profiler::Init", function);
			return IsProfiledThread(state);
		}

		void ResetFrame(ProfilerState& state)
		{
			state.Nodes.clear();
			state.Links.clear();
			state.FirstRoot = NoNode;
			state.LastRoot = NoNode;
			state.OpenScopes.clear();
			state.DroppedScopes = 0;
		}

		// The node named name below parent in the frame being recorded: an existing sibling of that name aggregates
		// the call; else a new node, or NoNode when the frame already holds MaxNodesPerFrame nodes
		uint32_t FindOrAddNode(ProfilerState& state, uint32_t parent, std::string_view name)
		{
			uint32_t sibling = parent == NoNode ? state.FirstRoot : state.Links[parent].FirstChild;
			for (; sibling != NoNode; sibling = state.Links[sibling].NextSibling)
			{
				if (state.Nodes[sibling].Name == name)
					return sibling;
			}
			if (state.Nodes.size() >= Profiler::MaxNodesPerFrame)
				return NoNode;

			const auto node = static_cast<uint32_t>(state.Nodes.size());
			state.Nodes.push_back(ProfileNode{ .Name = name,
				.Parent = parent == NoNode ? ProfileNode::NoParent : parent,
				.CallCount = 0,
				.TotalMs = 0.0 });
			state.Links.push_back(NodeLinks{});
			// Taken after the push_back, which may move the links
			uint32_t& firstChild = parent == NoNode ? state.FirstRoot : state.Links[parent].FirstChild;
			uint32_t& lastChild = parent == NoNode ? state.LastRoot : state.Links[parent].LastChild;
			if (lastChild == NoNode)
				firstChild = node;
			else
				state.Links[lastChild].NextSibling = node;
			lastChild = node;
			return node;
		}

		// The recorded frame with its nodes in depth-first order (a node's subtree follows it, siblings in first-call
		// order) and the parent indices remapped to that order
		ProfileFrame BuildFrame(const ProfilerState& state, uint64_t frame)
		{
			ProfileFrame result;
			result.Frame = frame;
			result.DroppedScopes = state.DroppedScopes;
			result.Nodes.reserve(state.Nodes.size());

			std::vector<uint32_t> newIndex(state.Nodes.size(), NoNode);
			std::vector<uint32_t> pending; // Nodes still to visit, the next one last
			for (uint32_t root = state.FirstRoot; root != NoNode; root = state.Links[root].NextSibling)
				pending.push_back(root);
			std::reverse(pending.begin(), pending.end());
			while (!pending.empty())
			{
				const uint32_t node = pending.back();
				pending.pop_back();
				newIndex[node] = static_cast<uint32_t>(result.Nodes.size());
				ProfileNode& copy = result.Nodes.emplace_back(state.Nodes[node]);
				if (copy.Parent != ProfileNode::NoParent)
					copy.Parent = newIndex[copy.Parent];

				const size_t firstChildPosition = pending.size();
				for (uint32_t child = state.Links[node].FirstChild; child != NoNode;
					child = state.Links[child].NextSibling)
					pending.push_back(child);
				std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(firstChildPosition), pending.end());
			}
			return result;
		}

	}

	void Profiler::Init()
	{
		ProfilerState& state = GetState();
		ResetFrame(state);
		state.Frames.clear();
		state.ProfiledThread.store(std::this_thread::get_id(), std::memory_order_relaxed);
	}

	void Profiler::BeginScope(const char* name)
	{
		ProfilerState& state = GetState();
		if (!IsProfiledThread(state))
			return;

		// A scope inside a dropped one is dropped too: it has no node to hang from
		const uint32_t parent = state.OpenScopes.empty() ? NoNode : state.OpenScopes.back().Node;
		const bool isParentDropped = !state.OpenScopes.empty() && parent == NoNode;
		const uint32_t node = isParentDropped ? NoNode : FindOrAddNode(state, parent, name);
		if (node == NoNode)
			++state.DroppedScopes;
		state.OpenScopes.push_back(OpenScope{ .Node = node, .Start = SteadyClock::now() });
	}

	void Profiler::EndScope()
	{
		ProfilerState& state = GetState();
		// Also nothing to close for a scope that began before Init on this thread
		if (!IsProfiledThread(state) || state.OpenScopes.empty())
			return;

		const OpenScope scope = state.OpenScopes.back();
		state.OpenScopes.pop_back();
		if (scope.Node == NoNode)
			return;
		ProfileNode& node = state.Nodes[scope.Node];
		++node.CallCount;
		node.TotalMs += std::chrono::duration<double, std::milli>(SteadyClock::now() - scope.Start).count();
	}

	void Profiler::EndFrame(uint64_t frame)
	{
		ProfilerState& state = GetState();
		if (!CheckProfiledThread(state, "EndFrame"))
			return;
		OX_CORE_ASSERT(
			state.OpenScopes.empty(), "Profiler::EndFrame({}) with {} open scopes", frame, state.OpenScopes.size());

		state.Frames.push_back(BuildFrame(state, frame));
		if (state.Frames.size() > MaxFrames)
			state.Frames.pop_front();
		ResetFrame(state);
	}

	std::vector<ProfileScopeSummary> Profiler::Summarize(uint32_t frames)
	{
		ProfilerState& state = GetState();
		if (!CheckProfiledThread(state, "Summarize"))
			return {};
		const size_t count = std::min<size_t>(frames, state.Frames.size());
		if (count == 0)
			return {};

		// Path → summed and largest per-frame total; std::map sorts the paths
		struct PathTimes
		{
			double SumMs = 0.0;
			double MaxMs = 0.0;
		};
		std::map<std::string, PathTimes> paths;
		for (size_t frameIndex = state.Frames.size() - count; frameIndex < state.Frames.size(); ++frameIndex)
		{
			const ProfileFrame& frame = state.Frames[frameIndex];
			// Depth-first order puts every parent before its children, so the parent's path is known
			std::vector<std::string> nodePaths(frame.Nodes.size());
			std::map<std::string, double> frameTotals;
			for (size_t node = 0; node < frame.Nodes.size(); ++node)
			{
				const ProfileNode& profileNode = frame.Nodes[node];
				nodePaths[node] = profileNode.Parent == ProfileNode::NoParent
					? std::string(profileNode.Name)
					: nodePaths[profileNode.Parent] + "/" + std::string(profileNode.Name);
				frameTotals[nodePaths[node]] += profileNode.TotalMs;
			}
			for (const auto& [path, totalMs] : frameTotals)
			{
				PathTimes& times = paths[path];
				times.SumMs += totalMs;
				times.MaxMs = std::max(times.MaxMs, totalMs);
			}
		}

		std::vector<ProfileScopeSummary> summaries;
		summaries.reserve(paths.size());
		for (const auto& [path, times] : paths)
		{
			summaries.push_back(ProfileScopeSummary{ .Path = path,
				.MeanMs = static_cast<float>(times.SumMs / static_cast<double>(count)),
				.MaxMs = static_cast<float>(times.MaxMs) });
		}
		return summaries;
	}

	std::vector<ProfileFrame> Profiler::GetFrames(uint32_t count)
	{
		ProfilerState& state = GetState();
		if (!CheckProfiledThread(state, "GetFrames"))
			return {};
		const size_t copied = std::min<size_t>(count, state.Frames.size());
		return { state.Frames.end() - static_cast<std::ptrdiff_t>(copied), state.Frames.end() };
	}

	template<>
	void DescribeType(TypeBuilder<ProfileScopeSummary>& type)
	{
		type.Name("ProfileScopeSummary").Documentation("CPU time of one profiled scope path over recent frames.");
		type.Field("Path", &ProfileScopeSummary::Path, "Scope names from the frame's root scope down, joined by '/'.");
		type.Field("MeanMs", &ProfileScopeSummary::MeanMs, "Mean milliseconds per summarized frame.");
		type.Field("MaxMs", &ProfileScopeSummary::MaxMs, "The largest milliseconds within one frame.");
	}

}
