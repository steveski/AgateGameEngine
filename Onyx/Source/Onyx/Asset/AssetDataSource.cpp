#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/Internal/ChangePoller.h"
#include "Onyx/Asset/Internal/CookCache.h"
#include "Onyx/Asset/Internal/FileDigests.h"
#include "Onyx/Asset/Internal/PakRegistry.h"
#include "Onyx/Asset/Internal/ProjectScanner.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// ProjectDirectorySource and PakSource (Design/Assets.md §2.2, §5, §6, §9; Arch §9.3). The walk and the .meta rules
// are Internal/ProjectScanner's, digests Internal/FileDigests', polling Internal/ChangePoller's, cook keys and
// remembered cooks Internal/CookCache's and the pak's registry Internal/PakRegistry's; this file registers, cooks,
// reads and reports.
namespace Onyx {

	namespace {

		constexpr std::string_view MetaExtension = ".meta";

		// The content of a registered file as a scan saw it: its digest, or the size and modification time of a file
		// without one (above MaxSourceFileSize), or that it could not be read
		struct ContentStamp
		{
			std::optional<Digest256> Digest = {};
			uint64_t Size = 0;
			int64_t ModificationTime = 0;
			bool IsReadable = true;
		};

		// A file that a scan registered: its record, its sub-asset table in .meta order and its content
		struct RegisteredFile
		{
			AssetMetadata Record = {};
			std::vector<SubAssetRecord> SubAssets = {};
			ContentStamp Content = {};
			// A model's glTF dependencies as its cook key saw them (§5), so a changed buffer or image changes the
			// model; empty without a cook function, which computes no keys (Q9)
			std::vector<std::optional<Digest256>> Dependencies = {};
			bool IsMetaWritten = false; // The scan that registered it wrote its .meta
		};

		using RegisteredFiles = std::map<AssetHandle, RegisteredFile>;

		bool IsSameContent(const ContentStamp& left, const ContentStamp& right)
		{
			if (left.IsReadable != right.IsReadable || left.Digest.has_value() != right.Digest.has_value())
				return false;
			if (left.Digest.has_value())
				return *left.Digest == *right.Digest;
			return left.Size == right.Size && left.ModificationTime == right.ModificationTime;
		}

		bool IsSameSettings(const ImportSettings& left, const ImportSettings& right)
		{
			// The canonical JSON compares every field, also those that later versions add
			return left.index() == right.index() && SerializeImportSettings(left) == SerializeImportSettings(right);
		}

		bool IsSameRecord(const AssetMetadata& left, const AssetMetadata& right)
		{
			return left.Handle == right.Handle && left.Type == right.Type && left.Path == right.Path
				&& left.Parent == right.Parent && left.SubAssetIndex == right.SubAssetIndex && left.Name == right.Name
				&& IsSameSettings(left.Settings, right.Settings);
		}

		bool IsSameTable(const std::vector<SubAssetRecord>& left, const std::vector<SubAssetRecord>& right)
		{
			return std::ranges::equal(
				left, right, [](const SubAssetRecord& leftRecord, const SubAssetRecord& rightRecord) {
					return leftRecord.Handle == rightRecord.Handle && leftRecord.Kind == rightRecord.Kind
						&& leftRecord.Index == rightRecord.Index && leftRecord.Name == rightRecord.Name;
				});
		}

		// True when file is new since previous or differs from it in record, content, dependencies or sub-asset table
		bool IsNewOrChanged(const RegisteredFiles& previous, const RegisteredFile& file)
		{
			const auto old = previous.find(file.Record.Handle);
			return old == previous.end() || !IsSameRecord(old->second.Record, file.Record)
				|| !IsSameContent(old->second.Content, file.Content) || old->second.Dependencies != file.Dependencies
				|| !IsSameTable(old->second.SubAssets, file.SubAssets);
		}

		AssetMetadata MakeFileRecord(const std::string& path, const AssetMeta& meta)
		{
			return AssetMetadata{
				.Handle = meta.Handle, .Type = meta.AssetType, .Path = path, .Settings = meta.Importer
			};
		}

		AssetMetadata MakeSubAssetRecord(const AssetMetadata& file, const SubAssetRecord& record)
		{
			return AssetMetadata{ .Handle = record.Handle,
				.Type = record.Kind,
				.Path = file.Path,
				.Parent = file.Handle,
				.SubAssetIndex = record.Index,
				.Name = record.Name };
		}

		// error's message and hint as one diagnostic message
		std::string DescribeError(const Error& error)
		{
			if (error.Hint.empty())
				return error.Message;
			return fmt::format("{}: {}", error.Message, error.Hint);
		}

		AssetDiagnostic MakeErrorDiagnostic(std::string path, const Error& error)
		{
			return AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = std::move(path),
				.Pointer = error.Pointer,
				.Message = DescribeError(error) };
		}

