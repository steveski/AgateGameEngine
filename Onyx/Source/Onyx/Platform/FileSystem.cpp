#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the file system. Every operation that returns a Result reports Unsupported, and the others return the neutral values
// FileSystem.h names.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its path
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform file system is a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	struct AtomicFileWriter::Implementation
	{};

	struct File::Implementation
	{};

	namespace FileSystem {

		Result<Buffer> ReadFile(std::string_view path, uint64_t)
		{
			return MakeStubError(fmt::format("FileSystem::ReadFile(\"{}\")", path));
		}

		Result<void> WriteFileAtomic(std::string_view path, std::span<const std::byte>, FilePermissions)
		{
			return MakeStubError(fmt::format("FileSystem::WriteFileAtomic(\"{}\")", path));
		}

		Result<std::vector<DirectoryEntry>> ListDirectory(std::string_view path, bool)
		{
			return MakeStubError(fmt::format("FileSystem::ListDirectory(\"{}\")", path));
		}

		Result<FileInfo> GetInfo(std::string_view path)
		{
			return MakeStubError(fmt::format("FileSystem::GetInfo(\"{}\")", path));
		}

		bool Exists(std::string_view)
		{
			return false;
		}

		Result<void> CreateDirectories(std::string_view path)
		{
			return MakeStubError(fmt::format("FileSystem::CreateDirectories(\"{}\")", path));
		}

		Result<void> Remove(std::string_view path)
		{
			return MakeStubError(fmt::format("FileSystem::Remove(\"{}\")", path));
		}

		Result<void> RemoveAll(std::string_view path)
		{
			return MakeStubError(fmt::format("FileSystem::RemoveAll(\"{}\")", path));
		}

		Result<void> Move(std::string_view from, std::string_view to)
		{
			return MakeStubError(fmt::format("FileSystem::Move(\"{}\", \"{}\")", from, to));
		}

		Result<void> Copy(std::string_view from, std::string_view to, FilePermissions)
		{
			return MakeStubError(fmt::format("FileSystem::Copy(\"{}\", \"{}\")", from, to));
		}

		Result<std::string> MakeAbsolute(std::string_view path)
		{
			return MakeStubError(fmt::format("FileSystem::MakeAbsolute(\"{}\")", path));
		}

	}

	std::string JoinPath(std::string_view, std::string_view)
	{
		return {};
	}

	std::string_view GetParentPath(std::string_view)
	{
		return {};
	}

	std::string_view GetFileName(std::string_view)
	{
		return {};
	}

	std::string_view GetExtension(std::string_view)
	{
		return {};
	}

	std::string_view GetStem(std::string_view)
	{
		return {};
	}

	Result<Scope<AtomicFileWriter>> AtomicFileWriter::Create(std::string_view path, FilePermissions)
	{
		return MakeStubError(fmt::format("AtomicFileWriter::Create(\"{}\")", path));
	}

	AtomicFileWriter::~AtomicFileWriter() = default;

	Result<void> AtomicFileWriter::Write(std::span<const std::byte>)
	{
		return MakeStubError(fmt::format("AtomicFileWriter::Write(\"{}\")", m_Path));
	}

	Result<void> AtomicFileWriter::Commit()
	{
		return MakeStubError(fmt::format("AtomicFileWriter::Commit(\"{}\")", m_Path));
	}

	AtomicFileWriter::AtomicFileWriter() = default;

	Result<Scope<File>> File::OpenRead(std::string_view path)
	{
		return MakeStubError(fmt::format("File::OpenRead(\"{}\")", path));
	}

	File::~File() = default;

	Result<size_t> File::ReadAt(uint64_t, std::span<std::byte>) const
	{
		return MakeStubError(fmt::format("File::ReadAt(\"{}\")", m_Path));
	}

	File::File() = default;

	Result<void> ProjectPathSet::Insert(std::string_view path)
	{
		return MakeStubError(fmt::format("ProjectPathSet::Insert(\"{}\")", path));
	}

	bool ProjectPathSet::Contains(std::string_view) const
	{
		return false;
	}

	std::optional<std::string_view> ProjectPathSet::FindEquivalent(std::string_view) const
	{
		return std::nullopt;
	}

	Result<void> ValidateProjectPath(std::string_view path)
	{
		return MakeStubError(fmt::format("ValidateProjectPath(\"{}\")", path));
	}

	Result<void> ValidateProjectPath(std::string_view path, const ProjectPathSet&)
	{
		return MakeStubError(fmt::format("ValidateProjectPath(\"{}\")", path));
	}

#ifndef OX_DIST
	namespace Detail {

		void SetAtomicWriteFaultHook(AtomicWriteFaultHook)
		{}

	}
#endif

}
