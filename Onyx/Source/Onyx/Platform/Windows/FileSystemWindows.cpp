#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/ASCII.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
// After <windows.h>, whose types it uses
#include <sddl.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Platform's file-system calls on Windows (Design/Core.md §3.1, §6). Every path reaches the wide-character API in its
// "\\?\" form (Utils::ToExtendedPath), so paths beyond MAX_PATH work without LongPathsEnabled. Files are opened shared
// for reading, writing and deletion as POSIX files are, a file replaces another by a rename with POSIX semantics and
// an entry is deleted by handle with POSIX semantics, so an atomic write replaces a file that a reader holds, and a
// removal takes the name of a file that a reader holds and lets its directory go, as on POSIX; the renames and the
// removals of a tree that indexers, antivirus scanners and running games block for a moment are retried.
namespace Onyx::NativeFileSystem {

	namespace {

		// Sharing, access and lock violations are retried 20 times 50 ms apart (Design/Core.md §3.1)
		constexpr int MaxRetries = 20;
		constexpr DWORD RetryDelayMs = 50;
		// One ReadFile or WriteFile call moves at most this much (its count is a DWORD)
		constexpr size_t MaxTransferBytes = size_t{ 1 } << 30u;
		// FILETIME counts 100 ns from 1601-01-01; the Unix epoch comes 11,644,473,600 s later
		constexpr int64_t UnixEpochTicks = 116444736000000000;
		constexpr int64_t NanosecondsPerTick = 100;
		// Readers share a file as POSIX does: others may read, write, rename and delete it meanwhile
		constexpr DWORD ReadShareMode = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
		// A directory opened for listing: its entries and its attributes
		constexpr DWORD ListDirectoryAccess = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES;
		// An entry opened for its deletion: DELETE, so it is deleted by handle, and its attribute tag
		constexpr DWORD DeletionAccess = DELETE | FILE_READ_ATTRIBUTES;
		// An entry opened for its deletion with FILE_WRITE_ATTRIBUTES too, which clearing FILE_ATTRIBUTE_READONLY needs
		constexpr DWORD RemovalAccess = DeletionAccess | FILE_WRITE_ATTRIBUTES;
		// The owner-only DACL of FilePermissions::OwnerOnly: protected from inheritance, with one ACE that allows the
		// owner (the OWNER RIGHTS SID) full access
		constexpr const wchar_t* OwnerOnlySecurityDescriptor = L"D:P(A;;FA;;;OW)";

		// Closes a file handle when it goes out of scope
		class ScopedHandle
		{
		public:
			explicit ScopedHandle(HANDLE handle)
				: m_Handle(handle)
			{}
			~ScopedHandle() { Reset(INVALID_HANDLE_VALUE); }

			ScopedHandle(ScopedHandle&& other) noexcept
				: m_Handle(other.Release())
			{}
			ScopedHandle& operator=(ScopedHandle&&) = delete;
			ScopedHandle(const ScopedHandle&) = delete;
			ScopedHandle& operator=(const ScopedHandle&) = delete;

			HANDLE Get() const { return m_Handle; }
			bool IsValid() const { return m_Handle != INVALID_HANDLE_VALUE; }
			void Reset(HANDLE handle)
			{
				if (m_Handle != INVALID_HANDLE_VALUE)
					::CloseHandle(m_Handle);
				m_Handle = handle;
			}
			HANDLE Release()
			{
				const HANDLE handle = m_Handle;
				m_Handle = INVALID_HANDLE_VALUE;
				return handle;
			}
		private:
			HANDLE m_Handle = INVALID_HANDLE_VALUE;
		};

		// Ends a FindFirstFileExW search when it goes out of scope
		class ScopedSearch
		{
		public:
			explicit ScopedSearch(HANDLE search)
				: m_Search(search)
			{}
			~ScopedSearch()
			{
				if (m_Search != INVALID_HANDLE_VALUE)
					::FindClose(m_Search);
			}

			ScopedSearch(const ScopedSearch&) = delete;
			ScopedSearch& operator=(const ScopedSearch&) = delete;

			HANDLE Get() const { return m_Search; }
		private:
			HANDLE m_Search = INVALID_HANDLE_VALUE;
		};

		HANDLE ToHandle(NativeHandle file)
		{
			return reinterpret_cast<HANDLE>(file);
		}

		// Errors that mean nothing is at the path
		bool IsNotFoundError(DWORD error)
		{
			return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_INVALID_NAME
				|| error == ERROR_INVALID_DRIVE || error == ERROR_BAD_NETPATH || error == ERROR_BAD_NET_NAME
				|| error == ERROR_BAD_PATHNAME;
		}

		// Sharing, access and lock violations: an indexer, antivirus scanner or running game holds the file for a
		// moment (Design/Core.md §3.1, Export.md §2.1)
		bool IsTransientError(DWORD error)
		{
			return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_LOCK_VIOLATION;
		}

		// The one refusal set of both POSIX-semantics calls, the rename (FileRenameInfoEx) and the deletion
		// (FileDispositionInfoEx), decisions H-a and K-a: ERROR_INVALID_PARAMETER and ERROR_NOT_SUPPORTED, with which a
		// volume without POSIX semantics (FAT32, for example) or the OS refuses them, and ERROR_INVALID_FUNCTION, with
		// which a file-system driver that lacks the information class refuses them. Only these fall back to the legacy
		// call, which gives up only the POSIX semantics; any other error is retried when transient, then returned.
		bool IsPosixSemanticsRefusal(DWORD error)
		{
			return error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION;
		}

