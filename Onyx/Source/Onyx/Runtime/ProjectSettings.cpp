#include "oxpch.h"

#include "Onyx/Runtime/ProjectSettings.h"

#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Scene/SceneMigrations.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The project settings of Design/Scene.md §9: the reflection of every section with the rules of the §9 table, the
// canonical writer and the strict reader. Each rule is expressed once, as a Range, a Length or one Constraint, so a
// violation is reported once; Core judges an object's constraints only when all of its fields read (Core.md §2.5),
// and the rules that compare layers with each other or need the asset registry run outside TypeInfo, on the sections
// that read cleanly. The reader never logs apart from MigrateDocument's Info lines (Arch D33).
namespace Onyx {

	namespace {

		// The source name that every message of the reader starts with (ReadDiagnostics)
		constexpr std::string_view SourceName = "Project.oxproj";

		// The layer that scenes and RigidBody.Layer default to (Design/Physics.md §4)
		constexpr std::string_view DefaultLayerName = "Default";

		constexpr size_t MaxTitleBytes = 256;
		constexpr size_t MaxListedLayers = 16;

		// The reserved device names of Windows, which no exported executable may be named (Arch D66)
		constexpr std::array<std::string_view, 22> DeviceNames = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3",
			"COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7",
			"LPT8", "LPT9" };

		bool IsASCIILetter(char character)
		{
			return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
		}

		bool IsASCIIDigit(char character)
		{
			return character >= '0' && character <= '9';
		}

		char ToASCIIUpper(char character)
		{
			return character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A') : character;
		}

		// ^[A-Za-z0-9][A-Za-z0-9 _-]*$ for a non-empty name; the length is Length's rule
		bool HasProjectNameCharacters(const ProjectSettings& settings)
		{
			const std::string& name = settings.Name;
			if (name.empty())
				return true;
			if (!IsASCIILetter(name.front()) && !IsASCIIDigit(name.front()))
				return false;
			return std::ranges::all_of(name, [](char character) {
				return IsASCIILetter(character) || IsASCIIDigit(character) || character == ' ' || character == '_'
					|| character == '-';
			});
		}

		bool IsDeviceName(std::string_view name)
		{
			return std::ranges::any_of(DeviceNames, [name](std::string_view deviceName) {
				return std::ranges::equal(
					name, deviceName, [](char left, char right) { return ToASCIIUpper(left) == ToASCIIUpper(right); });
			});
		}

		// ^[A-Za-z][A-Za-z0-9_]*$ for a non-empty name; the length is Length's rule
		bool HasLayerNameCharacters(const PhysicsLayer& layer)
		{
			const std::string& name = layer.Name;
			if (name.empty())
				return true;
			if (!IsASCIILetter(name.front()))
				return false;
			return std::ranges::all_of(name,
				[](char character) { return IsASCIILetter(character) || IsASCIIDigit(character) || character == '_'; });
		}

		// Calls visit with each part of text between dots: "a.b" has "a" and "b", "a." has "a" and ""
		template<typename Visit>
		void ForEachDotSeparatedPart(std::string_view text, Visit visit)
		{
			size_t start = 0;
			while (true)
			{
				const size_t dot = text.find('.', start);
				if (dot == std::string_view::npos)
				{
					visit(text.substr(start));
					return;
				}
				visit(text.substr(start, dot - start));
				start = dot + 1;
			}
		}

		// Empty, or ^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$; the length is Length's rule
		bool IsBundleIdentifier(const PublishingSettings& publishing)
		{
			if (publishing.BundleIdentifier.empty())
				return true;
			size_t labelCount = 0;
			bool isValid = true;
			ForEachDotSeparatedPart(publishing.BundleIdentifier, [&labelCount, &isValid](std::string_view label) {
				labelCount++;
				isValid = isValid && !label.empty() && std::ranges::all_of(label, [](char character) {
					return IsASCIILetter(character) || IsASCIIDigit(character) || character == '-';
				});
			});
			return isValid && labelCount >= 2;
		}

		// ^[0-9]+(\.[0-9]+){0,2}$
		bool IsGameVersion(const PublishingSettings& publishing)
		{
			size_t partCount = 0;
			bool isValid = true;
			ForEachDotSeparatedPart(publishing.Version, [&partCount, &isValid](std::string_view part) {
				partCount++;
				isValid = isValid && !part.empty() && std::ranges::all_of(part, &IsASCIIDigit);
			});
			return isValid && partCount <= 3;
		}

