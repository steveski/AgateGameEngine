// Compiled-in sanitizer defaults (docs/Architecture.md D98, Design/Testing.md §8.4), linked into every executable of
// a sanitizer preset by ox_configure_executable. Build-time runs (shader compiler, cooker, POST_BUILD test discovery)
// never see CTest's environment, so the option sets and the ASan, LSan and TSan suppressions live in the executable;
// the environment (ASAN_OPTIONS, UBSAN_OPTIONS, LSAN_OPTIONS, TSAN_OPTIONS) still overrides them. No option set names
// a suppressions file. The names below are the sanitizer runtimes' callbacks, so this file is exempt from the naming
// checks. Vendor/CMakeLists.txt compiles it twice: OnyxSanitizerDefaults, and OnyxSanitizerDefaultsHostTool, whose
// option sets carry detect_leaks=0. The option strings come from cmake/OnyxCompilerSettings.cmake, which also gives
// them to the CTest environment, and the suppressions from <build>/Generated/SanitizerSuppressions.inc.
#include "SanitizerSuppressions.inc"

extern "C" {

const char* __asan_default_options()
{
	return OX_SANITIZER_ASAN_DEFAULT_OPTIONS;
}

const char* __ubsan_default_options()
{
	return OX_SANITIZER_UBSAN_DEFAULT_OPTIONS;
}

const char* __lsan_default_options()
{
	return OX_SANITIZER_LSAN_DEFAULT_OPTIONS;
}

const char* __tsan_default_options()
{
	return OX_SANITIZER_TSAN_DEFAULT_OPTIONS;
}

const char* __asan_default_suppressions()
{
	return AsanSuppressions;
}

const char* __lsan_default_suppressions()
{
	return LsanSuppressions;
}

const char* __tsan_default_suppressions()
{
	return TsanSuppressions;
}
}
