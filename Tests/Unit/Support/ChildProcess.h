#pragma once

#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Child processes for the cases of Tests/Unit/Support/ and Tests/Unit/Sanitizers/ (Design/Testing.md §3, §8.4). A case
// watches a failure that would fail it in-process by running this test executable again: as a helper child
// ("--onyx-helper <Name>") or as a doctest child, a case decorated with doctest::skip() that discovery never registers
// and only its parent runs, with --no-skip. Main thread.
namespace Onyx::Testing {

	// The error of result as text, "" for a success: a safe REQUIRE_MESSAGE argument, which doctest also builds for a
	// passing assertion when it reports successes (-s)
	template<typename T>
	std::string DescribeError(const Result<T>& result)
	{
		return result.IsOk() ? std::string() : result.GetError().ToString();
	}

	// The longest a child may run: well below the unit label's 60 s CTest timeout, so a hung child, such as one that
	// waits for a dialog, fails its case with its output instead of CTest killing the parent
	inline constexpr uint32_t ChildTimeoutMs = 30000;

	// Runs executable with arguments and environment (changes applied over this process's environment) in
	// workingDirectory (absolute; empty is this process's) and returns how it ended; a child that cannot start or
	// outlives ChildTimeoutMs fails the running case
	inline ProcessResult RunChildProcess(std::string executable, std::vector<std::string> arguments,
		std::vector<EnvironmentVariable> environment = {}, std::string workingDirectory = {})
	{
		const ProcessSpecification specification{ .Executable = std::move(executable),
			.Arguments = std::move(arguments),
			.WorkingDirectory = std::move(workingDirectory),
			.Environment = std::move(environment) };
		Result<ProcessResult> result = RunProcess(specification, ChildTimeoutMs);
		REQUIRE_MESSAGE(result.IsOk(), DescribeError(result));
		ProcessResult run = std::move(result).GetValue();
		REQUIRE_MESSAGE(run.Exit.Kind != ProcessExitKind::TimedOut, specification.Executable, " ran longer than ",
			ChildTimeoutMs, " ms; its stderr: ", run.Stderr);
		return run;
	}

	// Runs this test executable again with arguments, as RunChildProcess does
	inline ProcessResult RunTestExecutable(std::vector<std::string> arguments,
		std::vector<EnvironmentVariable> environment = {}, std::string workingDirectory = {})
	{
		Result<std::string> executable = Paths::GetExecutablePath();
		REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
		return RunChildProcess(std::move(executable).GetValue(), std::move(arguments), std::move(environment),
			std::move(workingDirectory));
	}

	// Runs "<this executable> --onyx-helper <helper> [arguments]"
	inline ProcessResult RunHelperChild(std::string_view helper, std::vector<std::string> arguments = {},
		std::vector<EnvironmentVariable> environment = {}, std::string workingDirectory = {})
	{
		arguments.insert(arguments.begin(), { std::string(HelperOption), std::string(helper) });
		return RunTestExecutable(std::move(arguments), std::move(environment), std::move(workingDirectory));
	}

	// Runs the doctest-skipped case caseName alone, with the options CTest passes (Testing.md §2.1) and environment
	// changes applied over this process's environment. A ',' separates doctest's filters, so it is escaped as the
	// pinned discovery script escapes it.
	inline ProcessResult RunDoctestChild(
		std::string_view caseName, std::vector<EnvironmentVariable> environment = {}, std::string workingDirectory = {})
	{
		std::string filter = "--test-case=";
		for (const char character : caseName)
		{
			if (character == ',')
				filter += '\\';
			filter += character;
		}
		return RunTestExecutable({ "--no-skip=true", std::move(filter), "--no-intro=true", "--no-version=true" },
			std::move(environment), std::move(workingDirectory));
	}

	// The lines of a child's output, each without its "\n" or "\r\n" (Windows text-mode streams write "\r\n")
	inline std::vector<std::string> SplitLines(std::string_view text)
	{
		std::vector<std::string> lines;
		while (!text.empty())
		{
			const size_t end = text.find('\n');
			std::string_view line = text.substr(0, end);
			if (line.ends_with('\r'))
				line.remove_suffix(1);
			lines.emplace_back(line);
			if (end == std::string_view::npos)
				break;
			text.remove_prefix(end + 1);
		}
		return lines;
	}

	// The first argument of a helper child that does one of several things, "" without one
	inline std::string_view GetHelperMode(std::span<const std::string_view> arguments)
	{
		return arguments.empty() ? std::string_view() : arguments.front();
	}

	// True when text contains part
	inline bool Contains(std::string_view text, std::string_view part)
	{
		return text.find(part) != std::string_view::npos;
	}

}
