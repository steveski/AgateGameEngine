#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Onyx/Platform/DynamicLibrary.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>

#if defined(_WIN32)
#include "Onyx/Platform/Windows/UTF16.h"

#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/types.h>
#include <unistd.h>
#endif

// Platform's DynamicLibrary.h (Design/Core.md §3.3, §6, §9): the OS's own failure text and a system library.
namespace Onyx {

	namespace {

		// A library that the system always has, a function it exports and how to call that function
#if defined(_WIN32)
		constexpr std::string_view SystemLibrary = "kernel32.dll";
		constexpr std::string_view ExportedFunction = "GetCurrentProcessId";
		using ExportedFunctionType = DWORD(WINAPI*)();
#elif defined(__APPLE__)
		constexpr std::string_view SystemLibrary = "libSystem.B.dylib";
		constexpr std::string_view ExportedFunction = "getpid";
		using ExportedFunctionType = pid_t (*)();
#else
		constexpr std::string_view SystemLibrary = "libc.so.6";
		constexpr std::string_view ExportedFunction = "getpid";
		using ExportedFunctionType = pid_t (*)();
#endif

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("DynamicLibrary: a missing library fails with the OS message")
		{
			const std::string missing = Testing::GetTestOutputDirectory() + "/NoSuchLibrary.dll";
			const Result<Scope<DynamicLibrary>> library = DynamicLibrary::Open(missing, LibrarySearch::ExactPath);
			REQUIRE_FALSE(library.IsOk());
			CHECK(library.GetError().Code == ErrorCode::IOError);
			const std::string& message = library.GetError().Message;
			CHECK(message.find(missing) != std::string::npos);
			// The OS's own text for the same failure
#if defined(_WIN32)
			const std::string osMessage = Utils::GetWindowsErrorMessage(ERROR_MOD_NOT_FOUND);
#else
			REQUIRE(::dlopen(missing.c_str(), RTLD_NOW | RTLD_LOCAL) == nullptr);
			const char* error = ::dlerror();
			REQUIRE(error != nullptr);
			const std::string osMessage = error;
#endif
			CAPTURE(osMessage);
			CHECK(message.find(osMessage) != std::string::npos);
		}

		TEST_CASE(
			"DynamicLibrary: a system library resolves an exported function, and nullptr stands for an absent one")
		{
			const Result<Scope<DynamicLibrary>> opened = DynamicLibrary::Open(SystemLibrary, LibrarySearch::System);
			REQUIRE_MESSAGE(opened.IsOk(), (opened.IsOk() ? std::string() : opened.GetError().ToString()));
			const DynamicLibrary& library = *opened.GetValue();
			void* symbol = library.GetSymbol(ExportedFunction);
			REQUIRE(symbol != nullptr);
			// Calling it through the address proves that it is the function
			const auto function = reinterpret_cast<ExportedFunctionType>(symbol);
#if defined(_WIN32)
			CHECK(function() == ::GetCurrentProcessId());
#else
			CHECK(function() == ::getpid());
#endif
			CHECK(library.GetSymbol("OnyxNoSuchFunction") == nullptr);
		}

		TEST_CASE("DynamicLibrary: a relative path for ExactPath and a path for System are asserted")
		{
			CHECK_THROWS_AS(static_cast<void>(DynamicLibrary::Open("NoSuchLibrary.dll", LibrarySearch::ExactPath)),
				Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(DynamicLibrary::Open(
								Testing::GetTestOutputDirectory() + "/x.dll", LibrarySearch::System)),
				Testing::AssertionFailure);
		}
	}

}
