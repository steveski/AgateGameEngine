#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection/Declarations.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Onyx/Script/ScriptLimits.h"

#include <glm/vec3.hpp>

#include <cstdint>
#include <string>
#include <vector>

// The project settings (Design/Scene.md §9): Project.oxproj, document Type "Project", version 1. Every section is a
// reflected aggregate, so project.get_settings, project.set_settings (merge patch) and the settings panel need no extra
// code. The rules stated per member are checked by ProjectSettingsSerializer::Deserialize, the only reader; plain
// data otherwise. The player reads Name, StartScene, Window, Simulation, Physics, Scripting, Rendering.Quality,
// Audio.MasterVolume and UI.ReferenceHeight (Runtime.md §11.3); only the exporter reads Publishing (Arch D66).
namespace Onyx {

	class AssetRegistry;

	// The game's window and logical viewport
	struct WindowSettings
	{
		std::string Title = {}; // Window title; empty uses Name. At most 256 bytes.
		// The game's logical viewport in logical pixels (Arch D50, D89): the headless and editor session viewport, and
		// the initial client size of a windowed player in screen coordinates, whose framebuffer maps back to this size
		// through the pixel ratio (Runtime.md §11.3). Each 64-16384.
		uint32_t Width = 1280;
		uint32_t Height = 720;
		bool Fullscreen = false; // Starts fullscreen.
		bool VSync = true;       // Syncs to the display.
		bool Resizable = true;   // Lets the user resize.
	};

	// The fixed-step simulation (Arch §5)
	struct SimulationSettings
	{
		float FixedTimestep = 1.0f / 60.0f; // Seconds per physics and OnFixedUpdate step; 0.001-0.1 s.
		uint32_t MaxFixedStepsPerFrame = 8; // Steps per frame before the backlog is dropped and reported; 1-64.
		bool Interpolation = true;          // Presents transforms interpolated between steps (Sim §5.1).
	};

	// One collision layer; its index is its position in PhysicsSettings::Layers (Physics.md §4)
	struct PhysicsLayer
	{
		std::string Name = {}; // Layer name; ^[A-Za-z][A-Za-z0-9_]{0,31}$, unique among the layers.
		// Layers it collides with: existing names without duplicates; symmetric (A lists B iff B lists A)
		std::vector<std::string> CollidesWith = {};
	};

	// The physics world (Physics.md §4); the Runtime bridge converts it into Physics' PhysicsLayers
	struct PhysicsSettings
	{
		glm::vec3 Gravity = { 0.0f, -9.81f, 0.0f }; // World gravity; m/s², finite.
		// Collision layers and their matrix: 1-16 layers, one of them named Default. Scenes name layers, so reordering
		// is safe.
		std::vector<PhysicsLayer> Layers = { PhysicsLayer{ .Name = "Default", .CollidesWith = { "Default" } } };
	};

	// Rendering
	struct RenderingSettings
	{
		QualityPreset Quality = QualityPreset::High; // Rendering preset (Arch §13.5); users may override it (Phase 10).
	};

	// Audio
	struct AudioSettings
	{
		// Master volume each runtime starts with; scripts may change it during play, and the user's output volume
		// multiplies it (Audio.md A12). 0-1.
		float MasterVolume = 1.0f;
	};

	// Screen-space UI
	struct UISettings
	{
		uint32_t ReferenceHeight = 1080; // Viewport height that UI reference pixels are authored for; 1-16384.
	};

	// The identity of exported games (Arch D66, Export.md §6.2); read only by the exporter
	struct PublishingSettings
	{
		// macOS CFBundleIdentifier of exports: empty, or reverse-DNS ^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$ of at most 155
		// bytes. Empty exports as com.example.<Name> and project.validate warns, as it does for a com.example. prefix.
		std::string BundleIdentifier = {};
		// Game version: CFBundleShortVersionString, ExportManifest.GameVersion; ^[0-9]+(\.[0-9]+){0,2}$
		std::string Version = "1.0.0";
		uint32_t Build = 1; // Build number: CFBundleVersion, ExportManifest.GameBuild; 1-4,294,967,295.
	};

