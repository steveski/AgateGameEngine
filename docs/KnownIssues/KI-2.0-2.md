# KI-2.0-2: OX_USE_CCACHE=ON is verified only against a stand-in ccache

- **Status:** Open
- **Area:** Build
- **Plan:** No work package is planned, because no gate and no CI job of v1 builds with ccache (`OX_USE_CCACHE` is OFF
  by default, Arch §3.2); it is closed once a machine with ccache configures and builds a preset with
  `-DOX_USE_CCACHE=ON` and the configure checks pass against the real `ccache -k` output

## Problem
`cmake/OnyxCompilerSettings.cmake` launches ccache through `cmake -E env` with `CCACHE_DIR`, `CCACHE_TEMPDIR` and
`CCACHE_CONFIGPATH` inside the repository, unsets the variables that would redirect it, and checks
`ccache -k cache_dir`, `ccache -k temporary_dir` and `ccache -k sloppiness` at configure time (Arch §3.2, D110;
`docs/Decisions.md`, "2026-12-03 — WP 2.0 skeleton (bootstrap commit)"). ccache is not installed on the dev box
(openSUSE Tumbleweed), so these paths ran only against a stand-in script that printed the expected values. Reproduce
on a machine with ccache:

```
cmake --preset linux-clang-debug -DOX_USE_CCACHE=ON
cmake --build --preset linux-clang-debug
```

On the dev box the same configure stops with the message that ccache was not found, which is the tested behaviour.

## Impact
The opt-in ccache launcher and its configure checks are unverified with a real ccache. Builds with the default
`OX_USE_CCACHE=OFF`, every gate and every CI job are unaffected.

## Workaround
Leave `OX_USE_CCACHE` OFF.

## Resolution
None yet