		// NotFound when nothing is at path, else IOError, with the system's message
		Error MakeWindowsError(std::string_view action, std::string_view path, DWORD error)
		{
			return MakePathError(IsNotFoundError(error) ? ErrorCode::NotFound : ErrorCode::IOError, action, path,
				Utils::GetWindowsErrorMessage(error));
		}

		// Nanoseconds since 1970-01-01 UTC, saturated beyond the years 1678 and 2262
		int64_t ToNanoseconds(const FILETIME& time)
		{
			const uint64_t ticks = (static_cast<uint64_t>(time.dwHighDateTime) << 32u) | time.dwLowDateTime;
			const int64_t sinceEpoch = static_cast<int64_t>(ticks) - UnixEpochTicks;
			if (sinceEpoch >= std::numeric_limits<int64_t>::max() / NanosecondsPerTick)
				return std::numeric_limits<int64_t>::max();
			if (sinceEpoch <= std::numeric_limits<int64_t>::min() / NanosecondsPerTick)
				return std::numeric_limits<int64_t>::min();
			return sinceEpoch * NanosecondsPerTick;
		}

		// A name-surrogate reparse point (a symbolic link or junction) is a link that Onyx never follows; any other
		// reparse point (a deduplicated or cloud file) is the file or directory it holds
		FileType ToFileType(DWORD attributes, DWORD reparseTag)
		{
			if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && IsReparseTagNameSurrogate(reparseTag) != 0)
				return FileType::Symlink;
			return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? FileType::Directory : FileType::File;
		}

		FileInfo MakeFileInfo(
			DWORD attributes, DWORD reparseTag, DWORD sizeHigh, DWORD sizeLow, const FILETIME& written)
		{
			const FileType type = ToFileType(attributes, reparseTag);
			const uint64_t size = (static_cast<uint64_t>(sizeHigh) << 32u) | sizeLow;
			return FileInfo{
				.Type = type, .Size = type == FileType::File ? size : 0, .ModificationTime = ToNanoseconds(written)
			};
		}

		// FILE_FULL_DIR_INFO records are read in blocks of this size; ULONGLONG elements give the 8-byte alignment that
		// their LARGE_INTEGER fields need
		constexpr size_t DirectoryBlockBytes = size_t{ 64 } * 1024;

