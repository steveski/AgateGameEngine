#include "oxpch.h"

#include "OnyxTools/Cook/AssetCooker.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/Internal/StagingSink.h"
#include "OnyxTools/Import/AudioClipImporter.h"
#include "OnyxTools/Import/EnvironmentImporter.h"
#include "OnyxTools/Import/FontImporter.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "OnyxTools/Import/ImageImporter.h"
#include "OnyxTools/Import/ScriptImporter.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The cook pipeline (Design/Assets.md §3.1, §5): ReadImportSource reads a source with its glTF dependencies;
// CookSource matches the source's sub-assets, imports it into a Utils::StagingSink and publishes the staged products;
// AssetCooker::Cook runs CookSource for the project's cook cache and records the matched table in the .meta.
namespace Onyx {

	namespace {

		// The sink of the source types without products (Font and Script), whose importers only validate
		class NoProductSink final : public IProductSink
		{
		public:
			Result<void> Write(AssetType type, uint32_t index, Buffer) override
			{
				OX_CORE_ASSERT(
					false, "A Font or Script importer wrote product ({}, {})", static_cast<uint32_t>(type), index);
				return Error{ .Code = ErrorCode::Internal,
					.Message = fmt::format("Product ({}, {}) of a source type without products cannot be cooked",
						GetAssetTypeName(type), index) };
			}
		};

		// The importer of type; nullptr for a type without one
		Scope<IAssetImporter> CreateImporter(AssetType type)
		{
			switch (type)
			{
				case AssetType::Texture:
					return CreateScope<ImageImporter>();
				case AssetType::Environment:
					return CreateScope<EnvironmentImporter>();
				case AssetType::Model:
					return CreateScope<GltfImporter>();
				case AssetType::AudioClip:
					return CreateScope<AudioClipImporter>();
				case AssetType::Font:
					return CreateScope<FontImporter>();
				case AssetType::Script:
					return CreateScope<ScriptImporter>();
				default:
					return nullptr;
			}
		}

		// error's message and hint as one diagnostic sentence, the form of the importers' diagnostics
		std::string DescribeError(const Error& error)
		{
			if (error.Hint.empty())
				return error.Message;
			return fmt::format("{}: {}", error.Message, error.Hint);
		}

		AssetDiagnostic MakeErrorDiagnostic(std::string_view path, const Error& error)
		{
			return AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = std::string(path),
				.Pointer = error.Pointer,
				.Message = DescribeError(error) };
		}

		AssetDiagnostic MakeDiagnostic(DiagnosticSeverity severity, std::string_view path, std::string message)
		{
			return AssetDiagnostic{ .Severity = severity, .Path = std::string(path), .Message = std::move(message) };
		}

		// The diagnostic of a std::bad_alloc while cooking the source at path. It allocates little, after the unwinding
		// has freed what the cook held.
		AssetDiagnostic MakeOutOfMemoryDiagnostic(std::string_view path)
		{
			return MakeDiagnostic(DiagnosticSeverity::Error, path, fmt::format("Cooking {} ran out of memory", path));
		}

		Digest256 HashBytes(std::span<const std::byte> bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			return hash.Finalize();
		}

		// error's message, then its JSON Pointer into the file that it concerns when it has one
		std::string DescribeErrorAt(const Error& error)
		{
			if (error.Pointer.empty())
				return DescribeError(error);
			return fmt::format("{} (at {})", DescribeError(error), error.Pointer);
		}

		// The check of an existing cache entry of product type type (§5): ReadCookedPayload's for the header formats,
		// the strict DeserializeMaterial for .oxmat (the checks of ProjectDirectorySource's reads); its error says why
		// the entry is corrupt
		Result<void> CheckCookedEntry(const Buffer& bytes, AssetType type, const std::string& file)
		{
			if (type != AssetType::Material)
			{
				const Result<std::span<const std::byte>> payload = ReadCookedPayload(bytes.GetBytes(), type);
				if (!payload.IsOk())
					return payload.GetError();
				return {};
			}
			const Result<JSON> document = ParseJSON(bytes.GetText(), { .SourceName = file });
			if (!document.IsOk())
				return document.GetError();
			const Result<MaterialAsset> material = DeserializeMaterial(document.GetValue(), file, nullptr);
			if (!material.IsOk())
				return material.GetError();
			return {};
		}

