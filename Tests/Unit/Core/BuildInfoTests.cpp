#include "oxpch.h"

#include "Onyx/Core/BuildInfo.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		bool IsDigits(std::string_view text)
		{
			return !text.empty() && std::all_of(text.begin(), text.end(), [](char character) {
				return character >= '0' && character <= '9';
			});
		}

		// "<major>.<minor>.<patch>"
		bool IsVersion(std::string_view text)
		{
			const size_t firstDot = text.find('.');
			const size_t secondDot = text.find('.', firstDot == std::string_view::npos ? text.size() : firstDot + 1);
			return firstDot != std::string_view::npos && secondDot != std::string_view::npos
				&& IsDigits(text.substr(0, firstDot)) && IsDigits(text.substr(firstDot + 1, secondDot - firstDot - 1))
				&& IsDigits(text.substr(secondDot + 1));
		}

		// Arch D40: "<12 lowercase hex digits>[-dirty]" or "unknown"
		bool IsBuildID(std::string_view text)
		{
			if (text == "unknown")
				return true;
			if (text.ends_with("-dirty"))
				text.remove_suffix(6);
			return text.size() == 12 && std::all_of(text.begin(), text.end(), [](char character) {
				return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
			});
		}

		// The compiler's ID and major version, from this file's own view of the predefined macros
		std::string GetExpectedCompiler()
		{
#if defined(__apple_build_version__)
			return fmt::format("AppleClang {}", __clang_major__);
#elif defined(__clang__)
			return fmt::format("Clang {}", __clang_major__);
#elif defined(_MSC_VER)
			return fmt::format("MSVC {}", _MSC_VER);
#else
			return fmt::format("GCC {}", __GNUC__);
#endif
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("BuildInfo: GetBuildInfo names this build and its environment")
		{
			const BuildInfo& info = GetBuildInfo();
			CHECK(&info == &GetBuildInfo());
			CHECK(IsVersion(info.EngineVersion));
			CHECK(IsBuildID(info.BuildID));

#if defined(OX_DEBUG)
			CHECK(info.Configuration == "Debug");
#elif defined(OX_RELEASE)
			CHECK((info.Configuration == "Release" || info.Configuration == "RelWithDebInfo"));
#else
			CHECK(info.Configuration == "Dist");
#endif

#if defined(_WIN32)
			CHECK(info.Platform == "Windows");
#elif defined(__APPLE__)
			CHECK(info.Platform == "macOS");
#else
			CHECK(info.Platform == "Linux");
#endif

#if defined(__x86_64__) || defined(_M_X64)
			CHECK(info.Architecture == "x86-64");
#else
			CHECK(info.Architecture == "arm64");
#endif

			CHECK(info.Compiler == GetExpectedCompiler());
		}
	}

}
