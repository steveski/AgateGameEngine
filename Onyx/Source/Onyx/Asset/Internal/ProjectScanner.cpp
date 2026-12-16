#include "oxpch.h"

#include "Onyx/Asset/Internal/ProjectScanner.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/Internal/AssetText.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>

namespace Onyx::Utils {

	namespace {

		constexpr std::string_view AssetsDirectory = "Assets";
		constexpr std::string_view MetaExtension = ".meta";

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

		// error's message and hint as one diagnostic message
		std::string DescribeError(const Error& error)
		{
			if (error.Hint.empty())
				return error.Message;
			return fmt::format("{}: {}", error.Message, error.Hint);
		}

		Digest256 HashText(std::string_view text)
		{
			SHA256 hash;
			hash.Update(text);
			return hash.Finalize();
		}

	}

	bool IsIgnoredAssetName(std::string_view name)
	{
		if (name.starts_with('.'))
			return true;
		return !EndsWithIgnoringASCIICase(name, MetaExtension) && !IsAssetFileName(name);
	}

	bool IsMetaFileName(std::string_view name)
	{
		return !name.starts_with('.') && EndsWithIgnoringASCIICase(name, MetaExtension);
	}

	std::optional<std::vector<DirectoryChild>> ReadDirectoryChildren(std::string_view absolutePath)
	{
		// GetInfo does not follow a link, which ListDirectory would follow at the listed path itself
		const Result<FileInfo> info = FileSystem::GetInfo(absolutePath);
		if (!info.IsOk() || info.GetValue().Type != FileType::Directory)
			return std::nullopt;
		const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(absolutePath, false);
		if (!entries.IsOk())
			return std::nullopt;
		std::vector<DirectoryChild> children;
		for (const DirectoryEntry& entry : entries.GetValue())
		{
			if (!IsIgnoredAssetName(entry.Path))
				children.push_back({ .Name = entry.Path, .Type = entry.Type });
		}
		return children;
	}

	ProjectScan ProjectScanner::Scan(std::string_view projectDirectory, ProjectAccess access,
		const std::function<std::string(AssetHandle handle)>& findHolder)
	{
		OX_CORE_ASSERT(findHolder, "A project scan needs the registry's handle holders");
		ProjectScanner scanner(projectDirectory, access, findHolder);
		return scanner.Run();
	}

	ProjectScanner::ProjectScanner(std::string_view projectDirectory, ProjectAccess access,
		const std::function<std::string(AssetHandle handle)>& findHolder)
		: m_ProjectDirectory(projectDirectory), m_Access(access), m_FindHolder(findHolder)
	{}

	ProjectScan ProjectScanner::Run()
	{
		// Assets/ itself: a missing one scans as empty, and a link is not followed, as the player's VFS refuses it
		const std::string assetsPath = JoinPath(m_ProjectDirectory, AssetsDirectory);
		auto& assetsChildren = m_Scan.Directories[std::string(AssetsDirectory)];
		const Result<FileInfo> info = FileSystem::GetInfo(assetsPath);
		if (!info.IsOk())
		{
			if (info.GetError().Code != ErrorCode::NotFound)
			{
				AddDiagnostic(DiagnosticSeverity::Error, std::string(AssetsDirectory), {},
					fmt::format("The Assets directory cannot be read: {}", DescribeError(info.GetError())));
			}
			return std::move(m_Scan);
		}
		if (info.GetValue().Type != FileType::Directory)
		{
			const bool isLink = info.GetValue().Type == FileType::Symlink;
			AddDiagnostic(DiagnosticSeverity::Error, std::string(AssetsDirectory), {},
				isLink ? "Assets is a symbolic link, which Onyx never follows: make it a directory of the project"
					   : "Assets is not a directory, so the project has no assets");
			return std::move(m_Scan);
		}
		const Result<std::vector<DirectoryEntry>> listing = FileSystem::ListDirectory(assetsPath, true);
		if (!listing.IsOk())
		{
			AddDiagnostic(DiagnosticSeverity::Error, std::string(AssetsDirectory), {},
				fmt::format("The Assets directory cannot be listed: {}", DescribeError(listing.GetError())));
			return std::move(m_Scan);
		}

		assetsChildren = std::vector<DirectoryChild>();
		Classify(listing.GetValue());
		for (const auto& [path, entry] : m_Assets)
			ScanAsset(entry, path);
		ReportOrphans();
		for (auto& [path, children] : m_Scan.Directories)
		{
			if (children.has_value())
				std::ranges::sort(*children, {}, &DirectoryChild::Name);
		}
		return std::move(m_Scan);
	}

