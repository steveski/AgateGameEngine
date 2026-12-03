# KI-2.0-1: The linux-clang-dist preset is unverified

- **Status:** Open
- **Area:** Build
- **Plan:** No work package is planned, because no gate and no CI job of v1 builds the preset (the release gate builds
  `linux-gcc-dist`, Arch §16.6, D116); it is closed once a machine with LLVM's archiver and ranlib of the Clang version
  (`llvm-ar`, `llvm-ranlib`), or a CI step, builds it

## Problem
`CMakePresets.json` ships `linux-clang-dist` (Clang, Release, `OX_DIST`), but nothing has built it. Dist needs
link-time optimization, and static libraries of Clang's LTO objects need `llvm-ar` and `llvm-ranlib`, which CMake looks
up next to the compiler. The dev box (openSUSE Tumbleweed, Clang 23.1) has neither, so the preset stops at configure
there with the message of `cmake/OnyxCompilerSettings.cmake` that names them (Dependencies §8;
Research/AssetsAndBuild.md §5.4; `docs/Decisions.md`, "2026-12-03 — WP 2.0 skeleton (bootstrap commit)", D-c).
Reproduce on the dev box:

```
cmake --preset linux-clang-dist
```

## Impact
The preset's LTO build and link with Clang, lld and LLVM's archiver are unverified. Every other preset is unaffected,
and `linux-gcc-dist` covers the Linux Dist configuration in the release gate.

## Workaround
Build Linux Dist binaries with `linux-gcc-dist`, or install the LLVM tools of the Clang version first.

## Resolution
None yet
