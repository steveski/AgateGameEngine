#pragma once

#include "Onyx/Core/Result.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// OnyxCooker's command line (Design/Assets.md §8). It has two forms and is parsed whole before anything touches the
// file system, so a usage error writes nothing.
namespace Onyx::Cooker {

	// The form of a command line
	enum class CookerMode : uint8_t
	{
		Cook = 0,         // --input <source> --output <dir> [--meta <file.meta>] [--report <file.json>]
		EngineEnvironment // --engine-environment --input <file.hdr> --output <file.oxenv>
	};

	// A parsed command line. The paths are as given; the cook makes them absolute (FileSystem::MakeAbsolute).
	struct CookerArguments
	{
		CookerMode Mode = CookerMode::Cook;
		std::string Input = {};                 // The source file
		std::string Output = {};                // Cook: the output directory; EngineEnvironment: the .oxenv file
		std::optional<std::string> Meta = {};   // Cook only: the .meta whose handle, settings and table apply
		std::optional<std::string> Report = {}; // Cook only: the file that the report is also written to
	};

	// Parses arguments, the command line without the program name. Each flag of a form appears at most once and in
	// any order; --input, --output, --meta and --report take the next argument as their value, which must be
	// non-empty and must not start with "--" (such a value is a forgotten one). InvalidArgument, whose message names
	// the offending argument, for an unknown argument (any other flag, a positional argument, "--input=x"), a flag
	// without its value, a flag given twice, a missing --input or --output, and --meta or --report together with
	// --engine-environment. Pure: touches no file. Any thread.
	Result<CookerArguments> ParseCookerArguments(std::span<const std::string_view> arguments);

	// The usage text that a usage error prints on stderr: both forms, what they do and the exit codes, ending in a
	// newline. Static storage.
	std::string_view GetCookerUsage();

}