		// Publishes product, staged for the source at sourcePath (§5): an existing entry that passes its check is kept
		// and the staged file removed; one that fails it is replaced with a Warning; with no entry the staged file is
		// committed. False after an Error diagnostic: the entry cannot be read, or the commit failed.
		bool PublishProduct(
			Utils::StagedProduct& product, std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics)
		{
			const Result<Buffer> existing = FileSystem::ReadFile(product.File);
			if (existing.IsOk())
			{
				const Result<void> intact = CheckCookedEntry(existing.GetValue(), product.Type, product.File);
				if (intact.IsOk())
				{
					// Equal keys name equal inputs, so the entry stays, whatever its bytes; destroying the writer
					// removes the staged file
					product.Writer.reset();
					return true;
				}
				diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Warning, sourcePath,
					fmt::format("The cooked entry {} is corrupt, so it is replaced: {}", product.File,
						DescribeErrorAt(intact.GetError()))));
			}
			else if (existing.GetError().Code != ErrorCode::NotFound)
			{
				diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, sourcePath,
					fmt::format("The cooked entry {} cannot be read, so the cook stops: {}", product.File,
						DescribeError(existing.GetError()))));
				return false;
			}

			const Result<void> committed = product.Writer->Commit();
			product.Writer.reset();
			if (!committed.IsOk())
			{
				diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, sourcePath,
					fmt::format("The cooked entry {} cannot be published, so the cook stops: {}", product.File,
						DescribeError(committed.GetError()))));
				return false;
			}
			return true;
		}

		// The Error diagnostic for an output directory that cannot take the products of the source at sourcePath, if
		// any: a missing directory, or an entry that is neither a directory nor a symbolic link (one that leads
		// nowhere fails when the first product is staged)
		bool CheckOutputDirectory(
			std::string_view directory, std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics)
		{
			const Result<FileInfo> info = FileSystem::GetInfo(directory);
			if (info.IsOk()
				&& (info.GetValue().Type == FileType::Directory || info.GetValue().Type == FileType::Symlink))
				return true;
			std::string message;
			if (info.IsOk())
				message = fmt::format("The output directory {} is not a directory", directory);
			else if (info.GetError().Code == ErrorCode::NotFound)
				message = fmt::format("The output directory {} does not exist", directory);
			else
				message = fmt::format(
					"The output directory {} cannot be examined: {}", directory, DescribeError(info.GetError()));
			diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, sourcePath, std::move(message)));
			return false;
		}

		// CookSource's steps, filling output, whose SubAssets already holds the recorded table: returns early, output
		// unchanged but for its Diagnostics, when an Error arises; publishes and fills the rest when none does.
		// Destroying a StagingSink or its products discards every product not yet published.
		void CookInto(CookOutput& output, AssetType type, const ImportSource& source,
			std::span<const SubAssetRecord> recorded, std::string_view outputDirectory,
			const std::function<bool(AssetHandle handle)>& isTaken)
		{
			if (!CheckOutputDirectory(outputDirectory, source.Path, output.Diagnostics))
				return;

			const Scope<IAssetImporter> importer = CreateImporter(type);
			Result<std::vector<SubAssetDescriptor>> found = importer->ListSubAssets(source);
			if (!found.IsOk())
			{
				output.Diagnostics.push_back(MakeErrorDiagnostic(source.Path, found.GetError()));
				return;
			}
			const std::function<bool(AssetHandle handle)> takesNone = [](AssetHandle) { return false; };
			SubAssetMatch match =
				MatchSubAssets(source.Handle, recorded, found.GetValue(), isTaken ? isTaken : takesNone);

			// Font and Script sources are validated and have no products (§3.3); every other importer stages its
			// products, keyed by the matched table
			std::vector<Utils::StagedProduct> staged;
			ImportResult imported;
			if (GetImporterVersion(type).has_value())
			{
				Utils::StagingSink sink(AssetMeta{ .AssetType = type,
											.Handle = source.Handle,
											.Importer = source.Settings,
											.SubAssets = match.Records },
					Utils::ComputeSourceDigests(source), outputDirectory);
				imported = importer->Import(source, match.Records, sink);
				OX_CORE_ASSERT(!sink.HasFailed() || !imported.Succeeded,
					"The importer of {} reported success after its sink failed", source.Path);
				if (imported.Succeeded && !sink.HasFailed())
					staged = std::move(sink.GetProducts());
			}
			else
			{
				NoProductSink sink;
				imported = importer->Import(source, match.Records, sink);
			}
			OX_CORE_ASSERT(imported.Succeeded == !HasErrors(imported.Diagnostics),
				"The importer of {} reported Succeeded {} with diagnostics that disagree", source.Path,
				imported.Succeeded);
			output.Diagnostics.insert(output.Diagnostics.end(), std::make_move_iterator(imported.Diagnostics.begin()),
				std::make_move_iterator(imported.Diagnostics.end()));
			if (HasErrors(output.Diagnostics))
				return;
			OX_CORE_ASSERT(!GetImporterVersion(type).has_value()
					|| std::ranges::any_of(
						staged, [type](const Utils::StagedProduct& product) { return product.Type == type; }),
				"The importer of {} succeeded without writing the source's own product", source.Path);

			// Publishing in (Type, Index) order, the order of staging; it stops at the first Error, and staged's
			// destruction discards the products not yet published
			for (Utils::StagedProduct& product : staged)
			{
				if (!PublishProduct(product, source.Path, output.Diagnostics))
					return;
			}

			output.Products.reserve(staged.size());
			for (Utils::StagedProduct& product : staged)
			{
				output.Products.push_back(CookedProduct{ .Type = product.Type,
					.Index = product.Index,
					.Name = std::move(product.Name),
					.Handle = product.Handle,
					.Key = product.Key,
					.File = std::move(product.File) });
			}
			for (SubAssetChange& change : match.Changes)
			{
				if (change.Status == SubAssetStatus::Kept)
					continue;
				change.Path = source.Path;
				output.SubAssetChanges.push_back(std::move(change));
			}
			output.SubAssets = std::move(match.Records);
			output.Succeeded = true;
		}

		// True when the tables hold the same entries (Handle, Kind, Index and Name) in the same order
		bool IsSameTable(std::span<const SubAssetRecord> first, std::span<const SubAssetRecord> second)
		{
			return std::ranges::equal(first, second, [](const SubAssetRecord& left, const SubAssetRecord& right) {
				return left.Handle == right.Handle && left.Kind == right.Kind && left.Index == right.Index
					&& left.Name == right.Name;
			});
		}

		// Writes the .meta of source with its settings and table subAssets (canonical text, atomically); false after
		// an Error diagnostic naming the .meta
		bool WriteMeta(std::string_view projectDirectory, const AssetMetadata& source,
			const std::vector<SubAssetRecord>& subAssets, std::vector<AssetDiagnostic>& diagnostics)
		{
			const std::string metaPath = source.Path + ".meta";
			const Result<std::string> text = WriteJSON(SerializeAssetMeta(AssetMeta{ .AssetType = source.Type,
				.Handle = source.Handle,
				.Importer = source.Settings,
				.SubAssets = subAssets }));
			if (!text.IsOk())
			{
				diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, metaPath,
					fmt::format("{} cannot be written: {}", metaPath, DescribeError(text.GetError()))));
				return false;
			}
			const std::string_view bytes = text.GetValue();
			const Result<void> written = FileSystem::WriteFileAtomic(
				JoinPath(projectDirectory, metaPath), std::as_bytes(std::span<const char>(bytes.data(), bytes.size())));
			if (!written.IsOk())
			{
				diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, metaPath,
					fmt::format("{} cannot be written: {}", metaPath, DescribeError(written.GetError()))));
				return false;
			}
			return true;
		}

		// AssetCooker::Cook's steps for cooker, filling result, whose Succeeded is false until they all succeed
		void CookFile(
			const AssetCooker& cooker, const AssetMetadata& source, const AssetRegistry& registry, CookResult& result)
		{
			const Result<ImportSource> read = ReadImportSource(JoinPath(cooker.GetProjectDirectory(), source.Path),
				source.Path, source.Type, source.Handle, source.Settings);
			if (!read.IsOk())
			{
				result.Diagnostics.push_back(MakeErrorDiagnostic(source.Path, read.GetError()));
				return;
			}
			const ImportSource& importSource = read.GetValue();
			result.SourceDigest = HashBytes(importSource.Bytes.GetBytes());

			if (const Result<void> created = FileSystem::CreateDirectories(cooker.GetCacheDirectory()); !created.IsOk())
			{
				result.Diagnostics.push_back(MakeDiagnostic(DiagnosticSeverity::Error, source.Path,
					fmt::format("The cook cache {} cannot be created: {}", cooker.GetCacheDirectory(),
						DescribeError(created.GetError()))));
				return;
			}

			// The table as the scan registered it from the .meta, and the handles that it holds, sorted for isTaken
			const std::vector<const AssetMetadata*> subAssets = registry.GetSubAssets(source.Handle);
			std::vector<SubAssetRecord> recorded;
			recorded.reserve(subAssets.size());
			std::vector<AssetHandle> recordedHandles;
			recordedHandles.reserve(subAssets.size());
			for (const AssetMetadata* subAsset : subAssets)
			{
				recorded.push_back(SubAssetRecord{ .Handle = subAsset->Handle,
					.Kind = subAsset->Type,
					.Index = subAsset->SubAssetIndex,
					.Name = subAsset->Name });
				recordedHandles.push_back(subAsset->Handle);
			}
			std::ranges::sort(recordedHandles);
			const std::function<bool(AssetHandle handle)> isTaken = [&registry, &recordedHandles](AssetHandle handle) {
				return registry.Find(handle) != nullptr && !std::ranges::binary_search(recordedHandles, handle);
			};

			CookOutput output = CookSource(source.Type, importSource, recorded, cooker.GetCacheDirectory(), isTaken);
			result.Diagnostics = std::move(output.Diagnostics);
			if (!output.Succeeded)
				return;
			if (!IsSameTable(output.SubAssets, recorded)
				&& !WriteMeta(cooker.GetProjectDirectory(), source, output.SubAssets, result.Diagnostics))
			{
				return;
			}
			result.SubAssetChanges = std::move(output.SubAssetChanges);
			result.Succeeded = true;
		}

	}

	Result<ImportSource> ReadImportSource(
		std::string_view file, std::string_view path, AssetType type, AssetHandle handle, ImportSettings settings)
	{
		OX_TRY(ValidateProjectPath(path));
		// A missing source is NotFound and an unreadable one IOError, each naming file; one above the limit is
		// ParseError, before anything is allocated
		Result<Buffer> bytes = FileSystem::ReadFile(file, MaxSourceFileSize);
		if (!bytes.IsOk())
			return bytes.GetError();
		ImportSource source{
			.Path = std::string(path), .Bytes = std::move(bytes).GetValue(), .Handle = handle, .Settings = settings
		};
		if (type != AssetType::Model)
			return source;

		Result<std::vector<std::string>> dependencies = FindGltfDependencies(source.Bytes, path);
		if (!dependencies.IsOk())
			return dependencies.GetError();
		// FindGltfDependencies resolves every URI below path's folder, so each dependency lies at the same place
		// below file's folder
		const std::string_view fileFolder = GetParentPath(file);
		const std::string_view pathFolder = GetParentPath(path);
		for (std::string& dependency : dependencies.GetValue())
		{
			OX_CORE_ASSERT(pathFolder.empty()
					|| (dependency.size() > pathFolder.size() && dependency.starts_with(pathFolder)
						&& dependency[pathFolder.size()] == '/'),
				"FindGltfDependencies listed {}, which is not below {}", dependency, pathFolder);
			const std::string_view relative = pathFolder.empty()
				? std::string_view(dependency)
				: std::string_view(dependency).substr(pathFolder.size() + 1);
			Result<Buffer> dependencyBytes = FileSystem::ReadFile(JoinPath(fileFolder, relative), MaxSourceFileSize);
			ImportFile dependencyFile{ .Path = std::move(dependency) };
			if (dependencyBytes.IsOk())
				dependencyFile.Bytes = std::move(dependencyBytes).GetValue();
			else if (dependencyBytes.GetError().Code != ErrorCode::NotFound)
				return dependencyBytes.GetError();
			source.Files.push_back(std::move(dependencyFile));
		}
		return source;
	}

	CookOutput CookSource(AssetType type, const ImportSource& source, std::span<const SubAssetRecord> recorded,
		std::string_view outputDirectory, const std::function<bool(AssetHandle handle)>& isTaken)
	{
		OX_CORE_ASSERT(CreateImporter(type) != nullptr, "AssetType {} has no importer", static_cast<uint32_t>(type));
		OX_CORE_ASSERT(IsImportSettingsOf(type, source.Settings),
			"The source {} of type {} holds import settings alternative {}", source.Path, GetAssetTypeName(type),
			source.Settings.index());

		CookOutput output;
		output.SubAssets.assign(recorded.begin(), recorded.end());
		try
		{
			CookInto(output, type, source, recorded, outputDirectory, isTaken);
		}
		catch (const std::bad_alloc&)
		{
			// The unwinding destroyed every staged product, so nothing that was not yet published stays
			output.Diagnostics.push_back(MakeOutOfMemoryDiagnostic(source.Path));
			output.Succeeded = false;
			output.Products.clear();
			output.SubAssetChanges.clear();
			output.SubAssets.assign(recorded.begin(), recorded.end());
		}
		return output;
	}

	AssetCooker::AssetCooker(std::string_view projectDirectory)
		: m_ProjectDirectory(projectDirectory), m_CacheDirectory(JoinPath(projectDirectory, ".onyx/Cache/Cooked"))
	{}

	CookResult AssetCooker::Cook(const AssetMetadata& source, const AssetRegistry& registry) const
	{
		OX_CORE_ASSERT(registry.Find(source.Handle) != nullptr, "The cooked source {} is not registered", source.Path);
		OX_CORE_ASSERT(!source.Parent.IsValid() && !source.Handle.IsBuiltin(),
			"Only registered files are cooked, not the sub-asset or built-in {}", source.Path);

		CookResult result;
		try
		{
			CookFile(*this, source, registry, result);
		}
		catch (const std::bad_alloc&)
		{
			result.Diagnostics.push_back(MakeOutOfMemoryDiagnostic(source.Path));
			result.Succeeded = false;
			result.SubAssetChanges.clear();
		}
		return result;
	}

}