		// Input text for a message: quoted when it is short printable ASCII, else in fmt's escaped form, so that a
		// message never copies control characters
		std::string QuoteLayerName(std::string_view text)
		{
			constexpr size_t MaxQuotedBytes = 64;
			if (text.size() > MaxQuotedBytes)
				return fmt::format("{:?}...", text.substr(0, MaxQuotedBytes));
			if (std::ranges::all_of(text, [](char character) { return character >= ' ' && character <= '~'; }))
				return fmt::format("'{}'", text);
			return fmt::format("{:?}", text);
		}

		// Whether pointer is section or lies inside it
		bool IsWithin(std::string_view pointer, std::string_view section)
		{
			return pointer.starts_with(section) && (pointer.size() == section.size() || pointer[section.size()] == '/');
		}

		// One read of Project.oxproj: this read's own diagnostics, so its error count does not depend on the caller's
		class ProjectSettingsReader
		{
		public:
			ProjectSettingsReader(const AssetRegistry* assets, ErrorCode code)
				: m_Assets(assets), m_Code(code)
			{}

			// The settings of document; the problems are in GetDiagnostics()
			ProjectSettings Read(const JSON& document)
			{
				ProjectSettings settings;
				Result<JSON> migrated = MigrateDocument(document, GetProjectMigrations(), SourceName);
				if (!migrated.IsOk())
				{
					// MigrateDocument's messages name the source already; its content code becomes the caller's
					Error error = migrated.GetError();
					if (error.Code == ErrorCode::ParseError)
						error.Code = m_Code;
					m_Diagnostics.Errors.push_back(std::move(error));
					return settings;
				}
				JSON body = std::move(migrated).GetValue();
				body.erase("FormatVersion");
				body.erase("Type");

				const JSONReadOptions options = MakeReadOptions({});
				const TypeInfo& type = GetTypeInfo<ProjectSettings>();
				const Result<void> read = FromJSON(type, body, &settings, options);
				if (!read.IsOk())
				{
					// FromJSON stops at the first error; ValidateJSON reports every one, as a fresh read would
					std::vector<Error> errors = ValidateJSON(type, body, options);
					if (errors.empty())
						errors.push_back(read.GetError());
					for (Error& error : errors)
						AddError(std::move(error));
				}

				CheckStartScene(body);
				if (IsClean("/Physics"))
				{
					const std::optional<PhysicsSettings> physics =
						read.IsOk() ? std::optional<PhysicsSettings>(settings.Physics) : ReadPhysics(body);
					if (physics.has_value())
						CheckLayers(*physics);
				}
				return settings;
			}

			ReadDiagnostics& GetDiagnostics() { return m_Diagnostics; }
		private:
			JSONReadOptions MakeReadOptions(std::string pointerPrefix) const
			{
				JSONReadOptions options = { .Code = m_Code, .PointerPrefix = std::move(pointerPrefix) };
				if (m_Assets == nullptr)
					return options;
				// A path becomes the handle it names, checked against the field's asset type (AssetReference.h)
				options.ResolveAssetPath = [registry = m_Assets, code = m_Code](
											   std::string_view path, std::string_view assetType) {
					const std::optional<AssetType> expected =
						assetType.empty() ? std::optional<AssetType>(AssetType::None) : ParseAssetType(assetType);
					OX_CORE_ASSERT(expected.has_value(), "The reflected asset type '{}' is no AssetType", assetType);
					return ResolveAssetReference(*registry, path, expected.value_or(AssetType::None), {}, code);
				};
				return options;
			}

			// The Physics section alone, after the whole read failed elsewhere; nullopt if it fails, as it does when
			// its errors lay beyond ValidateJSON's cap
			std::optional<PhysicsSettings> ReadPhysics(const JSON& body) const
			{
				PhysicsSettings physics;
				const auto section = body.find("Physics");
				if (section == body.end())
					return physics;
				if (!FromJSON(GetTypeInfo<PhysicsSettings>(), *section, &physics, MakeReadOptions("/Physics")).IsOk())
					return std::nullopt;
				return physics;
			}