	void ProjectScanner::Classify(const std::vector<DirectoryEntry>& listing)
	{
		// The listing is in path byte order, so a directory comes before everything below it
		for (const DirectoryEntry& entry : listing)
		{
			std::string path = JoinPath(AssetsDirectory, entry.Path);
			if (IsBelowSkippedDirectory(path))
				continue;
			const std::string_view name = GetFileName(path);
			if (IsIgnoredAssetName(name))
			{
				if (entry.Type == FileType::Directory)
					m_SkippedDirectories.insert(path);
				continue;
			}
			AddChild(path, entry.Type);
			if (entry.Type == FileType::File && !IsMetaFileName(name))
				m_ListedFiles.insert(path);

			// Neither followed nor registered (Q-b): the player's VFS refuses links, so editor and player agree
			if (entry.Type == FileType::Symlink)
			{
				AddDiagnostic(DiagnosticSeverity::Warning, path, {},
					fmt::format("{} is a symbolic link, which Onyx neither follows nor registers: move or copy what it "
								"names into Assets/",
						path));
				m_Unusable.emplace(std::move(path), "a symbolic link");
				continue;
			}
			if (entry.Type == FileType::Other)
			{
				AddDiagnostic(DiagnosticSeverity::Warning, path, {},
					fmt::format("{} is neither a file nor a directory, so it is not registered", path));
				m_Unusable.emplace(std::move(path), "neither a file nor a directory");
				continue;
			}
			if (const Result<void> valid = ValidateProjectPath(path); !valid.IsOk())
			{
				AddDiagnostic(DiagnosticSeverity::Warning, path, {},
					fmt::format("{}, so it is not registered: rename it", DescribeError(valid.GetError())));
				SkipDirectory(path, entry.Type);
				m_Unusable.emplace(std::move(path), "a name that fails the project path rules");
				continue;
			}
			// The byte-smaller spelling came first and stays; the later one is refused, with its subtree
			if (const Result<void> inserted = m_Paths.Insert(path); !inserted.IsOk())
			{
				AddDiagnostic(DiagnosticSeverity::Error, path, {},
					fmt::format("{}; {} is not registered", DescribeError(inserted.GetError()), path));
				SkipDirectory(path, entry.Type);
				m_Unusable.emplace(std::move(path), "a case collision");
				continue;
			}

			if (entry.Type == FileType::Directory)
			{
				m_Scan.Directories.emplace(path, std::vector<DirectoryChild>());
				m_Unusable.emplace(std::move(path), "a directory");
			}
			else if (IsMetaFileName(name))
			{
				m_Scan.MetaFiles.emplace(
					std::move(path), ScannedMetaFile{ .Size = entry.Size, .ModificationTime = entry.ModificationTime });
			}
			else
				m_Assets.emplace_back(std::move(path), entry);
		}
	}

	void ProjectScanner::SkipDirectory(const std::string& path, FileType type)
	{
		if (type == FileType::Directory)
			m_SkippedDirectories.insert(path);
	}

	bool ProjectScanner::IsBelowSkippedDirectory(std::string_view path) const
	{
		for (size_t separator = path.find('/', AssetsDirectory.size() + 1); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			if (m_SkippedDirectories.contains(path.substr(0, separator)))
				return true;
		}
		return false;
	}

	void ProjectScanner::AddChild(std::string_view path, FileType type)
	{
		const auto directory = m_Scan.Directories.find(GetParentPath(path));
		if (directory == m_Scan.Directories.end())
			return;
		// A directory that the walk skips has no listing
		std::optional<std::vector<DirectoryChild>>& children = directory->second;
		if (children.has_value())
			children->push_back({ .Name = std::string(GetFileName(path)), .Type = type });
	}