		Error MakeNotImportedError(std::string_view path)
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("{}: not imported: run asset.refresh", path),
				.Hint = "asset.refresh in the editor cooks what is missing and reports why a cook failed" };
		}

		Error MakeNoRuntimeBytesError(const AssetMetadata& metadata)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("The {} asset {} ('{}') has no runtime bytes", GetAssetTypeName(metadata.Type),
					metadata.Handle.ToString(), metadata.Path),
				.Hint = "Other files are registered but never loaded, and code makes the other built-ins" };
		}

		// The size limit of a file that is served as it is (Q5)
		uint64_t GetMaxFileSize(AssetType type)
		{
			if (type == AssetType::Script)
				return MaxScriptFileSize;
			if (type == AssetType::Font)
				return MaxFontFileSize;
			return JSONParseOptions().MaxBytes;
		}

		// True for the source types whose products are cooked (§5)
		bool IsCookedSource(AssetType type)
		{
			return GetImporterVersion(type).has_value();
		}

		// Checks a cooked entry as its reader does (§5): the common header with its CRC-32, or for a glTF material the
		// strict .oxmat reader. The registry is left out: a reference problem is the material's, not the entry's.
		Result<void> CheckCookedEntry(const Buffer& bytes, AssetType productType, const std::string& entryPath)
		{
			if (productType != AssetType::Material)
			{
				const Result<std::span<const std::byte>> payload = ReadCookedPayload(bytes.GetBytes(), productType);
				if (!payload.IsOk())
					return payload.GetError();
				return {};
			}
			const Result<JSON> document = ParseJSON(bytes.GetText(), { .SourceName = entryPath });
			if (!document.IsOk())
				return document.GetError();
			const Result<MaterialAsset> material = DeserializeMaterial(document.GetValue(), entryPath, nullptr);
			if (!material.IsOk())
				return material.GetError();
			return {};
		}

		// The cache entry at entryPath, checked: NotFound for a miss, ParseError naming the entry when it is corrupt,
		// IOError when reading fails
		Result<Buffer> ReadCookedEntry(const std::string& entryPath, AssetType productType)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(entryPath);
			if (!bytes.IsOk())
				return bytes;
			if (const Result<void> intact = CheckCookedEntry(bytes.GetValue(), productType, entryPath); !intact.IsOk())
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("The cooked entry {} is corrupt: {}", entryPath, intact.GetError().Message),
					.Pointer = intact.GetError().Pointer,
					.Hint = "asset.refresh in the editor cooks it again" };
			}
			return bytes;
		}

		// A built-in environment's or font's engine file (BuiltinAssets::GetEngineResourcePath) through fileSystem
		Result<Buffer> ReadEngineFile(const VirtualFileSystem& fileSystem, const AssetMetadata& metadata)
		{
			const std::string_view path = BuiltinAssets::GetEngineResourcePath(metadata.Handle);
			if (path.empty())
				return MakeNoRuntimeBytesError(metadata);
			return fileSystem.ReadFile(path, metadata.Type == AssetType::Font ? MaxFontFileSize : UINT64_MAX);
		}

		Digest256 HashBytes(std::span<const std::byte> bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			return hash.Finalize();
		}

		// The identity of a cook of the source that mirror describes (A12): the key of its own product, which holds
		// every key input of the source (§5)
		Digest256 ComputeCookIdentity(const AssetMeta& mirror, std::vector<std::optional<Digest256>> sources)
		{
			return ComputeCookKey(MakeCookKeyInputs(mirror, mirror.AssetType, 0, std::move(sources)));
		}

		void SortReport(AssetRefreshReport& report)
		{
			std::ranges::sort(report.Changes, [](const AssetChange& left, const AssetChange& right) {
				return std::tie(left.Path, left.Handle) < std::tie(right.Path, right.Handle);
			});
			std::ranges::stable_sort(report.Diagnostics, {}, &AssetDiagnostic::Path);
			std::ranges::stable_sort(report.SubAssetChanges, {}, &SubAssetChange::Path);
		}

	}

	struct ProjectDirectorySource::Implementation
	{
		std::string ProjectDirectory;
		const VirtualFileSystem* VirtualFiles = nullptr;
		ProjectAccess Access = ProjectAccess::ReadOnly;
		CookFunction Cook;

		Utils::FileDigests Digests;
		Utils::CookCache Cooks;
		Utils::ChangePoller Poller;
		RegisteredFiles Files;         // The last scan's files by handle
		std::set<AssetHandle> Handles; // Every handle that the last scan registered, sub-assets included
		// The diagnostics and sub-asset changes of the cooks that reads started since the last scan
		std::vector<AssetDiagnostic> PendingDiagnostics;
		std::vector<SubAssetChange> PendingSubAssetChanges;

		std::string GetAbsolutePath(std::string_view projectPath) const
		{
			return JoinPath(ProjectDirectory, projectPath);
		}

		// The digest of the project file at projectPath now: stat, then the memo or a new hash. NotFound when it is
		// gone, IOError when it is no file or cannot be read.
		Result<std::optional<Digest256>> GetCurrentDigest(std::string_view projectPath, int64_t referenceTime)
		{
			const std::string absolutePath = GetAbsolutePath(projectPath);
			const Result<FileInfo> info = FileSystem::GetInfo(absolutePath);
			if (!info.IsOk())
				return info.GetError();
			if (info.GetValue().Type != FileType::File)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("{} is not a regular file", projectPath),
					.Hint = "Run asset.refresh" };
			}
			return Digests.GetDigest(
				projectPath, absolutePath, info.GetValue().Size, info.GetValue().ModificationTime, referenceTime);
		}

		// A dependency's digest for a cook key: nullopt when it is missing, no file or unreadable (§5)
		std::optional<Digest256> GetDependencyDigest(std::string_view projectPath, int64_t referenceTime)
		{
			const Result<std::optional<Digest256>> digest = GetCurrentDigest(projectPath, referenceTime);
			return digest.IsOk() ? digest.GetValue() : std::nullopt;
		}

		// FindGltfDependencies' list for the model at path whose bytes have digest, remembered per digest. A model
		// above MaxSourceFileSize (no digest) has none: its cook fails on the size.
		Result<std::vector<std::string>> GetDependencies(
			const std::string& path, const std::optional<Digest256>& digest)
		{
			if (!digest.has_value())
				return std::vector<std::string>();
			if (const Result<std::vector<std::string>>* known = Cooks.FindDependencies(path, *digest))
				return *known;
			const Result<Buffer> bytes = FileSystem::ReadFile(GetAbsolutePath(path), MaxSourceFileSize);
			if (!bytes.IsOk())
				return bytes.GetError();
			Result<std::vector<std::string>> dependencies = FindGltfDependencies(bytes.GetValue(), path);
			// Remembered for the bytes read, which a concurrent save may have changed since the digest
			Cooks.SetDependencies(path, HashBytes(bytes.GetValue().GetBytes()), dependencies);
			return dependencies;
		}

		// The cook-key sources of source (§5): its digest, then for a model the digest of each dependency
		Result<std::vector<std::optional<Digest256>>> GetSources(
			const AssetMetadata& source, const std::optional<Digest256>& digest, int64_t referenceTime)
		{
			std::vector<std::optional<Digest256>> sources = { digest };
			if (source.Type != AssetType::Model)
				return sources;
			const Result<std::vector<std::string>> dependencies = GetDependencies(source.Path, digest);
			if (!dependencies.IsOk())
				return dependencies.GetError();
			for (const std::string& dependency : dependencies.GetValue())
				sources.push_back(GetDependencyDigest(dependency, referenceTime));
			return sources;
		}

		// Records a model whose dependency scan failed as a failed cook with identity, the key of its bytes, settings
		// and table alone (§6): its error is reported once, and GetCookDiagnostics keeps it until one of them changes
		void RecordDependencyFailure(const AssetMetadata& source, const Digest256& identity, const Error& error,
			std::vector<AssetDiagnostic>& diagnostics)
		{
			if (Cooks.HasFailed(source.Handle, identity))
				return;
			AssetDiagnostic diagnostic = MakeErrorDiagnostic(source.Path, error);
			diagnostics.push_back(diagnostic);
			Cooks.RecordAttempt(source.Handle, { .Identity = identity, .Diagnostics = { std::move(diagnostic) } });
		}

		// Runs the cook function on source and remembers the attempt under identity (A12); a successful Font
		// validation admits its source digest to the font gate (Q-c)
		CookResult RunCook(const AssetMetadata& source, const AssetRegistry& registry, const Digest256& identity)
		{
			CookResult result = Cook(source, registry);
			for (SubAssetChange& change : result.SubAssetChanges)
			{
				if (change.Path.empty())
					change.Path = source.Path;
			}
			Cooks.RecordAttempt(source.Handle,
				{ .Identity = identity, .Succeeded = result.Succeeded, .Diagnostics = result.Diagnostics });
			if (source.Type == AssetType::Font && result.Succeeded)
				Cooks.AddValidatedFont(result.SourceDigest);
			return result;
		}

		// A read that started a cook reports it with the next scan (§6)
		void KeepForNextScan(const CookResult& result)
		{
			PendingDiagnostics.insert(PendingDiagnostics.end(), result.Diagnostics.begin(), result.Diagnostics.end());
			PendingSubAssetChanges.insert(
				PendingSubAssetChanges.end(), result.SubAssetChanges.begin(), result.SubAssetChanges.end());
		}

		// The cache entry of product of the source that mirror describes, whose cook-key sources are sources (§5)
		std::string GetProductEntryPath(const AssetMeta& mirror, const Utils::ProductID& product,
			const std::vector<std::optional<Digest256>>& sources) const
		{
			const CookKey key = ComputeCookKey(MakeCookKeyInputs(mirror, product.Type, product.Index, sources));
			return Utils::GetCookedEntryPath(ProjectDirectory, key, product.Type);
		}

		// After a successful cook of source with the key inputs that mirror, the registry's table, and sources give,
		// remembers the products that it did not publish, such as the textures of a glTF image that is missing or
		// undecodable (Assets.md §3.2). The same inputs cook the same products, so until one of them changes a scan
		// counts these as present and a read as not imported, and neither cooks again (A12). Nothing is remembered when
		// the source's own product, whose key is the identity, has no entry: the cook then published under other
		// inputs (a .meta that changed meanwhile), so the next scan must cook again.
		void RememberUnpublished(
			AssetHandle source, const AssetMeta& mirror, const std::vector<std::optional<Digest256>>& sources)
		{
			// The source's own product comes first
			const std::vector<Utils::ProductID> products = Utils::GetCookedProducts(mirror);
			if (!FileSystem::Exists(GetProductEntryPath(mirror, products.front(), sources)))
				return;
			std::vector<Utils::ProductID> unpublished;
			for (size_t index = 1; index < products.size(); index++)
			{
				if (!FileSystem::Exists(GetProductEntryPath(mirror, products[index], sources)))
					unpublished.push_back(products[index]);
			}
			Cooks.SetUnpublished(source, ComputeCookIdentity(mirror, sources), std::move(unpublished));
		}

		Result<Buffer> ReadCookedProduct(
			const AssetMetadata& source, const Utils::ProductID& product, const AssetRegistry& registry);
		Result<Buffer> ReadFont(const AssetMetadata& font, const AssetRegistry& registry);

		void ApplyRecords(AssetRegistry& registry, RegisteredFiles& files, std::vector<AssetHandle>& order,
			std::vector<AssetDiagnostic>& diagnostics) const;
		void CookAtScan(AssetRegistry& registry, RegisteredFile& file, int64_t referenceTime, Utils::ProjectScan& scan,
			AssetRefreshReport& report);
		bool UpdateSubAssets(AssetRegistry& registry, RegisteredFile& file, const CookResult& result,
			Utils::ProjectScan& scan, std::vector<AssetDiagnostic>& diagnostics) const;
		std::vector<AssetChange> FindChanges(const RegisteredFiles& files) const;
		void ResetPoller(const Utils::ProjectScan& scan, const RegisteredFiles& files, int64_t referenceTime);
	};

	Result<Buffer> ProjectDirectorySource::Implementation::ReadCookedProduct(
		const AssetMetadata& source, const Utils::ProductID& product, const AssetRegistry& registry)
	{
		const int64_t referenceTime = Utils::ReadReferenceTime();
		const Result<std::optional<Digest256>> digest = GetCurrentDigest(source.Path, referenceTime);
		if (!digest.IsOk())
			return digest.GetError();
		const AssetMeta mirror = Utils::MakeMetaMirror(registry, source);
		const Result<std::vector<std::optional<Digest256>>> sources =
			GetSources(source, digest.GetValue(), referenceTime);
		if (!sources.IsOk())
		{
			// The player has no cook to fail, so a broken model surfaces here with its own error (Q9)
			if (!Cook)
				return sources.GetError();
			RecordDependencyFailure(
				source, ComputeCookIdentity(mirror, { digest.GetValue() }), sources.GetError(), PendingDiagnostics);
			return MakeNotImportedError(source.Path);
		}

		const CookKey key = ComputeCookKey(MakeCookKeyInputs(mirror, product.Type, product.Index, sources.GetValue()));
		const std::string entryPath = Utils::GetCookedEntryPath(ProjectDirectory, key, product.Type);
		Result<Buffer> entry = ReadCookedEntry(entryPath, product.Type);
		if (entry.IsOk())
			return entry;
		const ErrorCode code = entry.GetError().Code;
		if (code != ErrorCode::NotFound && code != ErrorCode::ParseError)
			return entry;
		if (!Cook)
		{
			// The player cooks nothing: a miss asks for the editor's refresh, and a corrupt entry is its ParseError
			if (code == ErrorCode::NotFound)
				return MakeNotImportedError(source.Path);
			return entry;
		}

		// The editor treats a miss and a corrupt entry alike: one cook per source and key inputs (A12), then a
		// second read. A product that the last successful cook with these inputs did not publish is not cooked again.
		const Digest256 identity = ComputeCookIdentity(mirror, sources.GetValue());
		if (Cooks.HasFailed(source.Handle, identity) || Cooks.IsUnpublished(source.Handle, identity, product))
			return MakeNotImportedError(source.Path);
		const CookResult result = RunCook(source, registry, identity);
		KeepForNextScan(result);
		if (!result.Succeeded)
			return MakeNotImportedError(source.Path);
		// A rewritten sub-asset table is a key input that the registry learns only with the next scan, which adopts
		// it; until then this product's key names the old table, so the second read misses. An unchanged table is the
		// registry's, whose products the cook did not publish are remembered.
		if (!result.SubAssetChanges.empty())
			Cooks.SetIdentity(source.Handle, std::nullopt);
		else
			RememberUnpublished(source.Handle, mirror, sources.GetValue());
		Result<Buffer> cooked = ReadCookedEntry(entryPath, product.Type);
		if (!cooked.IsOk() && cooked.GetError().Code == ErrorCode::NotFound)
			return MakeNotImportedError(source.Path);
		return cooked;
	}

	Result<Buffer> ProjectDirectorySource::Implementation::ReadFont(
		const AssetMetadata& font, const AssetRegistry& registry)
	{
		const std::string absolutePath = GetAbsolutePath(font.Path);
		Result<Buffer> bytes = FileSystem::ReadFile(absolutePath, MaxFontFileSize);
		// The player serves fonts as read: the accepted risk of Design/Assets.md §14
		if (!bytes.IsOk() || !Cook)
			return bytes;

		// The editor's gate (Q-c): bytes are served only when a successful validation in this process read them, so
		// stb_truetype never sees bytes that skipped or failed the checks
		const Digest256 digest = HashBytes(bytes.GetValue().GetBytes());
		if (Cooks.IsValidatedFont(digest))
			return bytes;
		const Digest256 identity = Utils::ComputeValidationIdentity(digest, font.Settings);
		if (Cooks.HasFailed(font.Handle, identity))
			return MakeNotImportedError(font.Path);
		KeepForNextScan(RunCook(font, registry, identity));

		// The file may have changed during the validation: only bytes that a validation accepted pass
		Result<Buffer> checked = FileSystem::ReadFile(absolutePath, MaxFontFileSize);
		if (!checked.IsOk())
			return checked;
		if (Cooks.IsValidatedFont(HashBytes(checked.GetValue().GetBytes())))
			return checked;
		return MakeNotImportedError(font.Path);
	}

	void ProjectDirectorySource::Implementation::ApplyRecords(AssetRegistry& registry, RegisteredFiles& files,
		std::vector<AssetHandle>& order, std::vector<AssetDiagnostic>& diagnostics) const
	{
		std::map<AssetHandle, AssetMetadata> records;
		for (const auto& [handle, file] : files)
		{
			records.emplace(handle, file.Record);
			for (const SubAssetRecord& subAsset : file.SubAssets)
				records.emplace(subAsset.Handle, MakeSubAssetRecord(file.Record, subAsset));
		}

		// Removals first, so that a move, a swap or a re-key never meets a record that is about to go; a file takes
		// its sub-assets with it, and those that stay are added again below
		for (const AssetHandle handle : Handles)
		{
			const AssetMetadata* registered = registry.Find(handle);
			if (registered == nullptr)
				continue;
			const auto record = records.find(handle);
			if (record == records.end() || !IsSameRecord(*registered, record->second))
				registry.Remove(handle);
		}

		// Then the files in path order, each followed by its sub-assets in .meta order
		std::erase_if(order, [&](AssetHandle handle) {
			RegisteredFile& file = files.at(handle);
			if (registry.Find(handle) == nullptr)
			{
				if (const Result<void> added = registry.Add(file.Record); !added.IsOk())
				{
					diagnostics.push_back(MakeErrorDiagnostic(file.Record.Path, added.GetError()));
					files.erase(handle);
					return true;
				}
			}
			std::erase_if(file.SubAssets, [&](const SubAssetRecord& subAsset) {
				if (registry.Find(subAsset.Handle) != nullptr)
					return false;
				const Result<void> added = registry.Add(MakeSubAssetRecord(file.Record, subAsset));
				if (added.IsOk())
					return false;
				diagnostics.push_back(
					MakeErrorDiagnostic(file.Record.Path + std::string(MetaExtension), added.GetError()));
				return true;
			});
			return false;
		});
	}

	void ProjectDirectorySource::Implementation::CookAtScan(AssetRegistry& registry, RegisteredFile& file,
		int64_t referenceTime, Utils::ProjectScan& scan, AssetRefreshReport& report)
	{
		// A file that could not be read has its Error already, and its cook would only fail on the same read
		if (!file.Content.IsReadable)
			return;
		const AssetMetadata source = file.Record;
		if (source.Type == AssetType::Font || source.Type == AssetType::Script)
		{
			// Validation only (§6, Q-c): new and changed files, keyed by their digest and Importer text (A12). Bytes
			// that a read validated meanwhile, or whose validation failed, are not validated again.
			if (!IsNewOrChanged(Files, file))
				return;
			const Digest256 identity = Utils::ComputeValidationIdentity(file.Content.Digest, source.Settings);
			if (Cooks.HasAttempted(source.Handle, identity))
				return;
			const CookResult result = RunCook(source, registry, identity);
			report.Diagnostics.insert(report.Diagnostics.end(), result.Diagnostics.begin(), result.Diagnostics.end());
			return;
		}
		if (!IsCookedSource(source.Type))
			return;

		const AssetMeta mirror = Utils::MakeMetaMirror(registry, source);
		const Result<std::vector<std::optional<Digest256>>> sources =
			GetSources(source, file.Content.Digest, referenceTime);
		if (!sources.IsOk())
		{
			const Digest256 identity = ComputeCookIdentity(mirror, { file.Content.Digest });
			Cooks.ReconcileAttempt(source.Handle, identity);
			RecordDependencyFailure(source, identity, sources.GetError(), report.Diagnostics);
			return;
		}
		file.Dependencies.assign(std::next(sources.GetValue().begin()), sources.GetValue().end());

		// A product is missing when its entry does not exist, unless the last successful cook with these key inputs
		// did not publish it (a glTF image that is missing or undecodable cooks no texture, Assets.md §3.2): the same
		// inputs would cook the same products, so only a change of one of them cooks it again (A12). A model whose
		// .meta this scan wrote is cooked at once, so its sub-assets exist (§2.2).
		const Digest256 identity = ComputeCookIdentity(mirror, sources.GetValue());
		Cooks.ReconcileAttempt(source.Handle, identity);
		const bool isMissing = (source.Type == AssetType::Model && file.IsMetaWritten)
			|| std::ranges::any_of(Utils::GetCookedProducts(mirror), [&](const Utils::ProductID& product) {
				   return !Cooks.IsUnpublished(source.Handle, identity, product)
					   && !FileSystem::Exists(GetProductEntryPath(mirror, product, sources.GetValue()));
			   });
		if (!isMissing || Cooks.HasFailed(source.Handle, identity))
			return;

		const CookResult result = RunCook(source, registry, identity);
		report.Diagnostics.insert(report.Diagnostics.end(), result.Diagnostics.begin(), result.Diagnostics.end());
		report.SubAssetChanges.insert(
			report.SubAssetChanges.end(), result.SubAssetChanges.begin(), result.SubAssetChanges.end());
		// The table is a key input, so a cook that rewrote it is remembered with the new inputs
		const bool isTableRead = UpdateSubAssets(registry, file, result, scan, report.Diagnostics);
		if (isTableRead)
		{
			Cooks.SetIdentity(
				source.Handle, ComputeCookIdentity(Utils::MakeMetaMirror(registry, source), sources.GetValue()));
		}
		// The products that a successful cook did not publish, once the registry holds the table that it cooked
		if (result.Succeeded && (isTableRead || result.SubAssetChanges.empty()))
			RememberUnpublished(source.Handle, Utils::MakeMetaMirror(registry, source), sources.GetValue());
	}

	bool ProjectDirectorySource::Implementation::UpdateSubAssets(AssetRegistry& registry, RegisteredFile& file,
		const CookResult& result, Utils::ProjectScan& scan, std::vector<AssetDiagnostic>& diagnostics) const
	{
		// A cook rewrites the .meta when the sub-asset table changes; read it again unless it kept its stat
		const std::string metaPath = file.Record.Path + std::string(MetaExtension);
		const std::string absolutePath = GetAbsolutePath(metaPath);
		const Result<FileInfo> info = FileSystem::GetInfo(absolutePath);
		const auto baseline = scan.MetaFiles.find(metaPath);
		const bool isStatKept = info.IsOk() && baseline != scan.MetaFiles.end()
			&& info.GetValue().Size == baseline->second.Size
			&& info.GetValue().ModificationTime == baseline->second.ModificationTime;
		if (result.SubAssetChanges.empty() && isStatKept)
			return false;

		// What the cook left must still be this file's .meta; anything else (an edit meanwhile) keeps the old
		// baseline, so polling reports the change and the next scan reads it
		const Result<Buffer> bytes = FileSystem::ReadFile(absolutePath, JSONParseOptions().MaxBytes);
		if (!bytes.IsOk())
			return false;
		const Result<JSON> document = ParseJSON(bytes.GetValue().GetText(), { .SourceName = metaPath });
		if (!document.IsOk())
			return false;
		const Result<AssetMeta> meta = DeserializeAssetMeta(document.GetValue(), metaPath);
		if (!meta.IsOk() || meta.GetValue().Handle != file.Record.Handle
			|| meta.GetValue().AssetType != file.Record.Type
			|| !IsSameSettings(meta.GetValue().Importer, file.Record.Settings))
		{
			return false;
		}

		std::vector<AssetHandle> previous;
		for (const AssetMetadata* subAsset : registry.GetSubAssets(file.Record.Handle))
			previous.push_back(subAsset->Handle);
		for (const AssetHandle handle : previous)
			registry.Remove(handle);
		file.SubAssets.clear();
		for (const SubAssetRecord& subAsset : meta.GetValue().SubAssets)
		{
			Result<void> added = subAsset.Handle.GetValue() >= AssetHandle::FirstGenerated
				? registry.Add(MakeSubAssetRecord(file.Record, subAsset))
				: Result<void>(Error{ .Code = ErrorCode::ParseError,
					  .Message = fmt::format(
						  "{} gives a sub-asset the reserved handle {}", metaPath, subAsset.Handle.ToString()) });
			if (!added.IsOk())
			{
				diagnostics.push_back(MakeErrorDiagnostic(metaPath, added.GetError()));
				continue;
			}
			file.SubAssets.push_back(subAsset);
		}
		if (baseline != scan.MetaFiles.end() && info.IsOk())
		{
			baseline->second.Size = info.GetValue().Size;
			baseline->second.ModificationTime = info.GetValue().ModificationTime;
			baseline->second.Digest = HashBytes(bytes.GetValue().GetBytes());
		}
		return true;
	}

	std::vector<AssetChange> ProjectDirectorySource::Implementation::FindChanges(const RegisteredFiles& files) const
	{
		// Each handle once (§6): a move or type change under one handle is one Modified with the new path and type
		std::map<AssetHandle, AssetMetadata> previousRecords;
		for (const auto& [handle, file] : Files)
		{
			previousRecords.emplace(handle, file.Record);
			for (const SubAssetRecord& subAsset : file.SubAssets)
				previousRecords.emplace(subAsset.Handle, MakeSubAssetRecord(file.Record, subAsset));
		}

		std::vector<AssetChange> changes;
		std::set<AssetHandle> current;
		for (const auto& [handle, file] : files)
		{
			current.insert(handle);
			const auto previous = previousRecords.find(handle);
			const bool isAdded = previous == previousRecords.end();
			// A changed file changes every product of its sub-assets too: their keys hold its bytes and table
			const bool isModified = !isAdded && IsNewOrChanged(Files, file);
			if (isAdded || isModified)
			{
				changes.push_back({ .Handle = handle,
					.Type = file.Record.Type,
					.Kind = isAdded ? AssetChangeKind::Added : AssetChangeKind::Modified,
					.Path = file.Record.Path });
			}
			for (const SubAssetRecord& subAsset : file.SubAssets)
			{
				current.insert(subAsset.Handle);
				const AssetMetadata record = MakeSubAssetRecord(file.Record, subAsset);
				const auto previousSubAsset = previousRecords.find(subAsset.Handle);
				if (previousSubAsset == previousRecords.end())
				{
					changes.push_back({ .Handle = subAsset.Handle,
						.Type = subAsset.Kind,
						.Kind = AssetChangeKind::Added,
						.Path = record.Path });
				}
				else if (isModified || isAdded || !IsSameRecord(previousSubAsset->second, record))
				{
					changes.push_back({ .Handle = subAsset.Handle,
						.Type = subAsset.Kind,
						.Kind = AssetChangeKind::Modified,
						.Path = record.Path });
				}
			}
		}
		for (const auto& [handle, record] : previousRecords)
		{
			if (!current.contains(handle))
				changes.push_back(
					{ .Handle = handle, .Type = record.Type, .Kind = AssetChangeKind::Removed, .Path = record.Path });
		}
		return changes;
	}

	void ProjectDirectorySource::Implementation::ResetPoller(
		const Utils::ProjectScan& scan, const RegisteredFiles& files, int64_t referenceTime)
	{
		std::vector<Utils::WatchedDirectory> directories;
		directories.reserve(scan.Directories.size());
		for (const auto& [path, children] : scan.Directories)
			directories.push_back({ .Path = GetAbsolutePath(path), .Children = children });

		// Every .meta file, orphans included, is watched as the scan left it: with the digest of the bytes that the
		// scan read or wrote, and by size and modification time alone when it read none (an orphan, whose content
		// changes no registration, or an unreadable one). Each registered file is watched with the digest of its memo.
		std::vector<std::pair<std::string, Utils::WatchedFile>> watched;
		watched.reserve(scan.MetaFiles.size() + files.size());
		for (const auto& [path, metaFile] : scan.MetaFiles)
		{
			watched.emplace_back(path,
				Utils::WatchedFile{ .Path = GetAbsolutePath(path),
					.Size = metaFile.Size,
					.ModificationTime = metaFile.ModificationTime,
					.Digest = metaFile.Digest,
					.ReferenceTime = referenceTime });
		}
		for (const auto& [handle, file] : files)
		{
			const Utils::FileDigest* memo = Digests.Find(file.Record.Path);
			watched.emplace_back(file.Record.Path,
				Utils::WatchedFile{ .Path = GetAbsolutePath(file.Record.Path),
					.Size = file.Content.Size,
					.ModificationTime = file.Content.ModificationTime,
					.Digest = memo != nullptr ? memo->Digest : std::nullopt,
					.ReferenceTime = memo != nullptr ? memo->ReferenceTime : referenceTime });
		}
		std::ranges::sort(watched, {}, &std::pair<std::string, Utils::WatchedFile>::first);
		std::vector<Utils::WatchedFile> watchedFiles;
		watchedFiles.reserve(watched.size());
		for (auto& [path, file] : watched)
			watchedFiles.push_back(std::move(file));
		Poller.Reset(std::move(directories), std::move(watchedFiles));
	}

	ProjectDirectorySource::ProjectDirectorySource(
		std::string_view projectDirectory, const VirtualFileSystem& fileSystem, ProjectAccess access)
		: m_Implementation(CreateScope<Implementation>())
	{
		m_Implementation->ProjectDirectory = std::string(projectDirectory);
		m_Implementation->VirtualFiles = &fileSystem;
		m_Implementation->Access = access;
	}

	ProjectDirectorySource::~ProjectDirectorySource() = default;

	AssetRefreshReport ProjectDirectorySource::Scan(AssetRegistry& registry)
	{
		Implementation& source = *m_Implementation;
		// The racy-clean reference, read before any file is listed or hashed (Q1)
		const int64_t referenceTime = Utils::ReadReferenceTime();
		AssetRefreshReport report;
		report.Diagnostics = std::exchange(source.PendingDiagnostics, {});
		report.SubAssetChanges = std::exchange(source.PendingSubAssetChanges, {});

		// The walk and the .meta rules; this source's own records of the last scan are replaced, so their handles
		// are free for the files that hold them now
		const std::function<std::string(AssetHandle)> findHolder = [&](AssetHandle handle) {
			if (source.Handles.contains(handle))
				return std::string();
			const AssetMetadata* record = registry.Find(handle);
			return record == nullptr ? std::string() : record->Path;
		};
		Utils::ProjectScan scan = Utils::ProjectScanner::Scan(source.ProjectDirectory, source.Access, findHolder);
		report.Diagnostics.insert(report.Diagnostics.end(), scan.Diagnostics.begin(), scan.Diagnostics.end());

		// Digests: the memo's unless size or modification time changed or the file is racily clean (§6)
		RegisteredFiles files;
		std::vector<AssetHandle> order;
		std::set<std::string, std::less<>> digestPaths;
		for (Utils::ScannedAsset& asset : scan.Assets)
		{
			RegisteredFile file = { .Record = MakeFileRecord(asset.Path, asset.Meta),
				.SubAssets = std::move(asset.Meta.SubAssets),
				.Content = { .Size = asset.Size, .ModificationTime = asset.ModificationTime },
				.IsMetaWritten = asset.IsMetaWritten };
			const Result<std::optional<Digest256>> digest = source.Digests.GetDigest(
				asset.Path, source.GetAbsolutePath(asset.Path), asset.Size, asset.ModificationTime, referenceTime);
			if (digest.IsOk())
				file.Content.Digest = digest.GetValue();
			else
			{
				file.Content.IsReadable = false;
				report.Diagnostics.push_back(MakeErrorDiagnostic(asset.Path, digest.GetError()));
			}
			digestPaths.insert(asset.Path);
			order.push_back(asset.Meta.Handle);
			files.emplace(asset.Meta.Handle, std::move(file));
		}

		source.ApplyRecords(registry, files, order, report.Diagnostics);

		// Cooks and validations (editor only), in path order; a cook may rewrite its model's sub-asset table
		if (source.Access == ProjectAccess::ReadWrite && source.Cook)
		{
			for (const AssetHandle handle : order)
				source.CookAtScan(registry, files.at(handle), referenceTime, scan, report);
		}

		// Every new or changed .oxmat is checked against the complete registry (§7.1)
		for (const AssetHandle handle : order)
		{
			const RegisteredFile& file = files.at(handle);
			if (file.Record.Type != AssetType::Material || !IsNewOrChanged(source.Files, file))
				continue;
			const Result<Buffer> bytes =
				FileSystem::ReadFile(source.GetAbsolutePath(file.Record.Path), JSONParseOptions().MaxBytes);
			if (!bytes.IsOk())
			{
				report.Diagnostics.push_back(MakeErrorDiagnostic(file.Record.Path, bytes.GetError()));
				continue;
			}
			const Result<JSON> document = ParseJSON(bytes.GetValue().GetText(), { .SourceName = file.Record.Path });
			if (!document.IsOk())
			{
				report.Diagnostics.push_back(MakeErrorDiagnostic(file.Record.Path, document.GetError()));
				continue;
			}
			const Result<MaterialAsset> material =
				DeserializeMaterial(document.GetValue(), file.Record.Path, &registry);
			if (!material.IsOk())
			{
				report.Diagnostics.push_back(MakeErrorDiagnostic(file.Record.Path, material.GetError()));
				continue;
			}
			const std::vector<AssetDiagnostic> warnings =
				ValidateMaterialTextures(material.GetValue(), registry, file.Record.Path);
			report.Diagnostics.insert(report.Diagnostics.end(), warnings.begin(), warnings.end());
		}

		report.Changes = source.FindChanges(files);
		SortReport(report);

		// The state of this scan: the poll baseline after the scan's own writes, and memos only of what exists
		std::set<AssetHandle> handles;
		for (const auto& [handle, file] : files)
		{
			handles.insert(handle);
			for (const SubAssetRecord& subAsset : file.SubAssets)
				handles.insert(subAsset.Handle);
		}
		source.Cooks.PruneAttempts([&](AssetHandle handle) { return files.contains(handle); });
		source.Cooks.PruneDependencies([&](std::string_view path) { return digestPaths.contains(path); });
		source.ResetPoller(scan, files, referenceTime);
		source.Digests.Prune([&](std::string_view path) { return digestPaths.contains(path); });
		source.Files = std::move(files);
		source.Handles = std::move(handles);
		return report;
	}

	Result<Buffer> ProjectDirectorySource::ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry& registry)
	{
		Implementation& source = *m_Implementation;
		if (metadata.Handle.IsBuiltin())
			return ReadEngineFile(*source.VirtualFiles, metadata);
		if (metadata.Parent.IsValid())
		{
			// A glTF sub-asset: the product of its parent's cook, keyed with the parent's .meta mirror and sources
			if (GetCookedExtension(metadata.Type).empty())
				return MakeNoRuntimeBytesError(metadata);
			const AssetMetadata* parent = registry.Find(metadata.Parent);
			if (parent == nullptr)
			{
				return Error{ .Code = ErrorCode::NotFound,
					.Message = fmt::format("The parent {} of the sub-asset {} ('{}') is not registered",
						metadata.Parent.ToString(), metadata.Handle.ToString(), metadata.Path),
					.Hint = "Run asset.refresh" };
			}
			const AssetMetadata parentRecord = *parent;
			return source.ReadCookedProduct(
				parentRecord, { .Type = metadata.Type, .Index = metadata.SubAssetIndex }, registry);
		}
		switch (metadata.Type)
		{
			case AssetType::Texture:
			case AssetType::Environment:
			case AssetType::Model:
			case AssetType::AudioClip:
				return source.ReadCookedProduct(metadata, { .Type = metadata.Type, .Index = 0 }, registry);
			case AssetType::Material:
			case AssetType::Prefab:
			case AssetType::Scene:
			case AssetType::Script:
				return FileSystem::ReadFile(source.GetAbsolutePath(metadata.Path), GetMaxFileSize(metadata.Type));
			case AssetType::Font:
				return source.ReadFont(metadata, registry);
			case AssetType::None:
			case AssetType::Mesh:
			case AssetType::Other:
				break;
		}
		return MakeNoRuntimeBytesError(metadata);
	}

	bool ProjectDirectorySource::PollForChanges(float budgetMilliseconds)
	{
		return m_Implementation->Poller.Poll(budgetMilliseconds);
	}

	std::vector<AssetDiagnostic> ProjectDirectorySource::GetCookDiagnostics(AssetHandle source) const
	{
		const Utils::CookAttempt* attempt = m_Implementation->Cooks.FindAttempt(source);
		return attempt == nullptr ? std::vector<AssetDiagnostic>() : attempt->Diagnostics;
	}

	bool ProjectDirectorySource::IsReadOnly() const
	{
		return m_Implementation->Access == ProjectAccess::ReadOnly;
	}

	void ProjectDirectorySource::SetCookFunction(CookFunction cook)
	{
		OX_CORE_ASSERT(m_Implementation->Access == ProjectAccess::ReadWrite,
			"Only the editor's writable project source cooks (ProjectAccess::ReadWrite)");
		m_Implementation->Cook = std::move(cook);
	}

	struct PakSource::Implementation
	{
		Ref<const PakFile> Pak;
		Utils::PakRegistry Registry;
		bool IsScanned = false;
	};

	Result<Scope<PakSource>> PakSource::Create(Ref<const PakFile> pak)
	{
		OX_CORE_ASSERT(pak != nullptr, "A pak source needs a pak");
		Result<Utils::PakRegistry> registry = Utils::PakRegistry::Read(*pak);
		if (!registry.IsOk())
			return registry.GetError();
		Scope<PakSource> source(new PakSource());
		source->m_Implementation->Pak = std::move(pak);
		source->m_Implementation->Registry = std::move(registry).GetValue();
		return source;
	}

	PakSource::PakSource()
		: m_Implementation(CreateScope<Implementation>())
	{}

	PakSource::~PakSource() = default;

	AssetRefreshReport PakSource::Scan(AssetRegistry& registry)
	{
		// A pak never changes: the first scan registers it, and later ones find nothing new
		if (std::exchange(m_Implementation->IsScanned, true))
			return {};
		return m_Implementation->Registry.Register(registry);
	}

	Result<Buffer> PakSource::ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&)
	{
		const PakFile& pak = *m_Implementation->Pak;
		if (metadata.Handle.IsBuiltin())
		{
			const std::string_view enginePath = BuiltinAssets::GetEngineResourcePath(metadata.Handle);
			if (enginePath.empty())
				return MakeNoRuntimeBytesError(metadata);
			const PakEntry* entry = pak.Find(enginePath);
			if (entry == nullptr)
			{
				return Error{ .Code = ErrorCode::NotFound,
					.Message = fmt::format("The pak {} holds no {}", pak.GetPath(), enginePath),
					.Hint = "Export the game again" };
			}
			if (metadata.Type == AssetType::Font && entry->Size > MaxFontFileSize)
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("{} in the pak {} holds {} bytes, more than the font limit of {}",
						enginePath, pak.GetPath(), entry->Size, MaxFontFileSize) };
			}
			return pak.Read(*entry);
		}
		if (metadata.Type == AssetType::Other || metadata.Type == AssetType::None)
			return MakeNoRuntimeBytesError(metadata);

		const std::string* data = m_Implementation->Registry.FindData(metadata.Handle);
		const PakEntry* entry = data == nullptr ? nullptr : pak.Find(*data);
		if (entry == nullptr)
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("The pak {} holds no data for the asset {} ('{}')", pak.GetPath(),
					metadata.Handle.ToString(), metadata.Path),
				.Hint = "Export the game again" };
		}
		// Files served as they are keep their limits (Q5); cooked products are checked by their readers
		const bool isServedAsIs = metadata.Type == AssetType::Script || metadata.Type == AssetType::Font
			|| metadata.Type == AssetType::Prefab || metadata.Type == AssetType::Scene
			|| (metadata.Type == AssetType::Material && !metadata.Parent.IsValid());
		if (isServedAsIs && entry->Size > GetMaxFileSize(metadata.Type))
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{} in the pak {} holds {} bytes, more than the limit of {}", *data,
					pak.GetPath(), entry->Size, GetMaxFileSize(metadata.Type)) };
		}
		return pak.Read(*entry);
	}

	bool PakSource::PollForChanges(float)
	{
		return false;
	}

	std::vector<AssetDiagnostic> PakSource::GetCookDiagnostics(AssetHandle) const
	{
		return {};
	}

	bool PakSource::IsReadOnly() const
	{
		return true;
	}

}
