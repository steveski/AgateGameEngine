#include "oxpch.h"

#include "Unit/FeatureTest/FeatureTestProject.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx::Testing {

	std::string ReadFeatureTestFile(std::string_view projectPath)
	{
		const Result<Buffer> bytes =
			FileSystem::ReadFile(JoinPath(GetRepositoryDirectory(), JoinPath(FeatureTestDirectory, projectPath)));
		if (!bytes.IsOk())
			FAIL(bytes.GetError().ToString());
		return std::string(bytes.GetValue().GetText());
	}

	JSON ReadFeatureTestDocument(std::string_view projectPath)
	{
		const std::string text = ReadFeatureTestFile(projectPath);
		Result<JSON> document = ParseJSON(text, { .SourceName = std::string(projectPath) });
		if (!document.IsOk())
			FAIL(document.GetError().ToString());
		return std::move(document).GetValue();
	}

	JSON ReplaceEntityIDs(JSON document, const JSON& reference)
	{
		REQUIRE(document.is_object());
		REQUIRE(reference.is_object());
		const auto entities = document.find("Entities");
		const auto referenceEntities = reference.find("Entities");
		REQUIRE(entities != document.end());
		REQUIRE(referenceEntities != reference.end());
		REQUIRE(entities->is_array());
		REQUIRE(referenceEntities->is_array());
		REQUIRE(entities->size() == referenceEntities->size());

		std::map<std::string, JSON> replacements; // Keyed by the replaced ID
		for (size_t index = 0; index < entities->size(); index++)
		{
			const JSON& entity = (*entities)[index];
			const JSON& referenceEntity = (*referenceEntities)[index];
			REQUIRE(entity.is_object());
			REQUIRE(referenceEntity.is_object());
			const JSON id = entity.value("ID", JSON());
			const JSON referenceID = referenceEntity.value("ID", JSON());
			REQUIRE(id.is_string());
			REQUIRE(referenceID.is_string());
			replacements[id.get<std::string>()] = referenceID;
		}
		for (JSON& entity : *entities)
		{
			for (const char* key : { "ID", "Parent" })
			{
				const auto value = entity.find(key);
				if (value == entity.end() || !value->is_string())
					continue;
				const auto replacement = replacements.find(value->get<std::string>());
				if (replacement != replacements.end())
					*value = replacement->second;
			}
		}
		return document;
	}

	FeatureTestProject::FeatureTestProject()
	{
		const Result<void> copied = m_Directory.CopyFrom(FeatureTestDirectory);
		if (!copied.IsOk())
			FAIL(copied.GetError().ToString());
		// The player's source: no cook function, so the scan registers the committed .meta files as they are
		Scope<ProjectDirectorySource> source =
			CreateScope<ProjectDirectorySource>(m_Directory.GetPath(), m_FileSystem, ProjectAccess::ReadOnly);
		m_AssetManager = CreateScope<AssetManager>(std::move(source));

		// Project.oxproj of the copy, read as the player reads it: StartScene resolves against the scanned registry
		const Result<Buffer> bytes =
			FileSystem::ReadFile(JoinPath(m_Directory.GetPath(), FeatureTestSettingsPath), JSONParseOptions().MaxBytes);
		if (!bytes.IsOk())
			FAIL(bytes.GetError().ToString());
		const Result<JSON> document =
			ParseJSON(bytes.GetValue().GetText(), { .SourceName = std::string(FeatureTestSettingsPath) });
		if (!document.IsOk())
			FAIL(document.GetError().ToString());
		Result<ProjectSettings> settings = ProjectSettingsSerializer::Deserialize(
			document.GetValue(), &m_AssetManager->GetRegistry(), m_SettingsDiagnostics);
		if (!settings.IsOk())
			FAIL(settings.GetError().ToString());
		m_Settings = std::move(settings).GetValue();
	}

	SceneReadContext FeatureTestProject::MakeReadContext(std::string_view sourceName) const
	{
		SceneReadContext context;
		context.Assets = &m_AssetManager->GetRegistry();
		context.PhysicsLayers.clear();
		for (const PhysicsLayer& layer : m_Settings.Physics.Layers)
			context.PhysicsLayers.push_back(layer.Name);
		context.SourceName = std::string(sourceName);
		return context;
	}

	CookedFeatureTestProject::CookedFeatureTestProject()
		: m_Cooker(m_Directory.GetPath())
	{
		UUIDGenerator::InitializeEditTime(Random(1234).GetState());
		const Result<void> copied = m_Directory.CopyFrom(FeatureTestDirectory);
		if (!copied.IsOk())
			FAIL(copied.GetError().ToString());
		// The editor's source: the cook function cooks every source that the scan registers, inside the copy
		Scope<ProjectDirectorySource> source =
			CreateScope<ProjectDirectorySource>(m_Directory.GetPath(), m_FileSystem, ProjectAccess::ReadWrite);
		source->SetCookFunction([this](const AssetMetadata& metadata, const AssetRegistry& registry) {
			return m_Cooker.Cook(metadata, registry);
		});
		m_AssetManager = CreateScope<AssetManager>(std::move(source));
	}

}
