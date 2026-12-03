# KI-2.3-4: A manual Tidy.py run between a reconfigure and the next build can cache a stale result

- **Status:** Open
- **Area:** Tools
- **Plan:** No work package is planned: every gate builds before "Lint: tidy" runs and `PreCommit.py check` builds
  `linux-clang-debug` before it runs `Tidy.py`, so only a manual run on a build that was reconfigured but not rebuilt
  is exposed; the file is closed once `Scripts/Tidy.py` itself tells a dependency list recorded under an older
  compile command from a current one

## Problem
`Scripts/Tidy.py` caches a unit's diagnostics under a key over its compile command and every file of its Ninja
dependency list, and only while that list is current: recorded for every compile command of the unit, no file missing
or newer than its object (Testing.md T14, §9.2). A reconfigure that changes a unit's compile command without touching
its files (a new include directory or `-include`) leaves the old list current until Ninja rebuilds the unit. A manual
run in that window keys the new command with the old list, and a change to a header that only the new command reads
does not change that key, so a later manual run in the same window reuses the stale result. After the rebuild the
unit's key includes the new list, so the stale entry is never hit again. Reproduce in a scratch build of
`linux-clang-debug` from the repository root:

```
cmake --preset linux-clang-debug -B build/KiTidy
cmake --build build/KiTidy
printf '#pragma once\n' > Tests/Lint/KiTidyExtra.h
cmake -B build/KiTidy "-DCMAKE_CXX_FLAGS=-include $PWD/Tests/Lint/KiTidyExtra.h"
python3 Scripts/Tidy.py --build-dir build/KiTidy
printf '#pragma once\nint bad_name;\n' > Tests/Lint/KiTidyExtra.h
python3 Scripts/Tidy.py --build-dir build/KiTidy
```

The last run takes every unit that Ninja has built from the cache (on 2026-12-03, "17 translation units (15 from the
cache)"): those units reuse results computed before the header changed, although their compile command includes it.
It still reports `bad_name` only because the two units that Ninja never builds (the naming samples and the
`Lint: DoctestProperties` probe) are never cached; a header that only built units read would go unreported. Remove
`Tests/Lint/KiTidyExtra.h` and `build/KiTidy/` afterwards.

## Impact
A manual `Tidy.py` run in that window can report no diagnostic for a header change it did not see. Gates, the
pre-commit hook and CI are unaffected, since they build first.

## Workaround
Build (`cmake --build --preset linux-clang-debug`) before running `Tidy.py` by hand, as its `--preset` option
requires a configured and built preset.

## Resolution
None yet
