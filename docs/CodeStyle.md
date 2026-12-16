# Onyx C++ Code Style

Onyx follows the conventions of the [Hazel](https://github.com/TheCherno/Hazel) engine
([naming guide](https://docs.hazelengine.com/HazelForEngineers/DeveloperGuide#naming)).
Only the *style* is borrowed — no Hazel code is copied.

> Provenance: the official Hazel Developer Guide was retrieved via the Wayback Machine (snapshots 2026-01-19 and
> 2026-08-13, identical; see `docs/Research/HazelGuide.md`). No rule here contradicts it. Rules it does not cover are
> inferred from Hazel's public sources (`Core/Application.*`, `Core/Base.h`, `Scene/Scene.h`, `Scene/Components.h`,
> `Renderer/Buffer.h`) or marked **(Onyx)**. This file is authoritative for Onyx (Arch §17.1); if it is ever found to
> disagree with the guide, it is corrected to match the guide, with a `docs/Decisions.md` entry.

Formatting is enforced by `.clang-format`; naming is enforced by `.clang-tidy`
(`readability-identifier-naming`). Third-party code under `Vendor/` is exempt.

## 1. Naming

| Element | Rule | Example |
|---|---|---|
| Namespace | PascalCase; all engine code in `Onyx` (internal helpers may use `Onyx::Utils`) | `namespace Onyx {` |
| Class / struct / enum / alias | PascalCase | `SceneRenderer`, `TransformComponent` |
| Function / method | PascalCase, verb first | `PushLayer()`, `CalculateOffsetsAndStride()` |
| Getter / bool query / setter | `Get…` / `Is…`, `Has…`, `Can…` / `Set…` | `GetWindow()`, `IsRunning()`, `SetPaused(bool)` |
| Event handler / callback | `On…` | `OnEvent()`, `OnWindowResize()` |
| Factory | static `Create` (or `Copy`) | `Window::Create(spec)` |
| Private / protected data member | `m_` + PascalCase | `m_LayerStack`, `m_IsRunning` |
| Public struct field (POD, components, specs) | PascalCase, no prefix | `Translation`, `FixedRotation` |
| Static variable: static data member, file-scope static, function-local static | `s_` + PascalCase | `s_Instance`, `s_Data`, `static bool s_Initialized` |
| Global variable (avoid) **(Onyx)** | `g_` + PascalCase. clang-tidy classifies file-scope statics as globals, so it accepts `s_` or `g_` at namespace scope; review checks that the prefix matches the linkage | `g_AllocationStats` |
| Local variable, parameter, lambda parameter | camelCase | `timestep`, `specification` |
| Constant (`constexpr` / `static const`, at any scope; constness wins over `static`) **(Onyx, matches Hazel usage)** | PascalCase, no prefix | `MaxFramesInFlight`, `static constexpr uint32_t MaxSteps = 8;` |
| Enum | always `enum class`, PascalCase; enumerators PascalCase; braces as in §2 | `enum class BodyType` with `Static = 0, Dynamic, Kinematic` |
| Member named like its type **(Onyx)** | Declare it with the namespace-qualified type; GCC rejects the unqualified form because the member changes the meaning of the name inside the class ([basic.scope.class], `-Wchanges-meaning`) | `Onyx::BodyType BodyType = Onyx::BodyType::Dynamic;` |
| Macro | `OX_` + UPPER_SNAKE. **(Onyx)** no unprefixed macros (Hazel's `BIT` becomes `OX_BIT`); the only exceptions are EnTT's configuration macros in `Onyx/Scene/EnTT.h` (`ENTT_USE_ATOMIC`, `ENTT_ASSERT`) and the third-party glue in `Vendor/Integration/` | `OX_CORE_ASSERT`, `OX_BIND_EVENT_FN` |
| Template parameter | `T`, or short PascalCase | `template<typename T, typename... Args>` |
| Acronym **(Onyx: exact list)** | Upper case in every identifier, reflected or wire name, file and folder, with a digit suffix kept (`SHA256`); the list below is the only one | `UUID`, `GetEntityByUUID()`, `GPUError`, `JSONWriter`, `Tests/GPU/` |
| File | PascalCase, named after its main type | `SceneRenderer.h`, `SceneRenderer.cpp` |
| Folder | PascalCase, one per module | `Onyx/Source/Onyx/Renderer/` |
| Precompiled header | lowercase | `oxpch.h` |
| Third-party headers | keep their own names | `<glm/glm.hpp>`, `<entt/entt.hpp>` |

**(Onyx)** No C or C++ identifier may equal a Win32 A/W function-like macro (`GetEnvironmentVariable`,
`CreateDirectory`, `LoadImage`, `DrawText`, `GetObject`, `MessageBox`, …): `<windows.h>` renames it in Windows
translation units, a build break only Windows shows. Nor may any identifier be `near` or `far`: `<minwindef.h>`
defines both as empty macros, also through `vulkan.h` (write `nearClip`, `farClip`). The layering lint holds both lists
(`docs/Architecture.md` D62, §4).

**Acronyms (Onyx, `docs/Architecture.md` D87).** The list, mirrored by `Scripts/Acronyms.json` (authoritative for the
tools: Core's reflected-name assertion and lint rule F14 both read it):

`AABB AO API ASCII CLI CPU CRC CSM DFG DPI ELF EV FNV GPU GTAO GUI HDR IBL ID IO JSON LUT MCP MSAA OS PBR PCF PNG RHI
RNG RPC SDF SDK SHA SRGB TCP UI URL UTF UUID VFS`

- Written exactly so in PascalCase and in camelCase after the first word: `GPUTimerPool`, `ToJSON`, `SRGBToLinear`,
  `FNV1a64`, `IOError`, `ScriptAPI`; a camelCase name that starts with one writes it in lower case: `jsonText`,
  `gpuIndex`, `uuidSeed` (clang-tidy's camelBack rule).
- An acronym is upper case in reflected and wire names too (`"GPU"`, `"UUIDSeed"`, `"SHA256"`, `Kind: "GPUError"`), so
  JSON, Lua, automation and C++ never disagree.
- **Not acronyms:** third-party proper names keep their spelling (`ImGui`, `ImGuizmo`, `EnTT`, `NVRHI`, `GLFW`,
  `Vulkan`, `MoltenVK`, `Lua`, `Jolt`, `Mesa`, and the vendor directory names such as `NlohmannJson`), `glTF` is
  `Gltf` inside identifiers, unit abbreviations are words (`WaitMs`, `DurationMs`), and third-party API names stay
  as they are (`nvrhi::CpuAccessMode`).
- A new acronym joins the list in `Scripts/Acronyms.json` and this table in the same reviewed change.

## 2. Formatting

- **Indentation:** tabs (tab width 4). Contents of `namespace` blocks are indented one level, and a blank line follows
  the opening namespace brace and precedes the closing one (as in the official guide's example).
- **Braces:** Allman (own line) for classes, structs, functions, enums (always: clang-format cannot keep a one-line enum
  with Allman enum braces), and control flow. The namespace brace goes on the same line: `namespace Onyx {`. Lambda
  bodies open on the same line.
- **Access specifiers** sit at the column of the class braces, one level left of the members.
  The same specifier may repeat to group sections (for example methods, then data).
- **Constructor initializer lists** always go on the next line, indented: `: m_Specification(specification)`, even
  when short (clang-format cannot limit one-line lists to empty bodies). The body brace goes on its own line.
- **One-line bodies** only inside class definitions, for a member whose definition fits on one line, as Hazel writes
  accessors, short forwarding members and empty bodies: `Window& GetWindow() { return *m_Window; }`. Outside a class
  definition every body spans lines; an empty one is `{}` on the line after the declaration.
- **Single-statement `if`/`for`/`while`** may drop the braces. The statement then goes on the next line, never on the
  same line.
- **Pointers and references** bind to the type: `Layer* layer`, `const std::string& name`, `char** argv`.
- **`const`:** leading for types, trailing for member functions: `const Ref<Scene>& GetScene() const`.
- **Spacing:** a space after `if`/`for`/`while`/`switch`/`catch`, none before a call's `(`,
  spaces around binary operators. A wrapped expression's continuation line starts with the operator.
- **Templates:** `template<typename T>`, with no space before `<`.
- **Braced initialization** has spaces inside the braces: `glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };`.
- **Switch:** `case` labels are indented one level inside the switch braces.
- **Line length (Onyx):** 120 columns, a tab counting to the next multiple of 4, enforced by clang-format and, in the
  comments and raw string literals that clang-format leaves as they are, by `CheckFiles.py` rule F19, which measures
  every line of a C, C++ or GLSL file.
- **Files (Onyx):** UTF-8, LF line endings, a final newline, no trailing whitespace.

```cpp
namespace Onyx {

	class Scene
	{
	public:
		Scene();
		~Scene();

		Entity CreateEntity(const std::string& name = std::string());
		bool IsRunning() const { return m_IsRunning; }
	private:
		void OnPhysicsStart();
	private:
		entt::registry m_Registry;
		uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;
		bool m_IsRunning = false;

		friend class Entity;
	};

}
```

## 3. File structure

- Each header begins with `#pragma once`. Include guards are not used.
- Engine includes use the full path from the module source root, in quotes: `#include "Onyx/Core/Base.h"`.
- In a `.cpp`, includes go in this order, with a blank line between groups:
  1. `#include "oxpch.h"`, in the targets that precompile it (`Onyx`, `OnyxTools`, `OnyxEditorLib`, `OnyxTestSupport`
     and the test executables; Design/Testing.md §9.5 F7); the other targets' sources start with group 2
  2. the file's own header
  3. other Onyx headers
  4. third-party headers, in angle brackets
  5. the standard library
- A header includes its project headers first, then third-party headers, then the standard library.
- Prefer one primary type per file. Tightly related small types may share a file, such as `Components.h`.
- Inside a `.cpp`, put file-local helpers in an anonymous namespace or mark them `static`. Static member
  definitions come first, then member functions in declaration order.

## 4. Language usage

- **Readability first** (official guide, Etiquette §2): name symbols descriptively and write straightforward code that
  reads like prose. Prefer a plain loop or a named helper over template metaprogramming or chained functional
  constructs when it reads better.
- C++20. Use only features that GCC 13, Clang 17, MSVC 19.38 and Apple Clang 16 all support; the banned-feature list
  is in `docs/Architecture.md` §1.
- Ownership: `Scope<T>` is `std::unique_ptr<T>` (made with `CreateScope<T>(...)`), and `Ref<T>` is `std::shared_ptr<T>`
  (made with `CreateRef<T>(...)`). Raw pointers and references never own anything. **(Onyx)** A class whose
  constructor is private, so that only its static factory creates it (`File::OpenRead`, `Process::Start`,
  `PakFile::Open`), is made inside that factory as `Scope<T>(new T(...))` or `Ref<T>(new T(...))`, because
  `std::make_unique` and `std::make_shared` cannot reach a private constructor.
- Use `nullptr`, `enum class`, and C++ casts (`static_cast` and so on). Never use C-style casts.
- Use `auto` only where the type is obvious or unwieldy, such as iterators, lambdas or `CreateRef<T>` results.
- Prefer default member initializers to assignments in constructors: `bool m_Running = true;`.
- **(Onyx)** Every class-type member of a public aggregate (a struct with public fields that callers initialize, such as
  `Error`, specifications and components) has an explicit default member initializer, `= {}` when the default is the
  empty value: `std::string Message = {};`. With `-Wextra` and warnings as errors, GCC 16 and Clang 23 reject aggregate
  and designated initializers that omit a member without one (`-Wmissing-field-initializers`,
  `-Wmissing-designated-field-initializers`), such as `Error{ ErrorCode::NotFound, "x" }`.
- Write defaulted special members explicitly (`= default`). Give polymorphic bases a virtual destructor.
- Assertions: `OX_CORE_ASSERT(cond, "Message")` in the engine and `OX_ASSERT` in client code. Both are compiled out of
  Dist builds. `OX_CORE_VERIFY` always evaluates its condition. Asserts catch programmer errors only. Handle
  invalid *data*, such as files, scripts or RPC input, with error returns and log messages, never with asserts.
- Logging: `OX_CORE_TRACE/INFO/WARN/ERROR/CRITICAL` in the engine and `OX_TRACE/...` in applications.
- Events: handlers are `bool OnXxx(XxxEvent& e)`, bound with `OX_BIND_EVENT_FN(Class::Method)`.
- Profiling: put `OX_PROFILE_FUNCTION()` / `OX_PROFILE_SCOPE("Name")` on hot paths. They are no-ops unless profiling is
  enabled.
- Use `const` everywhere it applies. Pass non-trivial types by `const&`, and mark getters `const`.
- Multithreaded code uses `std::scoped_lock`. State a type's threading contract in a comment on the type.

## 5. Comments

- Use `//` comments in sentence case. Prefer *why* comments; add a short *what* comment when the code cannot be made
  self-explanatory. Section markers such as `// Physics` are fine.
- Every public engine API in a header gets a short `//` comment above it that states the contract
  (ownership, threading, units, error behaviour). Doxygen markup is not used.
- **(Onyx)** Don't commit `TODO`s. If one can't be avoided, write `// TODO(Area): KI-<WP>-<n> ...` and add the matching
  known-issue file `docs/KnownIssues/KI-<WP>-<n>.md` (one file per issue, `docs/Architecture.md` D67).

## 6. Shaders (GLSL)

Shaders follow Hazel's prefixes: `a_` for vertex attributes, `v_` for stage-to-stage varyings, `u_` for
uniform blocks, samplers and textures, and `o_` for fragment outputs. Functions are PascalCase and locals camelCase.
File and binding layout rules are in `docs/Architecture.md` §13.3–§13.4. Tools enforce both: the binding-reflection
test asserts the prefix of every reflected interface variable, and `CheckFiles.py` rule F12 checks function names
(`docs/Design/Testing.md` §9.5).

## 7. Third-party code

Code under `Vendor/<Name>/` keeps its upstream style and is never reformatted. The Onyx-written glue in
`Vendor/Integration/` follows `.clang-format` but is exempt from naming checks, because it defines third-party macros
(for example `luai_makeseed`). Wrap third-party APIs in Onyx types at
module boundaries, so third-party naming doesn't leak into public engine headers unless it has to (glm types are
fine everywhere).

## 8. Changes

- **2026-12-14, orchestrator amendment 2.amend-4:** `ASCII` joins the §1 list and `Scripts/Acronyms.json`, because
  Platform's `IsASCIILetter` and `ToASCIIUpper` (WP 2.4) and the amendment's `EqualsIgnoringASCIICase` write it as an
  acronym (`docs/Decisions.md`, 2.amend-4); no other rule changed.
- **2026-12-03, WP 2.0:** §4 gains the rule that every class-type member of a public aggregate has an explicit default
  member initializer (`std::string Message = {};`), because GCC 16 and Clang 23 with `-Wextra` and warnings as errors
  reject aggregate and designated initializers that omit such a member (`docs/Decisions.md`, "2026-12-03 — WP 2.0
  skeleton (bootstrap commit)", D-d). Design/Core.md, Design/Scene.md §3.4 and `docs/Architecture.md` §7 show the
  initializers; other design sketches state contracts and may omit them, as they may write compact enums (WP 1.5 entry
  below), while committed code always carries them. The bootstrap review added, in the same entry: §2's one-line
  bodies follow what Hazel's sources write and clang-format can enforce, so inside a class definition any member whose
  definition fits on one line takes one (the rule named only trivial accessors and empty bodies, which clang-format
  cannot tell from other short members, and Hazel's `Event::ToString` is such a member), while every body outside a
  class definition spans lines, an empty one as `{}` (`.clang-format` `Empty: false`); §3 exempts the targets that do
  not precompile `oxpch.h` (`OnyxEditor`, `OnyxPlayer` and `OnyxCooker`, which have few sources, and
  `OnyxShaderTools` and `OnyxShaderCompiler`, which have no Onyx dependency; Design/Testing.md §9.5 F7); §4 says how a
  factory makes a class whose constructor is private. The one-line rule became less strict; no other rule changed
  meaning. The orchestrator confirmed the one-line rule (same entry, D-e).

- **2026-12-02, Phase 1 gate:** the macOS compiler floor is Apple Clang 16 (Xcode 16.0; U7, `docs/Architecture.md`
  D104), so §4 names Apple Clang 16. No naming or formatting rule changed.

- **2026-12-01, design revision round 2:** the acronym rule is exact (§1 list, `Scripts/Acronyms.json`, Arch D87) and
  applies to reflected and wire names; the design documents were renamed to it (`GPUError`, `JSONWriter`, `SHA256`,
  `MCPAdapter`, `IOError`, `ScriptAPI`, `Tests/GPU/`). `near` and `far` are banned identifiers. Platform-specific
  sources follow `<OS>/` directories or `<Name><OS>.cpp` suffixes (Arch D88).

- **2026-12-01, design revision round 1:** `TODO`s cite a known-issue file `KI-<WP>-<n>` (D67); GLSL naming is
  enforced by tools (reflection test, CheckFiles F12); C and C++ identifiers never equal Win32 A/W macro names (D62).
  No naming or formatting rule changed meaning.

- **2026-12-01, Phase 1 consistency review (WP 1.5):** the formatting rules follow what clang-format 23 can enforce
  (Design/Testing.md §9.1): enums always take Allman braces and initializer lists always start on the next line. Added
  the rule for members named like their type (GCC), the `s_`/`g_` tidy note and the EnTT macro exception. Design
  documents may keep compact sketches (one-line enums, abridged bodies) because they state contracts; committed code is
  what clang-format produces.

- **2026-12-01, Phase 1:** reconciled with the official Hazel Developer Guide (`docs/Research/HazelGuide.md` §4). No
  existing rule changed meaning. Added: "Readability first" (§4, R1); *why*-first comments with *what* comments allowed
  where code cannot explain itself (§5, R2); `s_` for function-local static variables and "constness wins" for
  `static constexpr` constants (§1, R3); the blank lines inside namespace braces (§2, from the guide's example); the
  pointer to the banned C++20 features in `docs/Architecture.md` §1; the provenance note (R5). The guide's
  code-ownership rule (R4) is a process rule and lives in `AGENTS.md` (`docs/Architecture.md` §17.1).