	void ProjectScanner::ScanAsset(const DirectoryEntry& entry, const std::string& path)
	{
		// v1 decodes no MP3 (A16): the file registers as Other, and every scan says why while it exists
		if (EndsWithIgnoringASCIICase(path, ".mp3"))
			AddDiagnostic(DiagnosticSeverity::Warning, path, {}, "MP3 is not supported in v1; convert to .ogg");

		const std::string metaPath = path + std::string(MetaExtension);
		if (m_Scan.MetaFiles.contains(metaPath))
			ReadMeta(entry, path, metaPath);
		else if (const auto unusable = m_Unusable.find(metaPath); unusable != m_Unusable.end())
		{
			AddDiagnostic(DiagnosticSeverity::Error, path, {},
				fmt::format("{} is not registered: its .meta {} is {}", path, metaPath, unusable->second));
		}
		else
			CreateMeta(entry, path, metaPath);
	}

	void ProjectScanner::CreateMeta(const DirectoryEntry& entry, const std::string& path, const std::string& metaPath)
	{
		if (m_Access == ProjectAccess::ReadOnly)
		{
			AddDiagnostic(DiagnosticSeverity::Warning, path, {},
				fmt::format("{} has no .meta file, so it is not registered: open the project in the editor, which "
							"writes one",
					path));
			return;
		}
		if (const Result<void> valid = ValidateProjectPath(metaPath, m_Paths); !valid.IsOk())
		{
			AddDiagnostic(DiagnosticSeverity::Error, path, {},
				fmt::format("{} is not registered, since its .meta cannot be written: {}", path,
					DescribeError(valid.GetError())));
			return;
		}

		const AssetType type = GetAssetTypeForPath(path);
		const AssetMeta meta = {
			.AssetType = type, .Handle = GenerateHandle(), .Importer = GetDefaultImportSettings(type)
		};
		if (WriteMeta(metaPath, meta, nullptr) == WriteOutcome::Failed)
			return;
		Claim(path, meta);
		m_Scan.Assets.push_back({ .Path = path,
			.Meta = meta,
			.Size = entry.Size,
			.ModificationTime = entry.ModificationTime,
			.IsMetaWritten = true });
	}

	void ProjectScanner::ReadMeta(const DirectoryEntry& entry, const std::string& path, const std::string& metaPath)
	{
		const Result<Buffer> bytes =
			FileSystem::ReadFile(JoinPath(m_ProjectDirectory, metaPath), JSONParseOptions().MaxBytes);
		if (!bytes.IsOk())
		{
			AddDiagnostic(DiagnosticSeverity::Error, metaPath, bytes.GetError().Pointer,
				fmt::format("{} cannot be read: {}", metaPath, DescribeError(bytes.GetError())));
			return;
		}
		const std::string text(bytes.GetValue().GetText());
		m_Scan.MetaFiles[metaPath].Digest = HashText(text);

		// A corrupt or too new .meta leaves its file unavailable and is never overwritten
		const Result<JSON> document = ParseJSON(text, { .SourceName = metaPath });
		if (!document.IsOk())
		{
			AddDiagnostic(
				DiagnosticSeverity::Error, metaPath, document.GetError().Pointer, DescribeError(document.GetError()));
			return;
		}
		Result<AssetMeta> parsed = DeserializeAssetMeta(document.GetValue(), metaPath);
		if (!parsed.IsOk())
		{
			AddDiagnostic(
				DiagnosticSeverity::Error, metaPath, parsed.GetError().Pointer, DescribeError(parsed.GetError()));
			return;
		}
		AssetMeta meta = std::move(parsed).GetValue();
		bool isChanged = false;

		// The extension decides the type (§2.1), so a renamed file keeps its handle with the settings of its new type
		const AssetType type = GetAssetTypeForPath(path);
		if (meta.AssetType != type)
		{
			const std::string mismatch = fmt::format("{} declares AssetType {}, but {} is a {}", metaPath,
				GetAssetTypeName(meta.AssetType), path, GetAssetTypeName(type));
			if (m_Access == ProjectAccess::ReadOnly)
			{
				AddDiagnostic(DiagnosticSeverity::Error, metaPath, "/AssetType",
					fmt::format("{}, so it is not registered: open the project in the editor, which rewrites the .meta",
						mismatch));
				return;
			}
			AddDiagnostic(DiagnosticSeverity::Warning, metaPath, "/AssetType",
				fmt::format("{}: rewritten as {} with default import settings, keeping its handle", mismatch,
					GetAssetTypeName(type)));
			meta.AssetType = type;
			meta.Importer = GetDefaultImportSettings(type);
			meta.SubAssets.clear();
			isChanged = true;
		}

		// Only generated handles, each held by one path: the byte-smaller one, so every clone decides alike (§2.2)
		const bool isReserved = meta.Handle.GetValue() < AssetHandle::FirstGenerated;
		const std::string holder = isReserved ? std::string() : FindHolder(meta.Handle);
		const bool isRekeyed = isReserved || !holder.empty();
		if (isRekeyed)
		{
			const std::string problem = isReserved
				? fmt::format("{} has the reserved handle {}", metaPath, meta.Handle.ToString())
				: fmt::format("{} repeats the handle {} of {}", metaPath, meta.Handle.ToString(), holder);
			if (m_Access == ProjectAccess::ReadOnly)
			{
				AddDiagnostic(DiagnosticSeverity::Error, metaPath, "/Handle",
					fmt::format("{}, so {} is not registered: open the project in the editor, which re-keys it",
						problem, path));
				return;
			}
			meta.Handle = GenerateHandle();
			AddDiagnostic(DiagnosticSeverity::Warning, metaPath, "/Handle",
				fmt::format("{}: re-keyed to {}", problem, meta.Handle.ToString()));
		}
		const SubAssetFix subAssets = FixSubAssetHandles(meta, metaPath, isRekeyed);
		if (subAssets == SubAssetFix::Refused)
			return;
		isChanged = isChanged || isRekeyed || subAssets == SubAssetFix::Changed;

		bool isWritten = false;
		if (isChanged)
		{
			const WriteOutcome outcome = WriteMeta(metaPath, meta, &text);
			if (outcome == WriteOutcome::Failed)
				return;
			isWritten = outcome == WriteOutcome::Written;
		}
		Claim(path, meta);
		m_Scan.Assets.push_back({ .Path = path,
			.Meta = std::move(meta),
			.Size = entry.Size,
			.ModificationTime = entry.ModificationTime,
			.IsMetaWritten = isWritten });
	}

