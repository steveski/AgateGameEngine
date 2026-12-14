#include "oxpch.h"

#include "Support/FixtureFile.h"

#include "Support/Testing.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Onyx::Testing {

	namespace {

		// The bytes read at a time
		constexpr size_t ReadChunkBytes = size_t{ 64 } * 1024;

		// A relative path below the repository root: non-empty, '/' as the only separator, no leading '/', drive ("C:")
		// or empty segment, and no "." or ".." segment
		bool IsRepositoryRelativePath(std::string_view path)
		{
			if (path.empty() || path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos)
				return false;
			size_t segmentStart = 0;
			while (segmentStart <= path.size())
			{
				const size_t segmentEnd = std::min(path.find('/', segmentStart), path.size());
				const std::string_view segment = path.substr(segmentStart, segmentEnd - segmentStart);
				if (segment.empty() || segment == "." || segment == "..")
					return false;
				segmentStart = segmentEnd + 1;
			}
			return true;
		}

		Error MakeReadError(std::string_view path, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot read the fixture {}: {}", path, reason) };
		}

	}

	Result<std::string> ReadFixtureFile(std::string_view repositoryPath)
	{
		OX_ASSERT(IsRepositoryRelativePath(repositoryPath),
			"ReadFixtureFile takes a repository-relative path such as \"Tests/Data/Core/Canonical.json\", not \"{}\"",
			repositoryPath);

		const std::string path = fmt::format("{}/{}", GetRepositoryDirectory(), repositoryPath);
		errno = 0;
		std::ifstream stream(path, std::ios::in | std::ios::binary);
		if (!stream.is_open())
		{
			// The standard library's file streams open through the C library, which reports the cause in errno
			const int error = errno;
			if (error == ENOENT)
			{
				return Error{ .Code = ErrorCode::NotFound,
					.Message = fmt::format("The fixture {} does not exist", path) };
			}
			return MakeReadError(path, error != 0 ? std::generic_category().message(error) : "it cannot be opened");
		}

		// The size the stream reports is only what the read must yield, never how much to allocate: C libraries that
		// open a directory as a file report it a size (ext4 an enormous one) and then fail its reads, either with an
		// error (libstdc++'s badbit) or as an empty file (libc++)
		stream.seekg(0, std::ios::end);
		const std::streamoff size = stream.tellg();
		stream.seekg(0, std::ios::beg);
		if (!stream || size < 0)
			return MakeReadError(path, "its size cannot be determined");

		std::string contents;
		std::vector<char> chunk(ReadChunkBytes);
		while (stream)
		{
			stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
			contents.append(chunk.data(), static_cast<size_t>(stream.gcount()));
		}
		// Reading stops at the end of the file (eofbit) or at an error (badbit, or no eofbit)
		if (stream.bad() || !stream.eof())
			return MakeReadError(path, "a read failed");
		if (contents.size() != static_cast<size_t>(size))
			return MakeReadError(path, fmt::format("read {} of {} bytes", contents.size(), size));
		return contents;
	}

}
