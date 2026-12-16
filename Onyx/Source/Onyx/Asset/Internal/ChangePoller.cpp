#include "oxpch.h"

#include "Onyx/Asset/Internal/ChangePoller.h"

#include "Onyx/Asset/Internal/FileDigests.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"

#include <algorithm>
#include <span>
#include <utility>

namespace Onyx::Utils {

	void ChangePoller::Reset(std::vector<WatchedDirectory> directories, std::vector<WatchedFile> files)
	{
		m_Directories = std::move(directories);
		m_Files = std::move(files);
		m_IsRacy.clear();
		m_IsRacy.reserve(m_Files.size());
		for (const WatchedFile& file : m_Files)
			m_IsRacy.push_back(file.Digest.has_value() && IsRacilyClean(file.ModificationTime, file.ReferenceTime));
		m_Cursor = 0;
		m_PendingHash.reset();
	}

	bool ChangePoller::Poll(float budgetMilliseconds)
	{
		const size_t itemCount = m_Directories.size() + m_Files.size();
		if (itemCount == 0)
			return false;

		// NaN fails the comparison too, so it checks one item like a budget of 0
		const double budget =
			budgetMilliseconds > 0.0f ? std::min(static_cast<double>(budgetMilliseconds), MaxBudgetMilliseconds) : 0.0;
		const auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::duration_cast<std::chrono::steady_clock::duration>(
				std::chrono::duration<double, std::milli>(budget));
		for (size_t checked = 0; checked < itemCount; ++checked)
		{
			if (checked > 0 && std::chrono::steady_clock::now() >= deadline)
				return false;
			const Check check = m_Cursor < m_Directories.size() ? CheckDirectory(m_Directories[m_Cursor])
																: CheckFile(m_Cursor - m_Directories.size(), deadline);
			// The cursor stays on a changed item, so a later call reports it again at once
			if (check == Check::Changed)
				return true;
			if (check == Check::Incomplete)
				return false;
			m_Cursor = (m_Cursor + 1) % itemCount;
		}
		return false;
	}

	ChangePoller::Check ChangePoller::CheckDirectory(const WatchedDirectory& directory) const
	{
		return ReadDirectoryChildren(directory.Path) == directory.Children ? Check::Unchanged : Check::Changed;
	}

	ChangePoller::Check ChangePoller::CheckFile(size_t index, std::chrono::steady_clock::time_point deadline)
	{
		const WatchedFile& file = m_Files[index];
		const Result<FileInfo> info = FileSystem::GetInfo(file.Path);
		if (!info.IsOk() || info.GetValue().Type != FileType::File || info.GetValue().Size != file.Size
			|| info.GetValue().ModificationTime != file.ModificationTime)
		{
			m_PendingHash.reset();
			return Check::Changed;
		}
		if (!m_IsRacy[index])
			return Check::Unchanged;

		// Racily clean: an edit within one timestamp tick keeps size and time, so only the content can tell. The
		// file is opened anew by every call that continues the hash; one that changes meanwhile changes its stat or
		// its digest.
		if (!m_PendingHash.has_value() || m_PendingHash->File != index)
			m_PendingHash = PendingHash{ .File = index, .ReferenceTime = ReadReferenceTime() };
		const Result<Scope<File>> opened = File::OpenRead(file.Path);
		if (!opened.IsOk() || opened.GetValue()->GetSize() != file.Size)
		{
			m_PendingHash.reset();
			return Check::Changed;
		}
		PendingHash& pending = *m_PendingHash;
		std::vector<std::byte> chunk(static_cast<size_t>(std::min<uint64_t>(file.Size, DigestChunkSize)));
		while (pending.Offset < file.Size)
		{
			const Result<size_t> read = opened.GetValue()->ReadAt(pending.Offset, chunk);
			// A read error or an early end means other bytes than the scan's
			if (!read.IsOk() || read.GetValue() == 0)
			{
				m_PendingHash.reset();
				return Check::Changed;
			}
			pending.Hash.Update(std::span<const std::byte>(chunk.data(), read.GetValue()));
			pending.Offset += read.GetValue();
			if (pending.Offset < file.Size && std::chrono::steady_clock::now() >= deadline)
				return Check::Incomplete;
		}

		const Digest256 digest = pending.Hash.Finalize();
		const int64_t referenceTime = pending.ReferenceTime;
		m_PendingHash.reset();
		if (!file.Digest.has_value() || digest != *file.Digest)
			return Check::Changed;
		// A hash begun at least 2 s after the modification vouches for the content from now on
		if (!IsRacilyClean(file.ModificationTime, referenceTime))
			m_IsRacy[index] = false;
		return Check::Unchanged;
	}

}
