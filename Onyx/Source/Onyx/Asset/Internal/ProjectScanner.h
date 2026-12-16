#pragma once

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The walk of a project's Assets/ directory and the .meta rules of Design/Assets.md §2.2: which entries a scan looks
// at, links and names that are skipped with a warning, case collisions, missing, corrupt, mistyped and re-keyed .meta
// files, orphans and the .mp3 warning (A16). Module-private (Arch D28); main thread (new handles come from
// AssetHandle::Generate).
namespace Onyx::Utils {

	// True for a name under Assets/ that a scan ignores without a word: IsAssetFileName's exclusions (a name starting
	// with '.', Platform's atomic-write temporaries among them, "Thumbs.db" and "desktop.ini"), except a name that
	// ends in ".meta" and does not start with '.', which names a .meta file. A directory with an ignored name is
	// ignored with everything below it.
	bool IsIgnoredAssetName(std::string_view name);
	// True for the name of a .meta file: it ends in ".meta", compared ASCII case-insensitively, and is not ignored
	bool IsMetaFileName(std::string_view name);

	// One child of a directory as a listing names it
	struct DirectoryChild
	{
		std::string Name = {};
		FileType Type = FileType::File;

		bool operator==(const DirectoryChild& other) const = default;
	};

	// The children of the directory at absolutePath that a scan looks at (no ignored name), sorted by name bytes;
	// nullopt when nothing is there, the path is no directory (a symbolic link included, which is never followed) or
	// the listing fails
	std::optional<std::vector<DirectoryChild>> ReadDirectoryChildren(std::string_view absolutePath);

	// A file under Assets/ that the scan accepted with its .meta
	struct ScannedAsset
	{
		std::string Path = {};        // "Assets/..."
		AssetMeta Meta = {};          // With every handle final: the registry's records come from it
		uint64_t Size = 0;            // As listed
		int64_t ModificationTime = 0; // As listed
		bool IsMetaWritten = false;   // The scan wrote its .meta: a new file, a re-key or a type rewrite
	};

	// A .meta file as the scan left it, orphans included: a baseline of change polling
	struct ScannedMetaFile
	{
		uint64_t Size = 0;
		int64_t ModificationTime = 0;
		std::optional<Digest256> Digest = {}; // Of the bytes read or written; nullopt when the scan read none
	};

	// What one scan of Assets/ found
	struct ProjectScan
	{
		std::vector<ScannedAsset> Assets = {}; // In path byte order
		// Every .meta file by project path, as the scan left it
		std::map<std::string, ScannedMetaFile, std::less<>> MetaFiles = {};
		// "Assets" and every directory below it that the scan walked, with its children sorted by name bytes;
		// nullopt children when Assets/ is missing, no directory or cannot be listed
		std::map<std::string, std::optional<std::vector<DirectoryChild>>, std::less<>> Directories = {};
		std::vector<AssetDiagnostic> Diagnostics = {}; // In the order the findings arose
	};

	// One scan of a project's Assets/ directory (§2.2). It lists Assets/ recursively in path byte order and skips
	// links, other entries, invalid names and case collisions with a diagnostic. Then it reads each file's sibling
	// .meta. The editor (ProjectAccess::ReadWrite) writes the missing ones, re-keys null, reserved and repeated
	// handles and rewrites mistyped ones, with FileSystem::WriteFileAtomic and only when the bytes change. The player
	// (ProjectAccess::ReadOnly) writes nothing and reports those cases as errors. Orphan and corrupt .meta files are
	// never touched. Logs nothing.
	class ProjectScanner
	{
	public:
		// findHolder(handle) gives the project path of a registered record that holds handle and that this scan does
		// not replace (a built-in, another source's record), else an empty string; it must not change during the scan
		static ProjectScan Scan(std::string_view projectDirectory, ProjectAccess access,
			const std::function<std::string(AssetHandle handle)>& findHolder);
	private:
		enum class WriteOutcome : uint8_t
		{
			Failed = 0,
			Unchanged,
			Written
		};

		enum class SubAssetFix : uint8_t
		{
			Kept = 0, // Every handle was valid and unique
			Changed,  // Some handles were replaced by first-import handles
			Refused   // The player cannot use the table
		};

		ProjectScanner(std::string_view projectDirectory, ProjectAccess access,
			const std::function<std::string(AssetHandle handle)>& findHolder);

		ProjectScan Run();
		void Classify(const std::vector<DirectoryEntry>& listing);
		void SkipDirectory(const std::string& path, FileType type);
		bool IsBelowSkippedDirectory(std::string_view path) const;
		void AddChild(std::string_view path, FileType type);
		void ScanAsset(const DirectoryEntry& entry, const std::string& path);
		void CreateMeta(const DirectoryEntry& entry, const std::string& path, const std::string& metaPath);
		void ReadMeta(const DirectoryEntry& entry, const std::string& path, const std::string& metaPath);
		SubAssetFix FixSubAssetHandles(AssetMeta& meta, const std::string& metaPath, bool isRekeyed);
		WriteOutcome WriteMeta(const std::string& metaPath, const AssetMeta& meta, const std::string* currentText);
		void ReportOrphans();
		void Claim(const std::string& path, const AssetMeta& meta);
		std::string FindHolder(AssetHandle handle) const;
		AssetHandle GenerateHandle() const;
		void AddDiagnostic(DiagnosticSeverity severity, std::string path, std::string pointer, std::string message);
	private:
		std::string m_ProjectDirectory;
		ProjectAccess m_Access;
		const std::function<std::string(AssetHandle handle)>& m_FindHolder;

		ProjectScan m_Scan;
		ProjectPathSet m_Paths;                                       // Every accepted path: the collision check
		std::map<std::string, std::string, std::less<>> m_Unusable;   // Skipped entries and directories: path → what
		std::set<std::string, std::less<>> m_ListedFiles;             // Every listed file that is no .meta file
		std::set<std::string, std::less<>> m_SkippedDirectories;      // Ignored or refused, with their subtrees
		std::vector<std::pair<std::string, DirectoryEntry>> m_Assets; // Accepted asset files, in path order
		std::map<AssetHandle, std::string> m_Claims;                  // Handle → the path whose .meta holds it
	};

}
