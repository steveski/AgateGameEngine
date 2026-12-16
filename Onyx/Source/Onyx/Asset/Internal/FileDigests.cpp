#include "oxpch.h"

#include "Onyx/Asset/Internal/FileDigests.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <span>
#include <vector>

namespace Onyx::Utils {

	int64_t ReadReferenceTime()
	{
		const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
		return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(sinceEpoch).count());
	}

	bool IsRacilyClean(int64_t modificationTime, int64_t referenceTime)
	{
		if (modificationTime >= referenceTime)
			return true;
		// The distance in unsigned arithmetic, which holds every difference of two int64_t values without overflow
		const uint64_t distance = static_cast<uint64_t>(referenceTime) - static_cast<uint64_t>(modificationTime);
		return distance <= static_cast<uint64_t>(RacyCleanWindow);
	}

	Result<std::optional<Digest256>> HashFile(std::string_view path)
	{
		Result<Scope<File>> opened = File::OpenRead(path);
		if (!opened.IsOk())
			return opened.GetError();
		const File& file = *opened.GetValue();
		const uint64_t size = file.GetSize();
		if (size > MaxSourceFileSize)
			return std::optional<Digest256>();

		SHA256 hash;
		std::vector<std::byte> chunk(static_cast<size_t>(std::min<uint64_t>(size, DigestChunkSize)));
		uint64_t offset = 0;
		while (offset < size)
		{
			Result<size_t> read = file.ReadAt(offset, chunk);
			if (!read.IsOk())
				return read.GetError();
			// A file that shrank since it was opened ends early; its digest then covers what it held
			if (read.GetValue() == 0)
				break;
			hash.Update(std::span<const std::byte>(chunk.data(), read.GetValue()));
			offset += read.GetValue();
		}
		return std::optional<Digest256>(hash.Finalize());
	}

	Result<std::optional<Digest256>> FileDigests::GetDigest(std::string_view projectPath, std::string_view absolutePath,
		uint64_t size, int64_t modificationTime, int64_t referenceTime)
	{
		const auto memo = m_Digests.find(projectPath);
		if (memo != m_Digests.end() && memo->second.Size == size && memo->second.ModificationTime == modificationTime
			&& !IsRacilyClean(modificationTime, memo->second.ReferenceTime))
		{
			return memo->second.Digest;
		}

		Result<std::optional<Digest256>> digest = HashFile(absolutePath);
		if (!digest.IsOk())
		{
			if (memo != m_Digests.end())
				m_Digests.erase(memo);
			return digest.GetError();
		}
		const FileDigest entry = { .Size = size,
			.ModificationTime = modificationTime,
			.Digest = digest.GetValue(),
			.ReferenceTime = referenceTime };
		if (memo != m_Digests.end())
			memo->second = entry;
		else
			m_Digests.emplace(std::string(projectPath), entry);
		return digest;
	}

	const FileDigest* FileDigests::Find(std::string_view projectPath) const
	{
		const auto memo = m_Digests.find(projectPath);
		return memo == m_Digests.end() ? nullptr : &memo->second;
	}

	void FileDigests::Prune(const std::function<bool(std::string_view projectPath)>& keep)
	{
		std::erase_if(m_Digests, [&](const auto& memo) { return !keep(memo.first); });
	}

}