	ProjectScanner::SubAssetFix ProjectScanner::FixSubAssetHandles(
		AssetMeta& meta, const std::string& metaPath, bool isRekeyed)
	{
		if (meta.SubAssets.empty())
			return SubAssetFix::Kept;

		// A re-keyed file is a copy, so none of its sub-assets keeps a handle; otherwise the entries whose handle is
		// null, reserved, the file's own or held by a byte-smaller path count as absent (MatchSubAssets)
		std::vector<SubAssetRecord> recorded;
		if (!isRekeyed)
		{
			recorded = meta.SubAssets;
			size_t refusedCount = 0;
			std::string firstProblem;
			std::string firstPointer;
			for (size_t row = 0; row < recorded.size(); ++row)
			{
				SubAssetRecord& record = recorded[row];
				std::string problem;
				if (record.Handle.GetValue() < AssetHandle::FirstGenerated)
					problem = fmt::format("the reserved handle {}", record.Handle.ToString());
				else if (record.Handle == meta.Handle)
					problem = fmt::format("the handle {} of the file itself", record.Handle.ToString());
				else if (const std::string holder = FindHolder(record.Handle); !holder.empty())
					problem = fmt::format("the handle {} of {}", record.Handle.ToString(), holder);
				else
					continue;
				if (refusedCount == 0)
				{
					firstProblem = fmt::format("{} gives the {} sub-asset #{} {}", metaPath,
						GetAssetTypeName(record.Kind), record.Index, problem);
					firstPointer = AppendJSONPointer(AppendJSONPointer("/SubAssets", row), "Handle");
				}
				++refusedCount;
				record.Handle = AssetHandle();
			}
			if (refusedCount == 0)
				return SubAssetFix::Kept;
			if (m_Access == ProjectAccess::ReadOnly)
			{
				AddDiagnostic(DiagnosticSeverity::Error, metaPath, firstPointer,
					fmt::format("{}, so {} is not registered: open the project in the editor, which re-keys it",
						firstProblem, std::string_view(metaPath).substr(0, metaPath.size() - MetaExtension.size())));
				return SubAssetFix::Refused;
			}
			AddDiagnostic(DiagnosticSeverity::Warning, metaPath, firstPointer,
				fmt::format("{}: {} sub-asset handle(s) re-keyed to first-import handles", firstProblem, refusedCount));
		}

		std::vector<SubAssetDescriptor> found;
		found.reserve(meta.SubAssets.size());
		for (const SubAssetRecord& record : meta.SubAssets)
			found.push_back({ .Kind = record.Kind, .Index = record.Index, .Name = record.Name });
		const AssetHandle parent = meta.Handle;
		SubAssetMatch match = MatchSubAssets(parent, recorded, found,
			[&](AssetHandle handle) { return handle == parent || !FindHolder(handle).empty(); });
		meta.SubAssets = std::move(match.Records);
		return SubAssetFix::Changed;
	}

