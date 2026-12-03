// The probe of "Lint: DoctestProperties" (docs/Design/Testing.md §2.2, §18; Arch D82, T19). Each case runs as its own
// CTest test, which cmake/OnyxTesting.cmake's doctest discovery registers under the label its name gives, and checks
// from inside the test process that every entry of that label's ENVIRONMENT_MODIFICATION list, which the generated
// post-discovery property script assigns, arrived. DoctestProperties.cmake builds it in a scratch project, where
// OX_EXPECTED_ENVIRONMENT_DIRECTORY names the directory holding <label>.txt: the label's list as
// ox_get_test_environment returns it, one "<Name>=set:<Value>" or "<Name>=unset:" entry per line.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

	struct EnvironmentEntry
	{
		std::string Name = {};
		std::string Operation = {};
		std::string Value = {};
	};

	// The expected list of label; a missing file or a malformed entry fails the case.
	std::vector<EnvironmentEntry> ReadExpectedEnvironment(const std::string& label)
	{
		const std::string path = std::string(OX_EXPECTED_ENVIRONMENT_DIRECTORY) + "/" + label + ".txt";
		std::ifstream stream(path);
		REQUIRE_MESSAGE(stream.is_open(), "cannot open ", path);
		std::vector<EnvironmentEntry> entries;
		std::string line;
		while (std::getline(stream, line))
		{
			const size_t equals = line.find('=');
			const size_t colon = equals == std::string::npos ? std::string::npos : line.find(':', equals);
			REQUIRE_MESSAGE(colon != std::string::npos, "malformed entry in ", path, ": ", line);
			entries.push_back(
				{ line.substr(0, equals), line.substr(equals + 1, colon - equals - 1), line.substr(colon + 1) });
		}
		return entries;
	}

	void CheckEnvironment(const std::string& label)
	{
		const std::vector<EnvironmentEntry> entries = ReadExpectedEnvironment(label);
		// The property is list-valued: through doctest's PROPERTIES only its first entry would arrive (Arch D82)
		REQUIRE(entries.size() >= 3);
		for (const EnvironmentEntry& entry : entries)
		{
			const char* value = std::getenv(entry.Name.c_str());
			INFO(label, ": ", entry.Name, "=", entry.Operation, ":", entry.Value);
			if (entry.Operation == "set")
			{
				REQUIRE(value != nullptr);
				CHECK(std::string_view(value) == entry.Value);
			}
			else
			{
				REQUIRE(entry.Operation == "unset");
				CHECK(value == nullptr);
			}
		}
	}

}

TEST_CASE("LintEnvironment: every entry of the list reaches the test process")
{
	CheckEnvironment("lint");
}

TEST_CASE("GPUEnvironment: every entry of the list reaches the test process")
{
	CheckEnvironment("gpu");
}