	// The whole of Project.oxproj, sections in Design/Scene.md §9 order
	struct ProjectSettings
	{
		// Project and game name; also the exported executable's name. ^[A-Za-z0-9][A-Za-z0-9 _-]{0,63}$ without a
		// trailing space, and no device name (CON, PRN, AUX, NUL, COM1-COM9, LPT1-LPT9, in any case).
		std::string Name = "Untitled";
		AssetHandle StartScene = {}; // Scene the player starts with; a Scene asset, required by export.
		WindowSettings Window = {};
		SimulationSettings Simulation = {};
		PhysicsSettings Physics = {};
		RenderingSettings Rendering = {};
		AudioSettings Audio = {};
		UISettings UI = {};
		ScriptLimits Scripting = {}; // The Script module's budgets (Design/Scripting.md §4.1)
		PublishingSettings Publishing = {};
	};

	// Canonical writer and strict reader of Project.oxproj. Pure: no file I/O. Main thread (the registry's rule).
	class ProjectSettingsSerializer
	{
	public:
		// The canonical document {FormatVersion, Type "Project", every field}; never fails
		static JSON Serialize(const ProjectSettings& settings);
		// Migrates the document (GetProjectMigrations, Core's MigrateDocument) and reads it strictly: unknown keys fail
		// with a suggestion, missing fields take defaults and every rule above applies; when layer A lists B but B does
		// not list A, the error points at B's CollidesWith with the hint "add 'A' to B.CollidesWith".
		// StartScene follows the document rule of Onyx/Asset/AssetReference.h: it resolves through assets (a path
		// becomes a handle and must name a Scene; null assets reads handles only), a path that names no registered
		// asset is NotFound at /StartScene, and a well-formed handle that names no registered asset is kept with a
		// warning. code is the code of content errors (Arch D33): ParseError, the default, for Project.oxproj, and
		// InvalidArgument for project.set_settings, which reads its patched copy (Automation.md §2.2). Under
		// InvalidArgument a well-formed StartScene handle that names no registered asset is NotFound at /StartScene
		// instead, since the caller's input supplied it; project.set_settings fails on one only when its patch sets
		// StartScene, because otherwise it reads the copy with null assets, so a stored handle whose asset is gone
		// never fails an unrelated patch (Scene.md §4, §9). Errors and warnings go to diagnostics with pointers such as
		// /Physics/Layers/2/CollidesWith/0; on any error the result is the first one with "(and N more)" appended:
		// code, NotFound for an unknown StartScene as above, or VersionTooNew for a newer FormatVersion. Logs nothing
		// apart from MigrateDocument's Info lines; the caller reports a returned error in one log line.
		static Result<ProjectSettings> Deserialize(const JSON& document, const AssetRegistry* assets,
			ReadDiagnostics& diagnostics, ErrorCode code = ErrorCode::ParseError);
	};

	// Reflection (Core.md §2.6) of every section, with the rules above as ranges, lengths and constraints;
	// ProjectSettings.cpp
	template<>
	void DescribeType(TypeBuilder<WindowSettings>& type);
	template<>
	void DescribeType(TypeBuilder<SimulationSettings>& type);
	template<>
	void DescribeType(TypeBuilder<PhysicsLayer>& type);
	template<>
	void DescribeType(TypeBuilder<PhysicsSettings>& type);
	template<>
	void DescribeType(TypeBuilder<RenderingSettings>& type);
	template<>
	void DescribeType(TypeBuilder<AudioSettings>& type);
	template<>
	void DescribeType(TypeBuilder<UISettings>& type);
	template<>
	void DescribeType(TypeBuilder<PublishingSettings>& type);
	template<>
	void DescribeType(TypeBuilder<ProjectSettings>& type);

}
