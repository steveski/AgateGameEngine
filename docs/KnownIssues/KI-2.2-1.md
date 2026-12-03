# KI-2.2-1: Float schemas and the strict reader differ on values that round to the same float32 as a bound

- **Status:** Open
- **Area:** Core
- **Plan:** No fix planned: Float fields store float32 (Design/Core.md §2.6), and JSON Schema has no rounding;
  `docs/Decisions.md` ("2026-12-04 — WP 2.2 Core", F-a) records the rule below as a refinement of Arch D39.

## Problem

A generated schema accepts exactly what the reader accepts, apart from cross-field, reference and project-dependent
rules (Arch D39), except for float values that round to the same float32 as a bound (the components of Float, Vec2-4
and Color3/4 fields), the exception that F-a adds to Arch D39 and Design/Core.md C9. The reader (`FromJSON`,
`ValidateJSON`; `IsWithinFloatBounds` in `Onyx/Source/Onyx/Core/Internal/JSONNumber.cpp`, which `JSONObjectReader`'s
bounded float reads share) rounds the number to float32 and compares it with the bound rounded to float32, so every
stored value lies inside its bounds and a value written by `ToJSON` always validates again. `GenerateJSONSchema` writes
the declared bound, which a JSON Schema validator compares with the number as written:

- An exclusive minimum: `TestCamera.NearClip` (`Range(0, ∞).MinimumExclusive()`, `Tests/Unit/Core/ReflectionTests.cpp`)
  rejects `1e-50`, which rounds to the float32 0, while its schema `{"exclusiveMinimum": 0}` accepts it.
- An inclusive bound: `TestBody.Mass` (`Range(0.001, 1e6)`) accepts `0.00099999999`, which rounds to `0.001f`, while its
  schema `{"minimum": 0.001}` rejects it.

Reproduce: `build/linux-clang-debug/bin/OnyxUnitTests --test-case="Reflection: Length counts code points*"` and
`--test-case="Reflection: missing keys keep defaults*"` check both readings (a wildcard, because doctest splits a
`--test-case` filter at each comma).

## Impact

A value that rounds to the same float32 as a bound can pass an external schema validator and fail the reader (an
exclusive minimum: `1e-50` against NearClip's 0), or the other way round (an inclusive bound, whether float32 represents
it or not: `1000000.01` against Mass's maximum 1e6, `0.00099999999` against its minimum 0.001). Every other value is
judged alike. The reader accepts every value that the engine wrote; a schema validator does too, unless a bound is not
the canonical text of its own float32: a declared minimum of `0.00100000004` (or `9.0000106`) stores at least `0.001f`
(`9.0000105f`), which the canonical writer writes as `0.001` (`9.0000105`), below that minimum.

## Workaround

Treat the reader as authoritative: commands check their params with it (`FromJSON` into `TParams`,
Design/Automation.md §2.3; `ValidateJSON`, Design/Core.md §7), so an agent sees the reader's error, with its JSON
Pointer, for any such value.

## Resolution

None yet.
