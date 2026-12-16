---
name: onyx-code-style
description: The Onyx C++ and GLSL code style (Hazel conventions, docs/CodeStyle.md) and the tools that enforce it. Use when writing, editing or reviewing C, C++ or GLSL sources in this repository; covers naming, acronyms, formatting, includes, ownership, comments, banned C++20 features and the format, tidy, layering and file lints.
paths:
  - "**/*.cpp"
  - "**/*.h"
  - "**/*.c"
  - "**/*.vert"
  - "**/*.frag"
  - "**/*.comp"
  - "**/*.glslh"
---

# Onyx code style

`docs/CodeStyle.md` is authoritative (Hazel style); this skill is its working summary. `Vendor/<Name>/` keeps its
upstream style and is never reformatted; the Onyx-written `Vendor/Integration/` follows the format but not the naming.

## Critical rules

1. Format with `python3 Scripts/Format.py` (clang-format 23, `.clang-format`) and keep what it writes; never fight it
   by hand. `python3 Scripts/Format.py --check` only reports.
2. Names follow the table below exactly; clang-tidy reports every deviation as an error.
3. Acronyms are upper case, from `Scripts/Acronyms.json` only: `GPUError`, `ToJSON`, `UUID`, `SRGBToLinear`; a
   camelCase name starts with one in lower case: `jsonText`, `gpuIndex`.
4. No identifier equals a Win32 A/W macro (`GetEnvironmentVariable`, `CreateDirectory`, `LoadImage`, `DrawText`,
   `GetObject`, `MessageBox`, ...), and none is `near` or `far` (D62): write `ReadEnvironmentVariable`, `nearClip`.
5. No `TODO` without its known-issue file: only `// TODO(<Area>): KI-<WP>-<n> <text>` with
   `docs/KnownIssues/KI-<WP>-<n>.md` (D67).
6. C++20 without Arch §1's banned features: `std::format` (use fmt), `std::jthread` and `stop_token`, `<stacktrace>`,
   chrono time zones, modules, coroutines, floating-point `to_chars`/`from_chars`, `<execution>`, `std::source_location`
   in public APIs, and ordering JSON values with nlohmann's `<`, `<=`, `>`, `>=` or `<=>`, also through `std::less`,
   `std::map`, `std::set` or `std::sort` (use `Utils::CompareJSON`, whose header is Core-private (D28), so code outside
   Core asks for an amendment that makes it public; `==` and `!=` stay allowed but compare mixed number types through a
   lossy cast, so exact equality is `CompareJSON(a, b) == 0`). GCC 13, Clang 17, MSVC 19.38 and Apple Clang 16 must
   compile it.

## Naming (CodeStyle §1)

| Element | Rule | Example |
|---|---|---|
| Namespace, class, struct, enum, alias, concept | PascalCase; engine code in `Onyx` | `SceneRenderer` |
| Function, method | PascalCase, verb first; `Get`/`Is`/`Has`/`Set`/`On`, static `Create` | `GetWindow()` |
| Private and protected member | `m_` + PascalCase | `m_LayerStack` |
| Public field | PascalCase, no prefix | `Translation` |
| Static member, function-local static | `s_` + PascalCase | `s_Instance` |
| Namespace-scope variable | `g_` + PascalCase (or `s_` for file-local statics) | `g_AllocationStats` |
| Constant (`constexpr`, `static const`) | PascalCase, no prefix | `MaxFramesInFlight` |
| Local, parameter, lambda parameter | camelCase | `timestep` |
| Enum | always `enum class`; enumerators PascalCase | `BodyType::Static` |
| Macro | `OX_` + UPPER_SNAKE | `OX_CORE_ASSERT` |
| Template parameter | `T`, or short PascalCase | `template<typename T, typename... Args>` |
| File, folder | PascalCase, a file named after its main type | `SceneRenderer.h` |

A member named like its type is declared with the qualified type: `Onyx::BodyType BodyType = Onyx::BodyType::Dynamic;`.

## Formatting (CodeStyle §2; the formatter decides)

- Tabs of width 4, 120 columns, UTF-8, LF and a final newline, no trailing whitespace. The formatter leaves comments
  and raw string literals as they are, so wrap them yourself; `CheckFiles.py` rule F19 measures every line.
- Allman braces for types, functions, enums and control flow; `namespace Onyx {` on the same line, its contents
  indented, a blank line after `{` and before `}`; lambdas open on the same line.
- One-line bodies only inside a class definition; outside one every body spans lines, an empty one as `{}`.
- Access specifiers at the brace column; initializer lists on the next line; `Layer* layer`, `const T& name`;
  `template<typename T>`; braced lists with spaces inside: `{ 1.0f, 1.0f, 1.0f }`.

## File structure (CodeStyle §3)

- Headers begin with `#pragma once`; includes use full paths in quotes: `#include "Onyx/Core/Base.h"`.
- A `.cpp` includes, in groups separated by blank lines: `"oxpch.h"` (only in `Onyx`, `OnyxTools`, `OnyxEditorLib`,
  `OnyxTestSupport` and the test executables, rule F7), its own header, other Onyx headers, third-party headers in
  angle brackets, then the standard library.
- File-local helpers go into an anonymous namespace (`misc-use-internal-linkage`). One main type per file.
- Platform-only sources live in `<OS>/` directories or are named `<Name><OS>.cpp`, OS being Linux, Windows, MacOS or
  Posix (D88, rule F16); platform `#if`s appear only where Arch §4 allows them.

## Language (CodeStyle §4)

- `Scope<T>` and `Ref<T>` own (`CreateScope`, `CreateRef`); raw pointers and references never own. A class with a
  private constructor is made in its factory as `Scope<T>(new T(...))`.
- `nullptr`, `enum class`, C++ casts only (no C-style casts), `auto` only where the type is obvious, `const` wherever
  it applies, `= default` written out, a virtual destructor in polymorphic bases.
- Every class-type member of a public aggregate has a default member initializer: `std::string Message = {};`.
- Asserts (`OX_CORE_ASSERT`, `OX_ASSERT`) catch programmer errors only; bad data returns `Result<T>` with one log line.
  Thread-safe types say so in a comment and use `std::scoped_lock`.

## Comments (CodeStyle §5)

`//` comments in sentence case, why first; no Doxygen. Every public engine API in a header states its contract above
it: ownership, threading, units and error behaviour. `NOLINT` names its checks and gives a reason:
`// NOLINT(performance-no-int-to-ptr): VkSurfaceKHR travels as uint64_t` (rule F10).

## GLSL (CodeStyle §6)

`a_` vertex attributes, `v_` varyings, `u_` uniform blocks, samplers and textures, `o_` fragment outputs; PascalCase
functions (`main` excepted) and camelCase locals (rule F12). Binding and file layout follow Arch §13.3-§13.4.

## Checking a change

- `python3 Scripts/Format.py --check --changed` and `python3 Scripts/Tidy.py --preset linux-clang-debug --changed`;
  `--fix` lets clang-tidy apply its fixes, which you then review.
- `python3 Scripts/CheckLayering.py --changed`: includes, module edges, private headers, forbidden tokens (Arch §4).
- `python3 Scripts/CheckFiles.py files --changed`: encoding, line endings, line width, `TODO`s, names, acronyms, CMake
  3.28.
- The pre-commit hook runs the same lints on the staged files; `Lint: NamingSamples` proves the naming rules.
