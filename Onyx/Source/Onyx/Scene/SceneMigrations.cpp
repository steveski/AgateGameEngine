#include "oxpch.h"

#include "Onyx/Scene/SceneMigrations.h"

// The step tables of Design/Scene.md §6.4, written by WP 3.0 because v1 has no steps (Arch D109's stubs need a value
// to return); WP 3.4 owns this file and every future step.
namespace Onyx {

	const DocumentMigrations& GetSceneMigrations()
	{
		static const DocumentMigrations SceneMigrations = {
			.Type = "Scene", .CurrentVersion = 1, .OldestVersion = 1, .Steps = {}
		};
		return SceneMigrations;
	}

	const DocumentMigrations& GetPrefabMigrations()
	{
		static const DocumentMigrations PrefabMigrations = {
			.Type = "Prefab", .CurrentVersion = 1, .OldestVersion = 1, .Steps = {}
		};
		return PrefabMigrations;
	}

	const DocumentMigrations& GetProjectMigrations()
	{
		static const DocumentMigrations ProjectMigrations = {
			.Type = "Project", .CurrentVersion = 1, .OldestVersion = 1, .Steps = {}
		};
		return ProjectMigrations;
	}

}
