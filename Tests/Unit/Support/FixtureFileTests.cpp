#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Support/FixtureFile.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace Onyx::Testing {

	TEST_SUITE("Support")
	{
		TEST_CASE("FixtureFile: reads a committed fixture, while a missing one is NotFound")
		{
			// Whole and binary: all 256 byte values in order, NUL, CR, LF and Ctrl-Z included, come back unchanged
			constexpr std::string_view BytesFixture = "Tests/Data/Platform/Support/AllBytes.bin";
			const Result<std::string> bytes = ReadFixtureFile(BytesFixture);
			REQUIRE_MESSAGE(bytes.IsOk(), DescribeError(bytes));
			const std::string& text = bytes.GetValue();
			REQUIRE(text.size() == 256);
			size_t bytesInOrder = 0;
			while (bytesInOrder < text.size()
				&& static_cast<size_t>(static_cast<unsigned char>(text[bytesInOrder])) == bytesInOrder)
				++bytesInOrder;
			CHECK(bytesInOrder == 256);
			// The same bytes as Platform's reader, which every test after WP 2.2 uses
			const Result<Buffer> platform = FileSystem::ReadFile(JoinPath(GetRepositoryDirectory(), BytesFixture));
			REQUIRE_MESSAGE(platform.IsOk(), DescribeError(platform));
			CHECK(platform.GetValue().GetText() == text);

			const Result<std::string> empty = ReadFixtureFile("Tests/Data/Platform/Support/Empty.bin");
			REQUIRE_MESSAGE(empty.IsOk(), DescribeError(empty));
			CHECK(empty.GetValue().empty());

			// A missing fixture is NotFound and a directory IOError, each naming the path
			const Result<std::string> missing = ReadFixtureFile("Tests/Data/Platform/Support/Missing.bin");
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
			CHECK(Contains(missing.GetError().Message, "Tests/Data/Platform/Support/Missing.bin"));
			const Result<std::string> directory = ReadFixtureFile("Tests/Data/Platform/Support/Tree");
			REQUIRE_FALSE(directory.IsOk());
			CHECK(directory.GetError().Code == ErrorCode::IOError);
			CHECK(Contains(directory.GetError().Message, "Tests/Data/Platform/Support/Tree"));
		}

		TEST_CASE("FixtureFile: a path that is not repository-relative asserts")
		{
			for (const std::string_view path : { "", "/NoSuchDirectory/Fixture.bin", "C:/NoSuchDirectory/Fixture.bin",
					 "Tests\\Data", "Tests//Data", "Tests/Data/", "./Tests", "Tests/../Tests" })
			{
				CAPTURE(path);
				CHECK_THROWS_AS(static_cast<void>(ReadFixtureFile(path)), AssertionFailure);
			}
		}
	}

}