		// The attributes and reparse tag of the open handle; false with the last error set when they cannot be read
		bool GetAttributeTag(HANDLE handle, FILE_ATTRIBUTE_TAG_INFO& tag)
		{
			return ::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) != FALSE;
		}

		// A name-surrogate reparse point: a symbolic link or junction, which is never followed
		bool IsLink(const FILE_ATTRIBUTE_TAG_INFO& tag)
		{
			return (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
				&& IsReparseTagNameSurrogate(tag.ReparseTag) != 0;
		}

		bool IsDirectory(const FILE_ATTRIBUTE_TAG_INFO& tag)
		{
			return !IsLink(tag) && (tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		}

		// The entries of the directory open at directory (FILE_LIST_DIRECTORY access), read through the handle, so they
		// are the entries of the directory that was opened even when its path names something else meanwhile; path
		// names it in errors
		Result<std::vector<DirectoryEntry>> ListOpenedDirectory(HANDLE directory, std::string_view path)
		{
			std::vector<ULONGLONG> block(DirectoryBlockBytes / sizeof(ULONGLONG));
			const auto blockBytes = static_cast<DWORD>(block.size() * sizeof(ULONGLONG));
			std::vector<DirectoryEntry> entries;
			FILE_INFO_BY_HANDLE_CLASS informationClass = FileFullDirectoryRestartInfo;
			while (true)
			{
				if (::GetFileInformationByHandleEx(directory, informationClass, block.data(), blockBytes) == FALSE)
				{
					const DWORD error = ::GetLastError();
					// ERROR_FILE_NOT_FOUND at the start: an empty drive root, which lacks the "." and ".." entries that
					// every other directory lists
					if (error == ERROR_NO_MORE_FILES
						|| (error == ERROR_FILE_NOT_FOUND && informationClass == FileFullDirectoryRestartInfo))
						return entries;
					return MakePathError(ErrorCode::IOError, "list", path, Utils::GetWindowsErrorMessage(error));
				}
				informationClass = FileFullDirectoryInfo;
				const auto* bytes = reinterpret_cast<const std::byte*>(block.data());
				size_t offset = 0;
				while (true)
				{
					const auto* information = reinterpret_cast<const FILE_FULL_DIR_INFO*>(bytes + offset);
					const std::wstring_view name(information->FileName, information->FileNameLength / sizeof(wchar_t));
					if (name != L"." && name != L"..")
					{
						// EaSize holds a reparse point's reparse tag (MS-FSCC 2.4.17, FileFullDirectoryInformation)
						const DWORD reparseTag =
							(information->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ? information->EaSize : 0;
						// Both are 64-bit counts: 100 ns ticks since 1601 (a FILETIME's) and bytes
						const auto writeTicks = static_cast<uint64_t>(information->LastWriteTime.QuadPart);
						const auto size = static_cast<uint64_t>(information->EndOfFile.QuadPart);
						FILETIME written = {};
						written.dwLowDateTime = static_cast<DWORD>(writeTicks & 0xFFFFFFFFu);
						written.dwHighDateTime = static_cast<DWORD>(writeTicks >> 32u);
						const FileInfo info = MakeFileInfo(information->FileAttributes, reparseTag,
							static_cast<DWORD>(size >> 32u), static_cast<DWORD>(size & 0xFFFFFFFFu), written);
						entries.push_back(DirectoryEntry{ .Path = Utils::ToUTF8(name),
							.Type = info.Type,
							.Size = info.Size,
							.ModificationTime = info.ModificationTime });
					}
					if (information->NextEntryOffset == 0)
						break;
					offset += information->NextEntryOffset;
				}
			}
		}

		// An entry that RemoveTree or RemoveEntry opened for its removal
		struct RemovalHandle
		{
			ScopedHandle Handle;
			FILE_ATTRIBUTE_TAG_INFO Tag = {};
		};

		// Opens the entry at path for its removal, never following a link: DELETE access, so it is deleted by handle,
		// and FILE_WRITE_ATTRIBUTES to clear FILE_ATTRIBUTE_READONLY. A directory (asDirectory) is also opened for
		// listing and without FILE_SHARE_DELETE, so nobody renames it, or swaps it for a link, while RemoveTree works
		// below it. An entry whose kind differs from asDirectory is opened again as what it is. Sharing, access and
		// lock violations are retried.
		Result<RemovalHandle> OpenForRemoval(std::string_view path, bool asDirectory)
		{
			const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
			if (!widePath.IsOk())
				return widePath.GetError();
			for (int reopening = 0; reopening < 2; ++reopening)
			{
				const DWORD access = RemovalAccess | (asDirectory ? static_cast<DWORD>(FILE_LIST_DIRECTORY) : 0);
				const DWORD shareMode =
					asDirectory ? static_cast<DWORD>(FILE_SHARE_READ | FILE_SHARE_WRITE) : ReadShareMode;
				ScopedHandle handle(INVALID_HANDLE_VALUE);
				for (int attempt = 0;; ++attempt)
				{
					handle.Reset(::CreateFileW(widePath.GetValue().c_str(), access, shareMode, nullptr, OPEN_EXISTING,
						FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
					if (handle.IsValid())
						break;
					const DWORD error = ::GetLastError();
					if (attempt >= MaxRetries || !IsTransientError(error))
						return MakeWindowsError("remove", path, error);
					::Sleep(RetryDelayMs);
				}
				RemovalHandle opened{ .Handle = std::move(handle), .Tag = {} };
				if (!GetAttributeTag(opened.Handle.Get(), opened.Tag))
					return MakeWindowsError("read the metadata of", path, ::GetLastError());
				if (IsDirectory(opened.Tag) == asDirectory)
					return opened;
				asDirectory = !asDirectory;
			}
			return MakePathError(ErrorCode::IOError, "remove", path, "another process keeps replacing it");
		}

		// Opens the entry at path for RemoveEntry with access and reads its attribute tag, never retrying: the entry
		// itself, whatever it is (FILE_FLAG_BACKUP_SEMANTICS opens a directory too), never a link's target, shared for
		// reading, writing and deletion, so only a holder that does not share deletion refuses the open. nativePath is
		// the "\\?\" form of path, which names the entry in errors.
		Result<RemovalHandle> OpenEntryForRemoval(const std::wstring& nativePath, std::string_view path, DWORD access)
		{
			ScopedHandle handle(::CreateFileW(nativePath.c_str(), access, ReadShareMode, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
			if (!handle.IsValid())
				return MakeWindowsError("remove", path, ::GetLastError());
			RemovalHandle opened{ .Handle = std::move(handle), .Tag = {} };
			if (!GetAttributeTag(opened.Handle.Get(), opened.Tag))
				return MakeWindowsError("read the metadata of", path, ::GetLastError());
			return opened;
		}

		// What DeleteWithPosixSemantics did
		struct PosixDeletion
		{
			DWORD LastError = ERROR_SUCCESS; // ERROR_SUCCESS once the entry is marked for deletion
			bool IsRefused = false;          // Refused as IsPosixSemanticsRefusal lists, so nothing changed
		};

		// Marks the entry open at entry for deletion with POSIX semantics (FileDispositionInfoEx with
		// FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS). Unlike FileDispositionInfo, which
		// leaves the entry in its directory until its last handle closes, it takes the name out of the directory as
		// soon as this handle closes, also while other handles hold the file open, provided they share deletion, as
		// every Onyx reader does, and those handles keep reading the file until they close, as after a POSIX unlink
		// (FILE_DISPOSITION_INFORMATION_EX), so the directory can be removed next. A volume without POSIX semantics,
		// such as FAT32, its driver or the OS refuses the call as IsPosixSemanticsRefusal lists.
		PosixDeletion DeleteWithPosixSemantics(HANDLE entry)
		{
			FILE_DISPOSITION_INFO_EX disposition = {};
			disposition.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS;
			if (::SetFileInformationByHandle(entry, FileDispositionInfoEx, &disposition, sizeof(disposition)) != FALSE)
				return PosixDeletion{};
			const DWORD error = ::GetLastError();
			return PosixDeletion{ .LastError = error, .IsRefused = IsPosixSemanticsRefusal(error) };
		}

		// Marks the entry open at entry for deletion as volumes without POSIX semantics delete (FileDispositionInfo):
		// it leaves its directory only when its last handle closes, so a file that a reader holds open stays there,
		// pending deletion, and keeps its directory from being removed until the reader closes it (KI-2.4-4).
		// ERROR_SUCCESS or the error.
		DWORD DeleteWithLegacySemantics(HANDLE entry)
		{
			// Its one member, DeleteFile, shares its name with a Win32 A/W macro (Arch D62)
			FILE_DISPOSITION_INFO disposition = { TRUE };
			if (::SetFileInformationByHandle(entry, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE)
				return ERROR_SUCCESS;
			return ::GetLastError();
		}

		// Runs attempt, which returns ERROR_SUCCESS or its error, again 50 ms later while it fails with a sharing,
		// access or lock violation or, for a directory (isDirectory), because the directory is not empty yet
		// (delete-pending entries that a scanner holds), at most retries more times, and returns its last result
		template<typename Attempt>
		DWORD RetryDeletion(bool isDirectory, int retries, const Attempt& attempt)
		{
			for (int retry = 0;; ++retry)
			{
				const DWORD error = attempt();
				const bool isRetryable = IsTransientError(error) || (isDirectory && error == ERROR_DIR_NOT_EMPTY);
				if (error == ERROR_SUCCESS || retry >= retries || !isRetryable)
					return error;
				::Sleep(RetryDelayMs);
			}
		}

		// Deletes the entry open at removal, a link itself and never its target, a read-only entry too once
		// FILE_ATTRIBUTE_READONLY is cleared through the handle, which needs FILE_WRITE_ATTRIBUTES for that, as POSIX
		// allows: with POSIX semantics, so its name leaves the directory as soon as the handle closes, even while
		// readers hold the file (Design/Core.md §3.1), or, only where they are refused (IsPosixSemanticsRefusal), with
		// FileDispositionInfo (KI-2.4-4). Sharing, access and lock violations, and a directory that is not empty yet,
		// are retried at most retries times in either form: MaxRetries for RemoveTree, none for RemoveEntry.
		Result<void> DeleteByHandle(const RemovalHandle& removal, std::string_view path, int retries)
		{
			if ((removal.Tag.FileAttributes & FILE_ATTRIBUTE_READONLY) != 0)
			{
				// Zero times leave them unchanged; the attributes that cannot be set are left out
				FILE_BASIC_INFO basic = {};
				basic.FileAttributes = removal.Tag.FileAttributes
					& ~static_cast<DWORD>(
						FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT);
				if (basic.FileAttributes == 0)
					basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
				// A failure shows in the deletion, which reports it
				static_cast<void>(
					::SetFileInformationByHandle(removal.Handle.Get(), FileBasicInfo, &basic, sizeof(basic)));
			}
			const bool isDirectory = IsDirectory(removal.Tag);
			// With POSIX semantics, so that a reader holding a file keeps neither its name nor its directory
			// (Design/Core.md §3.1)
			bool isPosixDeletionRefused = false;
			DWORD error = RetryDeletion(isDirectory, retries, [&]() {
				const PosixDeletion outcome = DeleteWithPosixSemantics(removal.Handle.Get());
				isPosixDeletionRefused = outcome.IsRefused;
				return outcome.LastError;
			});
			if (isPosixDeletionRefused)
			{
				// FileDispositionInfo, the fallback where POSIX semantics are refused, leaves a file that another
				// handle holds open in its directory until that handle closes (KI-2.4-4)
				error = RetryDeletion(
					isDirectory, retries, [&]() { return DeleteWithLegacySemantics(removal.Handle.Get()); });
			}
			if (error == ERROR_SUCCESS)
				return {};
			return MakeWindowsError("remove", path, error);
		}

		// One directory of RemoveTree that is being emptied, held open until it is deleted
		struct RemovalLevel
		{
			RemovalHandle Directory;
			std::string Path = {};
			std::vector<DirectoryEntry> Entries = {};
			size_t Next = 0; // The next entry of Entries to remove
			bool IsListed = false;
		};

		// The reparse tag of the reparse point at path, which FindFirstFileExW reports in dwReserved0. A tag that
		// cannot be read counts as a symbolic link's, so an unknown link is never followed.
		DWORD GetReparseTag(const std::wstring& path)
		{
			WIN32_FIND_DATAW data = {};
			const ScopedSearch search(
				::FindFirstFileExW(path.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0));
			return search.Get() == INVALID_HANDLE_VALUE ? IO_REPARSE_TAG_SYMLINK : data.dwReserved0;
		}

		// Runs attempt, which returns ERROR_SUCCESS or its error, again 50 ms later while it fails with a sharing,
		// access or lock violation, at most MaxRetries more times (Design/Core.md §3.1), and returns its last result
		template<typename Attempt>
		DWORD RetryTransientErrors(const Attempt& attempt)
		{
			for (int retry = 0;; ++retry)
			{
				const DWORD error = attempt();
				if (error == ERROR_SUCCESS || retry >= MaxRetries || !IsTransientError(error))
					return error;
				::Sleep(RetryDelayMs);
			}
		}

		// What RenameWithPosixSemantics did
		struct PosixRename
		{
			DWORD LastError = ERROR_SUCCESS; // ERROR_SUCCESS once the entry has its new name
			bool IsRefused = false;          // Refused as IsPosixSemanticsRefusal lists, so nothing changed
		};

		// Renames the entry at from to to by handle, replacing a file at to (FileRenameInfoEx with
		// FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS). Unlike MoveFileExW it also replaces a
		// file that other handles hold open, provided they share deletion, as every Onyx reader does, and those handles
		// keep reading the replaced file, as after a POSIX rename (FILE_RENAME_INFORMATION). The handle opens the entry
		// itself, never a link's target, with the DELETE access that a rename needs, and writes through, which makes
		// NTFS flush the rename before the call returns (CreateFileW, Caching Behavior), as MOVEFILE_WRITE_THROUGH
		// does. A volume without POSIX semantics, such as FAT32, its driver or the OS refuses the call as
		// IsPosixSemanticsRefusal lists.
		PosixRename RenameWithPosixSemantics(const std::wstring& from, const std::wstring& to)
		{
			const ScopedHandle source(::CreateFileW(from.c_str(), DELETE, ReadShareMode, nullptr, OPEN_EXISTING,
				FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
			if (!source.IsValid())
				return PosixRename{ .LastError = ::GetLastError(), .IsRefused = false };

			// FILE_RENAME_INFO ends in FileName, FileNameLength bytes long without the terminating null that follows
			// them. The buffer holds sizeof(FILE_RENAME_INFO), whose FileName[1] leaves room for that null, plus the
			// name's bytes (FILE_RENAME_INFORMATION's size rule), in zeroed ULONGLONG elements, which align it for its
			// HANDLE; the header and the name are copied into it as bytes.
			const size_t nameBytes = to.size() * sizeof(wchar_t);
			const size_t informationBytes = sizeof(FILE_RENAME_INFO) + nameBytes;
			std::vector<ULONGLONG> information((informationBytes + sizeof(ULONGLONG) - 1) / sizeof(ULONGLONG));
			FILE_RENAME_INFO header = {};
			header.Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
			header.RootDirectory = nullptr;
			header.FileNameLength = static_cast<DWORD>(nameBytes);
			auto* bytes = reinterpret_cast<std::byte*>(information.data());
			std::memcpy(bytes, &header, offsetof(FILE_RENAME_INFO, FileName));
			std::memcpy(bytes + offsetof(FILE_RENAME_INFO, FileName), to.data(), nameBytes);
			if (::SetFileInformationByHandle(
					source.Get(), FileRenameInfoEx, information.data(), static_cast<DWORD>(informationBytes))
				!= FALSE)
				return PosixRename{};
			const DWORD error = ::GetLastError();
			return PosixRename{ .LastError = error, .IsRefused = IsPosixSemanticsRefusal(error) };
		}

	}

	std::string ToGenericPath(std::string_view path)
	{
		std::string generic(path);
		std::replace(generic.begin(), generic.end(), '\\', '/');
		return generic;
	}

	bool IsAbsolutePath(std::string_view path)
	{
		const auto isSeparator = [](char character) { return character == '/' || character == '\\'; };
		const bool isDriveLetter = path.size() >= 3 && Utils::IsASCIILetter(path[0]) && path[1] == ':';
		if (isDriveLetter && isSeparator(path[2]))
			return true;
		return path.size() >= 2 && isSeparator(path[0]) && isSeparator(path[1]);
	}

	Result<OpenedFile> OpenForReading(std::string_view path, bool followSymlink)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		const wchar_t* nativePath = widePath.GetValue().c_str();

		const DWORD flags = FILE_ATTRIBUTE_NORMAL | (followSymlink ? 0 : FILE_FLAG_OPEN_REPARSE_POINT);
		ScopedHandle file(
			::CreateFileW(nativePath, GENERIC_READ, ReadShareMode, nullptr, OPEN_EXISTING, flags, nullptr));
		if (!file.IsValid())
		{
			const DWORD error = ::GetLastError();
			// Without FILE_FLAG_BACKUP_SEMANTICS CreateFileW refuses a directory with ERROR_ACCESS_DENIED
			const DWORD attributes = ::GetFileAttributesW(nativePath);
			if (error == ERROR_ACCESS_DENIED && attributes != INVALID_FILE_ATTRIBUTES
				&& (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				return MakePathError(ErrorCode::IOError, "open", path, "it is a directory");
			return MakeWindowsError("open", path, error);
		}

		if (!followSymlink)
		{
			FILE_ATTRIBUTE_TAG_INFO tag = {};
			if (::GetFileInformationByHandleEx(file.Get(), FileAttributeTagInfo, &tag, sizeof(tag)) == 0)
				return MakeWindowsError("read the metadata of", path, ::GetLastError());
			if ((tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
			{
				if (IsReparseTagNameSurrogate(tag.ReparseTag) != 0)
					return MakePathError(
						ErrorCode::IOError, "open", path, "it is a symbolic link, which is never followed");
				// Another reparse point (a deduplicated or cloud file) holds a regular file: open what it holds
				file.Reset(::CreateFileW(
					nativePath, GENERIC_READ, ReadShareMode, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
				if (!file.IsValid())
					return MakeWindowsError("open", path, ::GetLastError());
			}
		}

		if (::GetFileType(file.Get()) != FILE_TYPE_DISK)
			return MakePathError(ErrorCode::IOError, "open", path, "it is not a regular file");
		LARGE_INTEGER size = {};
		if (::GetFileSizeEx(file.Get(), &size) == 0)
			return MakeWindowsError("read the size of", path, ::GetLastError());
		return OpenedFile{ .Handle = reinterpret_cast<NativeHandle>(file.Release()),
			.Size = static_cast<uint64_t>(size.QuadPart) };
	}

	Result<size_t> ReadAt(NativeHandle file, uint64_t offset, std::span<std::byte> destination, std::string_view path)
	{
		if (destination.empty())
			return size_t{ 0 };
		// ReadFile with an OVERLAPPED offset on a synchronous handle is a positional read, so threads never share a
		// file position
		OVERLAPPED overlapped = {};
		overlapped.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFu);
		overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32u);
		const auto count = static_cast<DWORD>(std::min(destination.size(), MaxTransferBytes));
		DWORD bytesRead = 0;
		if (::ReadFile(ToHandle(file), destination.data(), count, &bytesRead, &overlapped) == 0)
		{
			const DWORD error = ::GetLastError();
			if (error == ERROR_HANDLE_EOF)
				return size_t{ 0 };
			return MakePathError(ErrorCode::IOError, "read", path, Utils::GetWindowsErrorMessage(error));
		}
		return static_cast<size_t>(bytesRead);
	}

	Result<NativeHandle> CreateNewFile(std::string_view path, FilePermissions permissions)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();

		// Default and Executable take the ACL that the directory passes on; OwnerOnly gets its own protected DACL
		SECURITY_ATTRIBUTES attributes = {};
		attributes.nLength = sizeof(attributes);
		attributes.bInheritHandle = FALSE;
		PSECURITY_DESCRIPTOR descriptor = nullptr;
		if (permissions == FilePermissions::OwnerOnly)
		{
			if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(
					OwnerOnlySecurityDescriptor, SDDL_REVISION_1, &descriptor, nullptr)
				== 0)
			{
				return MakePathError(ErrorCode::IOError, "create", path,
					fmt::format(
						"its owner-only DACL cannot be built: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
			}
			attributes.lpSecurityDescriptor = descriptor;
		}
		const HANDLE file = ::CreateFileW(widePath.GetValue().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &attributes,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		const DWORD error = ::GetLastError();
		if (descriptor != nullptr)
			::LocalFree(descriptor);
		if (file == INVALID_HANDLE_VALUE)
		{
			const bool exists = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
			return MakePathError(exists ? ErrorCode::Conflict : ErrorCode::IOError, "create", path,
				Utils::GetWindowsErrorMessage(error));
		}
		return reinterpret_cast<NativeHandle>(file);
	}

	Result<void> WriteAll(NativeHandle file, std::span<const std::byte> data, std::string_view path)
	{
		size_t written = 0;
		while (written < data.size())
		{
			const auto count = static_cast<DWORD>(std::min(data.size() - written, MaxTransferBytes));
			DWORD bytesWritten = 0;
			if (::WriteFile(ToHandle(file), data.data() + written, count, &bytesWritten, nullptr) == 0)
				return MakePathError(
					ErrorCode::IOError, "write", path, Utils::GetWindowsErrorMessage(::GetLastError()));
			if (bytesWritten == 0)
				return MakePathError(ErrorCode::IOError, "write", path, "the device accepted no bytes");
			written += bytesWritten;
		}
		return {};
	}

	Result<void> Flush(NativeHandle file, std::string_view path)
	{
		if (::FlushFileBuffers(ToHandle(file)) == 0)
			return MakePathError(ErrorCode::IOError, "flush", path, Utils::GetWindowsErrorMessage(::GetLastError()));
		return {};
	}

	void Close(NativeHandle file)
	{
		if (file != InvalidHandle)
			::CloseHandle(ToHandle(file));
	}

	Result<void> Rename(std::string_view from, std::string_view to, bool replace)
	{
		const Result<std::wstring> source = Utils::ToExtendedPath(from);
		if (!source.IsOk())
			return source.GetError();
		const Result<std::wstring> target = Utils::ToExtendedPath(to);
		if (!target.IsOk())
			return target.GetError();
		const std::wstring& sourcePath = source.GetValue();
		const std::wstring& targetPath = target.GetValue();

		// Only a file, or a file link, replaces: a directory, and a directory link, which is one, needs its target
		// absent like any directory
		const DWORD attributes = ::GetFileAttributesW(sourcePath.c_str());
		const bool isReplacing =
			replace && (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0);
		DWORD error = ERROR_SUCCESS;
		bool isPosixRenameRefused = false;
		if (isReplacing)
		{
			// With POSIX semantics, so that a reader holding the target keeps the old file (Design/Core.md §3.1)
			error = RetryTransientErrors([&]() {
				const PosixRename outcome = RenameWithPosixSemantics(sourcePath, targetPath);
				isPosixRenameRefused = outcome.IsRefused;
				return outcome.LastError;
			});
		}
		if (!isReplacing || isPosixRenameRefused)
		{
			// MOVEFILE_WRITE_THROUGH returns once the rename is on the disk. MOVEFILE_REPLACE_EXISTING, the fallback of
			// volumes without POSIX semantics, cannot replace a file that another handle holds open (KI-2.4-4).
			DWORD flags = MOVEFILE_WRITE_THROUGH;
			if (isReplacing)
				flags |= MOVEFILE_REPLACE_EXISTING;
			error = RetryTransientErrors([&]() -> DWORD {
				if (::MoveFileExW(sourcePath.c_str(), targetPath.c_str(), flags) != FALSE)
					return ERROR_SUCCESS;
				return ::GetLastError();
			});
		}
		if (error == ERROR_SUCCESS)
			return {};
		const bool isSourceMissing =
			IsNotFoundError(error) && ::GetFileAttributesW(sourcePath.c_str()) == INVALID_FILE_ATTRIBUTES;
		return Error{ .Code = isSourceMissing ? ErrorCode::NotFound : ErrorCode::IOError,
			.Message = fmt::format(
				"Cannot rename {} to {}: {}", QuotePath(from), QuotePath(to), Utils::GetWindowsErrorMessage(error)) };
	}

	Result<void> SyncDirectory([[maybe_unused]] std::string_view directory)
	{
		// The rename wrote through already: on a handle with FILE_FLAG_WRITE_THROUGH, or with MOVEFILE_WRITE_THROUGH
		return {};
	}

	Result<FileInfo> GetInfo(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		// GetFileAttributesExW reports a link itself, never its target
		WIN32_FILE_ATTRIBUTE_DATA data = {};
		if (::GetFileAttributesExW(widePath.GetValue().c_str(), GetFileExInfoStandard, &data) == 0)
			return MakeWindowsError("read the metadata of", path, ::GetLastError());
		const DWORD reparseTag =
			(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ? GetReparseTag(widePath.GetValue()) : 0;
		return MakeFileInfo(
			data.dwFileAttributes, reparseTag, data.nFileSizeHigh, data.nFileSizeLow, data.ftLastWriteTime);
	}

	Result<NativeHandle> OpenDirectory(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		// FILE_FLAG_BACKUP_SEMANTICS opens a directory, following a link at path
		ScopedHandle directory(::CreateFileW(widePath.GetValue().c_str(), ListDirectoryAccess, ReadShareMode, nullptr,
			OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
		if (!directory.IsValid())
			return MakeWindowsError("list", path, ::GetLastError());

		FILE_ATTRIBUTE_TAG_INFO tag = {};
		if (!GetAttributeTag(directory.Get(), tag))
			return MakeWindowsError("read the metadata of", path, ::GetLastError());
		if (IsLink(tag))
			return MakePathError(ErrorCode::NotFound, "list", path, "it is a symbolic link, which is not followed");
		if ((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
			return MakePathError(ErrorCode::IOError, "list", path, "it is not a directory");
		return reinterpret_cast<NativeHandle>(directory.Release());
	}

	Result<NativeHandle> OpenSubdirectory(
		[[maybe_unused]] NativeHandle parent, [[maybe_unused]] std::string_view name, std::string_view path)
	{
		// Win32 opens nothing relative to a handle, so path is opened: FILE_FLAG_OPEN_REPARSE_POINT keeps a link at
		// name itself from being followed, not one that replaced a directory above it after the listing entered that
		// directory (KI-2.4-6)
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		const wchar_t* nativePath = widePath.GetValue().c_str();
		ScopedHandle directory(::CreateFileW(nativePath, ListDirectoryAccess, ReadShareMode, nullptr, OPEN_EXISTING,
			FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
		if (!directory.IsValid())
			return MakeWindowsError("list", path, ::GetLastError());

		FILE_ATTRIBUTE_TAG_INFO tag = {};
		if (!GetAttributeTag(directory.Get(), tag))
			return MakeWindowsError("read the metadata of", path, ::GetLastError());
		// A link, or another entry that is no directory, replaced the directory since it was listed
		if (!IsDirectory(tag))
			return MakePathError(ErrorCode::NotFound, "list", path, "it is no longer a directory");
		if ((tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
		{
			// Another reparse point (a cloud or deduplicated directory) holds a directory: list what it holds
			directory.Reset(::CreateFileW(nativePath, ListDirectoryAccess, ReadShareMode, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS, nullptr));
			if (!directory.IsValid())
				return MakeWindowsError("list", path, ::GetLastError());
		}
		return reinterpret_cast<NativeHandle>(directory.Release());
	}

	Result<std::vector<DirectoryEntry>> ReadOpenedDirectory(NativeHandle directory, std::string_view path)
	{
		return ListOpenedDirectory(ToHandle(directory), path);
	}

	Result<DirectoryCreation> MakeDirectory(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		if (::CreateDirectoryW(widePath.GetValue().c_str(), nullptr) != 0)
			return DirectoryCreation::Created;
		const DWORD error = ::GetLastError();
		if (error == ERROR_PATH_NOT_FOUND)
			return DirectoryCreation::ParentMissing;
		// ERROR_ALREADY_EXISTS, but also ERROR_ACCESS_DENIED for a drive root: what is there decides
		const DWORD attributes = ::GetFileAttributesW(widePath.GetValue().c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES)
		{
			if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				return DirectoryCreation::Exists;
			return MakePathError(
				ErrorCode::IOError, "create the directory", path, "an entry that is not a directory is there");
		}
		return MakePathError(ErrorCode::IOError, "create the directory", path, Utils::GetWindowsErrorMessage(error));
	}

	Result<void> RemoveEntry(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		// Without FILE_WRITE_ATTRIBUTES, which only clearing FILE_ATTRIBUTE_READONLY needs: an ACL can grant deletion
		// without it (FILE_DELETE_CHILD on the parent grants DELETE alone), and Remove never needed it for an entry
		// that is not read-only. Remove retries nothing (Design/Core.md §3.1); a handle closes on return, which takes
		// the name.
		const Result<RemovalHandle> entry = OpenEntryForRemoval(widePath.GetValue(), path, DeletionAccess);
		if (!entry.IsOk())
			return entry.GetError();
		if ((entry.GetValue().Tag.FileAttributes & FILE_ATTRIBUTE_READONLY) == 0)
			return DeleteByHandle(entry.GetValue(), path, 0);
		// A read-only entry is opened again with FILE_WRITE_ATTRIBUTES, through which DeleteByHandle clears the
		// attribute. Where the ACL withholds it, that open fails with the access error that deleting the read-only
		// entry gives, as when Remove failed to clear the attribute by path.
		const Result<RemovalHandle> writable = OpenEntryForRemoval(widePath.GetValue(), path, RemovalAccess);
		if (!writable.IsOk())
			return writable.GetError();
		return DeleteByHandle(writable.GetValue(), path, 0);
	}

	Result<void> RemoveTree(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		const DWORD attributes = ::GetFileAttributesW(widePath.GetValue().c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES)
			return MakeWindowsError("remove", path, ::GetLastError());
		Result<RemovalHandle> root = OpenForRemoval(
			path, (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0);
		if (!root.IsOk())
			return root.GetError();
		if (!IsDirectory(root.GetValue().Tag))
			return DeleteByHandle(root.GetValue(), path, MaxRetries);

		std::vector<RemovalLevel> levels;
		levels.push_back(RemovalLevel{ .Directory = std::move(root).GetValue(), .Path = std::string(path) });
		while (!levels.empty())
		{
			RemovalLevel& level = levels.back();
			if (!level.IsListed)
			{
				Result<std::vector<DirectoryEntry>> entries =
					ListOpenedDirectory(level.Directory.Handle.Get(), level.Path);
				if (!entries.IsOk())
					return entries.GetError();
				level.Entries = std::move(entries).GetValue();
				level.IsListed = true;
				RunTreeWalkHook(level.Path);
				continue;
			}
			if (level.Next < level.Entries.size())
			{
				const DirectoryEntry& entry = level.Entries[level.Next++];
				// The path resolves through the directories that levels holds open, which nobody can rename meanwhile
				const std::string entryPath = JoinPath(level.Path, entry.Path);
				Result<RemovalHandle> child = OpenForRemoval(entryPath, entry.Type == FileType::Directory);
				if (!child.IsOk())
				{
					// Removed since the listing
					if (child.GetError().Code == ErrorCode::NotFound)
						continue;
					return child.GetError();
				}
				if (IsDirectory(child.GetValue().Tag))
				{
					RemovalLevel next{ .Directory = std::move(child).GetValue(), .Path = entryPath };
					levels.push_back(std::move(next));
					continue;
				}
				// The handle closes here, which takes the entry's name out of the directory
				OX_TRY(DeleteByHandle(child.GetValue(), entryPath, MaxRetries));
				continue;
			}
			// Every entry is gone: the directory goes when levels releases its handle
			OX_TRY(DeleteByHandle(level.Directory, level.Path, MaxRetries));
			levels.pop_back();
		}
		return {};
	}

	Result<std::string> MakeAbsolute(std::string_view path)
	{
		// ToExtendedPath resolves "." and ".." segments as text and a path without a root ("x", "\x", "C:x") against
		// the working directory, while an input already in the "\\?\" or "\\.\" form keeps its segments as the call
		// receives them (Windows takes a "\\?\" path literally and normalizes a "\\.\" path itself)
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		std::string absolute = Utils::ToUTF8Path(widePath.GetValue());
		// A trailing separator goes, except the root's ("C:/")
		while (absolute.size() > 1 && absolute.back() == '/' && GetParentPath(absolute) != absolute)
			absolute.pop_back();
		return absolute;
	}

#ifndef OX_DIST
	Result<std::string> MakeAbsoluteForResolution(std::string_view path)
	{
		// Exactly the "\\?\" path that every Windows call receives, in '/' form, unlike MakeAbsolute, which trims it:
		// ToExtendedPath drops the trailing separator of a drive or share path as text, so the call acts on a link at
		// the last segment itself ("C:/x/Link/" is "C:/x/Link"), and keeps one only after a root ("C:/",
		// "//server/share/") and in an input that already has the "\\?\" or "\\.\" form
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		return Utils::ToUTF8Path(widePath.GetValue());
	}

	Result<std::string> ResolveExistingPath(std::string_view path)
	{
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		// FILE_FLAG_BACKUP_SEMANTICS opens a directory too, and without FILE_FLAG_OPEN_REPARSE_POINT every link is
		// followed; reading attributes is all that the final path needs
		const ScopedHandle entry(::CreateFileW(widePath.GetValue().c_str(), FILE_READ_ATTRIBUTES, ReadShareMode,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
		if (!entry.IsValid())
			return MakeWindowsError("resolve", path, ::GetLastError());
		// The length without the terminator on success, else the buffer size that the path needs with it
		std::wstring finalPath(MAX_PATH, L'\0');
		for (;;)
		{
			const DWORD length = ::GetFinalPathNameByHandleW(entry.Get(), finalPath.data(),
				static_cast<DWORD>(finalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
			// A volume without a drive letter has no DOS path; never NotFound, so the guard does not step past it
			if (length == 0)
			{
				return MakePathError(
					ErrorCode::IOError, "resolve", path, Utils::GetWindowsErrorMessage(::GetLastError()));
			}
			if (length < finalPath.size())
			{
				finalPath.resize(length);
				return Utils::ToUTF8Path(finalPath);
			}
			finalPath.resize(length);
		}
	}
#endif

}