			// The document rule of AssetReference.h for a StartScene handle, which Core reads without the registry: a
			// registered handle must name a Scene, and one that names no registered asset is kept with a warning, or
			// is NotFound under InvalidArgument, where the caller's input supplied it (Scene.md §9). A handle-shaped
			// value that parses never has a Core error, so the section is clean.
			void CheckStartScene(const JSON& body)
			{
				const auto value = body.find("StartScene");
				if (m_Assets == nullptr || value == body.end() || !value->is_string())
					return;
				const std::string& text = value->get_ref<const std::string&>();
				if (!AssetHandle::Parse(text).has_value())
					return;
				const Result<AssetHandle> resolved =
					ResolveAssetReference(*m_Assets, text, AssetType::Scene, "/StartScene", m_Code);
				if (resolved.IsOk())
					return;

				Error error = resolved.GetError();
				error.Message = fmt::format("ProjectSettings.StartScene: {}", error.Message);
				if (error.Code == ErrorCode::NotFound && m_Code != ErrorCode::InvalidArgument)
				{
					error.Message += "; the handle is kept until a scene with it is registered";
					AddWarning(std::move(error));
					return;
				}
				AddError(std::move(error));
			}

			// The layer rules of §9 that compare layers with each other, in order: Default exists, names are unique,
			// listed layers exist, and collision is symmetric (judged only between uniquely named layers)
			void CheckLayers(const PhysicsSettings& physics)
			{
				const std::vector<PhysicsLayer>& layers = physics.Layers;
				const auto findLayer = [&layers](std::string_view name) -> std::optional<size_t> {
					for (size_t index = 0; index < layers.size(); index++)
					{
						if (layers[index].Name == name)
							return index;
					}
					return std::nullopt;
				};
				// The names passed Core's rules, so they are short ASCII that a message can quote as they are
				std::string layerList = "The layers are ";
				for (size_t index = 0; index < layers.size() && index < MaxListedLayers; index++)
					layerList += fmt::format("{}'{}'", index == 0 ? "" : ", ", layers[index].Name);

				if (!findLayer(DefaultLayerName).has_value())
				{
					AddError(Error{ .Code = m_Code,
						.Message = fmt::format("PhysicsSettings.Layers has no layer named '{}'", DefaultLayerName),
						.Pointer = "/Physics/Layers",
						.Hint = fmt::format("Add {{\"CollidesWith\": [\"{0}\"], \"Name\": \"{0}\"}}: scenes and "
											"RigidBody.Layer default to the {0} layer",
							DefaultLayerName) });
				}

				bool hasUniqueNames = true;
				for (size_t index = 0; index < layers.size(); index++)
				{
					const std::optional<size_t> first = findLayer(layers[index].Name);
					if (first.has_value() && *first < index)
					{
						hasUniqueNames = false;
						AddError(Error{ .Code = m_Code,
							.Message = fmt::format("PhysicsSettings.Layers[{}].Name '{}' repeats the name of layer {}",
								index, layers[index].Name, *first),
							.Pointer = fmt::format("/Physics/Layers/{}/Name", index),
							.Hint = "Each layer has its own name; rename or remove one of them" });
					}
				}

				for (size_t index = 0; index < layers.size(); index++)
				{
					const std::vector<std::string>& collidesWith = layers[index].CollidesWith;
					for (size_t element = 0; element < collidesWith.size(); element++)
					{
						if (findLayer(collidesWith[element]).has_value())
							continue;
						AddError(Error{ .Code = m_Code,
							.Message = fmt::format("PhysicsSettings.Layers[{}].CollidesWith[{}] names no layer: {}",
								index, element, QuoteLayerName(collidesWith[element])),
							.Pointer = fmt::format("/Physics/Layers/{}/CollidesWith/{}", index, element),
							.Hint = layerList });
					}
				}

				// Each missing side fails once, at the layer that lacks it: A lists B but B does not list A
				if (!hasUniqueNames)
					return;
				for (const PhysicsLayer& layer : layers)
				{
					for (const std::string& otherName : layer.CollidesWith)
					{
						const std::optional<size_t> other = findLayer(otherName);
						if (!other.has_value() || layers[*other].Name == layer.Name)
							continue;
						const std::vector<std::string>& otherList = layers[*other].CollidesWith;
						if (std::ranges::find(otherList, layer.Name) != otherList.end())
							continue;
						AddError(Error{ .Code = m_Code,
							.Message = fmt::format("PhysicsSettings.Layers[{}].CollidesWith of '{}' lacks '{}', which "
												   "lists '{}'; collision is symmetric",
								*other, otherName, layer.Name, otherName),
							.Pointer = fmt::format("/Physics/Layers/{}/CollidesWith", *other),
							.Hint = fmt::format("add '{}' to {}.CollidesWith", layer.Name, otherName) });
					}
				}
			}

			// Whether no error of this read lies in section
			bool IsClean(std::string_view section) const
			{
				return std::ranges::none_of(
					m_Diagnostics.Errors, [section](const Error& error) { return IsWithin(error.Pointer, section); });
			}

