#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <span>
#include <string_view>

// Document versions and the document envelope (Arch §8.2, D37; Core.md §2.5, C16). Every Onyx document has a root
// "FormatVersion" (integer) and "Type"; one generic runner upgrades old versions, and the owning modules keep the step
// tables (GetSceneMigrations() in Scene, GetCoverageDumpMigrations() in Core).
namespace Onyx {

	// Upgrades a document from version N to N + 1. Pure: no I/O, globals or clocks. A failure is returned unchanged by
	// MigrateDocument (ParseError naming the problem, with a Pointer when known).
	using MigrationStep = Result<JSON> (*)(JSON document);

	// The version table of one document type
	struct DocumentMigrations
	{
		std::string_view Type = {};                // The root "Type" ("Scene"); static storage
		uint32_t CurrentVersion = 1;               // The version writers emit
		uint32_t OldestVersion = 1;                // The oldest version readers accept
		std::span<const MigrationStep> Steps = {}; // Steps[i] upgrades OldestVersion + i; empty for every v1 type
	};

	// Every document reader calls it first. Checks "Type" (missing or other: ParseError) and "FormatVersion" (missing,
	// not an integer or below OldestVersion: ParseError; above CurrentVersion: VersionTooNew), applies the steps from
	// the document's version in order, logging one Info line "Migrated <sourceName> from vN to vN+1" per step, and
	// writes "FormatVersion" = CurrentVersion. A failing step's error is returned unchanged; errors name sourceName.
	// Asserts that Steps has CurrentVersion - OldestVersion entries. Thread-safe.
	Result<JSON> MigrateDocument(JSON document, const DocumentMigrations& migrations, std::string_view sourceName);

	// The document of a reflected instance: ToJSON(type, instance) plus the root "FormatVersion"
	// (migrations.CurrentVersion) and "Type" (migrations.Type). Every reflected document (CoverageDump, PlayerReport,
	// ...) is written through it, so no TypeInfo describes the envelope keys. Write it with WriteJSON. Thread-safe.
	JSON ToDocument(const TypeInfo& type, const void* instance, const DocumentMigrations& migrations);

	// Reads a document into instance: MigrateDocument, then removes "FormatVersion" and "Type" and calls FromJSON with
	// options and Code ParseError (Arch D33). The instance may be partly updated on error, so callers read into a
	// temporary. Thread-safe for distinct instances.
	Result<void> FromDocument(const TypeInfo& type, JSON document, void* instance, const DocumentMigrations& migrations,
		std::string_view sourceName, const JSONReadOptions& options = {});

	// The schema of the whole document, which schema.get serves (Arch D39): GenerateJSONSchema(type) plus the required
	// root "FormatVersion" (integer, OldestVersion to CurrentVersion) and "Type" (enum [migrations.Type]), so a real
	// file validates against it. Thread-safe.
	JSON GenerateDocumentSchema(const TypeInfo& type, const DocumentMigrations& migrations);

}
