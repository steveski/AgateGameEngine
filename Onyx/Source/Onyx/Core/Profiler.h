#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The current function's signature, the name of OX_PROFILE_FUNCTION scopes (a compiler test, not a platform one)
#if defined(_MSC_VER)
#define OX_FUNCTION_SIGNATURE __FUNCSIG__
#else
#define OX_FUNCTION_SIGNATURE __PRETTY_FUNCTION__
#endif

namespace Onyx {

	// One node of a profiled frame: a scope, with identical siblings (same name, same parent) aggregated
	struct ProfileNode
	{
		static constexpr uint32_t NoParent = 0xFFFFFFFFu;

		std::string_view Name = {}; // The BeginScope name
		uint32_t Parent = NoParent; // Index of the parent node in the frame's Nodes; NoParent for a root scope
		uint32_t CallCount = 0;     // Calls aggregated into this node
		double TotalMs = 0.0;       // Their summed duration
	};

	// The scope tree of one frame
	struct ProfileFrame
	{
		uint64_t Frame = 0;                  // The Profiler::EndFrame value
		std::vector<ProfileNode> Nodes = {}; // Depth-first: parents precede children; siblings in first-call order
		uint32_t DroppedScopes = 0;          // Scopes that did not fit in MaxNodesPerFrame nodes, counted only
	};

	// Time of one scope path over recent frames, reflected for editor.get_stats (Automation.md)
	struct ProfileScopeSummary
	{
		std::string Path = {}; // Scope names from the frame's root scope down, joined by '/'
		float MeanMs = 0.0f;   // The path's total time per summarized frame (frames without it count as 0)
		float MaxMs = 0.0f;    // The path's largest total time within one frame
	};

	// CPU profiler of the thread that called Init (the main thread); scopes of other threads and scopes before Init are
	// ignored. Per frame it records a scope tree with identical siblings aggregated, at most MaxNodesPerFrame nodes
	// (the excess is counted), and keeps the last MaxFrames frames. Steady clock; its timings never feed simulation,
	// StateHash or assertions (Arch §14). Every function runs on the profiled thread, except that BeginScope and
	// EndScope return at once on others.
	class Profiler
	{
	public:
		static constexpr uint32_t MaxNodesPerFrame = 1024;
		static constexpr uint32_t MaxFrames = 300;

		// Makes the calling thread the profiled one and clears every recorded frame
		static void Init();
		// Opens a scope; name has static storage duration (a string literal or OX_FUNCTION_SIGNATURE)
		static void BeginScope(const char* name);
		// Closes the innermost open scope
		static void EndScope();
		// Closes the current frame and records it as frame; asserts that no scope is open
		static void EndFrame(uint64_t frame);
		// Mean and max time of every scope path over the last frames frames (at most MaxFrames), sorted by Path
		static std::vector<ProfileScopeSummary> Summarize(uint32_t frames);
		// Copies of the last count recorded frames (at most MaxFrames), oldest first
		static std::vector<ProfileFrame> GetFrames(uint32_t count);
	};

	// Profiles its own lifetime as one scope (OX_PROFILE_SCOPE, OX_PROFILE_FUNCTION)
	class ProfileScope
	{
	public:
		explicit ProfileScope(const char* name) { Profiler::BeginScope(name); }

		~ProfileScope() { Profiler::EndScope(); }

		ProfileScope(const ProfileScope&) = delete;
		ProfileScope& operator=(const ProfileScope&) = delete;
	};

	template<>
	void DescribeType(TypeBuilder<ProfileScopeSummary>& type);

}

// Hot paths (CodeStyle §4): OX_PROFILE_FUNCTION() at the top of a function, OX_PROFILE_SCOPE("Name") for a block. Both
// compile to nothing without OX_ENABLE_PROFILING.
#ifdef OX_ENABLE_PROFILING
#define OX_PROFILE_SCOPE(name) ::Onyx::ProfileScope OX_CONCAT(oxProfileScope, __LINE__)(name)
#define OX_PROFILE_FUNCTION() OX_PROFILE_SCOPE(OX_FUNCTION_SIGNATURE)
#else
#define OX_PROFILE_SCOPE(name) static_cast<void>(0)
#define OX_PROFILE_FUNCTION() static_cast<void>(0)
#endif