	ProjectScanner::WriteOutcome ProjectScanner::WriteMeta(
		const std::string& metaPath, const AssetMeta& meta, const std::string* currentText)
	{
		const Result<std::string> text = WriteJSON(SerializeAssetMeta(meta));
		if (!text.IsOk())
		{
			AddDiagnostic(DiagnosticSeverity::Error, metaPath, {},
				fmt::format("{} cannot be written: {}", metaPath, DescribeError(text.GetError())));
			return WriteOutcome::Failed;
		}
		// New content only, never to reformat a .meta (AssetMetadata.h)
		if (currentText != nullptr && *currentText == text.GetValue())
			return WriteOutcome::Unchanged;
		const std::string absolutePath = JoinPath(m_ProjectDirectory, metaPath);
		if (const Result<void> written = FileSystem::WriteFileAtomic(absolutePath, AsBytes(text.GetValue()));
			!written.IsOk())
		{
			AddDiagnostic(DiagnosticSeverity::Error, metaPath, {},
				fmt::format("{} cannot be written: {}", metaPath, DescribeError(written.GetError())));
			return WriteOutcome::Failed;
		}

		// The polling baseline holds the scan's own writes, so they never count as changes. A failed stat leaves a
		// time that no file has, so polling reports a change and the next scan looks again.
		if (currentText == nullptr)
		{
			OX_CORE_VERIFY(m_Paths.Insert(metaPath).IsOk(), "A .meta path that passed the collision check inserts");
			AddChild(metaPath, FileType::File);
		}
		ScannedMetaFile& baseline = m_Scan.MetaFiles[metaPath];
		baseline.Digest = HashText(text.GetValue());
		const Result<FileInfo> info = FileSystem::GetInfo(absolutePath);
		baseline.Size = info.IsOk() ? info.GetValue().Size : 0;
		baseline.ModificationTime =
			info.IsOk() ? info.GetValue().ModificationTime : std::numeric_limits<int64_t>::min();
		return WriteOutcome::Written;
	}

	void ProjectScanner::ReportOrphans()
	{
		for (const auto& [metaPath, metaFile] : m_Scan.MetaFiles)
		{
			// Only the exact sibling name belongs to a file: "Wall.png.meta" to "Wall.png"
			const std::string_view file = std::string_view(metaPath).substr(0, metaPath.size() - MetaExtension.size());
			if (metaPath.ends_with(MetaExtension) && m_ListedFiles.contains(file))
				continue;
			AddDiagnostic(DiagnosticSeverity::Warning, metaPath, {},
				fmt::format("{} belongs to no file: move it next to its file or delete it", metaPath));
		}
	}

	void ProjectScanner::Claim(const std::string& path, const AssetMeta& meta)
	{
		m_Claims.emplace(meta.Handle, path);
		for (const SubAssetRecord& record : meta.SubAssets)
			m_Claims.emplace(record.Handle, path);
	}

	std::string ProjectScanner::FindHolder(AssetHandle handle) const
	{
		if (const auto claim = m_Claims.find(handle); claim != m_Claims.end())
			return claim->second;
		return m_FindHolder(handle);
	}

	AssetHandle ProjectScanner::GenerateHandle() const
	{
		// 64 random bits rarely repeat a held handle, but nothing rules it out
		AssetHandle handle = AssetHandle::Generate();
		while (!FindHolder(handle).empty())
			handle = AssetHandle::Generate();
		return handle;
	}

	void ProjectScanner::AddDiagnostic(
		DiagnosticSeverity severity, std::string path, std::string pointer, std::string message)
	{
		m_Scan.Diagnostics.push_back({ .Severity = severity,
			.Path = std::move(path),
			.Pointer = std::move(pointer),
			.Message = std::move(message) });
	}

}
