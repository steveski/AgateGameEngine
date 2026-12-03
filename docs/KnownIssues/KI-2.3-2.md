# KI-2.3-2: `--gate release` has never run end to end

- **Status:** Open
- **Area:** Tests
- **Plan:** WP 10.3 (`Scripts/Package.py`) and WP 10.4 (`Tests/Lint/PlayerSymbols.py`) supply the missing parts, and
  the Phase 10 gate runs `--gate release` for the first time (Arch D116); the file is closed when that gate passes

## Problem
`Scripts/RunTests.py --gate release` runs the phase steps, then the `linux-gcc-dist` build with
`OnyxPlayer --version --json` and `Tests/Lint/PlayerSymbols.py`, `Scripts/Package.py --platform linux --container
podman --no-install`, `packaging perf` on `linux-gcc-release` and `fuzz` on `linux-clang-fuzz` (Arch §16.6). Only
`Lint: RunTests self-test` has run it, with fake processes: `Package.py` and `PlayerSymbols.py` arrive with WPs 10.3
and 10.4, no Dist, packaging, perf or fuzz test exists yet, and podman is not installed on the dev box. The
self-test covers the order of Arch D116 (`--gate phase`, `--gate release`, `--check-requirements` over both records),
the `NotVerified` rule of Arch D46 and the fresh sanitizer builds that keep the other gate's step directories.
Reproduce on the dev box once those WPs have merged:

```
python3 Scripts/RunTests.py --gate release
```

## Impact
The real release gate (Dist build, the container runtime, the packaging, perf and fuzz labels) is unverified until
Phase 10. The `wp` and `phase` gates are unaffected.

## Workaround
None

## Resolution
None yet
