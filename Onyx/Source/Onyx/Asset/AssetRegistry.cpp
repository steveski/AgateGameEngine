#include "oxpch.h"

#include "Onyx/Asset/AssetRegistry.h"

#include "Onyx/Asset/Internal/FoldedPathIndex.h"
#include "Onyx/Asset/Internal/SubAssetPath.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view AssetsRoot = "Assets/";
		constexpr std::string_view BuiltinRoot = "Builtin/";

		// A sub-asset's place among its parent's sub-assets, ordered as .meta files list them: Kind name, then Index
		struct SubAssetSlot
		{
			AssetType Kind = AssetType::None;
			uint32_t Index = 0;
		};

		struct SubAssetSlotLess
		{
			bool operator()(const SubAssetSlot& left, const SubAssetSlot& right) const
			{
				return Utils::IsBeforeInMetaOrder(left.Kind, left.Index, right.Kind, right.Index);
			}
		};

		using SubAssetSlots = std::map<SubAssetSlot, AssetHandle, SubAssetSlotLess>;

		// One entry of AssetRegistry.json as written: AssetRegistryEntry with the Settings object as read, which
		// DeserializeImportSettings reads once AssetType is known
		struct AssetRegistryEntryDocument
		{
			Onyx::AssetType AssetType = Onyx::AssetType::None;
			std::string Data = {};
			AssetHandle Handle = {};
			uint32_t Index = 0;
			std::string Name = {};
			AssetHandle Parent = {};
			std::string Path = {};
			JSON Settings = JSON::object();
		};

		// AssetRegistry.json without its envelope (FormatVersion, Type)
		struct AssetRegistryDocument
		{
			std::vector<AssetRegistryEntryDocument> Assets = {};
		};

		bool IsUnderAssetRoots(std::string_view path)
		{
			return path.starts_with(AssetsRoot) || path.starts_with(BuiltinRoot);
		}

		// InvalidArgument for a registry path that is no valid project path, with ValidateProjectPath's reason
		Result<void> ValidateRegistryPath(std::string_view path)
		{
			Result<void> valid = ValidateProjectPath(path);
			if (valid.IsOk())
				return valid;
			Error error = valid.GetError();
			error.Code = ErrorCode::InvalidArgument;
			if (error.Hint.empty())
				error.Hint = "Register a project path such as \"Assets/Scripts/Player.lua\"";
			return error;
		}

		// The order of AssetRegistry.json: Path bytes, then AssetType name, then Index
		template<typename Entry>
		bool IsBeforeInDocumentOrder(const Entry& left, const Entry& right)
		{
			if (left.Path != right.Path)
				return left.Path < right.Path;
			const std::string_view leftType = GetAssetTypeName(left.AssetType);
			const std::string_view rightType = GetAssetTypeName(right.AssetType);
			if (leftType != rightType)
				return leftType < rightType;
			return left.Index < right.Index;
		}

		Error MakeDocumentError(std::string_view sourceName, std::string message, std::string pointer, std::string hint)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: {}", sourceName, message),
				.Pointer = std::move(pointer),
				.Hint = std::move(hint) };
		}

		// The checks of one entry of AssetRegistry.json on its own: types, handles, paths and settings
		Result<ImportSettings> CheckDocumentEntry(
			const AssetRegistryEntryDocument& entry, const std::string& entryPointer, std::string_view sourceName)
		{
			if (entry.AssetType == AssetType::None || entry.AssetType == AssetType::Other)
			{
				return MakeDocumentError(sourceName,
					fmt::format("the entry of '{}' has the AssetType {}, which is never packed", entry.Path,
						GetAssetTypeName(entry.AssetType)),
					AppendJSONPointer(entryPointer, "AssetType"), "Pack only assets that Onyx loads");
			}
			if (entry.Handle.GetValue() < AssetHandle::FirstGenerated)
			{
				return MakeDocumentError(sourceName,
					fmt::format("the entry of '{}' has the handle {}, below 0x10000: null, built-in and reserved "
								"handles are never packed",
						entry.Path, entry.Handle.ToString()),
					AppendJSONPointer(entryPointer, "Handle"), "Export the project again with this build");
			}
			for (const auto& [key, path] : { std::pair<std::string_view, std::string_view>("Path", entry.Path),
					 std::pair<std::string_view, std::string_view>("Data", entry.Data) })
			{
				if (const Result<void> valid = ValidateProjectPath(path); !valid.IsOk())
				{
					return MakeDocumentError(sourceName, valid.GetError().Message, AppendJSONPointer(entryPointer, key),
						"Export the project again with this build");
				}
			}
			if (!entry.Path.starts_with(AssetsRoot))
			{
				return MakeDocumentError(sourceName,
					fmt::format("the entry path '{}' is not under Assets/", entry.Path),
					AppendJSONPointer(entryPointer, "Path"),
					"A pak holds project assets only; built-ins are never packed");
			}

			const std::string settingsPointer = AppendJSONPointer(entryPointer, "Settings");
			if (entry.Parent.IsValid())
			{
				// A sub-asset: a Mesh, Material or Texture without settings of its own ({}, §9)
				if (!Utils::IsSubAssetKind(entry.AssetType))
				{
					return MakeDocumentError(sourceName,
						fmt::format("the sub-asset {} of '{}' is a {}, not a Mesh, Material or Texture",
							entry.Handle.ToString(), entry.Path, GetAssetTypeName(entry.AssetType)),
						AppendJSONPointer(entryPointer, "AssetType"), "Export the project again with this build");
				}
				if (!entry.Settings.is_object() || !entry.Settings.empty())
				{
					const std::string pointer = entry.Settings.is_object() && !entry.Settings.empty()
						? AppendJSONPointer(settingsPointer, entry.Settings.items().begin().key())
						: settingsPointer;
					return MakeDocumentError(sourceName,
						fmt::format("the sub-asset {} of '{}' has settings; a sub-asset's Settings are {{}}",
							entry.Handle.ToString(), entry.Path),
						pointer, "Export the project again with this build");
				}
				return ImportSettings(std::monostate());
			}

			// A file: Index 0 and an empty Name, and the settings of its type
			if (entry.Index != 0)
			{
				return MakeDocumentError(sourceName,
					fmt::format(
						"the file entry of '{}' has the Index {}; only sub-assets have one", entry.Path, entry.Index),
					AppendJSONPointer(entryPointer, "Index"), "Export the project again with this build");
			}
			if (!entry.Name.empty())
			{
				return MakeDocumentError(sourceName,
					fmt::format("the file entry of '{}' has a Name; only sub-assets have one", entry.Path),
					AppendJSONPointer(entryPointer, "Name"), "Export the project again with this build");
			}
			Result<ImportSettings> settings = DeserializeImportSettings(entry.AssetType, entry.Settings,
				JSONReadOptions{ .Code = ErrorCode::ParseError, .PointerPrefix = settingsPointer });
			if (!settings.IsOk())
			{
				Error error = settings.GetError();
				error.Message = fmt::format("{}: {}", sourceName, error.Message);
				return error;
			}
			return settings;
		}

	}

	template<>
	void DescribeType(TypeBuilder<AssetRegistryEntryDocument>& type)
	{
		type.Name("AssetRegistryEntry").Documentation("One packed asset or sub-asset of a pak.");
		type.Field("AssetType", &AssetRegistryEntryDocument::AssetType, "The type of the asset; never None or Other.")
			.Required();
		type.Field("Data", &AssetRegistryEntryDocument::Data, "The pak path of the asset's runtime bytes.").Required();
		type.Field("Handle", &AssetRegistryEntryDocument::Handle, "The asset's handle, at least 0x10000.").Required();
		type.Field("Index", &AssetRegistryEntryDocument::Index, "A sub-asset's Index; 0 for a file.").Required();
		type.Field("Name", &AssetRegistryEntryDocument::Name, "A sub-asset's name; empty for a file.").Required();
		type.Field("Parent", &AssetRegistryEntryDocument::Parent,
				"The handle of the parent file, always a Model; null for a file.")
			.Required();
		type.Field("Path", &AssetRegistryEntryDocument::Path, "The registry path; a sub-asset's is its parent's.")
			.Required();
		type.Field("Settings", &AssetRegistryEntryDocument::Settings,
				"The .meta Importer object of a file; {} for a sub-asset.")
			.Required();
	}

	template<>
	void DescribeType(TypeBuilder<AssetRegistryDocument>& type)
	{
		type.Name("AssetRegistry").Documentation("The registry of the assets that a pak holds.");
		type.Field("Assets", &AssetRegistryDocument::Assets,
				"The packed assets and sub-assets, sorted by Path, then AssetType name, then Index.")
			.Required();
	}

	// Records with indexes by handle, exact path and folded path, and each file's sub-assets in .meta order. Files and
	// built-ins have paths of their own; a sub-asset is reached through its parent.
	struct AssetRegistry::Implementation
	{
		std::thread::id OwnerThread = std::this_thread::get_id();
		std::map<AssetHandle, AssetMetadata> Records = {};
		std::map<std::string, AssetHandle, std::less<>> Paths = {};
		Utils::FoldedPathIndex FoldedPaths = {};
		std::map<AssetHandle, SubAssetSlots> SubAssets = {};

		void AssertOwnerThread() const
		{
			OX_CORE_ASSERT(std::this_thread::get_id() == OwnerThread,
				"The AssetRegistry is used on a thread other than the one that created it (main thread only)");
		}

		// The record of a handle that an index holds: the indexes hold only registered handles
		const AssetMetadata& GetRecord(AssetHandle handle) const
		{
			const auto record = Records.find(handle);
			OX_CORE_ASSERT(
				record != Records.end(), "The registry indexes the unregistered handle {}", handle.ToString());
			return record->second;
		}

		AssetMetadata& GetRecord(AssetHandle handle)
		{
			const auto record = Records.find(handle);
			OX_CORE_ASSERT(
				record != Records.end(), "The registry indexes the unregistered handle {}", handle.ToString());
			return record->second;
		}

		// The checks of Add that need no other record: the handle, the type and the path
		static Result<void> CheckFields(const AssetMetadata& metadata)
		{
			if (!metadata.Handle.IsValid())
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The asset at '{}' has the null handle", metadata.Path),
					.Hint = "Register every asset with a handle: AssetHandle::Generate for a new file" };
			}
			if (metadata.Type == AssetType::None)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The asset {} has the type None", metadata.Handle.ToString()),
					.Hint = "Register it with its type: GetAssetTypeForPath for a file" };
			}
			OX_TRY(ValidateRegistryPath(metadata.Path));
			if (!IsUnderAssetRoots(metadata.Path))
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The asset path '{}' is not under Assets/ or Builtin/", metadata.Path),
					.Hint = "Project assets live under Assets/, built-ins under Builtin/" };
			}
			return {};
		}

		// The checks of a sub-asset against its parent and its siblings; self is the record that a Replace replaces
		Result<void> CheckSubAsset(const AssetMetadata& metadata, const AssetMetadata* self) const
		{
			const auto parent = Records.find(metadata.Parent);
			if (parent == Records.end())
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The sub-asset {} names the unknown parent {}", metadata.Handle.ToString(),
						metadata.Parent.ToString()),
					.Hint = "Register the parent file before its sub-assets" };
			}
			if (parent->second.Parent.IsValid())
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The sub-asset {} names the sub-asset {} as its parent",
						metadata.Handle.ToString(), metadata.Parent.ToString()),
					.Hint = "A sub-asset's parent is a file" };
			}
			if (metadata.Path != parent->second.Path)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The sub-asset {} has the path '{}', not its parent's '{}'",
						metadata.Handle.ToString(), metadata.Path, parent->second.Path),
					.Hint = "A sub-asset carries its parent file's path" };
			}
			if (parent->second.Type != AssetType::Model)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message =
						fmt::format("The sub-asset {} names '{}', a {}, as its parent: only a Model has sub-assets",
							metadata.Handle.ToString(), parent->second.Path, GetAssetTypeName(parent->second.Type)),
					.Hint = "Register sub-assets under the Model file whose import makes them" };
			}
			if (!Utils::IsSubAssetKind(metadata.Type))
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("The sub-asset {} is a {}, not a Mesh, Material or Texture",
						metadata.Handle.ToString(), GetAssetTypeName(metadata.Type)),
					.Hint = "Sub-assets are the meshes, materials and textures of a model" };
			}
			const AssetHandle sibling = FindSubAsset(metadata.Parent, metadata.Type, metadata.SubAssetIndex);
			if (sibling.IsValid() && (self == nullptr || sibling != self->Handle))
			{
				return Error{ .Code = ErrorCode::Conflict,
					.Message = fmt::format("'{}' has the {} sub-asset #{} already: {}", parent->second.Path,
						GetAssetTypeName(metadata.Type), metadata.SubAssetIndex, sibling.ToString()),
					.Hint = "Give each sub-asset of a file its own Kind and Index" };
			}
			return {};
		}

		// The checks of a file or built-in path against every other record's; self is the record that a Replace
		// replaces, whose own path the caller has taken out of FoldedPaths
		Result<void> CheckFilePath(std::string_view path, const AssetMetadata* self) const
		{
			const auto registered = Paths.find(path);
			if (registered != Paths.end() && (self == nullptr || registered->second != self->Handle))
			{
				return Error{ .Code = ErrorCode::Conflict,
					.Message = fmt::format(
						"The asset path '{}' is registered already, for {}", path, registered->second.ToString()),
					.Hint = "Give each file its own path" };
			}
			return FoldedPaths.CheckInsert(path);
		}

		AssetHandle FindSubAsset(AssetHandle parent, AssetType kind, uint32_t index) const
		{
			const auto slots = SubAssets.find(parent);
			if (slots == SubAssets.end())
				return AssetHandle();
			const auto slot = slots->second.find(SubAssetSlot{ .Kind = kind, .Index = index });
			return slot == slots->second.end() ? AssetHandle() : slot->second;
		}

		// The sub-asset of kind under parent named exactly name; a null handle when none or several are
		AssetHandle FindSubAssetByName(AssetHandle parent, AssetType kind, std::string_view name) const
		{
			const auto slots = SubAssets.find(parent);
			if (slots == SubAssets.end())
				return AssetHandle();
			AssetHandle found;
			for (const auto& [slot, handle] : slots->second)
			{
				if (slot.Kind != kind || GetRecord(handle).Name != name)
					continue;
				if (found.IsValid())
					return AssetHandle();
				found = handle;
			}
			return found;
		}
	};

	AssetRegistry::AssetRegistry()
		: m_Implementation(CreateScope<Implementation>())
	{}

	AssetRegistry::~AssetRegistry() = default;

	AssetRegistry::AssetRegistry(AssetRegistry&& other) noexcept = default;

	AssetRegistry& AssetRegistry::operator=(AssetRegistry&& other) noexcept = default;

	const AssetMetadata* AssetRegistry::Find(AssetHandle handle) const
	{
		m_Implementation->AssertOwnerThread();
		const auto record = m_Implementation->Records.find(handle);
		return record == m_Implementation->Records.end() ? nullptr : &record->second;
	}

	AssetHandle AssetRegistry::FindByPath(std::string_view path) const
	{
		m_Implementation->AssertOwnerThread();
		const Implementation& registry = *m_Implementation;
		if (const auto file = registry.Paths.find(path); file != registry.Paths.end())
			return file->second;
		// No registered file is a directory of another's path, so at most one reading names a registered file
		for (const Utils::SubAssetPath& reading : Utils::ParseSubAssetPaths(path))
		{
			const auto file = registry.Paths.find(reading.File);
			if (file == registry.Paths.end())
				continue;
			if (reading.Index.has_value())
				return registry.FindSubAsset(file->second, reading.Kind, *reading.Index);
			return registry.FindSubAssetByName(file->second, reading.Kind, reading.Name);
		}
		return AssetHandle();
	}

	AssetHandle AssetRegistry::FindSubAsset(AssetHandle parent, AssetType kind, uint32_t index) const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->FindSubAsset(parent, kind, index);
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetSubAssets(AssetHandle parent) const
	{
		m_Implementation->AssertOwnerThread();
		std::vector<const AssetMetadata*> subAssets;
		const auto slots = m_Implementation->SubAssets.find(parent);
		if (slots == m_Implementation->SubAssets.end())
			return subAssets;
		subAssets.reserve(slots->second.size());
		for (const auto& [slot, handle] : slots->second)
			subAssets.push_back(&m_Implementation->GetRecord(handle));
		return subAssets;
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetAll() const
	{
		m_Implementation->AssertOwnerThread();
		const Implementation& registry = *m_Implementation;
		std::vector<const AssetMetadata*> records;
		records.reserve(registry.Records.size());
		for (const auto& [path, handle] : registry.Paths)
		{
			records.push_back(&registry.GetRecord(handle));
			const auto slots = registry.SubAssets.find(handle);
			if (slots == registry.SubAssets.end())
				continue;
			for (const auto& [slot, subAsset] : slots->second)
				records.push_back(&registry.GetRecord(subAsset));
		}
		return records;
	}

	size_t AssetRegistry::GetCount() const
	{
		m_Implementation->AssertOwnerThread();
		return m_Implementation->Records.size();
	}

	std::optional<std::string> AssetRegistry::FindEquivalentPath(std::string_view path) const
	{
		m_Implementation->AssertOwnerThread();
		// Only a project path has an equivalent, as in ProjectPathSet::FindEquivalent
		if (!ValidateProjectPath(path).IsOk())
			return std::nullopt;
		const std::optional<std::string_view> equivalent = m_Implementation->FoldedPaths.FindEquivalent(path);
		if (!equivalent.has_value())
			return std::nullopt;
		return std::string(*equivalent);
	}

	std::string AssetRegistry::GetReferencePath(AssetHandle handle) const
	{
		m_Implementation->AssertOwnerThread();
		const AssetMetadata* metadata = Find(handle);
		if (metadata == nullptr)
			return {};
		if (!metadata->Parent.IsValid())
			return metadata->Path;
		// The name form only when ResolveAssetReference reads it back as handle: a unique name in a valid project path
		// that cannot read as another "#<Index>"; the index form otherwise
		if (!metadata->Name.empty())
		{
			std::string namePath = Utils::MakeSubAssetPath(metadata->Path, metadata->Type, metadata->Name);
			if (ValidateProjectPath(namePath).IsOk() && FindByPath(namePath) == handle)
				return namePath;
		}
		return Utils::MakeSubAssetPath(
			metadata->Path, metadata->Type, Utils::FormatSubAssetIndex(metadata->SubAssetIndex));
	}

	Result<void> AssetRegistry::Add(AssetMetadata metadata)
	{
		m_Implementation->AssertOwnerThread();
		Implementation& registry = *m_Implementation;
		OX_TRY(Implementation::CheckFields(metadata));
		if (const auto registered = registry.Records.find(metadata.Handle); registered != registry.Records.end())
		{
			return Error{ .Code = ErrorCode::Conflict,
				.Message = fmt::format("The handle {} of '{}' is registered already, for '{}'",
					metadata.Handle.ToString(), metadata.Path, registered->second.Path),
				.Hint = "Give each asset its own handle" };
		}

		if (metadata.Parent.IsValid())
		{
			OX_TRY(registry.CheckSubAsset(metadata, nullptr));
			registry.SubAssets[metadata.Parent].emplace(
				SubAssetSlot{ .Kind = metadata.Type, .Index = metadata.SubAssetIndex }, metadata.Handle);
		}
		else
		{
			OX_TRY(registry.CheckFilePath(metadata.Path, nullptr));
			registry.Paths.emplace(metadata.Path, metadata.Handle);
			registry.FoldedPaths.Insert(metadata.Path);
		}
		const AssetHandle handle = metadata.Handle;
		registry.Records.emplace(handle, std::move(metadata));
		return {};
	}

	Result<void> AssetRegistry::Replace(AssetMetadata metadata)
	{
		m_Implementation->AssertOwnerThread();
		Implementation& registry = *m_Implementation;
		const auto record = registry.Records.find(metadata.Handle);
		if (record == registry.Records.end())
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format(
					"No asset with the handle {} is registered, so it cannot be replaced", metadata.Handle.ToString()),
				.Hint = "Add the asset first" };
		}
		AssetMetadata& current = record->second;
		if (metadata.Parent != current.Parent)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("Replacing the asset {} would change its parent from {} to {}",
					metadata.Handle.ToString(), current.Parent.ToString(), metadata.Parent.ToString()),
				.Hint = "Remove the asset and add it again to change its parent" };
		}
		OX_TRY(Implementation::CheckFields(metadata));

		if (metadata.Parent.IsValid())
		{
			OX_TRY(registry.CheckSubAsset(metadata, &current));
			if (metadata.Type != current.Type || metadata.SubAssetIndex != current.SubAssetIndex)
			{
				// A registered sub-asset holds a slot of its parent
				SubAssetSlots& slots = registry.SubAssets[metadata.Parent];
				slots.erase(SubAssetSlot{ .Kind = current.Type, .Index = current.SubAssetIndex });
				slots.emplace(SubAssetSlot{ .Kind = metadata.Type, .Index = metadata.SubAssetIndex }, metadata.Handle);
			}
			current = std::move(metadata);
			return {};
		}

		// Only a Model file has sub-assets (§2.1), so a file that has some stays a Model
		if (const auto slots = registry.SubAssets.find(metadata.Handle);
			metadata.Type != AssetType::Model && slots != registry.SubAssets.end() && !slots->second.empty())
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("Replacing the {} '{}' with a {} would leave its {} sub-asset(s) under a file "
									   "that is no Model: only a Model has sub-assets",
					GetAssetTypeName(current.Type), current.Path, GetAssetTypeName(metadata.Type),
					slots->second.size()),
				.Hint = "Remove the file's sub-assets before it changes its type" };
		}

		if (metadata.Path != current.Path)
		{
			// Checked against every other record, so the file's own path leaves the folded index first, and a
			// failed check puts it back
			registry.FoldedPaths.Erase(current.Path);
			if (Result<void> path = registry.CheckFilePath(metadata.Path, &current); !path.IsOk())
			{
				registry.FoldedPaths.Insert(current.Path);
				return path;
			}
			registry.Paths.erase(current.Path);
			registry.Paths.emplace(metadata.Path, metadata.Handle);
			registry.FoldedPaths.Insert(metadata.Path);
			// The file's sub-assets move with it
			if (const auto slots = registry.SubAssets.find(metadata.Handle); slots != registry.SubAssets.end())
			{
				for (const auto& [slot, subAsset] : slots->second)
					registry.GetRecord(subAsset).Path = metadata.Path;
			}
		}
		current = std::move(metadata);
		return {};
	}

	void AssetRegistry::Remove(AssetHandle handle)
	{
		m_Implementation->AssertOwnerThread();
		Implementation& registry = *m_Implementation;
		const auto record = registry.Records.find(handle);
		if (record == registry.Records.end())
			return;
		const AssetMetadata& metadata = record->second;
		if (metadata.Parent.IsValid())
		{
			const auto slots = registry.SubAssets.find(metadata.Parent);
			if (slots != registry.SubAssets.end())
			{
				slots->second.erase(SubAssetSlot{ .Kind = metadata.Type, .Index = metadata.SubAssetIndex });
				if (slots->second.empty())
					registry.SubAssets.erase(slots);
			}
		}
		else
		{
			// A file takes its sub-assets with it
			if (const auto slots = registry.SubAssets.find(handle); slots != registry.SubAssets.end())
			{
				for (const auto& [slot, subAsset] : slots->second)
					registry.Records.erase(subAsset);
				registry.SubAssets.erase(slots);
			}
			registry.Paths.erase(metadata.Path);
			registry.FoldedPaths.Erase(metadata.Path);
		}
		registry.Records.erase(record);
	}

	const DocumentMigrations& GetAssetRegistryMigrations()
	{
		static const DocumentMigrations AssetRegistryMigrations = {
			.Type = "AssetRegistry", .CurrentVersion = AssetRegistryFormatVersion, .OldestVersion = 1, .Steps = {}
		};
		return AssetRegistryMigrations;
	}

	JSON SerializeAssetRegistryDocument(std::span<const AssetRegistryEntry> entries)
	{
		AssetRegistryDocument document;
		document.Assets.reserve(entries.size());
		for (const AssetRegistryEntry& entry : entries)
		{
			document.Assets.push_back(AssetRegistryEntryDocument{ .AssetType = entry.AssetType,
				.Data = entry.Data,
				.Handle = entry.Handle,
				.Index = entry.Index,
				.Name = entry.Name,
				.Parent = entry.Parent,
				.Path = entry.Path,
				.Settings = SerializeImportSettings(entry.Settings) });
		}
		std::stable_sort(document.Assets.begin(), document.Assets.end(),
			[](const AssetRegistryEntryDocument& left, const AssetRegistryEntryDocument& right) {
				return IsBeforeInDocumentOrder(left, right);
			});
		return ToDocument(GetTypeInfo<AssetRegistryDocument>(), &document, GetAssetRegistryMigrations());
	}

	Result<std::vector<AssetRegistryEntry>> DeserializeAssetRegistryDocument(
		const JSON& document, std::string_view sourceName)
	{
		// The envelope and every key's presence and JSON type; the errors name sourceName
		AssetRegistryDocument fields;
		const Result<void> read = FromDocument(GetTypeInfo<AssetRegistryDocument>(), document, &fields,
			GetAssetRegistryMigrations(), sourceName, JSONReadOptions{ .Code = ErrorCode::ParseError });
		if (!read.IsOk())
			return read.GetError();

		// Each entry on its own, in order, with its handle and its file path unique (folded paths included, as the
		// registry that a PakSource builds from the entries requires)
		std::vector<AssetRegistryEntry> entries;
		entries.reserve(fields.Assets.size());
		std::map<AssetHandle, size_t> rows;
		Utils::FoldedPathIndex filePaths;
		for (size_t row = 0; row < fields.Assets.size(); ++row)
		{
			const AssetRegistryEntryDocument& entry = fields.Assets[row];
			const std::string entryPointer = AppendJSONPointer("/Assets", row);
			Result<ImportSettings> settings = CheckDocumentEntry(entry, entryPointer, sourceName);
			if (!settings.IsOk())
				return settings.GetError();
			if (const auto [earlier, isNew] = rows.emplace(entry.Handle, row); !isNew)
			{
				return MakeDocumentError(sourceName,
					fmt::format("the handle {} of '{}' repeats the one at /Assets/{}", entry.Handle.ToString(),
						entry.Path, earlier->second),
					AppendJSONPointer(entryPointer, "Handle"), "Export the project again with this build");
			}
			if (row > 0 && !IsBeforeInDocumentOrder(fields.Assets[row - 1], entry))
			{
				return MakeDocumentError(sourceName,
					fmt::format("the entry of '{}' ({} #{}) is out of order or repeats the one before it", entry.Path,
						GetAssetTypeName(entry.AssetType), entry.Index),
					entryPointer, "Entries are sorted by Path, then AssetType name, then Index, each one once");
			}
			if (!entry.Parent.IsValid())
			{
				if (Result<void> path = filePaths.CheckInsert(entry.Path); !path.IsOk())
				{
					return MakeDocumentError(sourceName, path.GetError().Message,
						AppendJSONPointer(entryPointer, "Path"), path.GetError().Hint);
				}
				filePaths.Insert(entry.Path);
			}
			entries.push_back(AssetRegistryEntry{ .AssetType = entry.AssetType,
				.Data = entry.Data,
				.Handle = entry.Handle,
				.Index = entry.Index,
				.Name = entry.Name,
				.Parent = entry.Parent,
				.Path = entry.Path,
				.Settings = std::move(settings).GetValue() });
		}

		// Each sub-asset's parent is a file entry with the same path; parents may sort after their sub-assets
		for (size_t row = 0; row < entries.size(); ++row)
		{
			const AssetRegistryEntry& entry = entries[row];
			if (!entry.Parent.IsValid())
				continue;
			const std::string entryPointer = AppendJSONPointer("/Assets", row);
			const auto parent = rows.find(entry.Parent);
			if (parent == rows.end() || entries[parent->second].Parent.IsValid())
			{
				return MakeDocumentError(sourceName,
					fmt::format("the sub-asset {} of '{}' names the parent {}, which is no file entry",
						entry.Handle.ToString(), entry.Path, entry.Parent.ToString()),
					AppendJSONPointer(entryPointer, "Parent"), "Export the project again with this build");
			}
			if (entries[parent->second].Path != entry.Path)
			{
				return MakeDocumentError(sourceName,
					fmt::format("the sub-asset {} has the path '{}', not its parent's '{}'", entry.Handle.ToString(),
						entry.Path, entries[parent->second].Path),
					AppendJSONPointer(entryPointer, "Path"), "Export the project again with this build");
			}
			// Only a Model has sub-assets (§2.1)
			if (entries[parent->second].AssetType != AssetType::Model)
			{
				return MakeDocumentError(sourceName,
					fmt::format("the sub-asset {} of '{}' names the {} entry {} as its parent: only a Model has "
								"sub-assets",
						entry.Handle.ToString(), entry.Path, GetAssetTypeName(entries[parent->second].AssetType),
						entry.Parent.ToString()),
					AppendJSONPointer(entryPointer, "Parent"), "Export the project again with this build");
			}
		}
		return entries;
	}

}
