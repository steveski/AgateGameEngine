#include "OnyxCooker/CookerArguments.h"

#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx::Cooker {

	namespace {

		constexpr std::string_view InputFlag = "--input";
		constexpr std::string_view OutputFlag = "--output";
		constexpr std::string_view MetaFlag = "--meta";
		constexpr std::string_view ReportFlag = "--report";
		constexpr std::string_view EngineEnvironmentFlag = "--engine-environment";

		constexpr std::string_view Usage =
			"Usage:\n"
			"  OnyxCooker --input <source> --output <dir> [--meta <file.meta>] [--report <file.json>]\n"
			"  OnyxCooker --engine-environment --input <file.hdr> --output <file.oxenv>\n"
			"\n"
			"The first form cooks every product of one source into <dir>/<key>.<ext>, creating missing directories,\n"
			"and prints the cook report, canonical JSON, on stdout; --report also writes it to a file. Without --meta\n"
			"the source has default import settings and a handle made of its SHA-256 digest; --meta applies the\n"
			"handle, settings and sub-asset table of a .meta, which OnyxCooker reads and never writes. Dependencies\n"
			"resolve beside the source. The second form cooks a Radiance HDR file into an engine environment.\n"
			"\n"
			"Exit codes: 0 success (warnings allowed), 1 an error diagnostic or a failed write, 2 usage.\n";

		// A flag that takes one value, and the slot that receives it
		struct ValueFlag
		{
			std::string_view Name = {};
			std::optional<std::string>* Value = nullptr;
		};

		Error MakeUsageError(std::string message)
		{
			return Error{ .Code = ErrorCode::InvalidArgument, .Message = std::move(message) };
		}

	}

	Result<CookerArguments> ParseCookerArguments(std::span<const std::string_view> arguments)
	{
		std::optional<std::string> input;
		std::optional<std::string> output;
		std::optional<std::string> meta;
		std::optional<std::string> report;
		bool isEngineEnvironment = false;
		const std::array<ValueFlag, 4> valueFlags = { {
			{ InputFlag, &input },
			{ OutputFlag, &output },
			{ MetaFlag, &meta },
			{ ReportFlag, &report },
		} };

		for (size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string_view argument = arguments[index];
			if (argument == EngineEnvironmentFlag)
			{
				if (isEngineEnvironment)
					return MakeUsageError(fmt::format("{} is given twice", EngineEnvironmentFlag));
				isEngineEnvironment = true;
				continue;
			}

			const auto flag = std::ranges::find(valueFlags, argument, &ValueFlag::Name);
			if (flag == valueFlags.end())
				return MakeUsageError(fmt::format("\"{}\" is not an argument of OnyxCooker", argument));
			if (flag->Value->has_value())
				return MakeUsageError(fmt::format("{} is given twice", flag->Name));
			// A missing, empty or flag-like value is a forgotten one: "--output --report r" must not cook into a
			// directory named "--report"
			if (index + 1 == arguments.size() || arguments[index + 1].empty() || arguments[index + 1].starts_with("--"))
				return MakeUsageError(fmt::format("{} needs a value", flag->Name));
			++index;
			*flag->Value = std::string(arguments[index]);
		}

		if (!input.has_value())
			return MakeUsageError(fmt::format("{} is missing", InputFlag));
		if (!output.has_value())
			return MakeUsageError(fmt::format("{} is missing", OutputFlag));
		if (isEngineEnvironment && meta.has_value())
			return MakeUsageError(fmt::format("{} does not apply to {}", MetaFlag, EngineEnvironmentFlag));
		if (isEngineEnvironment && report.has_value())
			return MakeUsageError(fmt::format("{} does not apply to {}", ReportFlag, EngineEnvironmentFlag));

		return CookerArguments{ .Mode = isEngineEnvironment ? CookerMode::EngineEnvironment : CookerMode::Cook,
			.Input = std::move(*input),
			.Output = std::move(*output),
			.Meta = std::move(meta),
			.Report = std::move(report) };
	}

	std::string_view GetCookerUsage()
	{
		return Usage;
	}

}
