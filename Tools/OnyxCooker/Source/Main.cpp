#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxCooker/CookerArguments.h"
#include "OnyxCooker/CookerExit.h"
#include "OnyxCooker/CookerOutput.h"
#include "OnyxCooker/EnvironmentCook.h"
#include "OnyxCooker/SourceCook.h"

#include <cstdio>
#include <exception>
#include <span>
#include <string_view>
#include <vector>

// OnyxCooker (Design/Assets.md §8, Arch §9.2), a host tool: the command-line cook of one source, which prints its
// report on stdout, and the build-time cook of the engine environments (cmake/OnyxResources.cmake). Logs go to stderr
// through Core's loggers (Arch §12.2). The exit code is a CookerExit.
namespace Onyx::Cooker {

	namespace {

		// Runs the form that arguments, the command line without the program name, has
		CookerExit Run(std::span<const std::string_view> arguments)
		{
			const Result<CookerArguments> parsed = ParseCookerArguments(arguments);
			if (!parsed.IsOk())
			{
				// Nothing has been written: the reason goes to the log and the usage after it
				OX_ERROR("{}", parsed.GetError().Message);
				static_cast<void>(WriteToStream(stderr, GetCookerUsage()));
				return CookerExit::Usage;
			}
			if (parsed.GetValue().Mode == CookerMode::EngineEnvironment)
				return RunEnvironmentCook(parsed.GetValue());
			return RunSourceCook(parsed.GetValue());
		}

	}

}

int main(int argc, char** argv)
{
	// Onyx code throws nothing, and the cooks catch std::bad_alloc themselves; an exception that still escapes is a
	// defect, which ends the process with one line on stderr and exit 1 rather than with std::terminate
	try
	{
		Onyx::Log::Init(Onyx::LogSpecification{});

		std::vector<std::string_view> arguments;
		for (int index = 1; index < argc; ++index)
			arguments.emplace_back(argv[index]);
		const Onyx::Cooker::CookerExit status = Onyx::Cooker::Run(arguments);

		Onyx::Log::Shutdown();
		return static_cast<int>(status);
	}
	catch (const std::exception& exception)
	{
		std::fprintf(stderr, "OnyxCooker ended with an exception: %s\n", exception.what());
	}
	catch (...)
	{
		std::fputs("OnyxCooker ended with an exception that is not a std::exception\n", stderr);
	}
	return static_cast<int>(Onyx::Cooker::CookerExit::Failure);
}
