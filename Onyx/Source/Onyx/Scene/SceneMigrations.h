#pragma once

#include "Onyx/Core/Migrations.h"

// The step tables of the documents Scene reads (Design/Scene.md §6.4); the runner is Core's MigrateDocument (Arch D37).
// Bump rules are Arch §8.2's: Scene and Prefab bump together, and every production step ships its
// Tests/Data/Migrations/<Type>/V<N>.json → V<N+1>.json fixtures.
namespace Onyx {

	// Production migrations of the documents Scene reads. Scene 1, Prefab 1 and Project 1, with no steps in v1. Each
	// is a static table built on first use: immutable, valid for the whole program, any thread.
	const DocumentMigrations& GetSceneMigrations();
	const DocumentMigrations& GetPrefabMigrations();
	const DocumentMigrations& GetProjectMigrations();

}