			// Adds error with the source name; dropped at ReadDiagnostics::MaxErrors
			void AddError(Error error)
			{
				if (m_Diagnostics.Errors.size() >= ReadDiagnostics::MaxErrors)
					return;
				error.Message = fmt::format("{}: {}", SourceName, error.Message);
				m_Diagnostics.Errors.push_back(std::move(error));
			}

			void AddWarning(Error warning)
			{
				warning.Message = fmt::format("{}: {}", SourceName, warning.Message);
				m_Diagnostics.Warnings.push_back(std::move(warning));
			}
		private:
			const AssetRegistry* m_Assets = nullptr;
			ErrorCode m_Code = ErrorCode::ParseError;
			ReadDiagnostics m_Diagnostics = {};
		};

	}

	template<>
	void DescribeType(TypeBuilder<WindowSettings>& type)
	{
		type.Name("WindowSettings").Documentation("The game's window and logical viewport.");
		type.Field("Title", &WindowSettings::Title, "Window title, at most 256 bytes of UTF-8; empty uses Name.");
		type.Field("Width", &WindowSettings::Width,
				"Width of the game's logical viewport in logical pixels, and the initial client width of a windowed "
				"player.")
			.Units("px")
			.Range(64.0, 16384.0);
		type.Field("Height", &WindowSettings::Height,
				"Height of the game's logical viewport in logical pixels, and the initial client height of a windowed "
				"player.")
			.Units("px")
			.Range(64.0, 16384.0);
		type.Field("Fullscreen", &WindowSettings::Fullscreen, "Starts fullscreen.");
		type.Field("VSync", &WindowSettings::VSync, "Syncs to the display.");
		type.Field("Resizable", &WindowSettings::Resizable, "Lets the user resize.");
		type.Constraint("Title must be at most 256 bytes of UTF-8.", { "Title" },
			[](const WindowSettings& window) { return window.Title.size() <= MaxTitleBytes; });
	}

	template<>
	void DescribeType(TypeBuilder<SimulationSettings>& type)
	{
		type.Name("SimulationSettings").Documentation("The fixed-step simulation.");
		type.Field("FixedTimestep", &SimulationSettings::FixedTimestep, "Seconds per physics and OnFixedUpdate step.")
			.Units("s")
			.Range(0.001, 0.1);
		type.Field("MaxFixedStepsPerFrame", &SimulationSettings::MaxFixedStepsPerFrame,
				"Steps per frame before the backlog is dropped and reported.")
			.Range(1.0, 64.0);
		type.Field(
			"Interpolation", &SimulationSettings::Interpolation, "Presents transforms interpolated between steps.");
	}

	template<>
	void DescribeType(TypeBuilder<PhysicsLayer>& type)
	{
		type.Name("PhysicsLayer").Documentation("One collision layer; its index is its position in Layers.");
		// A layer without a name has none to be found by, so Name has no default to fall back on
		type.Field("Name", &PhysicsLayer::Name,
				"Layer name: a letter, then letters, digits and '_', at most 32 in all; unique among the layers.")
			.Length(1, 32)
			.Required();
		type.Field("CollidesWith", &PhysicsLayer::CollidesWith,
				"Layers it collides with, each listed once; collision is symmetric, so each of them lists this one.")
			.Unique();
		type.Constraint("Name must start with a letter and hold only letters, digits and '_'.", { "Name" },
			&HasLayerNameCharacters);
	}

	template<>
	void DescribeType(TypeBuilder<PhysicsSettings>& type)
	{
		type.Name("PhysicsSettings").Documentation("The physics world.");
		type.Field("Gravity", &PhysicsSettings::Gravity, "World gravity.").Units("m/s²");
		type.Field("Layers", &PhysicsSettings::Layers,
				"Collision layers and their matrix, one of them named Default; scenes name layers, so reordering is "
				"safe.")
			.Count(1, 16);
	}

	template<>
	void DescribeType(TypeBuilder<RenderingSettings>& type)
	{
		type.Name("RenderingSettings").Documentation("Rendering.");
		type.Field("Quality", &RenderingSettings::Quality, "Rendering preset; users may override it.");
	}

	template<>
	void DescribeType(TypeBuilder<AudioSettings>& type)
	{
		type.Name("AudioSettings").Documentation("Audio.");
		type.Field("MasterVolume", &AudioSettings::MasterVolume,
				"Master volume each runtime starts with; scripts may change it during play, and the user's output "
				"volume multiplies it.")
			.Range(0.0, 1.0);
	}

	template<>
	void DescribeType(TypeBuilder<UISettings>& type)
	{
		type.Name("UISettings").Documentation("Screen-space UI.");
		type.Field("ReferenceHeight", &UISettings::ReferenceHeight,
				"Viewport height that UI reference pixels are authored for.")
			.Units("px")
			.Range(1.0, 16384.0);
	}

	template<>
	void DescribeType(TypeBuilder<PublishingSettings>& type)
	{
		type.Name("PublishingSettings").Documentation("The identity of exported games; read only by the exporter.");
		type.Field("BundleIdentifier", &PublishingSettings::BundleIdentifier,
				"macOS CFBundleIdentifier of exports: empty, or reverse-DNS labels of letters, digits and '-' "
				"(com.example.Game), at most 155 bytes; empty exports as com.example.<Name>.")
			.Length(0, 155);
		type.Field("Version", &PublishingSettings::Version,
			"Game version: 1 to 3 dot-separated numbers, the CFBundleShortVersionString and GameVersion of exports.");
		type.Field("Build", &PublishingSettings::Build, "Build number: the CFBundleVersion and GameBuild of exports.")
			.Range(1.0, 4294967295.0);
		type.Constraint("BundleIdentifier must be empty or two or more dot-separated labels of letters, digits and "
						"'-'.",
			{ "BundleIdentifier" }, &IsBundleIdentifier);
		type.Constraint("Version must be 1 to 3 dot-separated numbers, such as 1.0.0.", { "Version" }, &IsGameVersion);
	}

	template<>
	void DescribeType(TypeBuilder<ProjectSettings>& type)
	{
		type.Name("ProjectSettings").Documentation("The settings of a project, stored in Project.oxproj.");
		type.Field("Name", &ProjectSettings::Name,
				"Project and game name, also the exported executable's name: a letter or digit, then letters, "
				"digits, spaces, '_' and '-', at most 64 in all, without a trailing space or a device name such as "
				"CON.")
			.Length(1, 64);
		type.Field("StartScene", &ProjectSettings::StartScene, "Scene the player starts with; export requires one.")
			.AssetType("Scene");
		type.Field("Window", &ProjectSettings::Window, "The game's window and logical viewport.");
		type.Field("Simulation", &ProjectSettings::Simulation, "The fixed-step simulation.");
		type.Field("Physics", &ProjectSettings::Physics, "The physics world and its collision layers.");
		type.Field("Rendering", &ProjectSettings::Rendering, "Rendering.");
		type.Field("Audio", &ProjectSettings::Audio, "Audio.");
		type.Field("UI", &ProjectSettings::UI, "Screen-space UI.");
		type.Field("Scripting", &ProjectSettings::Scripting, "The budgets of every Lua runtime state.");
		type.Field("Publishing", &ProjectSettings::Publishing, "The identity of exported games.");
		type.Constraint("Name must start with a letter or digit and hold only letters, digits, spaces, '_' and '-'.",
			{ "Name" }, &HasProjectNameCharacters);
		type.Constraint("Name must not end with a space.", { "Name" },
			[](const ProjectSettings& settings) { return settings.Name.empty() || settings.Name.back() != ' '; });
		type.Constraint("Name must not be a device name: CON, PRN, AUX, NUL, COM1-COM9 or LPT1-LPT9, in any case.",
			{ "Name" }, [](const ProjectSettings& settings) { return !IsDeviceName(settings.Name); });
	}

	JSON ProjectSettingsSerializer::Serialize(const ProjectSettings& settings)
	{
		return ToDocument(GetTypeInfo<ProjectSettings>(), &settings, GetProjectMigrations());
	}

	Result<ProjectSettings> ProjectSettingsSerializer::Deserialize(
		const JSON& document, const AssetRegistry* assets, ReadDiagnostics& diagnostics, ErrorCode code)
	{
		ProjectSettingsReader reader(assets, code);
		ProjectSettings settings = reader.Read(document);

		ReadDiagnostics& read = reader.GetDiagnostics();
		for (const Error& error : read.Errors)
		{
			if (diagnostics.Errors.size() >= ReadDiagnostics::MaxErrors)
				break;
			diagnostics.Errors.push_back(error);
		}
		for (Error& warning : read.Warnings)
			diagnostics.Warnings.push_back(std::move(warning));
		if (read.Errors.empty())
			return settings;

		// The first error, with the count of the others
		Error failure = read.Errors.front();
		if (read.Errors.size() > 1)
			failure.Message += fmt::format(" (and {} more)", read.Errors.size() - 1);
		return failure;
	}

}
