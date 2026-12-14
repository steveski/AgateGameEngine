#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "Support/TempDirectory.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Core's Log::SetFile through Platform's append-file hook (Design/Core.md §2.2, §9; Roadmap Phase 2's cross-WP tests:
// WP 2.2's Log needs WP 2.4's hook, so its file cases live here).
namespace Onyx {

	namespace {

		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// The whole file as text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string ReadText(std::string_view path)
		{
			const Result<Buffer> content = FileSystem::ReadFile(path);
			if (!content.IsOk())
				return "<" + content.GetError().ToString() + ">";
			return std::string(content.GetValue().GetText());
		}

		void WriteText(std::string_view path, std::string_view text)
		{
			const Buffer content = Buffer::Copy(text);
			const Result<void> written = FileSystem::WriteFileAtomic(path, content.GetBytes());
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
		}

		// The lines of text without their "\n"
		std::vector<std::string> SplitLines(std::string_view text)
		{
			std::vector<std::string> lines;
			while (!text.empty())
			{
				const size_t end = text.find('\n');
				lines.emplace_back(text.substr(0, end));
				if (end == std::string_view::npos)
					break;
				text.remove_prefix(end + 1);
			}
			return lines;
		}

		void SetLogFile(std::string_view path)
		{
			const Result<void> set = Log::SetFile(path);
			REQUIRE_MESSAGE(set.IsOk(), DescribeError(set));
		}

		// One file entry: "[<date> <time>] [<pid>] [Onyx] [info] <message>" (Log.cpp's file pattern)
		void CheckEntry(std::string_view line, std::string_view message)
		{
			CAPTURE(line);
			CHECK(line.starts_with('['));
			CHECK(line.find(fmt::format("] [{}] [Onyx] [info] ", GetCurrentProcessID())) != std::string_view::npos);
			CHECK(line.ends_with(fmt::format("] [info] {}", message)));
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("Log: SetFile appends and reopens")
		{
			const Testing::TempDirectory directory;
			// A UTF-8 path whose parent directories the hook creates
			const std::string path = JoinPath(directory.GetPath(), "Lögs/日本/Editor.log");
			SetLogFile(path);
			OX_CORE_INFO("First entry");
			SetLogFile("");
			// Closed: nothing reaches the file
			OX_CORE_INFO("Entry while closed");
			SetLogFile(path);
			OX_CORE_INFO("Second entry, after the reopen");
			SetLogFile("");

			const std::vector<std::string> lines = SplitLines(ReadText(path));
			REQUIRE(lines.size() == 2);
			CheckEntry(lines[0], "First entry");
			CheckEntry(lines[1], "Second entry, after the reopen");
		}

		TEST_CASE("Log: SetFile keeps the previous file when another cannot be opened")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Editor.log");
			SetLogFile(path);
			// A directory cannot be a log file
			const Result<void> failed = Log::SetFile(directory.GetPath());
			REQUIRE_FALSE(failed.IsOk());
			CHECK(failed.GetError().Code == ErrorCode::IOError);
			OX_CORE_INFO("Still the first file");
			SetLogFile("");

			const std::vector<std::string> lines = SplitLines(ReadText(path));
			REQUIRE(lines.size() == 1);
			CheckEntry(lines[0], "Still the first file");
		}

		TEST_CASE("Log: SetFile renames a log file of 16 MiB or more to .old")
		{
			const Testing::TempDirectory directory;
			const std::string path = JoinPath(directory.GetPath(), "Editor.log");
			const std::string old = path + ".old";
			REQUIRE(Log::FileRolloverBytes == 16ull * 1024 * 1024);
			const auto limit = static_cast<size_t>(Log::FileRolloverBytes);

			// One byte less: the file is kept and appended to
			const std::string belowLimit(limit - 1, 'a');
			WriteText(path, belowLimit);
			SetLogFile(path);
			SetLogFile("");
			CHECK_FALSE(FileSystem::Exists(old));
			const Result<FileInfo> kept = FileSystem::GetInfo(path);
			REQUIRE(kept.IsOk());
			CHECK(kept.GetValue().Size == limit - 1);

			// 16 MiB: the file becomes Editor.log.old, replacing an older one, and the log starts a new file
			WriteText(old, "An older rollover\n");
			const std::string atLimit(limit, 'b');
			WriteText(path, atLimit);
			SetLogFile(path);
			OX_CORE_INFO("After the rollover");
			SetLogFile("");
			CHECK(ReadText(old) == atLimit);
			const std::vector<std::string> lines = SplitLines(ReadText(path));
			REQUIRE(lines.size() == 1);
			CheckEntry(lines[0], "After the rollover");
		}
	}

}
