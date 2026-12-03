#include "oxpch.h"

#include "Support/TempDirectory.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Testing {

	namespace {

		// The longest <test> part of a directory name; TestOutput paths stay short for Windows (Testing.md §16)
		constexpr size_t MaxNameLength = 48;
		// Directory numbers tried before the constructor gives up
		constexpr uint32_t MaxCreationAttempts = 1000;

		// The <test> part of a directory name: ASCII letters and digits kept, every other run of characters one '_',
		// none at either end
		std::string MakeDirectoryName(std::string_view testName)
		{
			std::string name;
			bool pendingSeparator = false;
			for (const char character : testName)
			{
				const bool isAlphanumeric = (character >= 'a' && character <= 'z')
					|| (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9');
				if (!isAlphanumeric)
				{
					pendingSeparator = !name.empty();
					continue;
				}
				if (name.size() + (pendingSeparator ? 2 : 1) > MaxNameLength)
					break;
				if (pendingSeparator)
					name += '_';
				name += character;
				pendingSeparator = false;
			}
			return name.empty() ? std::string("Test") : name;
		}

		// Directory numbers count up per process, so one test's directories never collide
		uint32_t NextDirectoryNumber()
		{
			static uint32_t s_LastNumber = 0;
			return ++s_LastNumber;
		}

		Error MakeLinkError(std::string_view path)
		{
			return Error{ .Code = ErrorCode::PathOutsideProject,
				.Message = fmt::format("{} is a symbolic link, which TempDirectory::CopyFrom never follows", path) };
		}

		Error MakeTypeError(std::string_view path)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format(
					"{} is neither a file nor a directory, so TempDirectory::CopyFrom cannot copy it", path) };
		}

		// Copies the file source to target, creating target's missing parent directories
		Result<void> CopyRegularFile(std::string_view source, std::string_view target)
		{
			OX_TRY(FileSystem::CreateDirectories(GetParentPath(target)));
			return FileSystem::Copy(source, target);
		}

		// Copies the contents of the directory source into the directory target
		Result<void> CopyDirectoryContents(std::string_view source, std::string_view target)
		{
			OX_TRY(FileSystem::CreateDirectories(target));
			Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(source, true);
			if (!entries.IsOk())
				return entries.GetError();
			for (const DirectoryEntry& entry : entries.GetValue())
			{
				const std::string from = JoinPath(source, entry.Path);
				const std::string to = JoinPath(target, entry.Path);
				if (entry.Type == FileType::Directory)
					OX_TRY(FileSystem::CreateDirectories(to));
				else if (entry.Type == FileType::File)
					OX_TRY(CopyRegularFile(from, to));
				else if (entry.Type == FileType::Symlink)
					return MakeLinkError(from);
				else
					return MakeTypeError(from);
			}
			return {};
		}

	}

	TempDirectory::TempDirectory()
		: m_UncaughtExceptions(std::uncaught_exceptions())
	{
		const std::string parent = JoinPath(GetTestOutputDirectory(), "Temp");
		const std::string name = MakeDirectoryName(Detail::GetCurrentTestName());
		const uint32_t processID = GetCurrentProcessID();
		for (uint32_t attempt = 0; attempt < MaxCreationAttempts; ++attempt)
		{
			std::string candidate = JoinPath(parent, fmt::format("{}-{}-{}", name, processID, NextDirectoryNumber()));
			// A directory of an earlier process with the same ID, kept after a failure
			if (FileSystem::Exists(candidate))
				continue;
			const Result<void> created = FileSystem::CreateDirectories(candidate);
			if (!created.IsOk())
			{
				throw std::runtime_error(
					fmt::format("TempDirectory cannot create {}: {}", candidate, created.GetError().ToString()));
			}
			m_Path = std::move(candidate);
			return;
		}
		throw std::runtime_error(fmt::format("TempDirectory found no free name for {}-{}-<n> in {} after {} attempts",
			name, processID, parent, MaxCreationAttempts));
	}

	TempDirectory::~TempDirectory()
	{
		try
		{
			if (std::uncaught_exceptions() > m_UncaughtExceptions || Detail::HasCurrentTestFailed())
			{
				const std::string line =
					fmt::format("[Onyx] Kept the temporary directory of the failing test: {}\n", m_Path);
				std::fputs(line.c_str(), stderr);
				return;
			}
			const Result<void> removed = FileSystem::RemoveAll(m_Path);
			if (!removed.IsOk())
			{
				Detail::ReportFailure(
					fmt::format("TempDirectory cannot remove {}: {}", m_Path, removed.GetError().ToString()));
			}
		}
		catch (const std::exception& exception)
		{
			Detail::ReportFailure(exception.what());
		}
		catch (...)
		{
			Detail::ReportFailure("TempDirectory could not clean up its directory");
		}
	}

	Result<void> TempDirectory::CopyFrom(std::string_view repositoryPath, std::string_view destination)
	{
		OX_TRY(ValidateProjectPath(repositoryPath));
		if (!destination.empty())
			OX_TRY(ValidateProjectPath(destination));

		const std::string source = JoinPath(GetRepositoryDirectory(), repositoryPath);
		Result<FileInfo> info = FileSystem::GetInfo(source);
		if (!info.IsOk())
			return info.GetError();

		const FileType type = info.GetValue().Type;
		if (type == FileType::Directory)
			return CopyDirectoryContents(source, JoinPath(m_Path, destination));
		if (type == FileType::File)
			return CopyRegularFile(source, JoinPath(m_Path, destination.empty() ? GetFileName(source) : destination));
		if (type == FileType::Symlink)
			return MakeLinkError(source);
		return MakeTypeError(source);
	}

}
