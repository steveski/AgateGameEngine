#pragma once

#include "Onyx/Asset/CookKey.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// Content digests of project files for change detection and cook keys (Design/Assets.md §5, §6): SHA-256 streamed in
// 1 MiB chunks, memoized per project path with the size and modification time they were taken for, under git's
// racy-clean rule: a file modified no earlier than 2 s before the reference time of its hash may have changed within
// one timestamp tick of that hash, so its memo cannot vouch for the content and it is hashed again. Module-private
// (Arch D28); main thread.
namespace Onyx::Utils {

	// How far before a hash's reference time a modification time leaves the file racily clean, in nanoseconds
	inline constexpr int64_t RacyCleanWindow = 2'000'000'000;
	// The bytes that one read of a streamed hash takes: 1 MiB
	inline constexpr size_t DigestChunkSize = size_t{ 1024 } * 1024;

	// The current time of std::chrono::system_clock in nanoseconds since 1970, the scale of FileInfo's
	// ModificationTime: the racy-clean reference of a scan, a read or a poll's hash (§6, Q1). It only chooses what to
	// hash again and never decides an outcome. Thread-safe.
	int64_t ReadReferenceTime();

	// True when modificationTime lies at or after referenceTime - RacyCleanWindow; a future one is racily clean too
	bool IsRacilyClean(int64_t modificationTime, int64_t referenceTime);

	// The SHA-256 of the file at path, read in DigestChunkSize chunks through File::OpenRead and ReadAt, which share
	// deletion; the file is closed before this returns. nullopt for a file above MaxSourceFileSize, which no importer
	// reads. NotFound or IOError from the file system. Thread-safe.
	Result<std::optional<Digest256>> HashFile(std::string_view path);

	// The digest of one file as the memo holds it
	struct FileDigest
	{
		uint64_t Size = 0;                    // As listed or stat'ed when the hash began
		int64_t ModificationTime = 0;         // As listed or stat'ed when the hash began
		std::optional<Digest256> Digest = {}; // nullopt above MaxSourceFileSize
		int64_t ReferenceTime = 0;            // ReadReferenceTime before the hash read the file
	};

	// The digest memo of one project's files, by project path
	class FileDigests
	{
	public:
		// The digest of the file at projectPath (absolutePath on disk) whose size and modification time a listing or
		// stat has just given: the memo's when it was taken for both and the file was not racily clean against the
		// memo's reference time, else a new hash, remembered with referenceTime, which the caller read before
		// listing or stat'ing the file. Errors of HashFile, which forget the path.
		Result<std::optional<Digest256>> GetDigest(std::string_view projectPath, std::string_view absolutePath,
			uint64_t size, int64_t modificationTime, int64_t referenceTime);
		// The memo of projectPath; nullptr when there is none
		const FileDigest* Find(std::string_view projectPath) const;
		// Forgets every path for which keep returns false
		void Prune(const std::function<bool(std::string_view projectPath)>& keep);
	private:
		std::map<std::string, FileDigest, std::less<>> m_Digests;
	};

}
