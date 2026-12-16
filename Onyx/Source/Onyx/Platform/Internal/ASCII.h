#pragma once

#include "Onyx/Core/Base.h"

// The ASCII letter test of Platform's path rules (Design/Core.md §3.1, §6), defined once for FileSystem.cpp,
// TestWriteGuard.cpp, Internal/ExtendedLengthPath.cpp and Windows/FileSystemWindows.cpp, so every rule that reads a
// drive letter ("C:") accepts the same characters. Independent of the C locale, unlike std::isalpha. Pure;
// thread-safe.
namespace Onyx::Utils {

	// True for 'A'-'Z' and 'a'-'z', the letters that may name a Windows drive; false for every other byte, the bytes
	// of UTF-8 sequences included
	constexpr bool IsASCIILetter(char character)
	{
		return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
	}

}
