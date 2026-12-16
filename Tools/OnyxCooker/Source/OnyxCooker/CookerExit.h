#pragma once

#include <cstdint>

namespace Onyx::Cooker {

	// OnyxCooker's exit codes (Design/Assets.md §8); main returns the value
	enum class CookerExit : uint8_t
	{
		Success = 0, // The cook succeeded; warnings are allowed
		Failure = 1, // An Error diagnostic, or a report or product that could not be written
		Usage = 2    // The command line has neither form: an unknown argument, a missing value or a missing flag
	};

}
