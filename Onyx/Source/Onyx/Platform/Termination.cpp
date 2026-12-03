#include "oxpch.h"

#include "Onyx/Platform/Termination.h"

// WP 2.0's stub definition (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the signal and console-control handlers. Install reports Unsupported and installs nothing.
namespace Onyx::Termination {

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of the frozen interface; WP 2.4 keeps the list
	Result<void> Install(std::vector<std::string>, int)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = "Termination::Install is unsupported: the Platform termination handlers are a stub",
			.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
	}

}
