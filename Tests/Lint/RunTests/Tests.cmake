# Runner and gate lints (docs/Design/Testing.md §10.1-§10.2, §12, §18, T13, T17, T19, T27, T28; Arch §16.6, §16.7,
# D46, D82, D93, D106-D108, D116-D118; docs/Requirements.md B7, B12, M9). "Lint: RunTests self-test" proves
# Scripts/RunTests.py offline, with fake cmake, ctest, compilers and tools, a stubbed GitHub REST API (urllib opener)
# and clock, and temporary git repositories: the gate composition of Arch §16.6 with the two ASan option sets, the CTest
# call, JUnit to Summary.json, skips under --ci, the pending-marker rule, the environment pre-check against the
# generated property files, the empty-selection rule, the GateRecord with its tree hash, the removals of every gate,
# the Package.py NotVerified rule, the post-run checks, the hooks-path precheck, --ci-job over Scripts/Ci/Jobs.json,
# the --check-origin refusals, the --fetch-ci polling limits and token rule, every acceptance and rejection of
# --check-requirements over docs/Requirements.md, and a clean git status.
ox_add_script_test(NAME "Lint: RunTests self-test" LABEL lint SCRIPT Scripts/RunTests.py ARGS --self-test)
