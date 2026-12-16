#include "oxpch.h"

#include "Onyx/Asset/AssetReference.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/Internal/AssetText.h"
#include "Onyx/Asset/Internal/SubAssetPath.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view AssetsRoot = "Assets/";
		constexpr std::string_view BuiltinRoot = "Builtin/";
		constexpr std::string_view EngineRoot = "Engine/";

		// The most paths that one hint lists
		constexpr size_t MaxHintPaths = 8;

		constexpr std::string_view ReferenceForms =
			"An asset reference is a 16-digit lowercase hex handle or a registered path under Assets/ or Builtin/, "
			"such as \"Assets/Models/Ship.glb\", \"Assets/Models/Ship.glb/Mesh/Hull\" or \"Builtin/Meshes/Cube\"";

		// A kind folder in both forms: sub-asset paths use the singular one, built-ins the plural one (§2.3, §8)
		struct KindFolder
		{
			AssetType Kind = AssetType::None;
			std::string_view Singular = {};
			std::string_view Plural = {};
		};

		constexpr std::array<KindFolder, 5> KindFolders = { {
			{ .Kind = AssetType::Mesh, .Singular = "Mesh", .Plural = "Meshes" },
			{ .Kind = AssetType::Material, .Singular = "Material", .Plural = "Materials" },
			{ .Kind = AssetType::Texture, .Singular = "Texture", .Plural = "Textures" },
			{ .Kind = AssetType::Environment, .Singular = "Environment", .Plural = "Environments" },
			{ .Kind = AssetType::Font, .Singular = "Font", .Plural = "Fonts" },
		} };

		// The kind folder that folder spells in either form, in any ASCII case; nullptr for none
		const KindFolder* FindKindFolder(std::string_view folder)
		{
			const auto found = std::find_if(KindFolders.begin(), KindFolders.end(), [folder](const KindFolder& kind) {
				return Utils::EqualsIgnoringASCIICase(folder, kind.Singular)
					|| Utils::EqualsIgnoringASCIICase(folder, kind.Plural);
			});
			return found == KindFolders.end() ? nullptr : &*found;
		}

		// 16 hex digits in any case: the reference rule reads such text as a handle, a malformed one when it has an
		// upper-case digit or is all zeros
		bool IsHandleShaped(std::string_view text)
		{
			return text.size() == 16 && std::all_of(text.begin(), text.end(), [](char character) {
				return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')
					|| (character >= 'A' && character <= 'F');
			});
		}

		bool IsUnderAssetRoots(std::string_view path)
		{
			return path.starts_with(AssetsRoot) || path.starts_with(BuiltinRoot);
		}

		// The paths that a hint lists: the first MaxHintPaths of a list, and the length of the whole list
		struct HintPaths
		{
			std::vector<std::string> Paths = {};
			size_t Count = 0;
		};

		// "'a', 'b' and 'c'", or "'a', 'b', ... and 4 more"
		std::string JoinPaths(const HintPaths& paths)
		{
			std::string joined;
			for (size_t index = 0; index < paths.Paths.size(); ++index)
			{
				if (index > 0)
					joined += index + 1 == paths.Paths.size() && paths.Count == paths.Paths.size() ? " and " : ", ";
				joined += fmt::format("'{}'", paths.Paths[index]);
			}
			if (paths.Count > paths.Paths.size())
				joined += fmt::format(" and {} more", paths.Count - paths.Paths.size());
			return joined;
		}

		// The reference paths of parent's sub-assets of kind in .meta order, only those named name when it is set. Only
		// the listed paths are made, since each one scans the parent's sub-assets.
		HintPaths GetSubAssetPaths(const AssetRegistry& registry, AssetHandle parent, AssetType kind,
			std::optional<std::string_view> name = std::nullopt)
		{
			HintPaths paths;
			for (const AssetMetadata* subAsset : registry.GetSubAssets(parent))
			{
				if (subAsset->Type != kind || (name.has_value() && subAsset->Name != *name))
					continue;
				if (paths.Paths.size() < MaxHintPaths)
					paths.Paths.push_back(registry.GetReferencePath(subAsset->Handle));
				++paths.Count;
			}
			return paths;
		}

		// The handle of the registered file at path; a null handle for anything else
		AssetHandle FindFile(const AssetRegistry& registry, std::string_view path)
		{
			const AssetHandle handle = registry.FindByPath(path);
			const AssetMetadata* metadata = registry.Find(handle);
			return metadata != nullptr && !metadata->Parent.IsValid() ? handle : AssetHandle();
		}

		// How the registry spells the file at path: path itself, or the registered spelling that differs only in case
		std::optional<std::string> FindFileSpelling(const AssetRegistry& registry, std::string_view path)
		{
			if (FindFile(registry, path).IsValid())
				return std::string(path);
			return registry.FindEquivalentPath(path);
		}

		// The registered path that reference most likely means, for a "Did you mean" hint: the spelling that differs
		// only in case, a built-in with its plural folder, or a sub-asset path with its singular kind folder, its file
		// spelled as registered and its name in the registered case. nullopt when none resolves.
		std::optional<std::string> FindIntendedPath(const AssetRegistry& registry, std::string_view reference)
		{
			if (std::optional<std::string> equivalent = registry.FindEquivalentPath(reference))
				return equivalent;

			// Builtin/<Folder>/<Name> with the folder in the wrong form or case
			const size_t folderEnd = reference.find('/', BuiltinRoot.size());
			if (Utils::EqualsIgnoringASCIICase(reference.substr(0, BuiltinRoot.size()), BuiltinRoot)
				&& folderEnd != std::string_view::npos)
			{
				const KindFolder* folder =
					FindKindFolder(reference.substr(BuiltinRoot.size(), folderEnd - BuiltinRoot.size()));
				if (folder != nullptr)
				{
					std::string candidate =
						fmt::format("{}{}{}", BuiltinRoot, folder->Plural, reference.substr(folderEnd));
					if (registry.FindByPath(candidate).IsValid())
						return candidate;
					if (std::optional<std::string> equivalent = registry.FindEquivalentPath(candidate))
						return equivalent;
				}
			}

			// <file>/<Kind>/<Name or #Index> with the kind folder in the wrong form or case, the file in another case
			// or the name in another ASCII case
			for (size_t separator = reference.find('/'); separator != std::string_view::npos;
				separator = reference.find('/', separator + 1))
			{
				const size_t kindEnd = reference.find('/', separator + 1);
				if (kindEnd == std::string_view::npos)
					break;
				const KindFolder* folder = FindKindFolder(reference.substr(separator + 1, kindEnd - separator - 1));
				const std::string_view last = reference.substr(kindEnd + 1);
				if (folder == nullptr || !Utils::IsSubAssetKind(folder->Kind) || last.empty())
					continue;
				const std::optional<std::string> file = FindFileSpelling(registry, reference.substr(0, separator));
				if (!file.has_value())
					continue;
				std::string candidate = Utils::MakeSubAssetPath(*file, folder->Kind, last);
				if (registry.FindByPath(candidate).IsValid())
					return candidate;
				// The one sub-asset of the kind whose name differs only in ASCII case
				AssetHandle named;
				size_t namedCount = 0;
				for (const AssetMetadata* subAsset : registry.GetSubAssets(FindFile(registry, *file)))
				{
					if (subAsset->Type == folder->Kind && Utils::EqualsIgnoringASCIICase(subAsset->Name, last))
					{
						named = subAsset->Handle;
						++namedCount;
					}
				}
				if (namedCount == 1)
					return registry.GetReferencePath(named);
			}
			return std::nullopt;
		}

		// The hint of a malformed handle: its lower-case spelling, or why all zeros is no handle
		std::string MakeMalformedHandleHint(std::string_view reference)
		{
			std::string lower(reference);
			std::transform(lower.begin(), lower.end(), lower.begin(), Utils::ToASCIILower);
			if (AssetHandle::Parse(lower).has_value())
				return fmt::format("Handles are lower case: write '{}'", lower);
			return "A handle is never all zeros; documents write null for no asset";
		}

		// The hint of a path outside Assets/ and Builtin/
		std::string MakeOutsideHint(const AssetRegistry& registry, std::string_view reference)
		{
			if (reference.starts_with(EngineRoot))
			{
				return "Engine files are not assets: reference a built-in under Builtin/ instead, such as "
					   "'Builtin/Fonts/Default'";
			}
			const std::string projectPath = fmt::format("{}{}", AssetsRoot, reference);
			if (registry.FindByPath(projectPath).IsValid())
				return fmt::format("Did you mean '{}'? Project asset paths start with Assets/", projectPath);
			return std::string(ReferenceForms);
		}

		// NotFound with a "Did you mean" hint, the code of an ambiguous sub-asset name, or NotFound with the sub-assets
		// that the file has: the failure of a well-formed path that names no asset
		Error MakeMissError(
			const AssetRegistry& registry, std::string_view reference, std::string_view pointer, ErrorCode code)
		{
			const auto makeError = [pointer](ErrorCode errorCode, std::string message, std::string hint) {
				return Error{ .Code = errorCode,
					.Message = std::move(message),
					.Pointer = std::string(pointer),
					.Hint = std::move(hint) };
			};

			// A sub-asset path under a registered file: a name that several sub-assets share is the caller's error
			for (const Utils::SubAssetPath& reading : Utils::ParseSubAssetPaths(reference))
			{
				const AssetHandle parent = FindFile(registry, reading.File);
				if (!parent.IsValid())
					continue;
				const std::string_view kindName = GetAssetTypeName(reading.Kind);
				if (!reading.Index.has_value())
				{
					const HintPaths shared = GetSubAssetPaths(registry, parent, reading.Kind, reading.Name);
					if (shared.Count > 1)
					{
						return makeError(code,
							fmt::format("'{}' is ambiguous: {} {} sub-assets of '{}' are named '{}'", reference,
								shared.Count, kindName, reading.File, reading.Name),
							fmt::format("Use the index path of the one you mean: {}", JoinPaths(shared)));
					}
				}
				if (std::optional<std::string> intended = FindIntendedPath(registry, reference))
				{
					return makeError(ErrorCode::NotFound, fmt::format("No asset is registered at '{}'", reference),
						fmt::format("Did you mean '{}'?", *intended));
				}
				const std::string missing = reading.Index.has_value() ? Utils::FormatSubAssetIndex(*reading.Index)
																	  : fmt::format("'{}'", reading.Name);
				const HintPaths paths = GetSubAssetPaths(registry, parent, reading.Kind);
				return makeError(ErrorCode::NotFound,
					fmt::format("'{}' has no {} sub-asset {}", reading.File, kindName, missing),
					paths.Count == 0
						? fmt::format("'{}' has no {} sub-assets", reading.File, kindName)
						: fmt::format("'{}' has the {} sub-assets {}", reading.File, kindName, JoinPaths(paths)));
			}

			if (std::optional<std::string> intended = FindIntendedPath(registry, reference))
			{
				return makeError(ErrorCode::NotFound, fmt::format("No asset is registered at '{}'", reference),
					fmt::format("Did you mean '{}'? Asset paths match exactly, case included; built-ins use plural "
								"folders and sub-asset paths singular ones",
						*intended));
			}
			if (reference.starts_with(BuiltinRoot))
			{
				return makeError(ErrorCode::NotFound, fmt::format("No built-in asset is registered at '{}'", reference),
					"Built-ins live in Builtin/Meshes/, Builtin/Materials/, Builtin/Textures/, Builtin/Environments/ "
					"and Builtin/Fonts/, such as 'Builtin/Meshes/Cube'");
			}
			return makeError(ErrorCode::NotFound, fmt::format("No asset is registered at '{}'", reference),
				"Check the path, case included; a scan of the project (asset.refresh) registers new files");
		}

		// The caller's code when metadata, the asset that reference names, is not of the expected type; the hint lists
		// the expected kind's sub-assets of its file, which a Model reference usually means
		Result<void> CheckType(const AssetRegistry& registry, const AssetMetadata& metadata, std::string_view reference,
			AssetType expected, std::string_view pointer, ErrorCode code)
		{
			if (expected == AssetType::None || metadata.Type == expected)
				return {};
			const std::string described = IsHandleShaped(reference)
				? fmt::format("{} ({})", reference, registry.GetReferencePath(metadata.Handle))
				: std::string(reference);
			// A sub-asset carries its parent file's Path
			const AssetHandle file = metadata.Parent.IsValid() ? metadata.Parent : metadata.Handle;
			const HintPaths paths = GetSubAssetPaths(registry, file, expected);
			std::string hint = paths.Count == 0
				? fmt::format("Reference an asset of type {}: its handle or its path", GetAssetTypeName(expected))
				: fmt::format(
					  "'{}' has the {} sub-assets {}", metadata.Path, GetAssetTypeName(expected), JoinPaths(paths));
			return Error{ .Code = code,
				.Message = fmt::format(
					"{} is a {}; {} expected", described, GetAssetTypeName(metadata.Type), GetAssetTypeName(expected)),
				.Pointer = std::string(pointer),
				.Hint = std::move(hint) };
		}

	}

	Result<AssetHandle> ResolveAssetReference(const AssetRegistry& registry, std::string_view reference,
		AssetType expected, std::string_view pointer, ErrorCode code)
	{
		const auto makeError = [pointer](ErrorCode errorCode, std::string message, std::string hint) {
			return Error{ .Code = errorCode,
				.Message = std::move(message),
				.Pointer = std::string(pointer),
				.Hint = std::move(hint) };
		};

		// Text of the handle form is a handle, which must be registered
		if (IsHandleShaped(reference))
		{
			const std::optional<AssetHandle> handle = AssetHandle::Parse(reference);
			if (!handle.has_value())
			{
				return makeError(code,
					fmt::format(
						"'{}' is a malformed handle: a handle is 16 lowercase hex digits, not all zeros", reference),
					MakeMalformedHandleHint(reference));
			}
			const AssetMetadata* metadata = registry.Find(*handle);
			if (metadata == nullptr)
			{
				return makeError(ErrorCode::NotFound, fmt::format("No asset has the handle {}", reference),
					"The asset may be deleted or not imported yet; reference a registered asset by its handle or path");
			}
			OX_TRY(CheckType(registry, *metadata, reference, expected, pointer, code));
			return *handle;
		}

		// Anything else is an exact registered path; a spelling of one that differs only in case is NotFound
		if (const Result<void> valid = ValidateProjectPath(reference); !valid.IsOk())
		{
			const Error& error = valid.GetError();
			return makeError(code, fmt::format("The asset reference is malformed: {}", error.Message),
				error.Hint.empty() ? std::string(ReferenceForms) : error.Hint);
		}
		if (!IsUnderAssetRoots(reference))
		{
			if (std::optional<std::string> intended = FindIntendedPath(registry, reference))
			{
				return makeError(ErrorCode::NotFound, fmt::format("No asset is registered at '{}'", reference),
					fmt::format("Did you mean '{}'? Asset paths match exactly, case included", *intended));
			}
			return makeError(code, fmt::format("The asset path '{}' is not under Assets/ or Builtin/", reference),
				MakeOutsideHint(registry, reference));
		}
		const AssetHandle handle = registry.FindByPath(reference);
		const AssetMetadata* metadata = registry.Find(handle);
		if (metadata == nullptr)
			return MakeMissError(registry, reference, pointer, code);
		OX_TRY(CheckType(registry, *metadata, reference, expected, pointer, code));
		return handle;
	}

}
