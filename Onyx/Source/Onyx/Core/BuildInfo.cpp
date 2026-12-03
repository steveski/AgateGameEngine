#include "oxpch.h"

#include "Onyx/Core/BuildInfo.h"

#include "BuildInfo.inc"
#include "Onyx/Core/Internal/BuildInfoPlatform.h"

// The value of a predefined macro as a string literal: OX_BUILD_INFO_STRINGIZE(__GNUC__) is "16" with GCC 16
#define OX_BUILD_INFO_STRINGIZE_TOKENS(tokens) #tokens
#define OX_BUILD_INFO_STRINGIZE(macro) OX_BUILD_INFO_STRINGIZE_TOKENS(macro)

// The compiler's ID and major version (Arch D94), from its predefined macros. Apple Clang defines __clang__ as well,
// and Clang defines __GNUC__, so the order of the tests matters.
#if defined(__apple_build_version__)
#define OX_BUILD_INFO_COMPILER "AppleClang " OX_BUILD_INFO_STRINGIZE(__clang_major__)
#elif defined(__clang__)
#define OX_BUILD_INFO_COMPILER "Clang " OX_BUILD_INFO_STRINGIZE(__clang_major__)
#elif defined(_MSC_VER)
#define OX_BUILD_INFO_COMPILER "MSVC " OX_BUILD_INFO_STRINGIZE(_MSC_VER)
#elif defined(__GNUC__)
#define OX_BUILD_INFO_COMPILER "GCC " OX_BUILD_INFO_STRINGIZE(__GNUC__)
#else
#error "Onyx builds with GCC, Clang, Apple Clang or MSVC (Arch §1)"
#endif

// The target architecture (Arch D94): each slice of a universal macOS build is compiled on its own
#if defined(__x86_64__) || defined(_M_X64)
#define OX_BUILD_INFO_ARCHITECTURE "x86-64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define OX_BUILD_INFO_ARCHITECTURE "arm64"
#else
#error "Onyx builds for x86-64 and arm64 (Arch §1)"
#endif

namespace Onyx {

	const BuildInfo& GetBuildInfo()
	{
		static const BuildInfo Info = { .EngineVersion = OX_BUILD_INFO_ENGINE_VERSION,
			.BuildID = OX_BUILD_INFO_BUILD_ID,
			.Configuration = OX_BUILD_INFO_CONFIGURATION,
			.Platform = Detail::GetBuildPlatform(),
			.Architecture = OX_BUILD_INFO_ARCHITECTURE,
			.Compiler = OX_BUILD_INFO_COMPILER };
		return Info;
	}

}
