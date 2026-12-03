# Core's registrations beyond the doctest discovery (docs/Design/Testing.md §2.2; docs/Design/Core.md §2.5, §9).
#
# The exhaustive float32 sweep: every finite float32 bit pattern, written with the canonical writer's number formatter
# and read back, must give the same float (-0 reads as +0). It runs "OnyxUnitTests --onyx-helper Float32Sweep", the
# helper in Tests/Unit/Core/JSONWriterTests.cpp, under the opt-in label fuzz, which the release gate runs in the
# linux-clang-fuzz preset; the unit label checks 100,000 seeded random values on every platform.
ox_add_helper_test(NAME "Sweep: every finite float32 round-trips" EXECUTABLE OnyxUnitTests HELPER Float32Sweep
	LABEL fuzz)
