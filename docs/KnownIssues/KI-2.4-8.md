# KI-2.4-8: doctest's POSIX crash handler is not async-signal-safe, so one doctest child runs TSan without that report

- **Status:** Open
- **Area:** Tests
- **Plan:** No fix planned in Onyx: the handler is third-party code (`Vendor/Doctest/`, doctest 2.5.3), which changes
  only through `Scripts/Vendor.py` (`AGENTS.md` hard rule 4). The file is closed when a doctest update (skill
  `onyx-vendor-update`) makes `FatalConditionHandler::handleSignal` async-signal-safe, or when no doctest child crashes
  on purpose any more.

## Problem
doctest installs its POSIX `FatalConditionHandler` around every test case. Its `handleSignal` (in
`Vendor/Doctest/doctest/doctest.h`) calls `reportFatal`, which builds a `std::string` and writes through the
reporters: calls that are not async-signal-safe. ThreadSanitizer reports them as "signal-unsafe call inside of a
signal" and then ends the process with its exit code 66 instead of letting the signal end it.

One case starts a doctest child that crashes on purpose: `TestMain: an assertion off the doctest thread logs at
Critical and fails the process` (`Tests/Unit/Support/TestMainTests.cpp`) runs the doctest-skipped case `TestMain: child
that fails an assertion off the doctest thread`, whose assertion on a thread of its own makes TestMain's handler log,
flush and abort (Design/Testing.md §3). That one child runs with `report_signal_unsafe=0` appended to `TSAN_OPTIONS`,
so its `SIGABRT` reaches the parent; every other test process keeps the report.

To reproduce in `linux-clang-tsan` (the child aborts, so core files are off first):

```
ulimit -c 0
cd build/linux-clang-tsan/Tests
../bin/OnyxUnitTests --no-skip=true "--test-case=TestMain: child that fails an assertion off the doctest thread"
```

It exits with 66 after "WARNING: ThreadSanitizer: signal-unsafe call inside of a signal", whose SUMMARY names
`doctest::detail::FatalConditionHandler::handleSignal(int)`. With `TSAN_OPTIONS=report_signal_unsafe=0` it dies of
`SIGABRT` (exit status 134 in the shell).

## Impact
In `linux-clang-tsan`, a signal-unsafe call inside a signal handler goes unreported in that one child, which runs only
TestMain's assert handler and doctest's crash handler. Every other test process, and every other preset, is unaffected.
A test case that crashes by mistake under ThreadSanitizer still fails, with this report and exit code 66 in place of
the signal.

## Workaround
None needed.

## Resolution
None yet
