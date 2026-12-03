#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// The coverage-gate record (Arch §16.5, D101; Testing.md §6.2), frozen in WP 2.0 so every producer (Script,
// OnyxEditorLib, OnyxPlayer) writes one format. Core writes no file: Tests/Support's CoverageRecorder writes and reads
// dump files through Platform (Core.md C1).
namespace Onyx {

	// Core/Migrations.h
	struct DocumentMigrations;

	// What a dump counts (Arch D53, Testing.md §6.1)
	enum class CoverageKind : uint8_t
	{
		Commands = 0,    // Commands of the default registry: handler runs that returned success
		LuaBindings,     // Lua functions, methods, constructors, operators, non-component fields, constants, callbacks
		ComponentFields, // <Component>.<Field>@Get and @Set of every registered component field
		Components       // <Component>@Add, @Remove, @Has and @Access of every registered component
	};

	// One producer process's counters of one kind: reflected data, document Type "CoverageDump", written and read only
	// through ToDocument and FromDocument (Core/Migrations.h) with GetCoverageDumpMigrations(), so no TypeInfo
	// describes the envelope. Entries and Asserted are JSONObject members (ID → count), so no map field kind exists;
	// their readers check that every value is a non-negative integer. Plain data.
	struct CoverageDump
	{
		CoverageKind Kind = CoverageKind::Commands;
		std::string Producer = {};      // Fixed program identity ("OnyxPlayer", also for exported players)
		std::string Project = {};       // The only project the counting process opened, else ""
		std::string TestCase = {};      // The doctest case that wrote or recorded the dump
		std::string BuildID = {};       // The producer's GetBuildInfo().BuildID
		uint32_t Pid = 0;               // The counting process
		JSON Entries = JSON::object();  // Every ID of the producer's universe → count, zeros included (key order)
		JSON Asserted = JSON::object(); // Entered inside passing cases with checks (Arch D78); {} for Commands
		std::string UniverseHash = {};  // ComputeCoverageUniverseHash(Entries)
	};

	// FNV-1a 64 over the raw bytes of the IDs (the keys of entries, in key order) joined by "\n", as 16 lowercase hex
	// digits (Testing.md §6.2), so every producer of a universe reports the same hash. Thread-safe.
	std::string ComputeCoverageUniverseHash(const JSON& entries);

	// The CoverageDump document table: Type "CoverageDump", version 1, no steps
	const DocumentMigrations& GetCoverageDumpMigrations();

	template<>
	std::span<const std::string_view> GetEnumNames<CoverageKind>();
	template<>
	void DescribeType(TypeBuilder<CoverageDump>& type);

}
