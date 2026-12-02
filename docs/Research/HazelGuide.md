# Hazel Developer Guide: Official Rules vs `docs/CodeStyle.md`

Phase 1 research, 2026-12-01. The guide was retrieved, and **none of its rules contradict `docs/CodeStyle.md`**.
`CodeStyle.md` stays authoritative. The guide adds one principle that `CodeStyle.md` lacks (self-documenting code)
and one process rule (code ownership) that belongs in `AGENTS.md`.

## 1. Retrieval

| Attempt (browser User-Agent) | Result |
|---|---|
| `https://docs.hazelengine.com/HazelForEngineers/DeveloperGuide` | `curl: (28) Connection timed out after 30001 milliseconds` |
| `http://docs.hazelengine.com/HazelForEngineers/DeveloperGuide` | `curl: (28) Connection timed out after 30000 milliseconds` |
| DNS / sibling host | `docs.hazelengine.com` resolves to `194.163.44.24`. `https://hazelengine.com/` answers HTTP 200, so only the docs server is down. |
| `https://web.archive.org/web/2025/https://docs.hazelengine.com/HazelForEngineers/DeveloperGuide` | HTTP 200, redirected to snapshot **20260119024420** (24,616 bytes) |
| Wayback availability API, closest snapshot | **20260813123807**. Its body text is identical to the January snapshot. The CDX API answered "Temporarily Offline". |

Local copies (under `.cache/research/hazel-guide/`): `wayback2025.html`, `wayback20260813.html`, Hazel's
`.editorconfig` (`hazel-editorconfig.txt`), and `hazel-Application.h`, used as a tab-indentation sample.

Page structure: Developer Guide → *Etiquette* (1. Code Ownership, 2. Self-Documenting Code) → *Code Style* →
*Naming* → "To be continued...". The page has no formatting section. Formatting comes only from its single example.

## 2. The guide's rules (verbatim quotes)

**Code Style, intro:** "if you don't know what style to write your code in, look around! There's plenty of code, and
your goal is to blend in."

**Naming:**
- "Classes, functions, member functions, enums, namespaces, source code file names, and most other "titles" are
  always in Pascal Case (like the Win32 API and Microsoft's C# code style)."
- "Local variables (including parameters) are always camel case."
- "Private member variables are prefixed with m_ and then start with a capital letter (eg. m_VariableName)."
- "Static variables (either in a translation unit or class) are prefixed with an s_ and also start with a capital
  letter (eg. s_StaticVariable)."

**Example (structure only; the 20-line snippet itself is in the local copy):**
- `namespace MyNamespace {` has its brace on the same line. Contents are indented one level, with a blank line after
  the opening brace and before the closing `}`.
- File scope: `static int s_StaticInt = 0;` and `static void MyFunction();`. A file-static function has no prefix.
- `class ExampleClass` and its methods use Allman braces. `public:` / `private:` sit at the class-brace column.
- `void ThisIsMyFunction(int inputVariable)`, `m_MemberVariable = inputVariable;`,
  `std::string localVariable = ...;`, and a default member initializer `int m_MemberVariable = 0;`.

**Self-Documenting Code (Etiquette §2):** the guide asks for "easy-to-read, good, clean code ... naming symbols
descriptively, preferring verbose descriptive code to auto-generated templates or functional style programming".
It continues: "Your code should ideally be able to read like an English book as much as possible. If you can make your
function make more sense by expanding variable names or adding extra comments - do that!"

**Code Ownership (Etiquette §1):** don't modify code you don't own without an important reason, and tell the owner
first. In an emergency, inform the technical director.

## 3. Differences vs `docs/CodeStyle.md`

| # | Topic | Official guide | `CodeStyle.md` | Verdict |
|---|---|---|---|---|
| 1 | Types, functions, methods, enums, namespaces, file names | PascalCase | PascalCase (§1) | Consistent |
| 2 | Locals and parameters | camelCase | camelCase, also lambda parameters | Consistent (Onyx extends) |
| 3 | Private members | `m_` + capital | `m_` for private **and protected** | Consistent (extension matches Hazel sources) |
| 4 | Static variables, TU or class scope | `s_` + capital | `s_` for static data members and file-scope statics | Consistent |
| 5 | Function-local `static` variables | not covered | not covered | **Gap in both**, see R3 |
| 6 | Public struct fields, constants, globals, macros, template params, acronyms, enum class | not covered ("most other titles" PascalCase) | Explicit rules, partly marked **(Onyx)** | No conflict. The guide defers to existing code. |
| 7 | Braces / namespace indentation / access specifiers | shown in the example | §2, same layout | Consistent |
| 8 | Indentation character | The example *renders* with 4 spaces (mdBook HTML) | Tabs, width 4 | Consistent. Hazel's `.editorconfig` has `indent_style = tab`, and `Hazel/src/Hazel/Core/Application.h` has 51 tab-indented lines and 0 space-indented ones. The spaces are a rendering artifact. |
| 9 | Line endings / final newline | not covered (Hazel `.editorconfig`: `end_of_line = lf`, `insert_final_newline = true`) | LF + final newline (§2) | Consistent |
| 10 | Readability principle | Self-documenting code; descriptive names; avoid template/functional cleverness where plain code reads better | Not stated | **Gap**, see R1 |
| 11 | Comments | "adding extra comments" when it helps | "explaining *why* rather than *what*" (§5) | Compatible, needs one clarifying sentence (R2) |
| 12 | Code ownership | Process rule | Not applicable to a style doc | Belongs in `AGENTS.md` (R4) |
| 13 | Provenance note in `CodeStyle.md` | Guide now retrieved | Says the site refused connections and rules were inferred | Update the note (R5) |

## 4. Recommendations (for the orchestrator; this research did not edit `CodeStyle.md`)

- **R1:** Add a "Readability first" rule to `CodeStyle.md` §4. Prefer descriptive names and straightforward code.
  Avoid template metaprogramming or chained functional constructs where a plain loop or a named helper reads better.
  Rationale: this is the guide's main engineering principle.
- **R2:** Extend §5: "Prefer *why* comments; add a short *what* comment when code cannot be made self-explanatory."
  Rationale: this reconciles §5 with the guide's "adding extra comments".
- **R3 (Onyx):** State that function-local `static` variables also use `s_` (`static bool s_Initialized`).
  Rationale: this applies the guide's "static variables ... s_" literally and gives clang-tidy one rule.
- **R4:** Put "change only code within your task's scope, never edit `Vendor/`, and don't refactor unrelated code" in
  `AGENTS.md`. Rationale: this is the guide's code-ownership rule restated for agents.
- **R5:** Replace the provenance note with: "Official guide retrieved via the Wayback Machine (snapshots 2026-01-19 and
  2026-08-13, identical). No rule here contradicts it. Rules it does not cover are inferred from Hazel sources or
  marked (Onyx)."
