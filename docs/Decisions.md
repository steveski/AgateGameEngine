# Onyx Decision Log

Every deviation from `docs/Architecture.md` or a design document gets an entry here (Arch §17.6): date, context,
decision, consequences, affected documents. The affected documents are updated in the same commit, so this log is the
history and `docs/Architecture.md` the current state. Newest entry first. Only the orchestrator, `N.0` WPs and WP 12.6
edit this file (Roadmap §0).

## 2026-12-04 — WP 2.2 Core

**Context.** WP 2.2 (Roadmap Phase 2) implemented Core: the bodies behind the frozen Core headers of the WP 2.0 entry,
the template-bearing headers `Assert.h`, `Result.h`, `Reflection.h`, `Reflection/**` and `Events/Event.h`, which it
received by transfer and completed with their declarations unchanged (Arch D109), the module-private headers under
`Core/Internal/`, and the tests: 104 doctest cases in `Tests/Unit/Core/` (103 registered under `unit`, one pending on WP
2.4) and the helper test `Sweep: every finite float32 round-trips` (label `fuzz`), with their fixtures in
`Tests/Data/Core/` and `Tests/Data/Migrations/MigrationTest/`. The deviations below were found while building it and in
its fresh-context review, each verified on the dev box (openSUSE Tumbleweed; CMake 4.4.3, Ninja 1.13, Clang 23.1 with
lld, GCC 16.2, Python 3.13). F-a and F-b are the orchestrator's decisions on what they raised; F-b changes the number
rule of the canonical writer, so it also changes the contract comment of the frozen `Core/JSONWriter.h` and
`Scripts/OnyxJSON.py`. No pin changed and no Arch decision was added; D39 and §8.2 are refined.

### Tests

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Case names | Six cases of Core.md §9 are registered under reworded names, which §9 now carries: the `DebugDrawList`, `UUID` and `MigrateDocument` cases and the `Reflection` cases on `Length` and missing keys join their clauses with `,`, `while` or `and` instead of `;`, and the `Reflection` case on `GenerateJSONSchema` reads `Reflection: GenerateJSONSchema equals the fixtures in Tests/Data/Core/Schemas` instead of naming `Schemas/*.json`. The pinned `doctestAddTests.cmake` turns the `--list-test-cases` output into a CMake list (`string(REPLACE "\n" ";" …)`, then `foreach`), so a `;` splits a name: run by `cmake -P` over a stand-in executable that lists `Core: one; two`, it registered the tests `Core: one` and ` two`, and `OnyxUnitTests "--test-case=DebugDrawList: duration 0 lives one Advance"`, the first part of the design's name, selects no case ("test cases: 0 \| 0 passed \| 0 failed \| 104 skipped") and exits 0, so the case would never run while CTest reported a pass. `*` and `?` were already banned as `--test-case` filters (Testing.md §2.4; `RunTests.py` rejects a registered name that holds either), which the design's `Schemas/*.json` broke. Each case checks what its row names. Testing.md §2.4 now bans `;` as well, skill `onyx-build-test` repeats the rule, and the 22 case names of later work packages that held a `;` (Core.md §9 rows 2.4 and 5.1, Audio.md §14, Export.md §17, RHI.md §15, Scene.md §15, Testing.md §18) join their clauses the same way, so no later work package meets the split | Core.md §9; Testing.md §2.4, §18; Audio.md §14; Export.md §17; RHI.md §15; Scene.md §15; `.claude/skills/onyx-build-test/SKILL.md` |
| Default assert handler | `AssertHandler: the default handler logs the failure at Critical and aborts` (`Tests/Unit/Core/AssertHandlerTests.cpp`, beyond Core.md §9) proves §2.1's default handler in a helper child, `OnyxUnitTests --onyx-helper FailCoreAssertion`, which keeps that handler, and checks the `SIGABRT` (exit code 3 on Windows) and the Critical line on stderr. Starting the child needs Platform's `RunProcess` and `Paths::GetExecutablePath`, stubs until WP 2.4, so the case carries `OX_TEST_PENDING("2.4")` and its file transfers to WP 2.4 (Roadmap §0), which row 2.4, the Phase 2 cross-WP tests and Core.md §9's 2.4 row now name | Roadmap Phase 2 (row 2.4, cross-WP tests); Core.md §9 |

### JSON and reflection

| Item | Decision and evidence | Affected documents |
|---|---|---|
| `ParseJSON` | Step 2's pre-scan follows RFC 8259's grammar and also fails on an integer literal (no fraction or exponent) outside −2^63 to 2^64 − 1, as `ParseError` "the integer is outside the range -9223372036854775808 to 18446744073709551615" with line, column and pointer: nlohmann reads such a literal as a rounded double without an error, so its digits would change on the next write (`18446744073709551616.0`, a float literal, still parses). At a syntax error the pre-scan stops without a finding and nlohmann reports the error (step 4), so errors come in document order; nlohmann ends its input at a NUL byte, so where it accepts a text in which the pre-scan met a syntax error (`[1]`, a NUL byte, more text), that byte fails as "unexpected byte 0x00". `ParseJSON: a BOM is skipped, while comments, bad UTF-8, lone surrogates and overflow fail` checks each | Core.md §2.5 (Parsing) |
| Quoted input | A message that quotes input text (an unknown key, an enum value, a malformed token) quotes at most 64 bytes, cut at a UTF-8 boundary with `...` (`Utils::QuoteText`), and never copies ill-formed UTF-8, which a log entry or an RPC error could not carry (the canonical writer refuses it): such text is named "a string that is not valid UTF-8". A token that nlohmann's reason quotes ("last read: '…'", "number overflow parsing '…'") keeps at most its last 64 bytes, from a UTF-8 boundary, where the error is, after `...`, and an ill-formed byte there becomes `<0xNN>`; a `Pointer` names the input exactly, whatever its length. `ParseJSON: a long malformed token or key is quoted by 64 bytes` checks it with a 1 MiB string, a 1,000-digit number and a 1,000-byte repeated key | Core.md §2.3, §2.5 |
| Float range | The strict readers (`JSONObjectReader`'s float reads, `FromJSON`, `ValidateJSON`) take a float from any finite number within ±3.4028235e38, FLT_MAX's shortest float32 text (`Utils::FloatRangeLimit` in `Core/Internal/JSONNumber.h`), not within ±FLT_MAX: the canonical text `3.4028235e+38` of FLT_MAX reads back as a double just above FLT_MAX, so a bound of FLT_MAX would reject the writer's own text; every number within the limit rounds to a finite float32, while `3.4028236e38` and `1e39` fail. A generated schema gives a float component without a `Range` the bounds ±3.4028235e+38. `JSONObjectReader: the canonical text of every float reads back bit-exactly, the range limits included` checks it | Core.md §2.5 (JSONObjectReader, Strict reading) |
| Float bounds | The readers round a number to float32 and compare it with its bounds rounded to float32 (`Utils::IsWithinFloatBounds`), so every stored value lies within its bounds and the text that the writer gives a float within them reads back (the text `0.1` of `0.1f` meets a bound given as `0.1f`, although the double 0.1 lies below it). A generated schema states the declared bounds, which a JSON Schema validator compares with the number as written, so the two disagree on a value that rounds to the same float32 as a bound: `1e-50` against an exclusive minimum 0 (the reader rejects it, as it rounds to 0; the schema accepts it) and `0.00099999999` against a minimum 0.001 (the reader accepts it, as it rounds to `0.001f`; the schema rejects it). F-a accepts the gap, and `KI-2.2-1` records it | Arch D39; Core.md C9, §2.5 (Strict reading); `docs/KnownIssues/KI-2.2-1.md` |
| Rewrites of float32 values | Under the float32 rule that Arch §8.2, Core.md C6 and §2.5 and the contract of the frozen `Core/JSONWriter.h` stated (fmt's float32 form, `1e7f` → `1e+07`), Core.md §4 invariant 2 (`WriteJSON(ParseJSON(WriteJSON(x)))` = `WriteJSON(x)`) failed for a float32 value from 1e7 up to 1e16 in magnitude whose shortest float32 digits are not its exact value: fmt's float32 form `1.2345679e+08` of `123456792` reads back as the double `123456790`, which is no float32 value, so the next write took the double form `123456790`, stable from then on. A probe of `Scripts/OnyxJSON.py`, which writes the same bytes, changed 10,259 of 100,000 random float32 bit patterns (Python's `random.Random(1234)`) once, none twice, all inside [1e7, 1e16), and none once its float32 form took fixed notation up to decimal exponent 15, the double form's threshold. `OnyxJSON.py --check`, which knows no field types, also reported the engine's text of a `Vec3` field holding `123456792f` (`{"Translation": [1.2345679e+08, 1, 2.5]}`) as not in the canonical layout. F-b changes the rule, so no known issue remains: the engine and `OnyxJSON.py` write such a value in fixed notation, its shortest float32 digits followed by zeros (`123456790`), which reads back as the same float32 and is written again unchanged, and `JSONWriter: a rewrite keeps the text of every number` checks invariant 2 without exception | Arch §8.2; Core.md C6, §2.5; Testing.md §10.2; Scene.md §6.1, §6.3; `Core/JSONWriter.h` (contract comment); `Scripts/OnyxJSON.py` |

### Logging and build information

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Log messages | `LogEntry.Message` replaces each byte of ill-formed UTF-8 with U+FFFD as the ring copies it, still at most 4,096 bytes, cut at a UTF-8 boundary, so every ring entry is valid UTF-8 and a `log.read` page always passes `ValidateJSON` and the canonical writer, which refuse ill-formed UTF-8 (§2.5); spdlog passes a message's bytes through, and a Lua string may hold any bytes. `LogRing: a byte of ill-formed UTF-8 becomes U+FFFD, so every page validates and writes` checks it | Core.md §2.2 |
| `BuildInfo::Platform` | It comes from `Core/BuildInfo<OS>.cpp` (`BuildInfoLinux.cpp`, `BuildInfoWindows.cpp`, `BuildInfoMacOS.cpp`, behind the module-private `Detail::GetBuildPlatform()`), which `ox_filter_platform_sources` compiles only for its OS (Arch D88), not from predefined macros: lint L5 allows no OS `#if` in Core (Arch §4), and `BuildInfo.inc` (`cmake/OnyxBuildId.cmake`) carries only the engine version, build ID and configuration. `Architecture` and `Compiler` come from architecture and compiler macros (`__x86_64__`, `_M_X64`, `__aarch64__`, `_M_ARM64`, `__apple_build_version__`, `__clang_major__`, `_MSC_VER`, `__GNUC__`), which L5 allows. `BuildInfo: GetBuildInfo names this build and its environment` checks the values on this host; the Phase 2 gate's CI first compiles the Windows and macOS files | Core.md §2.7 |

### Orchestrator decisions

| ID | Decision | Affected documents |
|---|---|---|
| F-a | Confirmed as a refinement of Arch D39 and Core.md C9: the strict readers round a number to float32 and compare it with its bounds rounded to float32, while a generated schema states the declared bounds, so reader and schema may differ on a value that rounds to the same float32 as a bound, since Float fields store float32 (Core.md §2.6) and JSON Schema has no rounding. The reader is authoritative: commands check their params with it (`FromJSON` into `TParams`, Automation.md §2.3; `ValidateJSON`, Core.md §7), so an agent sees the reader's error with its pointer. Writing each bound's float32 rounding boundary into the schema would close the gap but show agents bounds that nobody declared (a value just below 0.001 for a declared 0.001), so no fix is planned; `KI-2.2-1` records the gap | Arch D39; Core.md C9, §2.5; `docs/KnownIssues/KI-2.2-1.md` |
| F-b | Option (a), so the rewrite leaves no known issue: the canonical writer writes a float32 value whose shortest float32 digits have a decimal exponent from 7 to 15 (a magnitude in [1e7, 1e16)) in fixed notation, as the double form already does there: its shortest float32 digits followed by zeros (`1e7f` → `10000000`, `123456792f` → `123456790`); every float32 in that range is an integer, so the text never has a fraction. Below 1e7, from 1e16 on and for doubles nothing changes, so both forms now take fmt's notation for a double, fixed for decimal exponents −4 to 15. A reader that takes the text `123456790` as a double gets 123456790.0, whose double form is the same text; `ParseJSON` and `OnyxJSON.loads` read it as the integer 123456790, which both writers write verbatim; a Float field reads it as `123456792f` again. So `WriteJSON(ParseJSON(WriteJSON(x)))` = `WriteJSON(x)` holds for every value (Core.md §4 invariant 2, without exception), and `OnyxJSON.py --check` accepts what the engine writes. Option (b) would have kept fmt's float32 form and made the one-time change an exception to invariant 2. This amendment changes the contract comment of the frozen `Core/JSONWriter.h` (no declaration), Arch §8.2, Core.md C6 and §2.5, Testing.md §10.2, the wording of Scene.md §6.1 and §6.3 ("shortest float32 digits", not "form") and `Scripts/OnyxJSON.py`: its number formatting, its self-test vectors (five float32 vectors now expect fixed notation, `10000000`, `16777216`, `16777215`, `100000000` and `10000000000`; new float32 vectors are 1e7's neighbours `9999999` and `10000001`, `123456792f` and its negative as `123456790` and `-123456790`, `10000001024f` as `10000001000`, `1e15f` as `1000000000000000` and the float32 values below, nearest to and above 1e16 as `9999999000000000`, `1e+16` and `1.0000001e+16`; two new double vectors, `123456790` and `9999999000000000`, are the texts of `123456792f` and of the float32 below 1e16 read as doubles) and the case "a rewrite keeps the text of every number". Verified with Python 3.13 on 12,457,827 float32 values, 3,170,293 of them in [1e7, 1e16) (1,000,000 bit patterns of `random.Random(20261204)`, 1,000,000 random values of both signs in [1e7, 1e16), 2,000 bit patterns on each side of every power of ten from 1e7 to 1e16, with both signs, and of 2^23, 2^24, 2^53 and 2^54, and every float32 from 1e7 to 1e7 + 2^20 and from 2^53 to 2e16): each text reads back as the same float32 and rewrites byte-identically, alone and inside a canonical document, with at most 9 significant digits; inside [1e7, 1e16) it is the previous rule's text in fixed notation, outside it equals that text, as it does for 1,386,611 doubles (1,000,000 random bit patterns, 200,000 random values in [2^23, 2^54) and their integer parts), which also read back exactly and rewrite byte-identically; over 1,220,061 bit patterns the text equals fmt 12.1.0's `{}` of the float (`{:.9g}` for `0x15AE43FD`; the pinned spdlog's bundled fmt) with exponents 7 to 15 written in fixed notation. WP 2.2 changes `Utils::AppendJSONNumber`, its writer tests and the fixtures `Tests/Data/Core/Canonical.json` and `CanonicalCompact.json` to match | Arch §8.2; Core.md C6, §2.5; Testing.md §10.2; Scene.md §6.1, §6.3; `Onyx/Source/Onyx/Core/JSONWriter.h` (contract comment); `Scripts/OnyxJSON.py` |

**Consequences.** Core is complete for Phase 2. WP 2.4 builds its pak, VFS and file code on Core's CRC-32, `Buffer`,
`Error` and `Log`, receives `Tests/Unit/Core/AssertHandlerTests.cpp` and removes its `OX_TEST_PENDING("2.4")` marker,
and writes `Log: SetFile appends and reopens` and `Log: SetFile renames a log file of 16 MiB or more to .old` in
`T/Unit/Platform/LogFile*` (Core.md §9). The `windows`, `windows-min` and `macos` CI jobs first build Core and run its
`unit` tests at the Phase 2 gate push (Arch D108): the aggregate member probe under MSVC 19.38 and Apple Clang 16,
`BuildInfoWindows.cpp` and `BuildInfoMacOS.cpp`, and other CRTs' `strtod` under
`JSONWriter: 100,000 random float32 values round-trip exactly` (Core.md §8); a failure there is fixed at that gate or
recorded in a `KI-2-<n>` file. No lint rejects a `;` in a case name yet (`RunTests.py` sees only the registered parts),
so reviews check Testing.md §2.4's rule until `2.amend-2` adds that check (below). Under F-b every committed Onyx JSON
document (`Scripts/*.json`, `Scripts/Ci/Jobs.json`, `Vendor/Vendor.json`) is still canonical, so none is rewritten.
Orchestrator amendment `2.amend-1` commits this entry with the documents it names, the contract comment of
`Core/JSONWriter.h` and `Scripts/OnyxJSON.py` among them, except `docs/KnownIssues/KI-2.2-1.md`, which WP 2.2's commit
adds. The amendment lands before that commit, whose writer, tests and fixtures follow F-b, and until WP 2.2 lands the
citations in Arch D39, Core.md C9 and §2.5 name a file that `main` lacks. `2.amend-1` records WP 2.2's deviations
only, so the three code notes of the WP 2.3 bootstrap review that the WP 2.3 entry assigned to it (`CheckAgentDocs.py`
compares a hard rule's indented continuation paragraph too, the name diffs of `NewWorkPackage.py check` and
`OnyxGit.py` pass `--ignore-submodules=none`, and 12 Python lines over 120 columns are reflowed) move to the next
orchestrator amendment, `2.amend-2`, which also adds a check that fails on a `;` in a doctest case name, with a
self-test case. No pin changed.

**Affected documents.** Arch D39, §8.2, §17.6; Roadmap Phase 2 (row 2.4, cross-WP tests); Core.md C6, C9, §2.2, §2.3,
§2.5, §2.7, §9; Testing.md §2.4, §10.2, §18; Audio.md §14; Export.md §17; RHI.md §15; Scene.md §6.1, §6.3, §15;
`Onyx/Source/Onyx/Core/JSONWriter.h` (contract comment); `Scripts/OnyxJSON.py`;
`.claude/skills/onyx-build-test/SKILL.md`; `docs/KnownIssues/KI-2.2-1.md`.

## 2026-12-03 — WP 2.3 tooling (bootstrap commit)

**Context.** WP 2.3 (Roadmap Phase 2) built the tooling as the third and last bootstrap commit (Arch D74, §17.3):
`RunTests.py`, `PreCommit.py` and `NewWorkPackage.py` with their shared git module `OnyxGit.py`, the lints
`Format.py`, `Tidy.py`, `CheckLayering.py`, `CheckFiles.py` and `CheckAgentDocs.py` with their data
(`LayeringRules.json`, `CMakeCompat.json`, `AgentDocsRules.json`, `TestLabels.json`, `ToolVersions.json`), the hooks
`.githooks/{pre-commit,commit-msg,post-commit,pre-push}`, `.github/workflows/ci.yml` with `Scripts/Ci/Jobs.json`, the
final `.clang-tidy` and `.clangd`, the lint CTests under `Tests/Lint/` (19 in Clang presets, 16 in GCC presets) and the
skills `onyx-build-test` and `onyx-code-style`. Its parts (commit gate, runner, structure lints, style lints, agent
documents and CI) were built separately and joined by an integrator, who ran every self-test, real `wp` gates and an
end-to-end trial in a clone: the three bootstrap commits, the hooks, `--gate wp` and `--gate phase`, and the creation
of WPs 2.1 and 2.2 with `NewWorkPackage.py`. The deviations below were found on the way and in the fresh-context
review of that first version, whose findings the rows that name "the first version" resolve, each verified on the dev
box (openSUSE Tumbleweed; CMake 4.4.3, Ninja 1.13, Clang 23.1 with lld, GCC 16.2, clang-format and clang-tidy 23.1.2,
Python 3.13, git 2.56; ccache, podman and `llvm-ar` are not installed). E-a to E-d are the orchestrator's decisions on
what they raised. No pin changed and no Arch decision was added; D47, D74 and Arch §1, §2, §8.2, §16.6, §16.7, §17.3
and §17.5 are refined.

### Commit gate (`PreCommit.py`, `NewWorkPackage.py`, `OnyxGit.py`)

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Patch-ids | Every patch-id is `git patch-id --stable` over one tree-to-tree diff with fixed options (`Scripts/OnyxGit.py`): `git -c core.quotePath=true -c core.attributesFile=<null device> -c core.bigFileThreshold=512m -c diff.suppressBlankEmpty=false --attr-source=<new tree> diff` with `--no-color`, `--no-ext-diff`, `--no-textconv`, `--full-index`, the `a/` and `b/` prefixes, `--no-relative`, `--submodule=short`, `--ignore-submodules=none`, the myers algorithm, `--indent-heuristic`, `-U3`, `--inter-hunk-context=0`, `-M50%` and `-l1000`, with `--config-env` resetting every `diff.<driver>.binary` key that a configuration sets to `auto` (`-c` would split a driver name that holds `=`), run with `GIT_ATTR_NOSYSTEM=1` (no `$(prefix)/etc/gitattributes`) and without `GIT_DIFF_OPTS`, which git lets override `--unified`; `512m`, `false` and `auto` are git's defaults, and `--ignore-submodules=none` lists every gitlink change as a tree diff does by default, so no patch-id of a default configuration changed (the pinned values below hold). Every git process that `OnyxGit.py` starts runs with `GIT_NO_REPLACE_OBJECTS=1`, so a replacement ref (`git replace`), a local ref that no clone fetches by default, changes no patch-id, tree, message or history that the gate and the audit read. While `$GIT_DIR/info/attributes` of the common directory holds an attribute line, which git applies to every diff, also under `--attr-source`, no patch-id is computed (`GitError`, exit 4, naming the file and the line). The design named the plain `git diff --cached HEAD \| git patch-id --stable` and `git show <commit> \| git patch-id --stable`, which a clone cannot reproduce (D113). Evidence: a binary change gave `96b65cd7…` with `core.abbrev=7` and `bdc054c5…` with 12, but `e5125466…` for both with `--full-index`; a working-tree `*.x -diff` attribute moved a tree diff from `f52d4d30…` to `6ace7832…` unless `--attr-source` was given; `diff.mnemonicPrefix`, `diff.noprefix` and `diff.context=5` gave `a6f9aeeb…`, `51e55ae7…` and `37674650…`, while the fixed options always gave `31142514…`, which equals the plain `git show HEAD \| git patch-id --stable` in a default configuration; a `*.txt -diff` line in `.git/info/attributes` moved a commit's patch-id from `32cfa2a5…` to `a7f98d9b…` before the refusal existed. With the earlier fixed options, a commit made through the real hooks while `GIT_DIFF_OPTS=--unified=1` was exported, or `diff.suppressBlankEmpty=true` set, passed `PreCommit.py audit` only with that setting ('the Reviewed-by: patch 136f5ef0… is not the commit's patch-id fd1925d3…' without it); on a commit with empty context lines in two hunks, a gitlink, a `diff=foo` file and a binary file, `GIT_DIFF_OPTS=-u1`, `diff.suppressBlankEmpty=true` (git prints an empty context line without its space, and `git patch-id` then hashes the next hunk or file header into the hunk), `core.bigFileThreshold=1`, `diff.default.binary=true` (the driver of every file without a `diff` attribute), `diff.foo.binary=true` and `diff.ignoreSubmodules=all` or `submodule.Lib.ignore=all` moved its patch-id from `a10d4cbb…` to `f1e4b56a…`, `02aa9d55…`, `b472d475…`, `acf27753…`, `56e5d29d…` and `333ad186…`, and a replaced blob moved a text change's from `f1d02754…` to `d22a59be…`. The options now give `a10d4cbb…` and `f1d02754…` under each (plain git still `d22a59be…` for the replaced blob), and commits made through the hooks with `GIT_DIFF_OPTS=-u1`, `diff.suppressBlankEmpty=true`, `core.bigFileThreshold=1` or `diff.default.binary=true`, or with a blob of `HEAD` replaced, pass the audit without it and in a fresh clone; `diff.orderFile`, `diff.colorMoved`, `diff.<driver>.textconv`, `.command` and `.algorithm`, `core.autocrlf` and `patchid.verbatim` moved none. `Lint: OnyxGit self-test` checks each of these settings (each changes what plain `git show` prints for its commit, none the helpers' patch-id) and a replaced blob and commit, and pins the patch-ids of a fixed change of every kind that takes part in one (a text edit, a binary change, a mode change, a rename into a new directory and an added file: `f50959db…`, its root commit `fdc354f8…`) as git 2.56 computes them, so every git that runs it checks that it computes the same values (KI-2.3-1) | Arch §17.3 (Enforcement, Bootstrap); Testing.md §10.3 (commit-msg, record-review, audit), §18; `docs/KnownIssues/KI-2.3-1.md` |
| Rebases | A review survives a conflict-free rebase only when the rebase leaves the three context lines of each hunk alone, because patch-id hashes them. Evidence: `-U3` gave `05f15a3c…` and `-U5` `400f7d8c…`; a change two lines away from a hunk gave `e0d0e89b…`, while `git merge-file` reported 0 conflicts. E-a accepts it | Arch §17.3; Testing.md §10.3, §18; Roadmap Phase 2 acceptance |
| Git 2.41 | The global option `git --attr-source=<tree>`, which every patch-id needs, arrived in git 2.41.0 (its release notes: "`git --attr-source=<tree> cmd $args` is a new way to have any command to read attributes not from the working tree but from the given tree object"; the 2.41.0 manual documents it, the 2.40.0 one does not), so `Tools.Git.Minimum` is 2.41 and `PreCommit.py`, `NewWorkPackage.py` and `RunTests.py`'s tool checks exit 4 on an older git; E-b puts the minimum in one place. The first version named 2.42 and "`git diff --attr-source`", from the manuals' versions it had compared. Only git 2.56 has computed the patch-ids (KI-2.3-1). Of the CI images, the cached `macos-15` readme (image 20261123.0558.1) names git 2.56.1; the git of `ubuntu-24.04` and `windows-2022` and of the `release-linux` container (Ubuntu 24.04's package) are verified by the first CI run (KI-2.3-3) | Dependencies §8; Testing.md §10.4; `Scripts/ToolVersions.json`; `docs/KnownIssues/KI-2.3-1.md`, `KI-2.3-3.md` |
| Choices where the design is silent | The current phase of an `env-` value is the phase of the newest work-package commit on `HEAD` while it has no `phase-N` tag, else the lowest untagged phase (10 or 11 while both are open); the `<counts>` of `Tests:` read `<passed> passed in <steps> steps`; a `ReviewRecord`'s id and file name is `<Scope>-<Verdict>-<16 hex digits of its SHA-256>.json`, so recording an equal verdict twice changes nothing; `--reviewer` takes letters, digits, spaces, `.`, `_` and `-`, at most 64 characters; the trailers are the last paragraph of a message, made only of `Key: value` lines; `commit-msg` judges the message as `git stripspace --strip-comments` leaves it up to a scissors line and writes back exactly that text with its trailers appended to the author's trailer block, so every `--cleanup` mode commits the judged text (the first version wrote its trailers into the raw file, and `git commit -m` or `-F` without an editor, whose cleanup `whitespace` keeps `#` lines, committed a leading `# Release notes` line as the subject and broke the trailer block with a `#123` line after it, which the audit then rejected); `core.commentChar=auto` is exit 4; a merge is refused while `MERGE_HEAD` exists, concluded with `git commit` or made by `git merge` (both ran the hook and committed two parents, which the audit fails); an amended commit that keeps its message is refused (it carries generated trailers), while one with a fresh message passes `commit-msg`, which compares the staged patch with the commit it replaces, and the `post-commit` hook reports it | Testing.md §10.3; Arch §17.3, §17.5 |
| Audit | Stricter than the design text: each bootstrap commit carries its own `Phase:` and `Work-Package:` pair (1 and `1.gate`, 2 and `2.0`, 2 and `2.3`) and "Bootstrap review: approve by <reviewer>"; a merge commit after the bootstrap fails; a present `GateRecord` whose counts differ from the `Tests:` trailer contradicts its commit, and so does a `ReviewRecord` of another `Reviewer`; the `Work-Package:` grammar and `Phase:` are checked on every gated commit. Evidence: the real `1.gate` and `2.0` commits plus a `2.3` commit pass in the end-to-end trial and the dry run | Testing.md §10.3; Arch §17.3, D74 |
| `GateRecord` files | A passed gate run writes `<TreeHash>-<gate>.json` and removes `<TreeHash>-<gate>.failed.json`; a failed run writes `<TreeHash>-<gate>.failed.json` beside the passed record of its tree and never replaces it (`OnyxGit.store_gate_record`, which `RunTests.py` and the self-tests share). Testing.md §10.2 had every run rewrite `<TreeHash>-<gate>.json`, so a failing rerun of a committed tree replaced the passed record that its `Tests:` trailer names, and the audit reported the commit as contradicted: a baseline `--gate wp` in the fresh, unchanged worktree of a first-test WP (4.1 in the evidence; D106 fails it until the WP registers its label's first test) turned `main`'s passed record into a failed one, and so would any failing rerun on `main` after a toolchain update, which no rerun of the old tree can repair. `commit-msg` and `--check-requirements` accept a passed record only while no failed run of the tree came after it (its `.failed.json`), and the audit reads `<TreeHash>-wp.json` alone, so a later failed run never contradicts a commit, while a record whose content contradicts the commit still fails it | Testing.md §10.1, §10.2, §10.3, §18; Arch §17.3; skills `onyx-work-package`, `onyx-build-test` |
| `post-commit` hook | `.githooks/post-commit` runs `PreCommit.py post-commit`, which checks the commit just made by the audit's rules for a gated commit and, when it breaks them, names the problems and how to take it back (`git reset --soft HEAD@{1}`); git keeps the commit whatever a post-commit hook returns. `commit-msg` cannot tell `git commit --amend` with a fresh message from a new commit: it compares the staged patch with the commit being replaced, so a review of the amend's delta (`record-review --base HEAD`) passed it and the audit failed the result ('the Reviewed-by: patch 1c69e3ee… is not the commit's patch-id 775e28d4…'), which `post-commit` now reports right after the commit | Testing.md §10.3, §18; Arch §17.3 |
| Review verdicts | The newest verdict on a scope and patch wins: `record-review` removes the records of the other verdict for the same scope and patch, and `commit-msg` refuses a patch while a `changes` record of it stands. Evidence: an `approve` by `reviewer-a` and a later `changes` by `reviewer-b` of the same patch let the commit through. Records read back from the git directory are checked against their schema (a `ReviewRecord`'s `Reviewer` like `--reviewer`: a newline in it had injected a trailer line into the commit message) | Testing.md §10.3; skill `onyx-review` |
| `NewWorkPackage.py` | `--owned` expands the Roadmap §0 shorthands (`O/`, `OSh/`, `OT/`, `OE/`, `OESh/`, `OP/`, `T/`) and takes `!` exclusion globs; `create` refuses a glob that would own a frozen header, a glob or a missing path in the frozen list and a second branch for the same `N.k`; blank lines and `#` comment lines of the frozen list are ignored; a failed configure removes the worktree and the branch again (exit 3); `check` counts the WP's own `docs/KnownIssues/KI-<N.k>-<n>.md` files (`<n>` a number from 1; `KI-6.5-notes.md` had passed) as owned and admits forced updates only as additions or modifications; a scenario's changed lines are diffed with `--text`, and a change without changed lines is no forced update (a NUL byte had made git diff the file as binary, without hunks, and any change passed as forced); `check --staged` judges the staged tree, `git write-tree` of the hook's index, which `PreCommit.py check --staged` passes (the working tree let a staged but reverted unowned change through and failed an unrelated unstaged file); the `WorkPackage` document is checked on every read (its slug, its branch `wp/<N.k>-<slug>`, its preset name, owned globs that compile, at least one of them positive, and frozen paths that are no globs; `OnyxGit.compile_glob` is the one glob compiler), and `remove` passes `--` before the branch name; `remove` refuses a worktree with uncommitted changes and keeps a branch that is not merged | Testing.md §10.3; Roadmap §0 |
| `PreCommit.py check` | The hook gives `Format.py`, `Tidy.py`, `CheckFiles.py` and `CheckLayering.py` the shared `--staged`, where Testing.md §10.3 said `Tidy.py --changed` and `CheckFiles.py files --changed`; `Tidy.py` always runs on `linux-clang-debug`, after `cmake --preset linux-clang-debug` when that build has no `CMakeCache.txt` and, when a changed path is a C or C++ file or a `.clang-tidy`, after `cmake --build --preset linux-clang-debug`: Testing.md §10.3 configured only, and a configure-only tree fails every unit that includes a header generated at build time (WP 2.2's `BuildInfo.cpp` and `BuildInfo.inc`), while the build also makes every Ninja dependency list belong to its unit's current compile command (KI-2.3-4 records the manual runs that remain exposed); `NewWorkPackage.py check` gets `--staged` under `check --staged`; the agent documents include `Scripts/*.py` and `Scripts/AgentDocsRules.json`, since the lint checks the script flags that documents cite | Testing.md §10.3, §20 |
| Registrations | `Lint: NewWorkPackage self-test` and `Lint: OnyxGit self-test` beside `Lint: PreCommit self-test` | Testing.md §18 |
| `Scripts/OnyxGit.py` | The git helpers that the runner, the commit gate and the lints share (temporary-index tree hashes and patch-ids, staged and changed files, the one trailer parser, the `Work-Package:` grammar, the `WorkPackage` document with its glob compiler, the gate-record store, the git minimum) live in one module beside `OnyxJSON.py`, so the hooks, the audit and the gates never disagree; no document named it, and Roadmap 2.3's owned paths did not list it. `resolve_commit` and `merge_base` raise `GitError` for every git failure but "no such revision" (exit 1), so a repository that git refuses ("detected dubious ownership", exit 128) is exit 4, never an empty history, and no git process that the scripts start receives `ONYX_CI_TOKEN` | Roadmap 2.3; Arch §2; Testing.md §1, §18 |
| Self-test repositories | No git process of a self-test starts automatic maintenance: `OnyxGit.isolated_git_environment` exports `maintenance.auto=false` with `init.defaultBranch=main` and `commit.gpgsign=false` as `GIT_CONFIG_COUNT` entries, which every git process and hook of a self-test inherits, `SELF_TEST_GIT_OPTIONS` repeats the three as `-c` options, and the bare remote of `PreCommit.py`'s pre-push case sets `receive.autogc=false`, since git drops `GIT_CONFIG_COUNT` and every `-c` for the `receive-pack` of a push to a local repository. git 2.56 starts a detached `git maintenance run --auto` after a commit, a merge or a fetch, and it holds `objects/maintenance.lock` for a moment after the command returned: in the first version, `Lint: CheckAgentDocs self-test`, which copies its freshly committed baseline repository with `shutil.copytree`, failed a `--gate phase` run when that file vanished during the copy (`[Errno 2] No such file or directory: …/objects/maintenance.lock`), and `PreCommit.py`'s local clones of its freshly committed template and `RunTests.py`'s copy of a committed repository were exposed alike (Testing.md §2.4: a flaky test is a bug). Evidence: the lock still existed after `git commit` returned in 2 to 6 of 100 rounds, and in none of 100 with `maintenance.auto=false`; traced with `strace -f -e trace=execve`, the self-tests of `PreCommit.py` and `CheckAgentDocs.py` started 50 and 4 detached maintenance runs without these settings, `PreCommit.py`'s still one with `maintenance.auto=false` but without `receive.autogc=false` (the push's `receive-pack`), and every script's self-test none with all of them, apart from the one foreground run of `Lint: OnyxGit self-test`, whose new case proves from a commit's trace2 events that its probe sees the run that `maintenance.auto=true` starts and none under the isolated environment | — |

### Runner (`RunTests.py`)

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Pending markers | They come from `Scripts/CheckFiles.py pending --json` (the F13 source scan, Type `PendingMarkers`), not from a `--no-skip` listing: `OX_TEST_PENDING` compiles to `::doctest::skip(true)`, so no executable's listing names the WP (verified with a doctest probe and `Tests/Support/Testing.h`). Of the two ways the WP 2.0 entry named, the source scan is the one. `--gate wp` also fails on a marker that names the work package under test (its worktree's `OnyxWorkPackage.json`), where T17 and Roadmap §0 left that to the skill: such a marker passed its own WP's gate, merged with it and then failed every later WP's gate on a file that WP does not own | Testing.md T17, §2.4, §9.5 (F13), §10.1; Arch §8.2; Roadmap §0 |
| `Summary.json` | Fields that §10.2 did not list: `Checks` at the top and per step; `Pending` entries `{File, Line, Name\|null, WorkPackage}`; `"Gate": null` in the run form; `Tools.Ninja`; a step `Result` of `NotRun` (after a gate stopped), also in the `GateRecord`; `Coverage` from `TestOutput/Coverage/Report.json`; under a gate every step directory gets the whole gate's `Summary.json` | Testing.md T27, §10.2 |
| Tool checks | clang-format is checked only when a step selects `lint`, and clang-tidy only for such a step of a Clang preset. Evidence: the CI table installs no clang-tidy for `linux-gcc13` and neither tool for Windows or macOS | Testing.md §10.1, §10.4 |
| `TestLabels.json` | Each label carries `CreatesDevice`: `{FormatVersion, Labels[{CreatesDevice, Default, FirstTestWorkPackage, Name}], Type}`; the self-test checks the labels against `OX_TEST_LABELS` and `OX_TEST_DEVICE_LABELS` of `cmake/OnyxTesting.cmake` | Testing.md §2.1 |
| Other rules | `--gate` accepts `--jobs` and refuses `--no-build` and `--repeat-until-fail` (exit 2); every test carries exactly one known label, and doctest's `<Target>_NOT_BUILT` placeholder of an unbuilt executable is reported; a `DISABLED` test counts as `NotRun` and fails only under `--ci`, while CTest's own `Not Run` always fails; a gate whose working tree changed fails and writes no `GateRecord`; an invalid repository document is exit 1 | Testing.md §10.1, §10.2; Arch D47 |
| Steps configure | Every step runs `cmake --preset P`, also on a configured build directory, where Testing.md §10.1 configured only an unconfigured one: `CMakePresets.json` is no regeneration dependency of the build (`build.ninja` names only the CMake files), so a changed `cacheVariables` entry never reached an existing build directory and a gate recorded a pass of preset values it had not built (Arch D47). Reconfiguring `linux-clang-debug` took 0.14 s, and Ninja then had nothing to rebuild | Testing.md §10.1 |
| Fresh sanitizer builds | `--gate phase` and `--gate release` empty `build/linux-clang-asan` and `build/linux-clang-tsan` before their sanitizer steps, keeping only the other gate's step directories `TestOutput/Gate-<other gate>-<n>/`, where Testing.md §10.1 removed the directories: in Arch D116's order (`--gate phase`, `--gate release`, `--check-requirements`) the release gate deleted the `Gate-phase-4` to `-6/JUnit.xml` files that the phase record lists, so `--check-requirements` failed at every gate whose due set holds Phase 10, and a phase rerun deleted the release record's. The self-test runs `--gate phase`, `--gate release`, `--check-requirements --phase 10`, a phase rerun and the check again in one fixture | Testing.md §10.1, §18; Arch §16.6 |
| `--fetch-ci` result | It exits 1 when a job did not succeed, after writing every result; step 5 of the skill `onyx-phase-gate` says so (WP 2.0 files below) | Testing.md §10.1 (exit codes); `onyx-phase-gate` |
| `--fetch-ci` requests | It reads `GET /repos/<owner>/<repo>/actions/runs?event=push&head_sha=<HEAD>&per_page=100` and takes the newest run whose `path` is `.github/workflows/ci.yml` (with or without `@<ref>`), not `/actions/workflows/ci.yml/runs`, which can answer 404 before GitHub has registered the workflow and would then take the token path instead of the 15-minute rule. The first read is immediate, then one every 300 s, and the limits count from the start (900 s without a run, 21,600 s for completion). Requests send `Accept: application/vnd.github+json`, `X-GitHub-Api-Version: 2026-03-10` and `User-Agent: Onyx-RunTests` with a 30 s timeout; the token travels as an unredirected `Authorization: Bearer` header, and redirects are followed only to `https://api.github.com/`; a rate limit is a 429, or a 403 with `x-ratelimit-remaining: 0` or `retry-after`; a 5xx response is exit 4; a credential in a remote URL is redacted in messages; `CiJobResult` also carries `FormatVersion` and `Type` (Arch §8.2 already listed the type), and `TestOutput/CI/` is replaced on each run. `ONYX_CI_TOKEN` reaches no child of a run or gate (`Context.child_environment` drops it: the whole environment had reached cmake, ctest, every test process and the scripts) and no git process (`Scripts/OnyxGit.py`) | Testing.md §10.1, §18 |
| `--check-requirements` | Problems: a failed record, a newer failed run of the tree (`<TreeHash>-<gate>.failed.json`, whose outputs now fill the step directories), a record whose `Gate` or `TreeHash` disagrees with its file name, a missing JUnit file and an unconfigured build directory (`ctest` never runs there). Acceptances: an entry counts only when its heading is in the working tree's `docs/Decisions.md`, and an entry whose heading is missing fails; a CI acceptance needs its known-issue file and a result for `HEAD` that is no success; a container case counts only while `HEAD` lacks the heading; items are case-sensitive `fnmatch` patterns. Proofs: a `*` or `?` makes a glob, and an "or" alternative holds when any part holds. The `AgentRunReport` is read leniently (its `Result` only). Without `--phase`, a `HEAD` without a single `Phase:` trailer is exit 2 | Testing.md §10.1, §10.4; Arch §16.6; Requirements.md §1 |
| `--ci-job` | The merged steps are renumbered 1…n into `TestOutput/CI-<job>-<n>/`, earlier ones removed; the job stops at its first failed step; a `Tests` step runs `ctest -R` without `-L` and with `--no-tests=error`; a `Command` step runs from the repository root in its preset's verification environment, is never built first, runs `python3` as the running interpreter and appends `.exe` on Windows; a job none of whose steps has merged exits 0 before any tool check, while a checkout whose `HEAD` names no commit or that git refuses is exit 4 (git's "detected dubious ownership" had read as a history in which no step had merged, so the job passed without running anything); `Jobs.json` is read strictly, and an unknown job is exit 2 | Testing.md §10.1, §12 |

### Structure lints (`CheckLayering.py`, `CheckFiles.py`)

| Item | Decision and evidence | Affected documents |
|---|---|---|
| `LayeringRules.json` | `PrivateHeaders` is a list of `{Owner, UnitTests}` objects (the internals of Onyx, OnyxTools and OnyxEditor with their unit-test folders), not a glob list. Further keys: per component `IncludeRoot`, `IncludePrefixes`, `ThirdParty` and `HeaderThirdParty`; per module `ThirdParty`, `Files` and `ThirdPartyFiles` (a library of the module's `ThirdParty` that only the files of its globs may include); `ExclusiveThirdParty`, `GeneratedIncludes`, `ModuleRoot` and `ForbiddenTokens[].AppliesTo`. The `GeneratedIncludes` (`Acronyms.inc`, `BuildInfo.inc`, `ShaderModules.inc`, `ShippedLicenses.inc`) are exempt from L1 | Testing.md §9.4 (abridged JSON, L1, L6, L7) |
| Rule scope | L3 covers every component's third-party edges and flags a C or C++ file that no component covers; L6 also covers the headers of OnyxPlayer, OnyxShaderTools and the tools; L10 covers module-private headers and restricts Platform's `vulkan` to its GLFW window TU (`Platform/Window*.cpp`, `Platform/Glfw*.cpp`, `Platform/Internal/Window/**`, WP 5.1's paths) as Arch §4 says, where the first version let every Platform file include it; `ForbiddenTokens` cover the whole banned families: all of `<format>` (`\bstd::\w*format\w*\b` but `std::chars_format`; the first version listed nine names and passed `std::formatter`, `std::format_error` and `std::format_context`) and vulkan.hpp with its `vk::` calls outside `O/RHI/` and `Tests/` (Arch D34, which no rule enforced); more platform macros are listed (`WIN32`, `__unix__`, `__MINGW32__` and others); the sol2 `ForbiddenCalls` names are `new_usertype`, `new_simple_usertype`, `new_enum`, `set_function`, `create_named_table` and `create_table_with`, and `set` is left out as too generic | Testing.md §9.4 (L3, L5, L6, L8, L9, L10) |
| Downloads check | It adds `--trace-expand` (without it a CMake 4.4.3 probe traced `file(${verb} …)` unexpanded), `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` and the whole `ExternalProject_Add*` family, and passes no `-S`. `Lint: configure makes no downloads` takes its preset from a `build/<preset>` folder name and is a failing test in any other folder, the agents' `-B` folders `build/Agent-*` included; CI, the gates and the workflows use `build/<preset>` | Testing.md §9.5 (`downloads`), §18 |
| `CheckFiles.py` rules | F15 covers every Onyx CMake file and `CMakePresets.json`, with command keywords, presets schema versions and fields, minimum-version checks and `if(POLICY)` guards, its data running through CMake 4.5, and treats every policy from CMP0156 on as newer, listed or not, since policies are numbered in release order (the data's `Policies` hold CMP0156 to CMP0226 without a gap, which its reader checks: the first version held the policy manual's navigation link "next" instead of CMP0226, so an unguarded CMP0226 passed); F5 also lists `*.oxclip`, Arch §8.3's cooked audio clip; F9 also catches `*_clock::now` without `std::chrono::`, clock aliases (`= std::chrono::steady_clock`, `typedef`) and `using namespace std::chrono`, which passed; F4 reads comments only and checks the `<Area>` and that the known issue is not Closed; F11 adds section and pattern rules; under F14 an all-lower-case word is never a violation, the third-party proper names of CodeStyle §1 (ImGui, ImGuizmo, EnTT, NVRHI, GLFW, Vulkan, MoltenVK, Lua, Jolt, Mesa, NlohmannJson) are taken out of a name before its words are judged (`ImGuiRenderer.h`, `OnImGuiRender` and `OnyxEditor/Shaders/ImGui/`, which Arch §2, RHI.md §1, Roadmap 5.5 and Editor.md §3 name, failed on `Gui`), members are skipped, and a qualified name is skipped only when its qualifier chain holds a third-party namespace or prefix or the global scope directly qualifies it (the first version read the qualifier at the first ':' of '::' and skipped every qualified name, `Onyx::GpuError` included, and took a pack's `...` for member access); F6 judges a file name before its first `.`, F7 names the precompiling source directories, and F17 accepts the four `${…}` variables and reads every line as a JSON object; a third command, `pending [--json]`, lists the F13 markers | Testing.md §9.5 (heading, F4, F5, F6, F7, F9, F11, F13, F14, F15, F17), §10.1; Arch §1 |

### Style lints (`Format.py`, `Tidy.py`, the naming samples)

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Compile database | `Tidy.py` gives clang-tidy a compile database derived from the build's without the precompiled-header flags. Evidence: an unreadable PCH gives `is not a valid PCH file … [clang-diagnostic-error]` and exit 1, and CI builds with Clang 17 while it runs clang-tidy 23 | Testing.md §9.2 |
| Cache and selection | The cache is currency-checked: a unit is cached only while its Ninja dependency list is current, and results with compiler errors are never cached; a run over every unit prunes the entries unused for 14 days; `--changed` and `--staged` select a unit by its recorded headers, plus every unit below a changed `.clang-tidy`. A list recorded under an older compile command still counts as current until Ninja rebuilds the unit, so a manual run between a reconfigure and the next build can cache a stale result; the gates and `PreCommit.py check` build first, and `docs/KnownIssues/KI-2.3-4.md` records the rest | Testing.md T14, §9.2; `docs/KnownIssues/KI-2.3-4.md` |
| Command lines | `--staged` (both scripts), `--build-dir` (`Tidy.py`; CTest passes `${CMAKE_BINARY_DIR}`), `--naming-samples` (`Tidy.py`) and `--root` (both) | Testing.md §9.1, §9.2, §9.3 |
| Unchecked units and write errors | `Tests/Lint/DoctestProperties/EnvironmentProbe.cpp` compiles into the `EXCLUDE_FROM_ALL` OBJECT library `OnyxDoctestPropertiesProbe` in Clang presets, as the naming samples do, so the compile database holds it and `Lint: tidy` checks it (it was in none); `Format.py` names a file that it cannot write ("<file>: error: cannot write: <reason>"), formats the others and exits 1, where a read-only directory or a file another process holds open had ended the run with a traceback | Testing.md §9.1, §9.2, §18 |
| Naming samples | Stricter than the design text: `Good.cpp` may have no diagnostic of any check, and `Bad.cpp` must give exactly its annotated (line, kind) pairs, which must cover every configured kind: 25 kinds on 28 lines, not the "18 rows" of §9.2's verified note | Testing.md §9.2 (heading note), §9.3 |

### Agent documents and CI (`CheckAgentDocs.py`, `ToolVersions.json`, `ci.yml`, `Scripts/Ci/Jobs.json`)

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Placeholders | `Scripts/ToolVersions.json` keeps the strings `<WP 10.3>` and `<WP 12.3>` for the values that later WPs fill, because `RunTests.py`'s strict reader requires strings there | Testing.md §10.4 |
| `Lint: DoctestProperties` | It proves each real label list whole (`lint`, 4 entries; `gpu`, 14), not a synthetic three-entry list. Evidence: mutated copies of `cmake/OnyxTesting.cmake` delivered 1 entry or none | Testing.md §18 |
| CI jobs | The Windows jobs run `python Scripts\RunTests.py` in `cmd` after `vcvarsall.bat`, assuming that the `windows-2022` image offers Python 3.12 as `python` and no `python3` command (unverified: no readme of that image is cached, KI-2.3-3); `linux-asan` runs `sudo sysctl -w vm.mmap_rnd_bits=28` (defensive; not verified as necessary); `release-linux` uses the `ubuntu:24.04` tag until WP 12.3 pins the digest of `Containers.BaseImage`, which WP 10.3 records (Roadmap 12.3: no WP of Phases 3–11 edits `.github/**`), and after its checkout runs `git config --global --add safe.directory "$GITHUB_WORKSPACE"`: the job runs as root in the container over the runner user's workspace, and `actions/checkout` trusts it only in a temporary global configuration that it removes, so every git command of `--ci-job` failed with "detected dubious ownership" and the job passed without running anything. Every job has a `timeout-minutes` (120; `macos` and `release-linux` 150), far below GitHub's 360-minute default, so a hung step ends its job and `--fetch-ci` sees the run complete | Testing.md §12; Arch §16.7; Roadmap 12.3; `docs/KnownIssues/KI-2.3-3.md` |
| WP 10.3's CI steps | The `Scripts/Ci/Jobs.json` steps of WP 10.3 are concrete: `Package.py` runs as Command steps under the debug presets; the export smoke is `build/<preset>/bin/OnyxEditor run --gpu none --project build/<preset>/TestOutput/Tmp/ExportSmoke --commands Tests/Packaging/ExportSmoke.jsonl`, whose scenario WP 10.3 adds (E-d); `release-linux` runs `cmake` configure (with `-DOX_GLFW_WAYLAND=ON`: Arch §3.2 has Wayland ON in release CI, so missing Wayland packages fail configure instead of shipping a player without Wayland; the first version left `AUTO`) and build Command steps for `linux-gcc-dist`, then `OnyxPlayer --version --json`, then `Package.py --platform linux --container none --no-install`, then `packaging` with the `Exclude` `^Packaging\.Storage: ` | Testing.md §12; Export.md §14; Roadmap 10.3 |
| `CheckAgentDocs.py` | The template's headings in `AgentDocsRules.json` are Purpose, Workflow, Conventions, Project layout and Verification. Extra checks: the hard rules must be the first `##` section; a skill directory without `SKILL.md` fails; the other Markdown files of a skill are scanned; fenced blocks count as code; frontmatter is a strict YAML subset; `structure` is accepted as a mode word. The layout of `AgentDocsRules.json` is the script's own, with 79 `PlannedCommands`. The hard rules are compared item by item: item k of the section's numbered list must equal rule k, with no repeated or extra item (a qualifier before a rule or an exception after it passed the first version's substring search). A checkout without a `main` branch is exit 4 (it read as one where nothing had merged). The `references` mode is implemented in this WP, as Roadmap 2.3 and the Phase 2 acceptance assign it, and WP 4.3 registers it: it runs `OnyxEditor docs export --out <scratch>` (inside the repository) for `commands.json` (`Commands[].Name` of the `rpc.discover` result, read leniently since WP 4.3 owns the rest) and `MCPInstructions.md`, and `--help` of both executables, and fails on an MCP tool name (`mcp__onyx__<name>`, or `<domain>_<verb>` of a command domain) or a `<domain>.<verb>` name of a command domain that `commands.json` lacks unless `PlannedCommands` lists it with a WP not on `main`, and on an `OnyxEditor` or `OnyxPlayer` flag that its `--help` lacks; a command domain is one of `commands.json` and `PlannedCommands`, so words such as `detect_leaks` or `build.ninja` are no commands. Its self-test runs on fake executables with a fixture `commands.json`: a renamed MCP tool fails in a document and in the instructions, a planned command passes before its WP's trailer and fails after, and an unknown flag of either executable fails. The first version exited 2 with a message naming WP 4.3 | Testing.md §9.5a; Automation.md §14; Roadmap 2.3, Phase 2 acceptance |

### Lint registrations

| Item | Decision and evidence | Affected documents |
|---|---|---|
| `Lint: Tidy self-test` | Registered only in Clang presets, like `Lint: tidy` and `Lint: NamingSamples`: it needs the real pinned clang-tidy, which the `linux-gcc13` CI job does not install. Evidence: `Tidy.py --help` says that the self-test "needs git, ninja and the pinned clang-tidy"; `ctest --preset linux-gcc-debug -N -L lint` lists 16 tests without it. The skill `onyx-build-test` already said so | Testing.md §2.1 (`lint` row), §9.2, §18 |
| The registered set | Testing.md §18 named only some registrations. The set follows the `Lint: <Script> self-test` convention, 19 lint tests in Clang presets and 16 in GCC presets, and §18 now names each, among them `Lint: CheckAgentDocs self-test`, `Lint: Format self-test`, `Lint: Tidy self-test`, `Lint: NewWorkPackage self-test`, `Lint: OnyxGit self-test`, `Lint: Vendor self-test` and `Lint: OnyxJSON self-test`, which it did not name | Testing.md §2.1, §18 |

### WP 2.0 files changed (Arch D74)

Arch D74 lets this commit carry reviewed fixes to WP 2.0 files that 2.3's lints or interfaces expose; its body lists the
same files.

| File | Change and reason |
|---|---|
| `.editorconfig` | A section after the Markdown and YAML one: `# The clang tools' configurations are YAML too.`, `[{.clang-format,.clang-tidy,.clangd}]`, `indent_style = space`, `indent_size = 2`. These YAML files fell under `[*]`'s `indent_style = tab`, and YAML forbids tab indentation; all three use 2-space indentation |
| `AGENTS.md`, Commands | "The tools above other than `Scripts/Vendor.py` arrive with WP 2.3; until it merges, the CMake workflows are the check." became "Every script prints its usage with `--help` and proves its checks with `--self-test`; skill `onyx-build-test` covers presets, labels, gates and CI.": the old text is false once 2.3 has merged |
| `AGENTS.md`, Docs index | `onyx-build-test` and `onyx-code-style` are listed among the existing skills; later WPs add `onyx-vendor-update` and the rest of Arch §17.2. The old list, which named both as later, is false once 2.3 has merged |
| `CLAUDE.md`, Skills | `onyx-build-test` (to build and test) and `onyx-code-style` (it loads with C, C++ and GLSL sources) are described as present, and the list of later skills starts at `onyx-vendor-update` (2.1); reflowed, no line over 120 columns |
| `.claude/skills/onyx-phase-gate/SKILL.md` | Step 5 adds "; it exits 1 when a job did not succeed, after writing every result.", the `--fetch-ci` exit code of the runner table |
| `.claude/skills/onyx-review/SKILL.md` | "Record the verdict" adds "The newest verdict on a scope and patch counts: recording one removes the other verdict's records of that scope and patch.", how `record-review` now behaves (the Review verdicts row) |
| `.claude/skills/onyx-work-package/SKILL.md` | Before the handoff, step 7 adds that a gate run of a first-test WP before it registers its label's first test fails by D106 and that its record lands beside `main`'s passed one as `<tree>-wp.failed.json`, never replacing it (the `GateRecord` files row); the pending-marker rule adds that the wp gate fails on a marker of the WP's own value in its worktree (the Pending markers row). Both describe 2.3's gate as it now behaves |

`.clang-tidy` is WP 2.3's by transfer (Roadmap 2.0, 2.3); only its header comment changed, and its checks are the ones
WP 2.0 committed. Neither `onyx-review` nor `onyx-work-package` claims that a review survives every conflict-free
rebase (E-a).

### Orchestrator decisions

| ID | Decision | Affected documents |
|---|---|---|
| E-a | A review survives only a rebase that leaves the three context lines of each hunk alone (the Rebases row): accepted. When a rebase voids a review, a fresh-context reviewer records it again after the rebase; the merge order keeps parallel WPs on disjoint files, so that rarely happens. The skills `onyx-review` and `onyx-work-package` claim nothing else, so they stay as they are | Arch §17.3; Testing.md §10.3, §18; Roadmap Phase 2 acceptance |
| E-b | git 2.41 or newer (2.42 in the first version; the Git 2.41 row) is a host-tool minimum with one source of truth, `Tools.Git.Minimum` "2.41" in `Scripts/ToolVersions.json`. `Scripts/OnyxGit.py` reads it there (`minimum_git_version()`, strictly: a missing or unreadable document is exit 4 as well) instead of a constant, for `PreCommit.py` and `NewWorkPackage.py`, and `RunTests.py`'s tool checks read the same key; on an older git each exits 4 with a message that names the minimum, the git found and the key. The self-tests prove it: `OnyxGit.py`'s reads fixture documents strictly and refuses a minimum above the installed git, `PreCommit.py`'s runs both scripts in a clone whose minimum exceeds the installed git (exit 4), and `RunTests.py`'s tool checks refuse a stand-in git 2.40.1 and a missing git | `Scripts/ToolVersions.json`; Dependencies §8; Testing.md §10.1, §10.4, §18; Roadmap 2.3; skill `onyx-build-test` |
| E-c | Summary warnings channel, closing the integrator's finding that `Summary.json`'s `Warnings` was always empty because no channel reached `RunTests.py`: a test process with a warning for the run summary (`GoldenDriverMismatch` and `GoldenNotCompared` from `GoldenTest`, WP 5.4; `ExpectationNotCompared` from the `ScenarioRunner`, WPs 4.6 and 8.4) writes one document of Type `TestWarning` `{FormatVersion: 1, Kind, Message, Type}` into `<TestOutput>/Warnings/` under a file name unique to that process (`<pid>-<n>.json`), atomically. `RunTests.py` clears that directory before each step and, after it, reads every `TestWarning` strictly into that step's `Summary.json` `Warnings` (`{Kind, Message}`), removing the files; an invalid document, a dot-file (an unfinished atomic write) or anything else there fails the step with its path and stays for inspection. The `RunTests.py` side and its self-test case (a valid warning reaches `Summary.json`, a stale one is cleared first, seven invalid forms fail the step, a gate lists the warnings of both its steps) are in this commit, and `RunTests.py` needs no amendment. A doctest process finds the directory through `GetTestOutputDirectory()`; the `scenario` label's process, `OnyxEditor run` with the `ScenarioRunner`, has no defined way to find its preset's `TestOutput/Warnings/` yet, so WP 4.6 adds one, for example an `ONYX_TEST_WARNINGS_DIR` entry of the `scenario` label's environment in `cmake/OnyxTesting.cmake` through an orchestrator amendment, which `RunTests.py`'s environment pre-check then compares like every other entry (an open item of WP 4.6, which Roadmap 4.6 now names, not of `RunTests.py`) | Testing.md §3, §10.1, §10.2, §18; Arch §8.2; Roadmap 4.6; skill `onyx-build-test` |
| E-d | Later-WP obligations, recorded where those WPs read them: WP 10.4's `Tests/Lint/PlayerSymbols.py` takes the Dist `OnyxPlayer` path as its only argument (`python3 Tests/Lint/PlayerSymbols.py <OnyxPlayer>`, which `--gate release` runs); WP 10.3 adds `Tests/Packaging/ExportSmoke.jsonl`, the export smoke that the `windows` and `macos` Command steps of `Scripts/Ci/Jobs.json` run; WP 2.4 writes Windows API calls whose names case an acronym differently from `Scripts/Acronyms.json` with the global qualifier (`::GetCurrentProcessId()`), which rule F14 skips | Roadmap 2.4, 10.3, 10.4 |

**Consequences.** The hooks become active after this commit: the orchestrator sets `core.hooksPath` to `.githooks` in
the main checkout and records a passed `wp` `GateRecord` on `main` (expected, as in the trial: `linux-clang-debug`
passes its 19 lint tests with `unit`, `vendor` and the later labels allowed empty by D106, and the `linux-gcc-debug`
`unit` step is `Empty`) before WPs 2.1 and 2.2 start, each created with `NewWorkPackage.py` and the 34 paths of the WP
2.0 entry's frozen list; their baseline gates fail by D106 and store `<tree>-wp.failed.json` beside that record. From
then on every commit passes through the hooks, and `PreCommit.py audit` accepts exactly the three bootstrap commits
before them. CI first runs at the Phase 2 gate push and settles what could not be verified here
(`docs/KnownIssues/KI-2.3-3.md`): whether CMake 3.28's `ctest --show-only=json-v1` lists `ENVIRONMENT_MODIFICATION`
(the environment pre-check of `RunTests.py` depends on it, so `linux-gcc13` fails if it does not, and the fix is a CI
or `RunTests.py` amendment), the Visual Studio installer step for the MSVC 14.38 toolset, `macos-15`'s `python3` and
the Xcode 16.0 path, apt.llvm.org's availability, whether the `vm.mmap_rnd_bits` sysctl is needed, the Windows and
macOS Command-step paths of `--ci-job`, the format of a workflow run's `path` field, which `--fetch-ci` has read only
from stubs (it accepts `.github/workflows/ci.yml[@ref]` and fails safe, exit 4 after 15 minutes), the git and Python of
the `ubuntu-24.04` and `windows-2022` images, and the `safe.directory` step of `release-linux`. The `release-linux` job
installs its toolchain on every push although no step runs before WP 10.3 merges, roughly a minute of free
hosted-runner time per gate push; WP 12.3 can make it lean. `Vendor.py` and `OnyxJSON.py` stay as WP 2.0 wrote them,
since no WP 2.3 lint or interface needs a change: a manual `Vendor.py` run outside CTest writes the ignored
`Scripts/__pycache__/`, and both exit 1, not 4, on a Python older than 3.12.

Further limits, each left open on purpose with its known-issue file (Arch D67): patch-ids were computed with git 2.56
only, so their identity across the git versions from `Tools.Git.Minimum` (2.41) on is unverified beyond the pinned
values of `Lint: OnyxGit self-test` (KI-2.3-1); `--gate release` has never run end to end, since it needs WP 10.3's
`Package.py` and WP 10.4's `PlayerSymbols.py` (E-d) and reads the later documents as their designs specify, while
`--gate phase` ran in the trial's clone (KI-2.3-2); the CI facts above (KI-2.3-3); and a manual `Tidy.py` run between a
reconfigure and the next build can cache a stale result, which the gates and the pre-commit hook avoid by building first
(KI-2.3-4). `PreCommit.py` and `RunTests.py` both read `GateRecord`s strictly, so a format change updates the writer in
`RunTests.py`, both readers and the records of the `PreCommit.py` self-test together. The Roadmap's transfers hold:
`Scripts/ToolVersions.json` to WP 4.6, `.github/**` and `Scripts/Ci/**` to WP 12.3. No pin changed.

**Affected documents.** Arch D47, D74, §1, §2, §8.2, §16.6, §16.7, §17.3, §17.5, §17.6; Roadmap §0 (path shorthand,
forced updates, pending markers), the Phase 2 rows 2.3 and 2.4 and the Phase 2 acceptance, the Phase 4 row 4.6, the
Phase 10 rows 10.3 and 10.4, the Phase 12 row 12.3; Dependencies §8; Requirements.md §1; Testing.md T14, T17, T27, §1,
§2.1, §2.4, §3, §9.1–§9.5, §9.5a, §10.1–§10.4, §12, §18, §20; Automation.md §14; Export.md §14;
`Scripts/ToolVersions.json`; `docs/KnownIssues/KI-2.3-1.md` to `KI-2.3-4.md`; `AGENTS.md`; `CLAUDE.md`; `.editorconfig`;
the skills `onyx-phase-gate`, `onyx-review`, `onyx-work-package` and `onyx-build-test`.

**Bootstrap review.** Verdict: approve by fresh-context reviewer (Arch D74, §17.3), round 3. Three fresh-context
reviewers (runner and commit gate, lints, agent documents with CI and records) reported 17 blocking findings and 16
non-blocking ones; the verdict reviewers of rounds 1 and 2 each found one more blocking defect (patch-ids that still
followed `GIT_DIFF_OPTS`, `diff.suppressBlankEmpty` and `core.bigFileThreshold`; a `Lint: CheckAgentDocs self-test`
that raced git's background maintenance). Fixers resolved all 19, with self-test cases, and the round-3 verdict
reviewer approved with no blocking issue left after rerunning every self-test, the six repository lints, both
`cmake --workflow` presets from clean build directories, the trial `--gate wp` and the whole commit flow in a sandbox
clone. Three of its non-blocking notes change code and go to the first orchestrator amendment through the hooks
(`2.amend-1`): `CheckAgentDocs.py` compares a hard rule's indented continuation paragraph too; the name diffs of
`NewWorkPackage.py check` and `OnyxGit.py` pass `--ignore-submodules=none`; and 12 Python lines over 120 columns are
reflowed. The orchestrator applied its documentation notes before this commit: the unfinished Plan sentence of
`KI-2.3-1`, the reflowed lines of `KI-2.3-4` and Testing.md §9.5a, and the `onyx-build-test` sentence on pending
markers (the work package under test stops `--gate wp` too).

## 2026-12-03 — WP 2.0 skeleton (bootstrap commit)

**Context.** WP 2.0 (Roadmap Phase 2) built the Phase 2 skeleton as the second bootstrap commit (Arch D74, §17.3): the
root CMake, every preset, the `cmake/` modules with the target helpers and their placeholder sources (Arch D109), the
target `CMakeLists.txt` files, `Vendor.py` and `OnyxJSON.py`, the vendored Spdlog, NlohmannJson, GLM, Doctest and Stb
with `Vendor/CMakeLists.txt`, the Core, Platform and test-support headers with their contract comments, the Platform
stubs, `Tests/Support/TestMain.cpp`, `AGENTS.md`, `CLAUDE.md`, `.claude/settings.json` and the skills
`onyx-work-package`, `onyx-review` and `onyx-phase-gate`. The deviations below were found while building it, each
verified on the dev box (openSUSE Tumbleweed; CMake 4.4.3, Ninja 1.13, Clang 23.1 with lld, GCC 16.2, clang-format and
clang-tidy 23, Python 3.13; ccache, podman, `llvm-ar` and `llvm-ranlib` are not installed). D-a to D-d are the
orchestrator's decisions on what they raised. The rows below also hold the fixes of the bootstrap review's first round
(build and tooling, C++ contracts, process and documents), each with its evidence. No pin changed and no Arch decision
was added; D109's stub rule, D110's ccache and temporary-file locations and D115's `License.Files` are refined.

### Build system and repository

| Item | Decision and evidence | Affected documents |
|---|---|---|
| `.gitignore` | Also ignores `/CLAUDE.local.md`, beyond Roadmap 2.0's list: `CLAUDE.md` (Arch §17.1) says a personal `CLAUDE.local.md` is never committed, and an untracked one would otherwise enter `GateRecord` tree hashes and review patch-ids through `git add -A` on the temporary index (Arch §17.3, D47) | Roadmap 2.0; Arch §2 |
| `.gitattributes` | After `/Vendor/** -text`, `text eol=lf` for the Onyx-owned `/Vendor/CMakeLists.txt`, `/Vendor/Vendor.json` and `/Vendor/Integration/**`, so only the vendored trees keep their upstream bytes | Arch §2; Roadmap 2.0 |
| `.clang-format` | `AlignAfterOpenBracket: false`: without it clang-format 23 aligns wrapped parameters to the open bracket with tabs plus spaces, against CodeStyle §2's one-tab continuation | Testing.md §9.1 |
| One-line bodies | `AllowShortFunctionsOnASingleLine` takes `Empty: false`: with `Empty: true` clang-format 23 rewrote an empty body outside a class definition to `void F() {}` (ten functions of the Platform stubs had that form), against CodeStyle §2; now it is `{}` on the next line. Inside a class definition `Inline: true` merges every member definition that fits, which clang-format cannot limit to trivial accessors, and Hazel writes such members too (`virtual std::string ToString() const { return GetName(); }` in `Events/Event.h`), so CodeStyle §2 allows one line there for any member whose definition fits, instead of naming only trivial accessors and empty bodies (the one CodeStyle rule that changed meaning, and it became less strict) | CodeStyle §2, §8; Testing.md §9.1 |
| Main-thread stack | 8 MiB through `/STACK:8388608` with MSVC and `LINKER:-stack_size,0x800000` on macOS; nothing on Linux, whose main-thread stack is `RLIMIT_STACK` (8 MiB by default) and which no ELF linker option sets. This is what Arch §3.1's "matching Linux and macOS" meant, now stated | Arch §3.1 |
| Configure checks | Stricter than Arch §3.2 spelled out: `OX_SANITIZE` must be exactly "", `Address;Undefined` or `Thread`, needs Clang or Apple Clang and is refused with `OX_DIST`; `OX_BUILD_FUZZERS` needs Clang and `Address;Undefined`; `OX_DIST` needs Release and refuses `OX_BUILD_EDITOR`, `OX_BUILD_TESTS` or `OX_ENABLE_PROFILING` set ON; `CMAKE_BUILD_TYPE` must be Debug, Release or RelWithDebInfo; multi-configuration generators are refused; `OX_BUILD_ID` must follow D40's grammar; `OX_USE_LLD` and `OX_GLFW_WAYLAND` must be `AUTO`, `ON` or `OFF` | Arch §3.2 |
| Dist LTO archivers | Configure requires `CMAKE_<LANG>_COMPILER_AR` and `CMAKE_<LANG>_COMPILER_RANLIB`, only for GCC and non-MSVC Clang; MSVC (clang-cl included) and Apple Clang are exempt. Evidence: with only the archiver supplied, the IPO archive rule failed (`CMAKE_C_COMPILER_RANLIB-NOTFOUND: command not found`); CMake looks up a compiler-specific archiver only for compilers that need one (`gcc-ar`, `llvm-ar`), and Apple's `ar` and `ranlib` read LTO objects through libLTO | Research/AssetsAndBuild.md §5.4; Arch §3.2; Dependencies §8 |
| Dist IPO check | The check links its test project with lld exactly when the build does: `-fuse-ld=lld` is appended to `CMAKE_<LANG>_FLAGS` inside a `block()`, because `check_ipo_supported` ignores `add_link_options` (probed) | Research/AssetsAndBuild.md §5.4 |
| ccache locations | With `OX_USE_CCACHE` the launcher also sets `CCACHE_TEMPDIR=<repo>/.cache/ccache/tmp` (ccache's `temporary_dir` otherwise defaults to `$XDG_RUNTIME_DIR/ccache-tmp`, `/run/user/1000/ccache-tmp` on the dev box, and `CCACHE_CONFIGPATH` does not stop environment variables, ccache manual) and runs `cmake -E env --unset=` for `CCACHE_REMOTE_STORAGE`, `CCACHE_SECONDARY_STORAGE`, `CCACHE_LOGFILE`, `CCACHE_STATSLOG` and `CCACHE_DEBUGDIR`; configure fails when one of them is set or `Ccache.conf` names a location, and checks `ccache -k temporary_dir` like `cache_dir`. ccache is not installed on the dev box, so configure and a build ran with a stand-in `ccache` script that answers `-k` from its environment, records every `CCACHE_*` variable it sees and runs the compiler: all 36 compiles of the build saw only `CCACHE_DIR`, `CCACHE_TEMPDIR` and `CCACHE_CONFIGPATH` although the five variables were exported for it, and configure refused an exported `CCACHE_LOGFILE`, an overriding `CCACHE_SLOPPINESS` and a `log_file` line in `Ccache.conf` | Arch §3.2, D110; Dependencies §8 |
| `TMPDIR` | The base configure preset sets `TMPDIR` to `${sourceDir}/build`, which the build and test presets inherit, so GCC's intermediate assembly and LTO partitions never reach `/tmp` whatever the caller exported. Not `build/${presetName}`: CMake 4.4.3 expands an inherited `${presetName}` with the inheriting preset's name (measured: the test preset of a workflow got `build/<test preset>`, which does not exist, and GCC and Python then use `/tmp`). CTest gives every test `TMPDIR=<TestOutput>/Tmp` (created at configure time) and `PYTHONDONTWRITEBYTECODE=1`, so script tests write neither `/tmp` nor `Scripts/__pycache__/` (Arch §16.1) | Arch §3.4, D110; Testing.md §2.3, §10.1; Dependencies §8 |
| Version | `project(Onyx VERSION 0.1.0)`; the documents gave only example versions | Arch §3.2 |
| `ci-linux-asan` labels | The workflow's test preset runs the labels `^(unit\|editor\|gpu\|scenario\|feature)$`, the phase gate's ASan set (Arch §16.6, Testing.md §8.4); no document named them | Arch §3.4 |
| Test presets without tests | The three `ci-*` test presets use `noTestsAction` `ignore`, so a label without tests passes the bootstrap workflows while the empty-label rule stays `RunTests.py`'s (D106); the mirrored test presets use `error` and carry no label filter, because ctest ANDs `-L` options and `RunTests.py` passes its own. Measured in 2.0: `ctest --preset linux-clang-debug` exits 8 ("No tests were found!!!"), `ctest --preset ci-linux-clang` exits 0 | Arch §3.4; Testing.md §10.1 |
| Vendor targets | The Onyx-written vendor targets `OnyxStbRuntime`, `OnyxStbImage`, `OnyxSanitizerDefaults` and `OnyxSanitizerDefaultsHostTool` are `EXCLUDE_FROM_ALL`, like the upstream ones | Arch §3.5 |
| Precompiled header | `oxpch.h` is precompiled per target for `Onyx`, `OnyxTools`, `OnyxEditorLib`, `OnyxTestSupport` and every test executable (`REUSE_FROM` needs identical flags); `OnyxEditor`, `OnyxPlayer` and `OnyxCooker` get none (few sources), nor do `OnyxShaderTools` and `OnyxShaderCompiler` (no Onyx dependency, so `oxpch.h` is not on their include path). CodeStyle §3 and `AGENTS.md`'s style digest therefore ask for `#include "oxpch.h"` first only in the targets that precompile it | Testing.md §9.5 (F7); CodeStyle §3, §8; `AGENTS.md` |
| Internal link edges | They exist from 2.0, so the skeleton builds with its include roots and precompiled headers: `OnyxTools` → `Onyx`; `OnyxEditorLib` → `Onyx`, `OnyxTools`; `OnyxEditor` → `OnyxEditorLib`; `OnyxPlayer` → `Onyx`; `OnyxCooker` → `OnyxTools`; `OnyxShaderCompiler` → `OnyxShaderTools`; `OnyxTestSupport` → `Onyx`, `OnyxTools`, `OnyxEditorLib`, `OnyxStbImage`, `doctest::doctest` (PUBLIC). The third-party edges are Arch §3.1's edges to 2.0's own pins, as Roadmap §0 and the 2.1 row say: `Onyx` → glm, nlohmann_json, spdlog (PUBLIC) and `OnyxStbRuntime` (PRIVATE); `OnyxTools` → `OnyxStbImage`, `OnyxStbRuntime` (both PRIVATE); `OnyxTestSupport` → `OnyxStbImage`, doctest | Roadmap §0 (CMake integration), 2.0, 2.1 |
| CMake helpers documented | Arch §2 lists `cmake/OnyxFailingTest.cmake`, Arch §3.1 the target helpers with their signatures, and Testing.md §2.2 the test helpers, `ox_apply_test_label` and `ox_get_test_environment` (for a `Tests.cmake` that calls `add_test` itself, whose test then carries the environment `RunTests.py` checks) included, and `ox_add_test_executable`'s `COMPILE_DEFINITIONS` | Arch §2, §3.1; Testing.md §2.2 |
| `Acronyms.inc` | Generated at configure time with `string(JSON)`, `Scripts/Acronyms.json` being a `CMAKE_CONFIGURE_DEPENDS` entry, exactly as Core.md §2.6 says; no document changes | — |

### Frozen interfaces and test support

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Aggregate initializers | Every class-type member of a public aggregate has an explicit default member initializer (`std::string Message = {};`). Evidence: with `-Wextra -Werror`, GCC 16.2.1 and Clang 23.1.2 reject `Error{ ErrorCode::NotFound, "x" }` and designated initializers that omit fields (`-Wmissing-field-initializers`, `-Wmissing-designated-field-initializers`) and accept them with `= {}`; recorded project-wide by D-d | CodeStyle §4, §8; Arch §7; Core.md §2.3, §2.5, §2.6, §3.4; Scene.md §3.4 |
| Default constructors | `Buffer` and `Random` get a default constructor that is not explicit beside the explicit sized or seeded one (`Buffer() noexcept = default` and `explicit Buffer(size_t size)`; `Random()`, the state of `Random(0)`, and `explicit Random(uint64_t seed)`), as LWG 2193 did for the standard containers. An explicit constructor with a default argument is an explicit default constructor: with it `Buffer Pixels = {};` in an aggregate such as RHI.md §6's `TextureReadback`, `return {};` and a designated initializer that omits the member failed with Clang 23 ("chosen constructor is explicit in copy-initialization") and GCC 16 | Core.md §2.4, §2.7 |
| `OX_BIT` | `(1u << static_cast<unsigned int>(x))`: clang-tidy's `bugprone-signed-bitwise` failed on every `OX_BIT(0..4)` under `WarningsAsErrors` | Core.md §2.1 |
| `OX_INTERNAL_ASSERT` | One void conditional expression instead of an `if` statement. It keeps the contract (valid in constexpr functions, the failure branch evaluated only when taken; failing during constant evaluation is a compile error, measured with GCC and Clang) and avoids MSVC C4127 for constant conditions (that rationale is unverified: MSVC is not on the dev box). The compiled-out forms are `static_cast<void>(sizeof(!(condition)))` and `static_cast<void>(condition)`: CodeStyle §4 bans C-style casts, and neither `-Wold-style-cast` nor `cppcoreguidelines-pro-type-cstyle-cast` reports a cast to `void` | Core.md §2.1 |
| Core refinements | Additions where the design is silent: `JSONObjectReader::Require(key)`; `JSONParseOptions::MaxBytes` is `uint64_t` and `SourceName` defaults to `"input"`; `ComputeCoverageUniverseHash()` and `GetCoverageDumpMigrations()` in `CoverageDump.h`; `UUIDGenerator` lives in `Core/Random.h` (from `UUID.h`, including `Random.h` would be an include cycle); `GetBytesPerPixel(ImageFormat)` and `Image::MaxDimension`; the constants `LogRing::MaxMessageBytes` and `MaxReadLimit`, `Log::FileRolloverBytes`, `LogRateLimiter::MaxKeys` and `SummaryIntervalFrames`; `FieldBuilder::Range` accepts an infinite bound; `TypeInfo::GetConstraints`, `CreateInstance`, `CloneInstance` and `CopyInstance` (`ReflectedInstance`); `EventCategory` is an `enum class` with constexpr `\|` and `&`; `Profiler::EndFrame` asserts that no scope is open; `DebugLine`, `DebugBox` and `DebugSphere` carry a double `RemainingDuration`; `AssetHandle::FirstBuiltin` (0x01) and `LastBuiltin` (0xff); `Buffer::Copy(std::string_view)`; `ListOperations::GetConstElement`; `MigrateDocument` asserts that `Steps` has `CurrentVersion - OldestVersion` entries; the header `Core/Reflection/Declarations.h` (the `DescribeType` and `GetEnumNames` declarations a reflected type's header includes) beside `AggregateMembers.h`; `Result` keeps no converting constructor, so a value that needs a user-defined conversion into `T` is converted first (`Scope<VFSFile>(CreateScope<DirectoryFile>())`) and arithmetic conversions stay at the call site, where `-Wconversion` reports them; `BuildInfo.EngineVersion`'s example is the project version `0.1.0` | Core.md §1, §2.2–§2.7 |
| Platform additions | `Process.h` adds `uint32_t GetCurrentProcessID()` and `Result<void> WriteEnvironmentVariable(name, std::optional<std::string_view>)`, and `Paths.h` adds `Paths::SettingsDirectoryVariable = "ONYX_SETTINGS_DIR"`: TestMain must set `ONYX_SETTINGS_DIR` to `TestOutput/Settings/<pid>` (Testing.md §2.3), `TempDirectory` names need the pid, and the setter's name avoids D62's banned `SetEnvironmentVariable` | Core.md §3.3 |
| Platform members | The OS-owning classes `File`, `AtomicFileWriter`, `DynamicLibrary`, `Process` and `VirtualFileSystem` hold `struct Implementation; Scope<Implementation>`. Evidence: clang 23 with `-Wall -Wextra -Werror` rejects stub classes with raw handle members ("private field 'm_Handle' is not used") | Core.md §3 |
| Platform contracts | Chosen where the design is silent or abridged: `FileType {File, Directory, Symlink, Other}` and `FileInfo`; `DirectoryEntry.ModificationTime` is int64 nanoseconds since 1970-01-01 UTC instead of "OS ticks", so Assets.md §6's 2 s racy-clean rule is computable everywhere; `ReadFile`'s `maxSize` failure is `ParseError`; `Copy` is one atomic regular-file copy; `RemoveAll` succeeds on nothing, `Remove` returns `NotFound`; `ProjectPathSet::FindEquivalent`; `Termination::Install`, `SecureRandom::Fill` and `GenerateRandomState` return `Result`; `DynamicLibrary::GetSymbol` returns `void*`; `SetAtomicWriteFaultHook(bool (*)(AtomicWriteStep))` exists only without `OX_DIST`; `VFSFile` is abstract; `PakFile` carries the format constants; `Process::GetPid()` and `IsOutputTruncated()`; an empty `ProcessSpecification.WorkingDirectory` runs the child in this process's working directory (Core.md said only "absolute"); `Paths::GetUserConfigDirectory` fails with `InvalidArgument` for a relative `ONYX_SETTINGS_DIR` and `NotFound` for a missing OS directory. `File`, `AtomicFileWriter`, `DynamicLibrary`, `Process` and `PakFile` keep their default constructor private, so their factories make them as `Scope<T>(new T())` or `Ref<PakFile>(new PakFile())` (`std::make_unique` and `std::make_shared` cannot reach it), which CodeStyle §4 now states | Core.md §3.1–§3.3; CodeStyle §4, §8 |
| Stub values | A stub function that cannot return `Unsupported` returns a neutral value (`false`, `nullopt`, `nullptr`, 0, an empty string), the pure `/` path helpers included (empty strings until WP 2.4), and `Process::Pump` returns `true` | Core.md §3; Arch D109 |
| Unexpected errors (T6) | An unexpected Error or Critical entry inside a live `LogCapture` fails the case through `FAIL_CHECK` on the doctest thread, found when a capture ends (each end checks the entries logged so far outside the live captures); one that no capture's end checked fails the process after the case (exit 1, naming the case). Evidence: in doctest 2.5.3's `Context::run`, `finalizeTestCaseData()` runs before `test_case_end`, so no listener hook can fail a case after its body; under CTest each case is its own process, so the result is the same | Testing.md T6, §3 |
| Helper exit code | A helper that fails the test (`Detail::ReportFailure`, a failed doctest assertion, an unexpected Error or Critical entry, an escaped exception) exits 1 whatever it returned, as T6 says. The first draft kept a non-zero return value, so a parent test that checks a child's exit code could pass although the child broke T6 | Testing.md §3 |
| Test-support API | Testing.md §3 lists what the frozen headers declare for test-support code: `SkipExitCode`, `HelperUsageExitCode`, `HelperOption`, `Detail::ReportFailure`, `GetCurrentTestName`, `HasCurrentTestFailed` and `IsPendingWorkPackage` (`Testing.h`), `Detail::CheckUnexpectedLogErrors` and `FinishLogChecks` (`LogCapture.h`); `SkipProcess`'s contract names the coverage dumps that a producer executable writes first (from WP 4.1) | Testing.md §3 |
| TestMain's one tolerance | TestMain tolerates exactly one stub result, `Unsupported` from `WriteEnvironmentVariable` (WPs 2.0–2.3): cases then keep CTest's `ONYX_SETTINGS_DIR`, while `Paths::GetUserConfigDirectory` is `Unsupported` too; WP 2.4, which receives `TestMain.cpp` by transfer (D-a), removes the tolerance when it implements the function | Testing.md §2.3; Roadmap 2.4 |
| Helper names | `OX_TEST_HELPER` registers helpers under their C++ identifiers, PascalCase under the naming lint: Core.md §9's modes `exit`, `echo`, `atomic-write` … are `Exit`, `Echo`, `AtomicWrite` …, as Testing.md §2.2's `HELPER Float32Sweep` already was | Core.md §9; Testing.md §3 |
| `LogCapture::Expect` | `Expect(level, substring, count)` means exactly `count` entries at exactly that level from any logger, so double logging is caught | Testing.md §3 |
| `RegisterHelper` | Declared `bool RegisterHelper(std::string_view, HelperFunction) noexcept`, as clang-tidy's `bugprone-throwing-static-initialization` requires for registration in static initializers | Testing.md §3 |
| `OX_TEST_PENDING` | `OX_TEST_PENDING("N.k")` expands to `::doctest::skip(...)`: the pinned `doctestAddTests.cmake` runs `<exe> --list-test-cases` without `--no-skip`, so the case is compiled but never registered (it is listed only with `--no-skip`), and CMake filters nothing itself. `RunTests.py` (WP 2.3) finds pending cases by listing with `--no-skip` or by scanning the sources for the marker | Testing.md §2.4, §3, §10.1 |

### Vendor tool

| Item | Decision and evidence | Affected documents |
|---|---|---|
| Scalar arrays | The canonical writer never wraps a scalar array, so `Vendor.json`'s `ApprovedHosts` is one 193-character line: Arch §8.2 makes Python write the C++ `JSONWriter`'s bytes, and Dependencies §7.1's wrapped example is a sketch | Dependencies §7.1 |
| `OnyxJSON` numbers | Numbers follow Core.md §2.5's C++ writer rule, not plain `repr()`: exact float32 values get their shortest float32 form, 611.0 is written as 611, -0 as 0, and `0x15AE43FD` gets 9 digits. Evidence: 0 mismatches against fmt 12.1.0 on 7,204,186 float32 and 600,183 double values | Core.md §2.5; Testing.md §10.2 |
| Failure conditions | `sync` and `verify` fail on more conditions than Dependencies §7.2 listed: an `Exclude` pattern that excludes nothing; a GitHub archive whose pax commit differs from `Commit`; a non-canonical `Vendor.json`, or a `VERSION` that differs from what `sync` would write; a kept `VERSION` file, a kept `LICENSE` that the `License` neither is nor lists in `Files`, names that differ only in case, or a name that a Windows checkout cannot hold (Microsoft's naming rules: `< > : " \| ? *` or a control character, a trailing period or space, a device name such as `CON` or `aux.c`); `verify` also recomputes every `LICENSE` offline from the `License` form and the kept files, so a `License` edited without `sync` fails (measured: Spdlog's D-b edit failed `verify` until `Vendor.py sync Spdlog`) | Dependencies §7.2 |
| `License.Files` naming the kept `LICENSE` | A `Files` list may name the kept upstream `LICENSE`: `Vendor.py` reads its text before the joined `LICENSE` replaces it (under the header line `----- LICENSE -----`), and `verify` checks the other parts and the frame around the replaced text. This applies D-b | Dependencies §7.1, §7.2; Arch D115 |
| `--root` and `verify [Name…]` | A global `--root DIR` option and named entries for `verify`, for Testing.md §9.6's tamper test on a copy; under `--root` the messages name that copy's `Vendor/` | Dependencies §7.2; Testing.md §9.6 |
| `git ls-remote` | `update --ref` resolves a tag with the system and user git configuration and the `GIT_CONFIG*` variables removed (`GIT_CONFIG_NOSYSTEM=1`, `GIT_CONFIG_GLOBAL` the null device), so a `url.<base>.insteadOf` or proxy setting there cannot send the request to a host that `ApprovedHosts` did not check | Dependencies §7.2 |
| Self-tests | `Vendor.py --self-test` has 30 cases: besides every manifest form it covers every refusal of `sync` (a case-only collision, a kept `VERSION`, a kept `LICENSE` outside the `License`, the Windows name rules), an HTTP 404, a body shorter than its `Content-Length`, a damaged cache file that is downloaded again, and `verify` on a non-canonical manifest, an edited `VERSION`, a missing `LICENSE` and a `License` edited without `sync`. Its scratch directory, like `OnyxJSON.py`'s, lies under `$TMPDIR` when that names a directory inside the repository (CTest sets `TestOutput/Tmp`), else under `build/Tmp/`, so the lint CTests of WP 2.3 write only below `TestOutput/` (Arch §16.1) | Dependencies §7.2; Testing.md §2.3 |

### Orchestrator decisions

| ID | Decision | Affected documents |
|---|---|---|
| D-a | `Tests/Support/{TestMain,LogCapture,TempDirectory,FixtureFile}.cpp` transfer to WP 2.4, which writes their tests (`T/Unit/Support/**`) and implements the Platform functions they call; their headers (`Testing.h`, `LogCapture.h`, `TempDirectory.h`, `FixtureFile.h`) stay frozen as WP 2.0 froze them | Roadmap 2.0, 2.4 |
| D-b | Spdlog's `License` takes the `Files` form `["LICENSE", "include/spdlog/fmt/bundled/fmt.license.rst"]` (`Spdx` stays `MIT`), so an export's `LICENSES/` also carries the bundled fmt's license (Spdlog is a Player dependency). Applied in this commit: the first draft deferred it, because `Vendor.py sync Spdlog` refused a `Files` list naming the kept `LICENSE`, and the bootstrap review found that nobody would apply it once `Vendor.py` left WP 2.0. `Vendor.py` now accepts that form (Vendor tool table), and `Vendor.py sync Spdlog` rewrote `Vendor/Spdlog/LICENSE` from the cached archive (`TreeSHA256` `6e8d2924738d6cbdb65b5874ce04d274fdf85f1c5d33325252cd6f6be6cb6486`; only `LICENSE` and `VERSION` changed) | `Vendor/Vendor.json`; Dependencies §2, §7.1; Arch D115 |
| D-c | The `linux-clang-dist` preset needs `llvm-ar` and `llvm-ranlib` (LLVM's binutils, which Clang LTO archives need); they are not installed on the dev box, so that preset stops at configure there with a clear message. The gates never use it (the release gate builds `linux-gcc-dist`). The first draft wrote no known-issue file; the bootstrap review found that `docs/KnownIssues/README.md` requires one for an unverified item that a change deliberately leaves open, so `KI-2.0-1` records it | Dependencies §8; Research/AssetsAndBuild.md §5.4; `docs/KnownIssues/KI-2.0-1.md` |
| D-d | CodeStyle §4 gains one rule: every class-type member of a public aggregate (a struct with public fields that callers initialize, such as `Error`, specifications and components) has an explicit default member initializer (`std::string Message = {};`), because `-Wextra -Werror` (GCC 16, Clang 23) rejects aggregate and designated initializers that omit such fields; CodeStyle §8 records it, and no existing rule changed meaning | CodeStyle §4, §8 |
| D-e | The bootstrap review relaxed CodeStyle §2's one-line-body rule to what Hazel's sources write and clang-format can enforce: inside a class definition any member whose definition fits on one line may take one line (Hazel's `Event::ToString` is such a member), and outside a class definition every body spans lines, an empty one as `{}` (`.clang-format` `Empty: false`). The orchestrator confirms it: CodeStyle follows the Hazel guide and, where the guide is silent, Hazel's sources (CodeStyle's provenance note), and a rule the formatter cannot enforce would leave committed code to each reviewer's taste | CodeStyle §2, §8; `.clang-format` |

**Frozen headers.** WP 2.0's frozen set (Roadmap §0): the explicit list, one path per line, that the orchestrator passes
to `NewWorkPackage.py --frozen-list` for every later WP.

```
Onyx/Source/Onyx/Core/Base.h
Onyx/Source/Onyx/Core/PlatformHooks.h
Onyx/Source/Onyx/Core/Log.h
Onyx/Source/Onyx/Core/UUID.h
Onyx/Source/Onyx/Core/Hash.h
Onyx/Source/Onyx/Core/Random.h
Onyx/Source/Onyx/Core/JSON.h
Onyx/Source/Onyx/Core/JSONReader.h
Onyx/Source/Onyx/Core/JSONWriter.h
Onyx/Source/Onyx/Core/Migrations.h
Onyx/Source/Onyx/Core/Timestep.h
Onyx/Source/Onyx/Core/Profiler.h
Onyx/Source/Onyx/Core/Buffer.h
Onyx/Source/Onyx/Core/Image.h
Onyx/Source/Onyx/Core/DebugDrawList.h
Onyx/Source/Onyx/Core/ColorSpace.h
Onyx/Source/Onyx/Core/KeyCodes.h
Onyx/Source/Onyx/Core/RenderTypes.h
Onyx/Source/Onyx/Core/CoverageDump.h
Onyx/Source/Onyx/Core/BuildInfo.h
Onyx/Source/Onyx/Platform/FileSystem.h
Onyx/Source/Onyx/Platform/Paths.h
Onyx/Source/Onyx/Platform/VirtualFileSystem.h
Onyx/Source/Onyx/Platform/PakFile.h
Onyx/Source/Onyx/Platform/SecureRandom.h
Onyx/Source/Onyx/Platform/DynamicLibrary.h
Onyx/Source/Onyx/Platform/Process.h
Onyx/Source/Onyx/Platform/Console.h
Onyx/Source/Onyx/Platform/Termination.h
Onyx/Source/Onyx/Platform/ErrorDialog.h
Tests/Support/Testing.h
Tests/Support/LogCapture.h
Tests/Support/TempDirectory.h
Tests/Support/FixtureFile.h
```

**Transfers.** To WP 2.2, with their declarations fixed (Arch D109): `Onyx/Source/Onyx/Core/Assert.h`, `Result.h`,
`Reflection.h`, `Reflection/Declarations.h`, `Reflection/AggregateMembers.h` and `Events/Event.h`. To WP 2.4: the ten
Platform stubs in `Onyx/Source/Onyx/Platform/`,
`{FileSystem,Paths,VirtualFileSystem,PakFile,SecureRandom,DynamicLibrary,Process,Console,Termination,ErrorDialog}.cpp`,
the hook stubs `Onyx/Source/Onyx/Platform/Linux/PlatformHooksLinux.cpp`, `Windows/PlatformHooksWindows.cpp` and
`MacOS/PlatformHooksMacOS.cpp`, and by D-a `Tests/Support/{TestMain,LogCapture,TempDirectory,FixtureFile}.cpp`. To
WP 2.1: every target `CMakeLists.txt` (the root `CMakeLists.txt` excluded), `Vendor/Vendor.json` and
`Vendor/CMakeLists.txt`. The Roadmap's standing transfers hold as well (`.clang-tidy` to 2.3, `Tests/Sanitizers/*` to
12.2, `docs/KnownIssues/README.md` and WP 2.0's `KI-2.0-1.md` to 12.6, and `AGENTS.md`, `CLAUDE.md` and
`.claude/skills/**` except `onyx-make-game` to 12.4). `Onyx/Source/oxpch.{h,cpp}` stay WP 2.0's: a change needs an
orchestrator amendment.

**Consequences.** The documents describe the skeleton as built, and the frozen headers above bind every later WP
(Roadmap §0); a change to one is an orchestrator amendment. WP 2.4 inherits the four test-support sources with their
contracts, implements the Platform contracts that Core.md §3 now records and drops TestMain's tolerance of the
`WriteEnvironmentVariable` stub. WP 2.3 finds `OX_TEST_PENDING` markers by a `--no-skip` listing or the F13 source scan
and applies F7 to the precompiled-header targets listed above. `linux-clang-dist` configures only where LLVM's
binutils are installed, which no gate needs; `KI-2.0-1` keeps it visible as unverified. Spdlog's `LICENSE` carries the
bundled fmt's license (D-b). WP 2.4 makes its private-constructor classes in their factories with `Scope<T>(new T())`
(CodeStyle §4). Follow-ups that the bootstrap review assigned to later WPs: WP 2.3's `Tidy.py` passes an
`--exclude-header-filter` anchored at the repository root (the committed `.clang-tidy` regex matches absolute paths, so
a checkout under a directory named `Vendor` or `build` would lose header diagnostics), and its `RunTests.py` pre-check
expects `TMPDIR` and `PYTHONDONTWRITEBYTECODE` on every test; WP 2.4's `TestMain.cpp` turns off the Windows crash,
abort and CRT-report dialogs in helper processes and outside test bodies, proven by its Windows CI cases. The Phase 2
gate's Windows CI log may show the librarian warning LNK4221 for the placeholder libraries and `oxpch.cpp`, which no
setting turns into an error. `KI-2.0-2` records that `OX_USE_CCACHE=ON` was verified only against a stand-in ccache,
because ccache is not installed on the dev box. No pin changed.

**Affected documents.** Arch D109, D110, D115, §2, §3.1, §3.2, §3.4, §3.5, §7, §17.6; Roadmap §0 (CMake
integration) and the Phase 2 rows 2.0, 2.1 and 2.4; Dependencies §2, §7.1, §7.2, §8; CodeStyle §2, §3, §4, §8; Core.md
§1, §2.1–§2.7, §3 (§3.1–§3.4), §9; Testing.md T6, §2.2, §2.3, §2.4, §3, §9.1, §9.5, §9.6, §10.1, §10.2; Scene.md §3.4;
Research/AssetsAndBuild.md §5.4; Export.md §6.3; `AGENTS.md`; `docs/KnownIssues/KI-2.0-1.md`, `KI-2.0-2.md`.

**Bootstrap review.** Verdict: approve by fresh-context reviewer (Arch D74, §17.3). Three fresh-context reviewers
(build and tooling, C++ contracts, process and documents) reported 10 blocking findings (nine distinct issues) and 26
non-blocking ones. A fixer resolved every blocking finding and the clearly right non-blocking ones, and recorded the
rest with reasons. A fresh-context verdict reviewer checked each fix, reran the bootstrap tests (`cmake --workflow
--preset ci-linux-clang` and `ci-linux-gcc` from clean build directories, `Vendor.py verify` and `--self-test`,
`OnyxJSON.py --self-test`, clang-format over every Onyx-owned C and C++ file) and approved in round 1 with no blocking
issue left. The orchestrator then applied the verdict reviewer's non-blocking notes: D-e, the follow-ups and
`KI-2.0-2` above, `Export.md` §6.3 for D-b, `TMPDIR` in Testing.md §18's `RunTests.py` self-test row, the corrected
precompiled-header sentence of CodeStyle §8, this entry's context sentence and the `secondary_storage` comment in
`Scripts/Ccache.conf`.

## 2026-12-02 — Phase 1 gate

**Context.** The Phase 1 gate (Roadmap Phase 1, Arch D74) asked the user to approve the design, to answer U1–U7 and to
accept or strike each data addition of Arch §0. The user's reply, verbatim: "U! yes, U2 none, U3 yes, U4 I added an
origin to github already, U5 no I don't want any further costs incurred, U6 yes, U7 yes, all". "U!" is U1, and "all"
accepts every data addition. The reply answers every gate question and objects to nothing, so it is the design approval
that Roadmap Phase 1 asks for, including Arch §1's non-goals (the undo scope of D65), WP 2.0's `.claude/settings.json`
(it enables the `onyx` MCP server and pre-allows the `mcp__onyx__*` tools) and WP 2.3's commit hooks
(`core.hooksPath=.githooks`, D47). The six residual items that the design verification left after its two fix rounds,
held for these answers because S1.0 depended on U3, are fixed with them (under "Residual verification items"). Facts the
orchestrator checked on 2026-12-02:
- `origin` is a public GitHub repository (GitHub's REST API answers for it without authentication) and still empty (no
  refs); a git credential helper is configured, so pushes use the user's own git credentials; the `gh` CLI is not
  authenticated.
- podman is not installed on the dev box; docker is, and D45 refuses docker.
- GitHub's billing documentation: standard GitHub-hosted runners are free for public repositories; larger runners are
  billed in every repository; a private repository's runner minutes count against a free quota and can then be billed.

**Answers.**

| Question | Answer | Consequence | Affected documents |
|---|---|---|---|
| U1: asio 1.39.0 | Approved ("U! yes") | asio 1.39.0 (BSL-1.0) joins the locked pins: WP 2.1 vendors it and records its archive SHA-256 with `Vendor.py update`, `OnyxEditorLib` links it unconditionally, and WP 4.2's TCP transport is asio only (D27); the POSIX `poll` / WinSock `WSAPoll` transport, the alternative the user declined, is not planned | Arch D27, §0, §2, §3.1; Dependencies §1, §4; Automation.md §10.1, §19, §21; Roadmap 2.1, 4.2 |
| U2: engine license | None ("U2 none") | The engine gets no license: it is proprietary, all rights reserved by its owner, and the repository has no `LICENSE` file; exports still ship the license texts of every third-party `Player` entry, so an export's `LICENSES/` holds third-party texts only (no `Onyx.txt`; E12's expected license set has no engine entry); third-party attribution files such as `Tests/Data/Notice.md` stay | Arch §0, §2; Dependencies §1; Export.md E12, §6.3, §17 |
| U3: release containers | Approved ("U3 yes") | `Scripts/Package.py` builds Linux release runtimes in rootless podman exactly as D45 states; the user installs rootless podman on the dev box before the Phase 10 gate, whose release gate runs the first real container build (WP 10.3's tests use a fake `podman`), and the report of the gate before Phase 10 reminds the user; every branch for a declined U3 became D46's contingency for a release gate whose container path cannot run, under the S1.0 rule | Arch D46, §0, §14, §15, §16.1, §18; Dependencies §1, §8; Export.md E16, §10, §11, §16, §17; Automation.md §15; Testing.md §2.1, §5.3, §10.4, §15, §19; Requirements.md §1; Roadmap §0, 12.4, 12.5, Phases 10, 11, 12 and the final demo |
| U4: CI remote | Created ("U4 I added an origin to github already") | The user's public GitHub repository is `origin` (still empty); CI runs there on standard GitHub-hosted runners at no cost, and from the Phase 2 gate on the orchestrator pushes `main` (the gate-tested `HEAD`, D116) with the user's own git credentials after checking that `origin` is still public, so the Phase 1 commit reaches `origin` with that first push (D117); `ONYX_CI_TOKEN` is optional; the `release-linux` job runs `packaging` except `Packaging.Storage: *` through the new `Scripts/Ci/Jobs.json` step field `Exclude`, since its container has no podman; the private-repository wording and every branch for a declined U4 are gone | Arch D80, D108, D116, D117, §0, §1, §2, §16.7, §17.2, §17.4, §18; Dependencies §8; Requirements.md §1; Testing.md §1, §10.1, §10.3, §12, §18, §19; Export.md §14; Research/RHI.md §9; Roadmap §0, 2.0, 2.3, 12.3, Phases 1, 2, 5, 12 |
| U5: agent-run credential and budget | Declined ("U5 no I don't want any further costs incurred") | No Console API key, no `apiKeyHelper`, no per-token billing and no run with the user's own credential either, so no agent run executes (D118). This answer is D118's standing `NotVerified` acceptance of every `AgentRun` proof and of every proof that reads an agent run's output, which WP 2.3 records in `Scripts/ToolVersions.json` citing this entry's heading and every gate report lists; the user may withdraw it or grant U5 at any later gate (a grant removes the entry and records the per-run cost caps as `Scripts/ToolVersions.json` `AgentRunGrant`, and every due run runs at the next gate). The model-free machinery is still built and gated (`AgentRun.py` with its self-tests on fakes, the prompts, the agent-facing documents and their lints, the MCP server and its scripted-client tests), and B22 gains the model-free proofs `CoverageCheck` (4), `Lint: AgentRun self-test` (4) and `CoEditing: *` (11); WP 12.5 runs nothing and has nothing to merge; the Phase 12 final demo stays the user's own check with their own Claude Code login, outside the gates | Arch D68, D107, D118, §0, §2, §3.5, §12.2, §17.4, §18; Requirements.md §1, B22, M3; Testing.md T2, §1, §2.2, §2.4, §4.3, §10.1, §10.4, §18, §19; Dependencies §8; Automation.md §15; Export.md §16; Roadmap §0, 2.3, 4.6, 12.1, 12.5, 12.6, Phases 2, 4, 12 and the final demo |
| U6: download hosts | Approved ("U6 yes") | `Vendor.json` `ApprovedHosts` lists `www.lua.org` and `dl.polyhaven.org` besides GitHub's archive hosts; `Vendor.py` still refuses any other host, and the manual-download fallback is not planned | Arch D105, D115, §0; Dependencies §1, §7.1, §7.2; Roadmap 2.1 |
| U7: macOS compiler floor | Approved ("U7 yes") | The macOS floor is Apple Clang 16 (Xcode 16.0), deployment target still macOS 12.0, verified by the `macos` CI job (`macos-15` with Xcode 16.0); toolchain tables say Apple Clang 16+ (Xcode 16.0+), and no Apple Clang 15 floor or "Apple Clang 15 not verified" item remains | Arch D104, §1, §18; Dependencies §8; CodeStyle §4, §8; Testing.md §10.4, §12; Core.md §8; Scripting.md §16; Research/Automation.md §9; Research/SimulationScripting.md §6; Roadmap §0 |
| Data additions | All accepted ("all") | WP 2.1 vendors `Vendor/MiniaudioTestData`, `Vendor/GltfSampleAssets` (it pins the commit and stops and asks the user if the subset exceeds 30 MiB) and `Vendor/FontLicenses` (it pins the `google/fonts` commit), and `stb_vorbis.c` comes with WP 2.0's Stb; the fallbacks (WAV-only import, no OGG import, the Onyx-authored replacement glTF fixtures, ProggyClean as `Mono`) are not planned, while `GltfFixtureWriter` stays for the synthetic `cgltf_write` files; proof names stay independent of fixtures | Arch D26, §0; Dependencies §1, §2, §3; Requirements.md §1; Audio.md §14; Assets.md §2.1, §13; Export.md §6.3; Roadmap 2.1, 3.2, Phases 3, 6 |

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D26 | Built-in fonts Roboto-Medium and Cousine-Regular from the pinned Dear ImGui tag, with their license texts in `Vendor/FontLicenses`; no `ProggyClean.ttf` fallback | A fallback font that the user's acceptance of `Vendor/FontLicenses` makes unnecessary | Arch §0; Dependencies §3; Export.md §6.3 |
| D27 | asio 1.39.0 (BSL-1.0) is a locked pin since the user approved it (U1), confined to one `.cpp`; `OnyxEditorLib` links it on every platform, and no fallback transport is planned | The open U1 question and the Onyx `poll`/`WSAPoll` fallback behind the same interface | Arch §2, §3.1; Dependencies §1, §4; Automation.md §10.1, §19, §21; Roadmap 2.1, 4.2 |
| D46 | Every release gate checks the native `linux-gcc-dist` runtime (Dist parity, symbol scan, license check) and, with `build/Runtimes/Linux/` removed first, builds the tested tree's container runtime with `Package.py --platform linux --container podman --no-install`, installed beside no editor, and every gate first removes `bin/Runtimes/` from the build directory of each preset it runs; only where the `Package.py` step exits 3 because D45's container path cannot run (podman unavailable, or the pinned image or snapshot unobtainable) does `--gate release` record each container case that then skips as `NotVerified` with `Package.py`'s reason in the release `GateRecord` and pass when every other case passes (any other `Package.py` failure, or a container case that skips after a successful build, fails it), while `Containers.Status` stays `Approved` and Linux exports say `Distributable: false`; no gate step needs an acceptance: `--check-requirements` reads the user's acceptances from the working tree that the `N.gate` commit then records and fails unless every `NotVerified` item that the records report is accepted, and accepted CI failures (D108) and agent-run proofs (D118) take the same route; a Dist/Release `StateHash` mismatch always fails the release gate | U3 is approved, so the branch for a declined U3 became a contingency; under D116's order Phase 10's own gate could not close when the container path cannot run, because the release gate needed an acceptance that only the later `N.gate` commit records, and an acceptance written into the working tree first gives the release `GateRecord` a tree that is not `HEAD`'s (S1.0); no gate step built the container runtime, so the container cases checked whatever runtime an earlier `Package.py` run had left, possibly of an earlier tree (with none, S1.0's rule would have recorded them `NotVerified` even with podman installed), and a failing container build went unseen; a runtime that `Package.py`'s default install or `AgentRun.py setup` left beside an editor took precedence over the dev player in the `export` cases (Export.md §5, §17); and `Package.py`'s exit 3 also covered defects of the repository's own container setup (`Containers.Status` not `Approved`, storage outside `.cache/containers/`), which would have become items to accept instead of failures (they exit 1 now, Export.md §10) | Arch §0, §3.5, §14, §15, §16.1, §16.6, §17.4, §17.5, §18; Testing.md §2.1, §5.3, §10.1, §10.2, §10.4, §13, §15, §18, §19; Export.md E16, §10, §11, §16, §17; Requirements.md §1; Dependencies §8; Roadmap §0, Phases 2, 10, 11, 12 |
| D68 | `AgentRun.py` refuses unless `Scripts/ToolVersions.json` records a U5 grant (no `NotVerified` entry accepts `AgentRun` proofs, since a grant removes D118's, and the per-run cost caps that the user set with it are recorded) and a credential is set, both checked before any `claude` process starts, whatever credential the environment holds; `--max-budget-usd` takes the run's recorded cap | With U5 declined, an `ANTHROPIC_API_KEY` that the environment holds for another purpose would have started runs billed per token, with no defined cap | Arch §12.2; Dependencies §8; Testing.md §10.4, §18; Roadmap 4.6, Phase 4 |
| D80 | The weston-headless Wayland smoke runs in CI (§16.7) | The U4 condition on the smoke | Arch §18 |
| D104 | Xcode 16.0's Apple Clang 16 on `macos-15` is the macOS floor the user approved (U7) | U7's open proposal | Arch §1, §18; Dependencies §8; CodeStyle §4, §8; Testing.md §10.4, §12; Core.md §8; Scripting.md §16; Research/Automation.md §9; Research/SimulationScripting.md §6 |
| D105 | Downloads outside GitHub come only from hosts the user approved at a gate: `www.lua.org` and `dl.polyhaven.org`, both approved at the Phase 1 gate (U6); no manual-download fallback | The open U6 question and its offline manual fallback | Arch §0; Dependencies §1, §7.2; Roadmap 2.1 |
| D107 | A proof that a user-accepted `NotVerified` item covers (D46's container cases, a CI job accepted at its gate, D118's agent-run proofs) holds by that acceptance | "User-declined decisions" no longer fit: U3 and U4 are granted, and U5's decline carries a standing acceptance | Arch §16.6; Requirements.md §1; Testing.md §10.1, §18; Roadmap Phase 2 |
| D108 | `--fetch-ci` reads the job results of the gate-tested `HEAD` through the GitHub REST API under D117 | A required U4 token for the results of a public repository | Arch §16.7, §18; Testing.md §10.1; Dependencies §8 |
| D115 | `Vendor.json` `ApprovedHosts` lists GitHub's archive hosts plus `www.lua.org` and `dl.polyhaven.org` (U6, D105), and `Vendor.py` refuses any other host, with no manual-file instruction | The declined-U6 case and its manual files | Dependencies §7.1, §7.2; Roadmap 2.1 |
| D116 | The phase end's push of the gate-tested `HEAD` follows D117 at every gate from Phase 2 | The U4 condition on the push | Arch §17.2, §17.4; Roadmap §0; Testing.md §10.1 |
| D117 | CI runs on the user's public GitHub repository (`origin`, created by the user at the Phase 1 gate, U4) and costs nothing: `ci.yml` uses only standard GitHub-hosted runners, never larger or self-hosted runners and never paid services; before each push the `pre-push` hook runs `RunTests.py --check-origin`, which refuses the push unless GitHub's REST API shows that the pushed repository is public, and the phase-gate procedure then stops and asks the user; the orchestrator pushes `main` with the user's own git credentials, never with `--no-verify`, never force-pushes and never pushes WP branches; `RunTests.py --fetch-ci` reads the runs and jobs of the public repository without authentication and uses `ONYX_CI_TOKEN` only when it is set (never logged or written), stopping with a message that names `ONYX_CI_TOKEN` on a 401, 403 or 404 response or when the rate limit is reached | U4's plan of a private repository with a required token: the user chose a public repository and declined any further cost (U5), GitHub bills larger runners in every repository and a private repository's runner minutes beyond its free quota, and the unauthenticated API limit (60 requests per hour) covers one gate's job results | Arch §0, §1, §2, §16.7, §17.2, §17.4, §17.6, §18, D80, D108, D116; Dependencies §8; Requirements.md §1; Testing.md §1, §10.1, §10.3, §12, §18, §19; Export.md §14; Roadmap §0, 2.0, 2.3, 12.3, Phases 1, 2 |
| D118 | U5 is declined, so no agent run executes. The user's Phase 1 gate answer is the standing `NotVerified` acceptance of every `AgentRun` proof and of every proof that reads an agent run's output (`Examples/Trifall/**`, `Tests/AgentRuns/<Run>/Attempts/**`, `Tests/Scenarios/AgentRuns/*.jsonl`, `Golden System/Trifall/*`), which WP 2.3 records as one `Scripts/ToolVersions.json` `NotVerified` entry citing the `docs/Decisions.md` heading "2026-12-02 — Phase 1 gate"; the tests that read those outputs are registered only when their input exists, so no `OX_TEST_PENDING` marker waits for a run; every gate report lists the accepted items; if the user grants U5 at a later gate, the entry is removed and every due agent run runs at the next gate | Agent-run proofs due from the Phase 4 gate, and Trifall's checks that read run output, with no credential to run them: the user declined any further cost, while B22 keeps the model-free automation and MCP tests and the Phase 12 final demo, which the user runs with their own Claude Code login | Arch §0, §2, §3.5, §12.2, §17.4, §17.6, §18, D68, D107; Requirements.md §1, B22, M3; Testing.md T2, §1, §2.2, §2.4, §4.3, §10.1, §10.4, §18, §19; Dependencies §8; Automation.md §15; Export.md §16; Roadmap §0, 2.3, 4.6, 12.1, 12.5, 12.6, Phases 2, 4, 12 and the final demo |

### Residual verification items

| Item | Fix | Affected documents |
|---|---|---|
| R3#17 | The per-environment promise reads the same everywhere, the optional parts (c) and (d) included: the macOS universal slices are different `Architecture`s, so physics hashes are promised only within one environment; world matrices may differ across environments (platform, compiler or math library), and `StateHash` equality is promised only within one environment; the offline PCM hash is comparable, and cooked bytes are identical, only within one environment; each cites Arch §14, D94, and Export.md E14's rationale gives the same cooked-bytes scope, citing Assets.md §11. The risk row that the item placed in Assets.md §16 is in §14 | Physics.md §10; Scene.md §11; Audio.md §8; Assets.md §11, §14; Export.md E14; the "Determinism wording" row of the fix-round-2 entry below |
| S0.5 | Audio.md §15's Windows COM row: the Null-mode fallback and thread cases call `ma_context_init({ ma_backend_null })`, which runs `CoInitializeEx` on the test's main thread (`miniaudio.h:43403` → `:43155`), so `windows` and `windows-min` exercise the COM path from the Phase 8 gate (Arch D108), and only opening a real WASAPI device stays a review item. Its platform row, one statement with S1.6 item 2, drops the Phase 12 manual device check that no Roadmap item scheduled: `windows`, `windows-min` and `macos` run the Offline and Null tests from the Phase 8 gate, a failure is fixed there or recorded in a `KI-8-<n>` file that the user accepts as `NotVerified`, and device opening and playback on WASAPI and CoreAudio stay review items. Renderer.md §23 as under S1.6 | Audio.md §15; Renderer.md §23; D108's affected documents in the fix-round-1 entry and the "CI mitigations" row of the fix-round-2 entry below |
| S1.0 | The chosen rule, for every `NotVerified` acceptance: no gate step needs an acceptance that is committed only after it. `--gate release` records each container case it could not run (one that skips after the gate's `Package.py` step exits 3, D46) as `NotVerified`, with its reason, in the release `GateRecord` (new field `NotVerified[]`; `Summary.json` `NotVerified[]` holds `{Name, Reason}`) and passes when every other case passes; a Dist/Release `StateHash` mismatch always fails it. Only `--check-requirements` checks acceptances: it reads `HEAD`'s `GateRecord`s and, from the working tree, the acceptances that the `N.gate` commit then records (`Scripts/ToolVersions.json` `NotVerified` entries `{Decision, Items[], Reason}`, each citing the `docs/Decisions.md` heading of the user's acceptance, which must exist), and fails unless every `NotVerified` item that the records report is accepted; it reads the acceptance headings and a CI job's `KI-N-<n>` file from the working tree too, and an accepted container case counts only while `HEAD`'s `docs/Decisions.md` lacks its heading, so each release gate that cannot run the container path asks the user again. Chosen over an `N.amend-<k>` acceptance followed by a rerun of both gates and over an acceptance before the Phase 10 gate, because it removes the circular dependency without rerunning gates and every acceptance (container cases, CI failures, agent runs) now takes one route, the one that CI and agent-run acceptances already took, so D116's order stays unchanged. Nits: Testing.md §5.3's growth puts release-runtime parity in Phase 10, and Arch §16.6 and this log say that no attempt is added after the counting gate instead of "only at" it (the Trifall and workflow runs add their attempts in WP 12.5, and Trifall's dry run is at the Phase 10 gate) | Arch D46, §16.6, §17.4, §17.5; Testing.md §5.3, §10.1, §10.2, §10.4, §13, §15, §18, §19; Export.md E16, §16, §17; Requirements.md §1; Dependencies §8; Roadmap §0, Phases 2, 10; the fix-round-2 entry below |
| S1.6 | Renderer.md §23's MoltenVK row, one accurate statement with S0.5 item 3: sample counts use caps gating, which the capabilities and `PipelineCache` cases of `Scripts/Ci/MacOSRHICases.txt` cover in the `macos` job against the bundled MoltenVK from WP 12.3; renderer GPU tests do not run on macOS, so fast math and cube storage views stay review items, backed by the bit-pattern finite tests (Renderer.md §20) and the cube writes that the `Environment` GPU cases prove on lavapipe (§22). Audio.md §15 as under S0.5. Item 3, the chosen meaning: "ported research probes" are the module WPs' own `unit` cases, each ported by the WP that owns the probed code (Arch §16.7, Testing.md §12), so WP 12.3 lists none and covers only its own work (the `golden` job and its container, the macOS LunarG SDK with `MacOSRHICases.txt`, the Wayland smoke, the Windows lavapipe evaluation, the fixes of CI known issues), and Export.md §14 drops "and WP 12.3 finalizes them". Item 4: the macOS RHI probe cases run from the Phase 12 gate (WP 12.3). Item 5: Testing.md §19's Phase 5 row reads the validation layer on CI from the Phase 5 `--fetch-ci` summaries of `linux-clang` and `linux-asan` | Renderer.md §23; Audio.md §15; Arch §16.7, §18; Testing.md §12, §19; Export.md §14; Research/RHI.md §9; Roadmap 12.3 |
| S2.0 | Testing.md §19's Phase 12 row states the workflow-run condition as Roadmap Phase 12 and Arch §12.2 do: `InstructionFiles` holds the session root's `CLAUDE.md` and nothing outside the session root except a managed policy `CLAUDE.md` (Arch D110); the optional case "a logged managed-policy `CLAUDE.md` path passes" joins the workflow part of `Lint: AgentRun self-test` | Testing.md §18, §19; Roadmap Phase 12 |
| S2.1 | Item 1, the preferred fix: `VK_LOADER_LAYERS_DISABLE=set:~implicit~` has its own row for every device-creating CTest label (`gpu golden scenario feature export packaging perf`, the soak included), and Dependencies §8 says "every device-creating CTest label"; the `ONYX_SETTINGS_DIR` rationale says that a windowed player started by a script "never reads or writes its `Settings.json` under `~/.config/`", since the Vulkan loader still scans `~/.config/vulkan/` read-only (Dependencies §8). Item 2: this log's fix-round-1 facts bullet notes that fix round 2 dropped sccache, and D110's affected documents add Testing.md §8.3 and §10.1 | Testing.md §2.3; Dependencies §8; the fix-round-1 entry below |

**Consequences.** Arch §0 gains D117 and D118 and records the answers in "User decisions at the Phase 1 gate (answered
2026-12-02)", with a Status column for the data additions; D26, D27, D46, D68, D80, D104, D105, D107, D108, D115 and
D116 are refined, and Arch's status line and §17.6 name the gate answers. asio 1.39.0 joins the locked pins; no other
pin changed. Requirements.md B4 records that U1–U7 were asked together and answered, and its proof
`Decision Phase 1 gate` reads this heading. The user installs rootless podman on the dev box before the Phase 10 gate,
and the report of the gate before Phase 10 reminds the user; a release gate whose container path still cannot run
follows D46, and `--check-requirements` then passes only once the user has accepted its `NotVerified` container cases.
The orchestrator makes the first push at the Phase 2 gate: the gate-tested `HEAD` of `main`, which brings the Phase 1
commit to `origin`. Before each push the `pre-push` hook (`RunTests.py --check-origin`) checks through GitHub's REST
API that `origin` is still public, else the push is refused and the orchestrator asks the user; the orchestrator pushes
with the user's own git credentials, never with `--no-verify`, never force-pushes and never pushes WP branches, and
CI runs only on pushes to `main` and only on standard GitHub-hosted runners, so CI costs nothing (D117, Arch §16.7). No
agent run executes and nothing is billed per token: `AgentRun.py` refuses every run until a U5 grant is recorded,
whatever credential the environment holds (D68, D118); every gate report lists the agent-run items that the user's
answer accepts. The Phase 1 documents with this entry form the first bootstrap commit (`Phase: 1`,
`Work-Package: 1.gate`, Arch D74); the orchestrator then tags `phase-1` and pauses.

**Bootstrap review.** Verdict: approve by fresh-context reviewer (Arch D74). The review of the Phase 1
documents found every Roadmap Phase 1 criterion met and no blocking item. Its non-blocking notes were applied afterwards:
- the `pre-push` hook with `RunTests.py --check-origin` makes D117's public-origin check mechanical;
- `linux-asan` installs clang-format and clang-tidy 23 and lavapipe (Testing.md §12);
- the `Vendor/MiniaudioTestData/data/` paths;
- CodeStyle.md's authority sentence;
- a table cell in Research/Automation.md.

A second fresh-context review of those edits asked for three fixes: no push with `--no-verify`, the `--check-origin`
exit codes, and D117's affected documents. After they were applied it approved.

## 2026-12-02 — Design verification fix round 2 (Phase 1)

**Context.** A second verification pass re-checked the fix-round-1 changes and reported residual gaps in 19 issues:
the requirements check could not pass at the Phase 11 gate or at any gate after v1 (proofs whose tests only the
release gate runs), and Testing.md read its JUnit files and `Empty` steps differently from Arch; the feature-matrix
universe had no implementer and the Feature Test's main-run records no selection rule; the per-environment determinism
wording, the MSVC side of the Lua header pragma and the exporter's `PlayerVersionInfo` disagreed with the rest of the
design; the round-1 entry below missed two refined decisions and document schemas lacked their envelope; ten CI
mitigations still pointed at Phase 12, CI results had no defined commit, CI step authorship was double and the
validation-layer question waited for WP 12.3 while the Linux GPU jobs ran from Phase 5; the EnTT exemption, the
multi-file license texts and the `RunTests.py` synopsis were half applied; an MCP instruction unit cited an unlisted
tool; Trifall's `-text` byte lock cannot outrank the example's own `.gitattributes`; the pak rerun did not exist at the
Phase 10 gate and dropped `--tests` and `--fixed-dt`; the workflow-run part of `Lint: AgentRun self-test` sat in
Phase 4 although its code is WP 12.1's, and a `repository` run in a worktree would read the user's own local settings;
some CTest labels, the soak script and sccache could still reach the user's home; and the commit audit failed in a
reused clone while the post-v1 flow had no route to shared files. The chief architect fixed all of them; choices
between alternatives are under "Conflicts decided". Facts verified for this entry (sources inside the repository):
- Claude Code (cached `settings.md`, "Where Claude Code keeps the local file in a git repository", and
  `permissions.md`): in a worktree Claude Code reads and writes `.claude/settings.local.json` at the main checkout's
  root and keys workspace trust there; a git repository nested inside another is its own trust root.
- Claude Code (cached `memory.md`): `.claude/AGENTS.md` loads at session start like `AGENTS.md` when no `CLAUDE.md`
  counts; `InstructionsLoaded` hooks do not fire for an `AGENTS.md` read through the Project instructions setting but
  do for one that a `CLAUDE.md` imports; `settings-reference.md` lists `allowManagedHooksOnly` and `disableAllHooks`,
  which stop hooks from running.
- The pinned nlohmann/json guards its GCC pragmas with `#ifdef __GNUC__` (`json/include/nlohmann/json.hpp:3713`), and
  its changelog records MSVC warning C4068 "unknown pragma 'GCC'" (`.cache/research/json/ChangeLog.md:715`); CMake's
  Ninja generators pass MSVC's `-external:I` for SYSTEM includes from VS 16.10 (cached `release_3.22.html`).
- The pinned Vulkan-Headers `LICENSE.md` only links to its license texts, `LICENSES/Apache-2.0.txt` (SHA-256
  `cfc7749b…`, as Dependencies §3 states) and `LICENSES/MIT.txt`; NVRHI keeps `LICENSE.txt` and
  `ThirdPartyLicenses.txt`; ImGui's `docs/FONTS.md` gives Roboto Apache-2.0 and Cousine OFL-1.1.
- The Vulkan loader scans `$XDG_CONFIG_HOME` (else `~/.config`) and `$XDG_DATA_HOME` (else `~/.local/share`) for layer
  manifests, and `VK_LOADER_LAYERS_DISABLE=~implicit~` disables every implicit layer (cached
  `LoaderLayerInterface.md`).
- Taken from the tools' manuals, not from the cache, and proven by the build or test that first uses them: MSVC's
  `#pragma system_header` (VS 2019 16.10 and later; the `windows` and `windows-min` CI builds of `OnyxVendorSmoke`),
  ccache's `-k`/`--get-config` (WP 2.0's configure check under the opt-in `OX_USE_CCACHE`), and git's attribute
  precedence, in which a `.gitattributes` in a deeper directory overrides the root file for the paths below it (the
  CRLF cases of `Lint: AgentRun self-test` and of the `Lint: Trifall provenance` self-test).

**Consequences.** Arch §0 gains D116, and D17, D71, D94, D99, D106, D107, D108, D110, D111, D112, D113, D114 and D115
are refined; U4 pushes the gate-tested `HEAD`. Every phase gate whose due set holds Phase 10 also runs `--gate
release`, Phase 11 and every post-v1 gate included, and the phase end follows one order (D116). `Scripts/AgentRun.py`
and `T/Lint/AgentRun/**` move 4.6 → 10.4 → 12.1, so the Phase 10 agent run has the pak rerun and the workflow-run
self-test lands with its code in Phase 12. The `repository` workflow run uses a local clone. `Examples/Trifall/` is
content-locked through git's own normalization instead of a root `-text` rule. sccache is no longer supported. WP 10.2
receives `PlayerReport*` to fill `Environment`, and WP 12.6 the orchestrator's gate-recorded known-issue files. No pin
changed. The Phase 1 gate still needs the user's answers to U1–U7 and the data additions.

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D116 | Phase end in a fixed order on the gate-tested `HEAD`: `--gate phase`, `--gate release` whenever Phase 10 is in the due set, the agent run, the push and `--fetch-ci`, `--check-requirements`, then the `N.gate` commit and its `phase-N` tag | The Phase 11 gate and every post-v1 gate failing on release-only proofs (`Packaging.DistParity: *`, `Packaging.Export: *`, `Fuzz: *`, `Soak: *`); "the gate commit" holding the acceptance of its own CI failures | Arch §0 U4, §16.6, §16.7, §17.4, D107, D108; Requirements.md §1; Testing.md §10.1, §10.2, §12, §18, §19; Dependencies §8; Roadmap §0, Phases 2, 10, 11 |

**Refined decisions.** D17 and D94 (the determinism promise holds within one environment, not per build and machine);
D71 (the `repository` workflow run is a local clone, never a worktree); D99 (the forwarding headers' pragma depends on
the compiler; the fake-header test runs in GCC and Clang presets, and the Windows CI builds prove MSVC's branch); D106
(a label may also be empty in the worktree of its first-test WP; `Empty` steps list `"JUnit": null`); D107 (one CTest
rule: a Passed result in at least one listed JUnit file and no other result in any; golden results count only from a
case that passed in the gate; an `AgentRun` proof reads the run's last attempt); D108 (CI results belong to the
gate-tested `HEAD`; WP 2.3 writes every job but `golden` and every step of Phases 2–11; the validation layer is settled
at the Phase 5 gate; WP 12.3 fixes the causes of open CI known issues and WP 12.6 closes the files); D110
(`.claude/AGENTS.md` excluded, the session root's `CLAUDE.md` required in the log, `<repo>` paths; every child process
of an agent run and every demo gets the cache variables and `VK_LOADER_LAYERS_DISABLE=~implicit~`; CTest sets
`XDG_CACHE_HOME` and `ONYX_SETTINGS_DIR` for every label and `MESA_SHADER_CACHE_DIR` for every device-creating one;
ccache only, with absolute paths, `-Xclang -fno-pch-timestamp` with Clang and configure checks of `ccache -k cache_dir`
and `ccache -k sloppiness`); D111 (a `player.run` hash takes part in self-consistency and expectation updates only when
comparable; the pak rerun mirrors every hash-relevant argument and is WP 10.4's; the exporter's version probe reads
`Environment` and never compares it); D112 (the template's `AGENTS.md` and `CLAUDE.md` move to 12.4, not all six agent
files); D113 (the audit checks each named record where it exists; the work-package rules apply in every phase, and
post-v1 changes reach shared files through orchestrator amendments); D114 (content lock through git's normalized content
instead of a `-text` byte lock); D115 (`URL` or `Archive`/`Member` sources, a member's own hash, and `License.Files`).

### Conflicts decided

| Conflict | Decision | Why |
|---|---|---|
| Release-only proofs after Phase 10: due only at gates that run `--gate release` versus running the release gate at every later gate | Every gate whose due set holds Phase 10 runs `--gate release` (D116) | "Once due, always due" keeps one meaning, and Dist parity, packaging, fuzzing and the soak stay proven after every later change, the GUI phase and post-v1 batches included; the price is the release steps' time at those gates |
| `FeatureUniverse.json`: a 10.0 amendment of `CoverageRecorder`, a transfer of `CoverageRecorder*.cpp` to 10.4, or the Feature Test harness | The harness (`T/System/Feature/`, WP 10.4) writes it | Arch §16.4 and Renderer.md §5 already named the harness, and no shared test-support file changes hands in Phase 10 |
| Main-run selection: a list of case names in two scripts versus a recorded flag | `TestCaseRecord.MainRun`, set through `RecordEditor`/`RecordPlayer` | `RunTests.py` (Phase 2) and `CheckCoverage.py` (WP 10.4) read one explicit field that cannot drift from the harness |
| Pak rerun at the Phase 10 gate: move the code into Phase 10 versus keep bundled runtimes away from that run | `AgentRun.py` transfers to WP 10.4, which adds the rerun | The Trifall dry run and later gates meet bundled runtimes too; an install-order rule would be fragile |
| Workflow-run part of `Lint: AgentRun self-test`: move it to 12.1 versus build the settings generator in 4.6 | Move it to WP 12.1 and the Phase 12 acceptance | 4.6 would build settings that no Phase 4 code uses |
| Trifall lock: hash git's normalized content versus fail any attempt with CR bytes | Normalized content (D114) | It equals what the project would commit (D96) and costs no paid attempt for a line ending |
| sccache: an isolation check for its server versus dropping it | Drop it; ccache only | An opt-in cache needs one tool, and no configure check here can prove which cache and configuration a running sccache server uses |
| CI step authorship: 2.3 writes every step versus 12.3 adds its own | 2.3 writes every job but `golden` and every step of Phases 2–11; 12.3 adds `golden` and its own steps | Each step has exactly one author, and the golden container is chosen only in Phase 12 |
| Validation-layer question: WP 12.3 versus the first CI run of `gpu` | The Phase 5 gate, by the ordinary CI failure rule | The Linux GPU jobs run `gpu` from WP 5.2 on; waiting for 12.3 would leave them failing at seven gates |
| Post-v1 single changes: a tool mode without ownership checks versus permanent rules | Permanent rules; frozen headers and shared files change through orchestrator amendments | No new tool mode and the same reviewed path as v1; round 1's "outside v1 they cost nothing" is withdrawn |
| Commit audit trigger: records present in the checkout versus each named record | Each named record where it exists; a missing record is no error | A clone that runs its own gates or commits its own work packages still audits everyone else's commits |
| Counted agent-run attempt at later gates: a recorded `Counted` flag versus the last attempt | The last attempt | D69 already makes the counted attempt the last one, and no attempt is added after its gate, so no new field is needed |
| `Empty` step JUnit: an empty JUnit file versus `null` | `"JUnit": null` | No file pretends that a CTest run happened |

### Refinements

| Area | Decision | Affected documents |
|---|---|---|
| Feature matrix | The 10.4 harness writes `FeatureUniverse.json`; `TestCaseRecord` with `MainRun`, error-path records ignored; golden results only from passed cases; `ContinuousCollision=true` as the boolean example (`LockRotation` is a `bvec3`) | Arch §8.2, §16.4, §16.5; Testing.md §3, §5.3, §6.3, §10.1, §18; Roadmap 9.5, 10.4 |
| Document types | `FeatureUniverse`, `ComponentTypes`, `TestCaseRecord`, `GoldenResult`, `CiJobResult` | Arch §8.2; Testing.md §3, §6.3, §10.1; Dependencies §8 |
| Document schemas | `GenerateDocumentSchema` adds the required root `FormatVersion` and `Type`; `schema.get` serves whole-document schemas | Core.md §2.5; Automation.md §8 (`schema.get`); Roadmap 2.2 |
| Core log and sweep | "16 MiB or more" in §2.2; the 2.4 test `Log: SetFile renames a log file of 16 MiB or more to .old`; the sweep under its registered name | Core.md §2.2, §9 |
| Export contracts | `PlayerVersionInfo.Environment`, read and never compared; the `--version --json` example and `RuntimeManifest.Version` carry it, and the manifest matches the probe in every key but `Environment.MathLibrary` (a host property on Linux and macOS); resolver tests for both; the parity repeats' screenshot reason | Export.md §5, §9, §11, §15, §16, §17; Roadmap 10.0 |
| Player report | WP 10.2 fills `Environment` by transfer of `PlayerReport*` from 8.4 (from 5.6 before it); the symbol scan's CTest names the dev player | Runtime.md §11.5, §15; Roadmap 5.6, 8.4, 10.2 |
| Scenario runner | A `player.run` hash joins self-consistency and `--update-expectations` only when comparable; tests for that and for the editor's `--version --json` | Arch §14; Automation.md A33, §12, §13, §22 |
| MCP instructions | Unit 10 lists `play.step`; a test checks that each unit's cited tools are in its row | Automation.md §11.3, §22 |
| CI mitigations | Every design's Windows and macOS mitigation runs from its WP's gate; failures are fixed or accepted (D108) | Core.md §8; RHI.md §14; Runtime.md §16; Automation.md §21; Scripting.md §16, §19; Editor.md §15; Export.md §16; Audio.md §15; at the Phase 1 gate also Renderer.md §23 |
| EnTT path | "The only engine path"; the smoke source is lint L4's one exemption; `L4Exempt` shown in the abridged rules | Arch §10.2; Dependencies §5; Scene.md §2; Testing.md §9.4 |
| Runner synopsis | Two run forms; `--gate` takes no `--preset`, `--labels` or `--tests` | Arch §16.6 |
| Lua headers | Compiler-conditional pragma; fake-header test in GCC and Clang presets | Arch D99; Dependencies §1, §5; Scripting.md §2, §16; Testing.md §9.6, §18, §19; Roadmap 2.1, Phase 2 |
| Vendor manifest | `License.Files` (FontLicenses, VulkanHeaders, NVRHI); FontLicenses SPDX `Apache-2.0 AND OFL-1.1`; `update --source` | Arch §3.5, D115; Dependencies §3, §7.1, §7.2; Export.md §6.3; Roadmap 2.0 |
| Requirements | B5 cites D110 and the two workflow runs | Requirements.md §2 |
| Determinism wording | Non-goals say "across environments"; at the Phase 1 gate the remaining per-machine, per-build and per-platform scopes say "within one environment" (Arch §14, D94) | Physics.md §1; Runtime.md §1; Testing.md §1; at the Phase 1 gate also Physics.md §10, Scene.md §11, Audio.md §8, Assets.md §11, §14, Export.md E14 |
| Known issues | WP 12.6 receives the orchestrator's gate-recorded `KI-N-<n>` files; WP 12.3 fixes CI causes through amendments | Roadmap §0, 12.3, 12.6 |
| Phase 2 CI report | All six Phase 2 jobs, `lint` in `linux-gcc13` | Testing.md §19; Roadmap Phase 2 |
| Validation layer | Settled at the Phase 5 gate, the first CI run of `gpu`: pass, a CI amendment with LunarG layers the user approves there, or an accepted known issue that WP 12.3 fixes | Arch §16.7, §18, D108; Testing.md §10.4, §12, §20; Roadmap 12.3, Phase 5 |
| CI step authorship and results | WP 2.3 writes every job but `golden` and every step of Phases 2–11, WP 12.3 the rest; `--fetch-ci` reads the gate-tested `HEAD`; `ToolVersions.json` keeps 2.3's toolchain pins | Arch §16.7, D108; Testing.md §10.1, §10.4, §12; Requirements.md §1; Dependencies §8; Roadmap 2.3, 12.3, Phase 2 |

## 2026-12-02 — Design verification fix round 1 (Phase 1)

**Context.** A verification pass re-checked the round-3 fixes and the Phase 2 plan. It reported residual gaps in ten
round-3 issues (scenario recording paths, Feature Test case statuses, the requirements check, feature-matrix entry
kinds, the update-expectations proof, golden and hash scopes, Lua header pinning, sanitizer build-time runs, the CI job
lists) and 23 new issues: Phase 2 could not build or gate as planned (empty test labels, targets without sources,
untested frozen template headers, 2.4 needing 2.2, unowned sanitizer self-tests, CI jobs that cannot pass before
Phase 10, 2.1's link edges refused by its own tool, the smoke target refused by lint L4, two-download vendor entries,
the U6 fallback invisible to worktrees, `__pycache__` in tree hashes, a bootstrap without a repair channel, relative
suppression paths, a usage error in a demo command), contracts that disagreed across documents (the requirements check,
agent-run exit codes, MCP texts naming unregistered tools, a phase swap, struck data additions, two test names, CI job
content, Trifall's byte lock, cross-toolchain player hashes), and hygiene and scope issues (ancestor instruction files
in workflow runs, ccache and Mesa caches in the user's home, a commit audit that needed uncommitted records). The chief
architect fixed all of them; choices between alternatives are under "Conflicts decided". Facts verified for this entry
(sources inside the repository):
- Claude Code (cached `memory.md`, `settings-reference.md`): `CLAUDE.md` and `CLAUDE.local.md` in every directory above
  the working directory load at launch; `AGENTS.md` is read when no `CLAUDE.md` exists there or above;
  `claudeMdExcludes` works in any settings layer with globs over absolute paths, except for a managed policy
  `CLAUDE.md`; the `InstructionsLoaded` hook reports which instruction files loaded.
- clang's sanitizer documentation (cached in `.cache/research/sanitizers/`): an ignorelist entry without a section
  applies to every enabled sanitizer, `[address]`-style sections scope it, and `src:` patterns are globs such as
  `*/mylib/*`; a relative ASan `suppressions=` path is resolved against the executable's location; ASan suppressions
  (`interceptor_via_fun`, `interceptor_via_lib`, `interceptor_name`, `odr_violation`, `alloc_dealloc_mismatch`) can be
  compiled in through `__asan_default_suppressions`.
- Lua 5.4.9: `LUAL_BUFFERSIZE` is `((int)(16 * sizeof(void*) * sizeof(lua_Number)))` (`lua/src/luaconf.h:775`), used at
  `lauxlib.h:198`; sol2 v3.5.0 probes `<lua/lua.h>` first (`sol/compatibility/lua_version.hpp:31-35`).
- Binaries built on the dev box need `GLIBC_2.44` (`docs/Research/AssetsAndBuild.md:367`), so the environment
  examples now say `glibc 2.44`.
- Taken from the tools' manuals, not from the cache, and checked by the WP that first uses them: `CPATH` directories
  are searched after command-line `-I` and before `-isystem` ones, and `#pragma GCC system_header` marks a header as a
  system header (GCC and Clang; WP 2.1's fake-header test proves the combination); ccache's `CCACHE_DIR` and
  `CCACHE_CONFIGPATH` and sccache's `SCCACHE_DIR` and `SCCACHE_CONF` (WP 2.0's configure check, only with the opt-in
  `OX_USE_CCACHE`; fix round 2: sccache dropped; the checks are `ccache -k cache_dir` and `ccache -k sloppiness`); the
  host GitHub redirects release assets to (WP 2.0's first download).

**Consequences.** Arch §0 gains D106–D115, and D29, D71, D74, D93, D94, D95, D98, D99, D101 and D102 are refined; U4
adds the CI token and every CI job; hard rule 2 names the U4 remote. Roadmap: Phase 2's WPs are re-cut (2.0 adds
placeholders, Platform stubs, `FixtureFile`, the `.gitignore` entries and the full `Vendor.py`; the template-bearing
Core headers move to 2.2; 2.4 starts after 2.2 and owns the test-support and sanitizer self-tests; 2.1 owns the target
CMake files through `--target-cmake`); CI is staged by `Scripts/Ci/Jobs.json`; the end-to-end update-expectations proof
is a named Phase 8 test; Phase 10 adds the feature-matrix universe accessors and `PlayerReport.Environment`; WP 12.4
receives the project template's `AGENTS.md` and `CLAUDE.md`. No pin changed. The Phase 1 gate still needs the user's
answers to U1–U7 and the data additions; U4 now also asks for a CI token.

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D106 | Gate steps write their own JUnit and summary, listed in the `GateRecord`; a label without tests is allowed only until its first-test WP merged (fix round 2: or while that WP is the one under test), and a step of only such labels is `Empty` (fix round 2: listed with `"JUnit": null`) | Gates failing on unpopulated labels from WP 2.3 on; two sanitizer steps overwriting one JUnit, which lost B3's proof | Arch §8.2, §16.6; Testing.md T27, §2.1, §10.1, §10.2, §18, §19; Roadmap 2.3, Phase 2 |
| D107 | The requirements check: due proofs over gated phases plus the closing one; five proof kinds read from the gate's records; declined decisions and accepted CI failures | Arch §16.6 contradicting Requirements.md §1; a swapped Phase 10/11 demanding unbuilt work | Arch D93, §16.6, §17.4; Requirements.md §1; Testing.md §10.1, §18; Roadmap §0, Phase 2 |
| D108 | CI staged by `Scripts/Ci/Jobs.json` `From` WPs; full-history checkout; `--fetch-ci` with the U4 token; failing jobs fixed or accepted | Jobs that could not pass before Phases 9–12; no result fetch; shallow clones hiding trailers; `windows-min` missing from U4 | Arch §0 U4, §2, §8.2, §16.7, §17.1, §17.4, §18; Requirements.md §1; Testing.md T28, §1, §10.1, §12, §19; Dependencies §8; Export.md §14; Roadmap 2.3, 12.3, Phase 2; in fix round 2 also the staged CI mitigations of Core.md §8, RHI.md §14, Runtime.md §16, Automation.md §21, Scripting.md §19, Editor.md §15, Export.md §16 and Audio.md §15, and at the Phase 1 gate Renderer.md §23 |
| D109 | Placeholder sources for empty targets; test executables only with tests; Platform stubs; template-bearing Core headers completed by 2.2 | Targets without sources; 2.0 freezing untested reflection templates | Arch §3.1; Core.md (status), §2.1; Testing.md §2.2; Roadmap 2.0, 2.2, 2.4 |
| D110 | Workflow runs exclude ancestor instruction files and log loaded ones; caches inside run, `$TMP` or `.cache/` directories; `OX_USE_CCACHE` OFF by default | Ancestor `CLAUDE.md` files outside the repository entering workflow runs; Mesa and ccache in the user's home | Arch D71, §3.2, §3.3, §12.2; Dependencies §8; Testing.md §18 (and §2.3, §2.4, §8.3, §10.1 in fix round 2); Roadmap §0, 2.0, 4.6, 12.1, Phase 4 |
| D111 | `Environment` in `PlayerReport` and `--version --json`; `player.run` `HashComparable`; like-with-like recorded and live comparisons; agent-run pak rerun | Agent-run criteria and replays comparing a GCC 13 runtime with a Clang editor | Arch §1, §12.2, §14, §15; Automation.md A33, §8, §11.3, §13, §15, §22; Export.md §8 (and §5, §9 in fix round 2); Runtime.md §11.4, §11.5, §15; Roadmap 10.0, 10.3, Phases 10, 12 |
| D112 | Registry-gated MCP instruction units; `PlannedCommands` and `PlannedScripts`; the template's `AGENTS.md` and `CLAUDE.md` to 12.4 | Phase 4 texts naming Phase 6–10 tools; `onyx-phase-gate` citing `AgentRun.py` before 4.6; no owner for later texts | Arch §17.1; Automation.md A32, §11.3, §22; Testing.md §9.5a, §18; Roadmap 2.0, 2.3, 4.3, 4.4, 12.4, Phases 2, 4 |
| D113 | Clone-verifiable trailers and audit; the parallel-WP rules are the v1 process; single-WP phases after v1 (fix round 2: a per-record audit, and the rules apply in every phase) | `--gate phase` impossible in a fresh clone; no change flow after Phase 12 | Arch §17.3, §17.4, §17.6; Testing.md §10.3, §18; Roadmap §0, Phase 2 |
| D114 | `Examples/Trifall/**` byte-locked: `-text`, exempt from F1–F4 (fix round 2: content-locked through git's normalized content instead of `-text`) | Lint rules that only a new paid run could satisfy | Arch §2; Testing.md §9.5, §18; Roadmap 2.0, 2.3, Phase 2 |
| D115 | `Vendor.json` `Sources` lists and `ApprovedHosts`; the main checkout's download cache | Two-download entries; U6 declined but still downloading; worktrees missing manual files | Arch §0; Dependencies §1, §3, §7.1, §7.2; Roadmap 2.0, 2.1 |

**Refined decisions.** D29 (the append-open hook performs the log's 16 MiB `.old` rollover through `rolloverBytes`), D71
(ancestor exclusion), D74 (the 2.3 commit may fix 2.0 files), D93 (entry kinds, engine universes, both boolean values),
D94 (`--version --json`, environment equality across presets of one toolchain, hashes only in packaging repeats, the
UCRT on Windows), D95 (the `${ProjectDir}` prefix, `Inputs` only with inputs, path-typed F17, the replay check before
`Result`), D98 (no `suppressions=` paths, `__asan_default_suppressions`, a preset-wide sectioned ignorelist), D99
(`OnyxLuaHeaders` with `#pragma GCC system_header`; the smoke source's L4 exemption), D101 (`ToDocument`/`FromDocument`
only; `Entries` and `Asserted` are `JSONObject` members) and D102 (`play.get_state` in Edit returns the last session's
tests); Arch §12.2 step 1 now exits 4 for an old Claude Code.

### Conflicts decided

| Conflict | Decision | Why |
|---|---|---|
| Empty gate labels: an `Empty` result versus a self-contained `unit` test in 2.0 | Each label may lack tests only until its first-test WP merged (`Scripts/TestLabels.json`); a step of only such labels is `Empty` | No artificial test; the per-label check, on the same trailer mechanism as `OX_TEST_PENDING`, keeps a label that empties later from passing silently, also inside a step with other labels |
| Template-bearing Core headers: 2.0 implements them versus 2.2 completes them | 2.2 completes them (transfer), 2.0's declarations stay fixed | Their tests are 2.2's; no WP runs in parallel with 2.2 that needs them complete |
| Stub sources: listed stub files with transfers versus generated placeholders | Generated placeholders for empty targets; real stub files only for Platform's frozen OS-service functions | Six transfers fewer; frozen interfaces keep the `N.0` stub convention |
| CI growth: named `.github/**` amendments per phase versus data with `From` WPs | `Scripts/Ci/Jobs.json` written once by 2.3, finalized by 12.3 | No WP of Phases 3–11 edits CI; a step runs exactly when its WP has merged |
| A failing CI job at a gate: must pass versus triage | Fixed at that gate, or a known-issue file the user accepts as `NotVerified` | Windows and macOS code first compiles at the push; the user decides what stays unverified |
| Editor case statuses: compare the frame-2,900 snapshot versus read them after the stop | `play.get_state` in Edit returns the last session's tests | One exact comparison with the player's report; the same rule as `script.get_errors` |
| Golden in packaging repeats: extend the `driverInfo` rule versus drop the screenshot | Packaging repeats compare hashes only | The release container's Mesa never matches the golden's; the image is already proven by the `feature`/`export` cases |
| Cross-toolchain player hashes: change the reference preset versus compare like with like | `HashComparable` and like-with-like checks; the release gate keeps the one cross-toolchain equality | The reference toolchain stays the fast Clang Debug build; agents are told when hashes are comparable |
| Phase swap: remove the option versus a gated-phase due rule | The due set is the tagged phases plus the closing one | The user keeps the swap; the rule is one sentence and needs no renumbering |
| Struck data additions: a substitution table versus fixture-neutral names | Fixture-neutral test names | One name per proof whatever the user strikes; nothing to edit at the gate |
| Trifall lint: normalize `project.write_file` versus exempt the example | Exempt `Examples/Trifall/**` and mark it `-text` (fix round 2 replaced the `-text` mark, which the example's own `.gitattributes` outranks, with hashes of git's normalized content, D114) | Normalizing would change agent content and still cannot fix a `TODO`; the example must equal the agent's bytes |
| MCP texts: generated from the registry versus per-phase amendments | Registry-gated instruction units; planned names allowed in committed documents until their WP merges | The served text is exact in every phase; committed documents describe the planned workflow and 12.4 reviews the final form |
| Process scope: move the parallel-WP rules into an optional skill versus scope them | Keep them as the binding v1 process (Roadmap §0) and make only the commit gate permanent and clone-verifiable (fix round 2: the rules apply in every phase, D113) | The roadmap's 60-odd WPs run in parallel worktrees, where these rules prevent collisions; outside v1 they cost nothing |
| `${ProjectDir}` for other absolute paths: recorder versus `AgentRun.py` | The recorder writes the project prefix; `AgentRun.py` maps `<Dir>/Inputs/` and other `<Dir>/` paths | The recorder knows the project; only the harness knows the run directory |

### Refinements

| Area | Decision | Affected documents |
|---|---|---|
| Phase 2 order | 2.4 is created after 2.2 merges; Core tests read fixtures through `FixtureFile`; 2.4 owns `T/Unit/{Support,Sanitizers}/**` and `T/Tools/SanitizerProbe/**`; 2.1 is created with `--target-cmake` | Roadmap Phase 2; Testing.md §1, §3, §8.4, §18; Arch §16.1 |
| Core contracts | `OpenFileForAppend(path, rolloverBytes)` performs the 16 MiB rollover; `ToDocument`/`FromDocument` add and strip the envelope; `FieldInfo` carries list and optional operations; `CoverageDump` maps are `JSONObject` members | Arch D29, §4, D101; Core.md §2.1, §2.2, §2.5, §2.6, §2.7; Roadmap 2.0, 2.2 |
| Sanitizers | `--gate phase` builds the two sanitizer presets from clean; `Asan.supp` joins the compiled-in suppressions; the self-tests move from 12.2 to 2.4 | Arch §3.2, §16.6, D98; Testing.md T26, §1, §8.4, §10.1, §18, §19; Dependencies §1, §6; Roadmap 2.0, 2.4, 12.2, Phases 2, 3, 5 |
| Requirements | CTest globs are `fnmatch` patterns; golden proofs need `Compared`; B16 and B23 name fixture-neutral tests (`AudioWorld: every supported clip format decodes and streams`, `GltfSample: *`) | Requirements.md §1, §2; Audio.md §14; Assets.md §13 |
| Test names | `ExportParity: exported player matches editor checkpoints` and `PlayerSymbols: no editor, importer or socket symbols` everywhere | Export.md §17 |
| Feature Test | The runner lives only in `FeatureTest.oxscene` and `Second.oxscene`; the editor run reads final counts from `play.step` and statuses after the stop | Testing.md §5.2, §5.3; Arch §16.4; Automation.md §8 |
| Scenarios | `ScenarioRunOptions`, `ScenarioReport` and `EditorLaunchOptions.UpdateExpectations`; `Tests/Scenarios/Play/UpdateExpectations.jsonl` with one recorded hash and the test `Scenario: --update-expectations rewrites the seeded hash`; A27's wording | Automation.md A27, §12, §22; Roadmap 4.3, 8.4, Phases 4, 8; Testing.md §19 |
| Lints | F17 checks path-typed params and home prefixes only; L4 exempts `Tests/Vendor/VendorSmoke.cpp`; the sanitizer pre-check compares against the generated property files | Testing.md §9.4, §9.5, §10.1, §18; Arch §4, §16.6 |
| Vendor smoke | `Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2` | Testing.md §9.6, §18, §19; Roadmap 2.1, Phase 2 |
| Agent runs | Exit 3 without a credential, 4 for an old Claude Code; `${TempDir}` for other run-directory paths; `InstructionFiles` in the report | Arch §12.2; Roadmap 4.6, Phase 4 (fix round 2 moved the workflow-run part of the self-test to WP 12.1 and Phase 12) |
| Verification command | `python3 Scripts/RunTests.py --gate wp` (gates take no `--preset`) | Roadmap Phase 2; Arch §16.6 (fix round 2) |

## 2026-12-01 — Design revision round 3 (Phase 1)

**Context.** A third critic pass reported 54 issues (2 critical, 20 major, 32 minor; several reported twice) on test
runs in shipped games and smoke runs, Feature Test coverage that could not reach 100 %, traceability of the brief,
recorded hashes and goldens outside their environment, build-time sanitizer runs, header and toolchain facts, agent-run
records and work-package ordering. The chief architect fixed every critical and major issue and every minor one; the
choices between alternative fixes are under "Conflicts decided". Facts verified for this entry (sources inside the
repository):
- sol2 v3.5.0 tests `__has_include(<lua/lua.h>)` before `<lua.h>` under `SOL_USING_CXX_LUA`
  (`.cache/research/sol2/include/sol/compatibility/lua_version.hpp:31-40`); Lua 5.4.9 defines
  `LUA_VERSION_RELEASE_NUM` as 50409 (`lua/src/lua.h:21-24`).
- The pinned `MoltenVK-macos.tar`'s `libMoltenVK.dylib` carries `LC_ID_DYLIB` `@rpath/libMoltenVK.dylib` and
  `minos 12.0` in both slices (x86_64, arm64), read from its load commands with a stdlib Python parser; its
  `MoltenVK_icd.json` names `./libMoltenVK.dylib`.
- doctest 2.5.3 discovers tests in a POST_BUILD step (`scripts/cmake/doctest.cmake:135-136`).
- clang's documentation (cached in `.cache/research/sanitizers/`): `__asan`, `__lsan`, `__tsan` and `__ubsan`
  default-option hooks and `__lsan`/`__tsan`/`__asan`/`__ubsan_default_suppressions` exist, the environment takes
  precedence over them, and UBSan runtime suppressions work only for recoverable checks, while
  `-fsanitize-ignorelist` exempts code at compile time.
- GitHub's runner images (cached in `.cache/research/ci-runners/`): the macOS 14 images were retired for GitHub
  Actions arm64 on November 2, and `macos-15-arm64` carries Xcode 16.0–16.4 and 26.x only; Visual Studio 2022 17.8
  ships CMake 3.27.
- Mesa main's lavapipe reports sample counts 1/4/8 and `maxSamplerAnisotropy` 16
  (`rendering-refs/mesa/lvp_device.c:81-82, 1055`), so Testing.md's "anisotropy 16x → 8x on lavapipe" was wrong.
- Claude Code (cached `mcp.md`, `env-vars.md`): denying `ToolSearch` makes MCP tools load upfront, and
  `ENABLE_TOOL_SEARCH=true` defers them.
- Scene's Euler extraction uses `asin` and `atan2` (Scene.md §5.1), so recorded hashes depend on the C math library.

**Consequences.** Arch §0 gains D90–D105, U6 and U7, and D49, D54, D69, D72, D73, D76, D78 and D84 are refined;
`docs/Requirements.md` is new. Roadmap: Phase 9 moves editor script hosting to 9.4 and the `ScriptCoverage` counters to
9.0; Phase 11 moves the Preferences panel to 11.3; Phase 12 splits the documentation WP into 12.4 (agent documents and
guides, before the counted runs) and 12.6 (records, last), merge order 12.2 → 12.3 → 12.1 → 12.4 → 12.5 → 12.6; the
end-to-end `--update-expectations` acceptance moves from Phase 4 to Phase 8. No pin changed. The Phase 1 gate now
needs the user's answers to U1–U7 and the data additions.

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D90 | Tests run only on request: `--tests`, `play.start`/`player.run {RunTests = true}`; never in smoke runs, GUI Play or interactive players | Every export of a project with a test waiting more than 3 frames failing its smoke run; shipped games and GUI Play running and failing the developer's harness | Arch §11.4, §12.1, §15, §16.4, §17.2; Runtime.md §3.7, §11.4–§11.6, §14, §15; Scripting.md S20, §9.6, §9.7, §10, §11.2, §20; Automation.md A29, §8, §14, §15, §22; Export.md E11, §8, §11, §17; Testing.md T23, §5.3, §17; Editor.md §4.2, §9.1, §16; Roadmap 8.0, 8.4, 9.3, 10.1, 10.3, 11.1, 12.1, Phases 9, 10, 12 |
| D91 | Failing checks are catchable errors; re-registering a finished case is ignored | `Test.Fail` impossible to assert; Trifall's R reload faulting its test script | Arch §11.4; Scripting.md S21, §9.7, §10, §20; Automation.md §14, §15; Roadmap 9.3, Phase 9 |
| D92 | `Runner:` cases make the Feature Test's `Scene.Load` and `Application.Quit` calls; the `--gpu none` variant is the three-process set | `AssertedBindings` and the `--gpu none` coverage criterion unreachable | Arch D78, §16.4; Testing.md T8, T9, §5.2, §5.3, §6.3; Scripting.md §10, §18, §20; Roadmap 9.5, 10.4, Phase 10 |
| D93 | `docs/Requirements.md` traceability with `--check-requirements`; `FeatureMatrix.json` gate; extended presence; review rule against set-then-get-only checks | Brief sentences without traced proofs; must-haves defined only in the orchestrator's prompt; features reached but not checked | Arch §1, §2, §8.2, §16.4–§16.6, §17.2; Requirements.md; Testing.md T24, §5.1, §6.3, §10.1, §19; Scene.md §15; Roadmap §0, Phases 1–3, 10, 12 |
| D94 | Recorded hashes carry their environment; in-case goldens compare only on the manifest's Mesa; the reference preset; `env-` refreshes | Recorded expectations and the Final golden failing by construction in CI, other presets and after a dev-box update | Arch §1, §12.2, §14, §16.3, §16.6, §16.7, §17.5, D73, D76; Automation.md A30, §12, §13, §22; Core.md §2.7, §3.3; Export.md §5, §9 (fix round 2), §11, §17; Testing.md T25, §3, §4.1, §10.1–§10.3, §12; Roadmap §0, Phases 4, 8 |
| D95 | `${InputsDir}` and the `Inputs` directive; lint F17; replays pass from a fresh worktree | Committed replays naming files under one machine's `build/` and the user's home path | Arch §12.2; Automation.md A30, §13; Testing.md §9.5; Roadmap §0, 4.6, Phases 4, 8, 9, 10, 12 |
| D96 | `ProjectFiles` = the project's trackable files | `Examples/Trifall/` needing exports and machine paths in the index | Arch D72, §2, §12.2; Roadmap 12.5, Phase 12 |
| D97 | Deferred tool loading in every agent run (`ENABLE_TOOL_SEARCH=true`, `ToolSearch` allowed); a `tools/list` size bound | Counted runs silently loading every schema upfront when `ToolSearch` was denied | Arch D49, §12.2, §18; Automation.md A31, §11.2, §22; Roadmap 4.3, 4.6, Phases 4, 12 |
| D98 | Compiled-in sanitizer defaults and suppressions; compile-time ignorelist | Build-time tool runs and test discovery aborting the sanitizer builds | Arch §2, §3.1, §3.2; Testing.md T26, §2.2, §8.4, §9.5, §18, §19; Dependencies §1, §6; Roadmap 2.0, Phases 2, 3, 5 |
| D99 | Generated `lua/` forwarding headers; `ScriptSol.h` with a version assertion; lint L4 for `<sol/…>` | sol2 compiling against a host Lua while the vendored one is linked | Arch §4; Scripting.md S16, §2; Dependencies §5; Testing.md §9.4; Roadmap 2.1, 9.0, Phase 2 |
| D100 | `ox_copy_moltenvk` for every dev executable; the dylib copied unchanged and codesigned in exports; `otool -D` check | No WP copying MoltenVK before Phase 10; `install_name_tool` at export time | Arch §2, §3.1, §15, D84; Dependencies §5; RHI.md §2, §11; Export.md §6.1, §10, §15; Testing.md §2.2, §12, §16; Roadmap 5.0, 5.2, 10.1–10.3 |
| D101 | `CoverageDump` gains `Asserted`; reflected data only; files through `CoverageRecorder` | A frozen header without the field three WPs need; file I/O in Core | Core.md §2.7, §9; Testing.md §6.2; Scripting.md §10, §12; Arch §16.5 |
| D102 | `play.step` returns `Tests` counts | Three pass criteria reading a field the command did not return | Arch §12.1; Automation.md §8, §11.3, §15; Scripting.md §10; Testing.md §17; Roadmap 8.4, Phase 9 |
| D103 | Editor hosting in 9.4, `ScriptCoverage` in 9.0, Preferences panel in 11.3, WP 12.4 before and 12.6 after the counted runs | WPs whose tests could not pass in their own worktree; counted runs on documents that changed afterwards | Arch D69, §12.2; Roadmap §0, Phases 9, 11, 12; Scripting.md §18, §20; Automation.md §7; Editor.md §2.1; Export.md §9 |
| D104 | `macos-15` with Xcode 16.0 and U7; `windows-min` with MSVC 14.38; the IDE's bundled CMake | A retired CI image; a compiler floor nothing builds; an IDE that cannot configure the presets | Arch §1, §3.4, §16.7, §17.2, §18; Dependencies §8; Testing.md §10.4, §12; Roadmap 12.3 |
| D105 | U6 approves the `www.lua.org` and `dl.polyhaven.org` downloads, with an offline manual fallback | Vendored downloads from hosts the hard rule does not name | Arch §0, §17.1; Dependencies §1; Roadmap Phase 1 |

### Conflicts decided

| Conflict | Decision | Why |
|---|---|---|
| Tool loading in bare agent runs: `ENABLE_TOOL_SEARCH=false` (upfront) with the workflow runs proving deferred loading (critic) versus deferred loading everywhere | Deferred everywhere: `ENABLE_TOOL_SEARCH=true`, `ToolSearch` the one built-in tool allowed and checked | It is Claude Code's default and the user's mode, the descriptions are written for it, and it costs less context and budget; the `tools/list` size bound still protects clients that load upfront |
| Re-registering a test case name after a reload: ignore finished names versus a new `Test.IsRegistered` | Ignore finished names with one Info line; pending names still raise | No new binding to cover and teach; an agent's natural `OnCreate` keeps working after a reload |
| Script editing: an "open in default application" action versus a non-goal | Non-goal with the external-editor workflow (copy path, LuaLS stubs, polling hot reload) | The editor keeps spawning only `OnyxPlayer` and `codesign`; a real code editor is a product of its own |
| Recorded hashes: environment fingerprint versus Onyx-owned transcendental math for cross-machine equality | Fingerprint, self-consistency elsewhere, reference preset, `env-` refreshes | Cross-machine determinism stays an Arch §1 non-goal; owning `sin`, `atan2`, `pow` and Lua's `math` is v1.x scope and risk |
| Shell test: `--project` on a copy of `Empty` versus transferring `T/System/Shell/**` to 6.5 | `--project` from Phase 5 | The test keeps one owner and one command line |
| `schema.get` formats: named `N.0` amendments versus a registration table | Named amendments (5.0, 8.0, 10.0), each case pending on its implementing WP | No new shared registration point; the catalog row states the owners |
| Sanitizer build-time runs: compiled-in defaults versus building host tools without sanitizers | Compiled-in defaults plus a compile-time ignorelist | One build tree; host tools still run instrumented; UBSan runtime suppressions cannot work under `-fno-sanitize-recover=all` |
| Editor script hosting: a working 9.0 amendment, a new WP, or 9.4 | 9.4, which already owns the editor side of scripting and merges after the VM | No new WP, no behaviour in an interface WP |
| 4.4's scaffolding test, 9.0's coverage counters, 11.1's Preferences panel | Pending marker for 4.4 (the copy rule is 4.3's); ownership moves for the counters (9.0) and the panel (11.3) | The counters are part of 9.0's working builder; the panel draws with 11.3's field drawers |
| Download hosts: approval versus "the pins imply their hosts" | Approval as U6, with an offline manual fallback | The hard rule's wording names GitHub; the user decides, and a decline costs only a manual download |
| macOS compiler floor: raise to Apple Clang 16 versus keep 15 as not verified | Ask the user (U7), proposing Apple Clang 16 | The floor is the user's locked decision; no hosted runner can build Apple Clang 15 any more |

### Refinements

| Area | Decision | Affected documents |
|---|---|---|
| Shell and player | The Phase 5 shell test runs `--project` on a copy of `Tests/Data/Projects/Empty` (an entity-less start scene, `.meta` files committed); `ONYX_WINDOW_PLATFORM` selects GLFW Null for windowed player tests; the log file is `<ExeStem>.log` everywhere | Arch §3.2; Core.md §3.4, §9; Runtime.md §2, §13, §15; RHI.md §15; Testing.md §3; Roadmap 4.0, 5.6, Phase 5 |
| Expectations | The end-to-end `OnyxEditor run --update-expectations` acceptance is 8.4's `T/Scenarios/Play` scenario; Phase 4 proves the rewrite in-process over a test-only registry | Automation.md §12, §22; Testing.md §19; Roadmap Phases 4, 8 |
| Input | `InputEvent` combination rules are rules on values (the canonical writer emits every field), with a canonical round-trip test | Core.md §3.4, §9; Runtime.md §9 |
| Lints | F16 matches whole PascalCase words (`Window.h` passes); F17 rejects absolute paths in scenarios; L6 covers engine headers and allows ImGui and NVRHI in editor headers; F11 covers the ignorelist; `CheckAgentDocs.py` checks the template's own rules, cited scripts and flags, and, from WP 4.3, every cited tool, command and executable flag; `audit` validates each commit's trailers against the gate and review records | Arch §2, §4, §17.1, §17.3; Testing.md §9.4, §9.5, §9.5a, §10.3, §18; Roadmap 2.3, 4.3, Phases 2, 4 |
| Shaders | `ShaderBindings` uses a subset rule over the pipelines registered with `OX_REGISTER_PIPELINES` (frozen by 5.0); per-set probe shaders (6.0) compare for equality; `PrewarmAll` skips sample counts the device lacks; lavapipe clamp tests read the device's masks | Arch §13.3, §13.5; RHI.md §7.2, §8.2, §15; Renderer.md §15, §22; Testing.md §4.3; Roadmap 5.0, 5.2, 6.0, Phases 5–7 |
| Ownership | `O/Scene/TransformMath*.cpp` (3.3), `T/Unit/Runtime/{InputPlayback,DebugDraw}*` (8.1), `T/Editor/App/**` (11.1), `Tests/Data/Notice.md` (2.1), `T/Lint/AgentDocsReferences/**` (4.3), `OSh/Test/BindingProbes/**` (6.0), `T/Tools/FakePlayer/**` (10.1, outside every test glob; the one exception to R14), `cmake/OnyxMoltenVK.cmake` (5.0 → 5.2), `Tests/Sanitizers/*` (2.0 → 12.2) | Roadmap Phases 2–12; Testing.md §2.1, §20; Export.md §17; Arch §16.1 |
| Protocol and catalog | −32700 has its own kind `InvalidJSON`; `schema.get` formats and the `editor.get_stats` `Renderer` field arrive with named `N.0` amendments | Automation.md §8, §9, §22; Roadmap 5.0, 6.0, 8.0, 10.0 |
| Records and paths | Attempt folders are `Attempts/Attempt<n>/` (lint F6); `Dependencies §8` lists every location agent runs write; `Renderer.md` names golden suites `Renderer/<Area>/<Name>`; `Scene.md` calls Core's `MigrateDocument`; `Physics.md` header comments state the (fraction, `UserData`, sub-shape ID) order; Audio's `SetPaused` holds only miniaudio output | Arch §12.2; Dependencies §8; Renderer.md §22; Scene.md §6.1; Physics.md §5.2; Audio.md §4.2, §5.1, §6.1, §14 |
| Trifall recipe | Step 18 checks the report, not the golden (goldens hold only on lavapipe); tests after the R reload use new names behind a `Session` flag | Automation.md §15; Scripting.md §10 |
| CI | The `macos` job runs an explicit RHI case list, each case its own process, with `VK_DRIVER_FILES` at the ICD JSON beside the test executable; `Readme:*` belongs to the export spec | Testing.md §2.2, §12; Arch §16.7 |

## 2026-12-01 — Design revision round 2 (Phase 1)

**Context.** A second critic pass reported 67 issues (3 critical, 30 major, 34 minor) on agent-run feasibility,
process bootstrap, work-package ordering and ownership, interface ownership, test enforcement and build facts. The chief
architect fixed all of them; where two critics proposed different fixes, the choice is under "Conflicts decided". Facts
re-verified for this entry (sources inside the repository, or measured on the dev box):
- Claude Code (cached `headless.md`, `permissions.md`, `mcp.md`, `env-vars.md`, `claude-directory.md`): `--bare`
  never reads OAuth credentials or the keychain and needs `ANTHROPIC_API_KEY` or an `apiKeyHelper` from `--settings`;
  it still reads settings files and their permission rules; its MCP, system-reminder and background-task limits hold
  from v2.1.286; `CLAUDE_CONFIG_DIR` relocates settings, history and `.claude.json`; `CLAUDE_CODE_TMPDIR` relocates
  temp files (default `/tmp` on Linux); `--no-session-persistence` writes no transcript or image file; in `claude -p`
  an untrusted folder's `.mcp.json` servers connect but `permissions.allow` rules are ignored, and trust can be
  recorded as `projects["<root>"].hasTrustDialogAccepted` in `.claude.json`; a successful text result over 50,000
  characters (or the tool's `anthropic/maxResultSizeChars`, ≤ 500,000) is moved to a file under `~/.claude/projects/`;
  image results count against `MAX_MCP_OUTPUT_TOKENS` (25,000).
- Vulkan loader: the swapchain probe and a minimal loader probe, run with `VK_LOADER_DRIVERS_SELECT=*lvp*` and
  `VK_LOADER_LAYERS_DISABLE=~implicit~`, receive three WARNING messages (type GENERAL, `pMessageIdName` "Loader
  Message", `messageIdNumber` 0) through the instance-chained messenger; none without the variables.
- doctest 2.5.3 (`scripts/cmake/doctest.cmake:145`, `doctestAddTests.cmake:104-110`) passes `PROPERTIES` as one flat
  list re-emitted element by element, so a list-valued property keeps only its first element.
- NVRHI (`CMakeLists.txt:224-230, 386-412`): `nvrhi_vk` uses `src/common` objects of `nvrhi` without a link edge.
- g++ 16.2 slim LTO objects (`-flto=auto -fno-fat-lto-objects`) fail to link with `-fuse-ld=lld` ("undefined symbol:
  main") and link with GNU ld.
- GLFW 3.5.1 (`src/platform.c:86-99`) selects Wayland when `XDG_SESSION_TYPE=wayland` and `WAYLAND_DISPLAY` are set;
  `src/wl_window.c` raises `GLFW_FEATURE_UNAVAILABLE` for icon, position, opacity, floating, cursor position and
  missing pointer lock or confinement.
- Jolt v5.7.0 (`Jolt/Jolt.cmake:974-983`, `Jolt/Core/Core.h:177-181`) emits `JPH_USE_SSE4_*` for MSVC only under
  Visual Studio generators; MSVC defines no `__SSE4_1__`, so Ninja builds fall back to SSE2.

**Consequences.** Arch §0 gains D68–D89 and U5; D51 gains the event-stamped frame rule; Arch §2, §3, §4, §5, §8, §10.5,
§11, §12, §15, §16, §17 and §18 change as listed below; Roadmap §0 gains the forced-update, CMake-ownership,
`docs/Performance.md` and attempt rules; Phase 2 runs 2.0 and 2.3 serially (merge order 2.0 → 2.3 → 2.1 → 2.2 → 2.4);
Phase 12 splits WP 12.1 into 12.1 (contract, checks, harness) and 12.5 (the runs; merge order 12.2 → 12.3 → 12.1 →
12.5 → 12.4). Identifier spellings in this log's earlier entries follow D87. No pin changed. The Phase 1 gate now needs
the user's answers to U1–U5 and the data additions.

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D68 | Agent runs: U5 credential, `CLAUDE_CONFIG_DIR`/`CLAUDE_CODE_TMPDIR` in the run directory, `--no-session-persistence`, `--max-budget-usd`, Claude Code ≥ 2.1.286 | Every agent-run gate failing under a subscription-only login; user settings and session files outside the repository; unpinned bare-mode behaviour | Arch §0, §3.5, §12.2, §18; Roadmap §0, Phase 1, 4.6, Phase 4; Testing.md §10.4, §18; Dependencies §8 |
| D69 | Numbered, kept attempts; only the first attempt after a change counts; stop after three failures | Gates passing after unrecorded failures | Arch §12.2; Roadmap §0, Phase 12 |
| D70 | MCP attach on `project.open` of a project held by a same-build editor | No MCP path to a running GUI editor from the repository root | Arch §12.2; Automation.md A25, §8, §10.3, §11.3, §11.4, §21, §22; Roadmap 4.3, Phases 4 and 11; Editor.md §16 |
| D71 | Non-bare workflow runs (repository worktree, scaffolded project) with `--permission-mode dontAsk` | The real workflow (agent docs, skill, settings, `.mcp.json`, `Games/`) tested only by hand | Arch §12.2; Roadmap 12.1, 12.5, Phase 12 |
| D72 | `Examples/Trifall/` copied verbatim and hash-checked; an observable contract in the prompt; contract-based system tests reviewed before the run | A hand-fixed example presented as agent-built; gameplay checked only by the agent's own tests | Arch §2, §12.2; Automation.md §15; Roadmap 10.4, 12.1, 12.5; Testing.md §18, §19 |
| D73 | `run --update-expectations` for recorded `StateHash` values | Recorded scenarios broken by every legitimate simulation change | Arch §12.2; Automation.md A27, §12, §13; Roadmap §0; Testing.md T22, §10.3 |
| D74 | Bootstrap of the commit gate (Phase 1, 2.0, 2.3), 2.3 serial, hooks and a `GateRecord` before 2.1, 2.2, 2.4 | Gate machinery that cannot gate its own creation | Arch §17.3; Roadmap Phases 1 and 2; Testing.md §10.3 |
| D75 | Goldens in the WP's own squash commit; separate golden commits only for environment refreshes | Split commits failing the patch-id and gate checks | Arch §16.3; Testing.md T22, §4.2 |
| D76 | `Work-Package:` grammar `N.k`, `N.amend-<k>`, `N.gate`, `env-<date>` | Routine commits without a defined trailer | Arch §17.3, §17.5; Testing.md §10.3, §18; Dependencies §7.2; Roadmap §0, Phase 2 |
| D77 | Numeric shadow and GTAO tests with stated widths and tolerances | Soft shadows and good SSAO judged only by eye | Renderer.md §10, §11, §22; Roadmap 7.1, 7.2, Phase 7; Testing.md §4.3, §19 |
| D78 | "No checks" fails a case; `AssertedBindings` gated from Phase 10 | Feature Test calls without assertions satisfying the gate | Arch §11.4, §16.4, §16.5, §17.2; Scripting.md §10, §11.1, §12, §20; Testing.md T21, §5.3, §6; Roadmap 9.0, 9.3, 9.5, 10.4 |
| D79 | Result budgets, cursors, ≤ 4 inline images, the adapter's overflow guard, the budget law | MCP results persisted where MCP-only agents cannot read them | Arch §12.1, §16.5; Automation.md A26, §2.5, §8, §11.2, §11.3, §21, §22; Scripting.md §14; Roadmap 4.3, 4.6, Phase 4 |
| D80 | X11 whenever `DISPLAY` is set; GLFW feature errors are warnings; CI Wayland smoke | Shipped games running an untested Wayland path; benign limits exiting 1 | Arch §3.2, §16.7, §18; Core.md §3.4, §5, §6, §9; Runtime.md §13; Export.md §14; Testing.md §12; Roadmap 5.0, 5.1, Phase 5, 12.3; Dependencies §8 |
| D81 | Loader notices of the test environment's own filters logged at Info | Every device-creating test failing on machines with a second ICD or implicit layers | Arch §16.2; RHI.md §5.1, §15; Testing.md T20, §2.3; Roadmap 5.2, Phase 5 |
| D82 | List-valued CTest properties set after doctest discovery; environment pre-check | Silently lost environment and sanitizer options | Arch §16.6; Testing.md T19, §2.2, §2.3, §10.1, §18; Roadmap 2.0, 2.3, Phase 2 |
| D83 | `nvrhi_vk` → `nvrhi` edge; lld only with Clang | GNU ld link failure; `linux-gcc-dist` failing with lld | Arch §3.1, §3.2, §16.6; Dependencies §5, §8; RHI.md §1; Roadmap 2.1 |
| D84 | Plain `OnyxPlayer` on every OS; exports assemble the `.app` | Directory-project runs unable to mount `Engine/` on macOS | Arch §2, §3.1, §8.1, §15; Runtime.md §11.2, §13; Export.md §5, §6; Dependencies §5; Roadmap 5.6, 10.2, 10.3 |
| D85 | `viewport.screenshot` overlays added with their producers; no `Icons` parameter | A Phase 6 command depending on Phase 8 and 11 code; a parameter without output | Arch §12.1; Automation.md §8, §22; Editor.md §2.1, §4.3, §7, §14; Renderer.md §21, §22; Roadmap 6.5, 8.4, 11.0, 11.2 |
| D86 | One owner each: `InputPlayback` queue, Runtime `ScriptAudio` adapter, `PhysicsSystem` hooks and poses, per-receiver `ScriptContactEvent` | Duplicate queues, two `ScriptAudio` implementations, frozen headers missing methods, two contact orders | Arch §5, §11.2, §12.1; Core.md C13, §3.4, §4, §9; Runtime.md §3, §7, §8, §9, §15; Physics.md §6; Audio.md §1, §4.2, §7, §12; Scripting.md §11; Roadmap 5.0, 5.1, 8.0, 8.1, 9.3 |
| D87 | Exact acronym list (`Scripts/Acronyms.json`), applied to every name; the designs renamed | Reflected names firing Core's assertion (`Gpu`, `GpuError`, `Cpu`, `UuidSeed`); inconsistent spellings | CodeStyle §1, §8; Core.md §2.6, §9; Testing.md F14; every design document; Roadmap 2.0, 2.2, 2.3 |
| D88 | `<OS>/` directories and `<Name><OS>.cpp` files selected by `ox_filter_platform_sources`; tests may use platform `#if` | Undefined per-OS source selection; tests forced to break the lint | Arch §2, §4; Testing.md L5, F16, §2.2; CodeStyle §8; Roadmap 2.0, 2.3, 2.4 |
| D89 | `Window` sizes are logical pixels; windowed players map by the pixel ratio | HiDPI windowed games seeing other coordinates than `play.step` | Arch §15; Scene.md §9; Runtime.md §2, §3.7, §11.3, §11.4, §15; Core.md C13, §3.4; Editor.md §6.4; Roadmap 5.1, 10.2 |

### Conflicts decided

| Conflict | Decision | Why |
|---|---|---|
| Wayland: a mandatory Wayland runtime check versus forcing X11 when `DISPLAY` is set (two critics) | Both: X11 whenever `DISPLAY` is set (XWayland), Wayland only without it, feature errors as warnings, and a CI Wayland smoke for the fallback | The dev box cannot run Wayland; XWayland is present on Ubuntu 24.04 desktops; the fallback still gets tested where CI exists |
| macOS dev player: plain executable versus a dev bundle with `Contents/Resources` discovery (two critics) | Plain executable on every OS; only exports are bundles | Fewer moving parts: one `Engine/` rule (`<exeDir>/Resources`) and the exporter already assembles bundles from parts |
| Bootstrap: minimal tools in 2.0 versus 2.3 serial after 2.0 (two critics) | 2.3 serial after 2.0; Phase 1, 2.0 and 2.3 committed with a recorded fresh-context review | One implementation of each tool; the only cost is a shorter parallel window in Phase 2 |
| Phase 2 link edges: reorder to 2.1 before 2.2 versus giving 2.0 the stb targets and early edges | Both: 2.0 owns the stb integration and the edges of what it vendors; merge order 2.0 → 2.3 → 2.1 → 2.2 → 2.4 | Core builds and tests without waiting for every pin |
| Recorded `StateHash` expectations: update workflow versus self-consistency checks | Update workflow (`--update-expectations`, always exits 1) | Keeps the regression value of recorded hashes, mirrors the golden workflow agents already know |
| MCP attach: automatic switch on `project.open` versus an attach tool | Automatic switch for a same-build editor; `Conflict` otherwise | No extra tool for agents to learn; the server instructions state it |
| Input queue owner: Runtime `InputPlayback` versus Core `InputState` | `InputPlayback` (Runtime); `InputState` applies immediately | The frame index and the attach rule live in Runtime |
| `ScriptAudio`: `AudioSystem` itself versus a Runtime adapter | Runtime adapter, like `ScriptPhysics` | Session-scoped lifetime across switches and one teardown guard |
| Contact events: one canonical type versus a specified conversion | `EntityContactEvent` canonical; `ScriptContactEvent` a field-for-field per-receiver copy in Physics order | Script cannot include Runtime (Arch §4); a copy without reordering cannot change the order |
| Lua `Scene.Instantiate` of models: allowed versus dropped from Arch §10.5 | Allowed (Prefab or Model) | `InstantiateModel` is already a pure mapping (D35) usable in play; agents need not wrap a model in a prefab |
| Acronyms: strict upper case versus Hazel-style exceptions | Strict list, no exceptions besides third-party names | One rule a lint can check; Hazel writes `UUID`, `RendererAPI` |
| Export parity: 60-frame checkpoints through `player.run` versus 100-frame checkpoints of a spawned executable | `player.run {CheckpointInterval: 100}` against an editor run of 100-frame steps | One procedure through the command agents use; the Feature Test's 100-frame convention |
| Shadow and AO readout: debug views versus feature-on/feature-off ratios | Ratios of HDR renders | The implementing WP owns them before the debug views (7.4) exist |

### Refinements

| Area | Decision | Affected documents |
|---|---|---|
| Ownership | Implementing WPs never own target `CMakeLists.txt` files; forced updates of goldens and recorded hashes; `docs/Performance.md` rows by the orchestrator; `Scripts/ToolVersions.json` 2.3 → 4.6 → 10.3 → 12.3; perf helpers in `Tests/Perf/<Module>/`; the three `OE/App` layout headers frozen by 11.0; 6.5's and 8.4's viewport files outside 11.0's freeze, transferred to 11.2; Phase 9 runtime cases as `ScriptSystem:` in 9.1's `T/Unit/Script/Vm/`; WP 12.4 owns only `docs/KnownIssues/README.md` and receives merged WPs' files; `onyx-make-game` has one copy (4.3 → 12.5) | Roadmap §0, Phases 2–12; Testing.md §11; Editor.md §2.1, §15; Runtime.md §15 |
| Shader tests | `ShaderBindings` is WP 5.2's; sidecars are configure dependencies; stale `.spv` files are pruned | Roadmap 5.2, 5.3; RHI.md §8.3, §15 |
| Interfaces | `ApplicationSpecification::VSync`; `PlayerOptions.h` frozen by 5.0; `GameData` grows in 10.0; `AssetDiagnostics.h` frozen by 3.0; `SceneChange` records; `GetLastPendingInputFrame`; `Window::GetPixelRatio` | Runtime.md §2, §3.7, §8, §11.6; Assets.md §1, §3.1; Physics.md §6.4; Core.md §3.4; Roadmap 3.0, 5.0, 6.0, 10.0 |
| Files and names | Migration fixtures `V<N>.json`; `OnyxPlayer/Platform/MacOS/`; exported bundles `<Name>.app`; PolyHaven's license as inline `License.Text`; `ProjectSettings.Scripting` is `ScriptLimits`; Scene defines `GetEnumNames` only for its own enums | Arch §2, §8.2; Core.md §9; Scene.md §3.5, §6.4, §9; Export.md §6; Dependencies §3, §5, §7.1 |
| Agent files | The agent-file set is exactly six files; `.luarc.json` is tooling | Arch §12.2; Automation.md A28, §14; Roadmap 4.4, 9.5 |
| Toolchains and CI | Clang 17 in `linux-clang`; lint F15 (CMake ≤ 3.28); "minimum toolchains not verified" while U3 and U4 are declined; the LunarG SDK on macOS; the Feature Test `--gpu none` variant on Windows and macOS; `near`/`far` banned; Jolt SSE4 on MSVC | Arch §1, §4, §16.7, §18; Testing.md §9.4, §9.5, §12; Physics.md §10; Dependencies §5, §8; Roadmap 12.3 |
| Acceptance | Phase 3 fallbacks for struck data; Phase 8 checks the C++ APIs and Phase 9 the Lua ones; Phase 8's agent run imports a glTF and an HDR; Phase 11 adds every-field drawer commits, GUI import and GUI hot reload; Phase 12's final demo uses the brief's request "Build me a game like Tetris"; Lua `Scene.Instantiate` accepts models | Roadmap Phases 3, 8, 9, 11, 12; Editor.md §16; Scripting.md §9.5, §11.1 |
| Phase dependencies | 10.0 and 11.0 name their dependency when the user swaps Phases 10 and 11 | Roadmap Phases 10, 11 |
| Runtime records | `PlayerReport.ScriptErrors` and `Tests` use exactly the `ScriptHost.h` field sets; `OnReload` runs in any editor host | Runtime.md §3.5, §11.5 |

## 2026-12-01 — Design revision round 1 (Phase 1)

**Context.** Critics reviewed the Phase 1 documents for requirement coverage, process enforcement, work-package
ownership, cross-document consistency and technical facts, and reported 86 issues (5 critical, 33 major, 48 minor). The
chief architect fixed every critical and major issue and every minor one; where two documents disagreed, the decision
is below and in `docs/Architecture.md`. Facts re-verified for this entry:
- LeakSanitizer and lavapipe: the research probe `.cache/research/probes/nvrhi` built with `clang++ -fsanitize=address`
  and run with `VK_LOADER_DRIVERS_SELECT=*lvp*` passes every check, then reports 240 bytes leaked in 3 allocations,
  every frame `<unknown module>` (the loader unloads the ICD in `vkDestroyInstance`); the same without validation and
  with `libvulkan.so.1` preloaded; clean with `detect_leaks=0`.
- miniaudio 0.11.26 opens Vorbis through a VFS in stb_vorbis push mode, whose length is 0 (`miniaudio.h:66248-66250`,
  documented at `:10095`); the stream job stores that 0 (`:73478-73490`).
- NVRHI's timer queries come from one device-wide allocator (`maxTimerQueries` 256 by default, `vulkan.h:74`); a full
  allocator reports "Insufficient query pool space" (`vulkan-queries.cpp:94-99`).
- Lua 5.4.9's `table.sort` mixes `clock()` and `time()` into pivots unless `l_randomizePivot` is defined
  (`ltablib.c:233-259, 394`); `lua.h:149` includes `LUA_USER_H` first.
- `JPH_DISABLE_TEMP_ALLOCATOR` is only a version-ID bit inside Jolt (`Jolt/Core/Core.h:53`, `RegisterTypes.cpp:88`);
  Jolt's tests switch to `TempAllocatorMalloc` themselves (`UnitTests/PhysicsTestContext.cpp:18-22`).
- GLFW's X11 configure stops with `FATAL_ERROR` without the RandR, Xinerama, Xkb, Xcursor, XInput and X Shape headers
  (`glfw/src/CMakeLists.txt:175-213`).
- `MoltenVK-macos.tar` (v1.4.2) holds four symlinks, all outside the kept files.
- Vulkan-Headers' `LICENSES/Apache-2.0.txt` has SHA-256 `cfc7749b…`, the apache.org text, so Roboto's license needs no
  new download.
- Claude Code (cached `headless.md`, `skills.md`, `memory.md`): `--bare` loads no `CLAUDE.md`, skill, hook, plugin,
  auto memory or `.mcp.json`; `-p` shows no workspace-trust or server prompt; project skills are searched up to the
  repository root; `system/init` lists tools and MCP server status.

**Consequences.** Arch §0 gains D45–D67, a rewritten U3, the new U4 and an explicit list of data additions with
fallbacks; Roadmap §0 gains the frozen-set, private-header, `N.0`-amendment, cross-WP-test, CMake-integration,
known-issue and agent-run rules; the merge orders of Phases 3, 5, 6, 8 and 10 change; WP 12.1 depends on Phase 10.
No pin changed. The decisions need the user's answers to U1–U4 and the data additions at the Phase 1 gate.

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D45 | Rootless podman only, every container byte under `.cache/containers/`, digest-pinned base image, pinned Ubuntu snapshot | Container storage and downloads outside the repository (hard rules) | Arch §0, §15; Export.md E15, §10, §16, §17; Dependencies §1, §8; Testing.md §10.4; Roadmap 10.3 |
| D46 | Without U3, native Dist checks plus a user-accepted `NotVerified` list; a Dist/Release mismatch blocks the release gate | Phase 12 unpassable without U3; Export.md's "record in KnownIssues" mitigation contradicting a green gate | Arch §0, §14, §16.6, §18; Export.md E16, §11, §16, §17; Testing.md §2.1, §5.3, §10; Roadmap Phases 10, 12 |
| D47 | Gate and review records keyed by tree hash and patch id; the `commit-msg` hook enforces them and writes the trailers; hooks required | Review and tests before every commit enforced only by convention | Arch §2, §3.5, §16.6, §17.3, §17.5; Testing.md T18, §10.1–§10.3, §18; Roadmap Phase 2 |
| D48 | `Lint: AgentDocs` checks `AGENTS.md`, `CLAUDE.md`, the skills and the template agent files | Must-have 10 without an automated acceptance; two user hard rules missing from Arch §17.1 | Arch §17.1; Testing.md §9.5a; Roadmap Phases 2, 12 |
| D49 | `Scripts/AgentRun.py` harness; agent runs at the Phase 4, 8, 9, 10 gates and in WP 12.1 | Undefined zero-intervention setup; MCP-only checked only by reading; agent-usability defects found late | Arch §12.2, §17.4; Automation.md §14, §15; Roadmap §0, Phases 4, 8, 9, 10, 12 |
| D50 | Session viewport size (`play.start {ViewportWidth, ViewportHeight}`, `--width/--height`), default `ProjectSettings.Window`, letterboxed in the GUI, a determinism input | Viewport size undefined for headless `play.step`; editor and player screenshots of different sizes | Arch §12.1, §14, §15, §16.4; Automation.md A21, §8; Runtime.md §3.7, §7, §11.4, §12; Scripting.md §9.6, §11.1; Editor.md §6.4; Testing.md §5; Export.md §8, §11 |
| D51 | One frame-index convention (0-based running frame; "after N frames" for screenshots) | `ScreenshotFrames` without a base; a Feature Test quit at a frame that never ran | Arch §5, §12.1; Automation.md A22, §8, §15; Runtime.md §3.2, §11.4; Scripting.md §9.6, §10; Testing.md §5.2, §5.3; Export.md §11 |
| D52 | A second input script while events are pending is `Conflict`; `Input[]` and `input.inject` merge | `InputFile` re-attached on every `play.step` breaking parity | Arch §12.1; Automation.md §8; Runtime.md §3.7, §9; Testing.md §5.3; Export.md §11 |
| D53 | Coverage kinds `LuaBindings` (with constants), `ComponentFields` and `Components` | Field-less components and constants outside the gated universes | Arch §11.4, §16.5; Scripting.md §12, §14; Testing.md T5, §6 |
| D54 | Feature Test presence per (component, field); features of the first-wins components stay on; the final frame's content | Two readings of "every field non-default" | Arch §16.4; Testing.md §5.1, §5.2; Scene.md §15; Roadmap 3.5 |
| D55 | `ScriptEngine` in `EditorProject` and `PlayerApplication`; WP 9.5 wires the hosts | No Phase 9 WP owned host wiring | Arch §11.1; Runtime.md §2, §3.7; Scripting.md S18, §11.2, §18; Export.md §9; Roadmap Phase 9 |
| D56 | Static or Kinematic targets raise; bodiless entities are ignored; deg/s converted once in Runtime's `ScriptPhysics` adapter | Three documents with different rules; a possible double conversion | Physics.md §6.3, §6.4, §9, §12; Runtime.md §7, §8, §15; Scripting.md S19, §9.4, §11.1; Roadmap 8.4 |
| D57 | Debug draws expire by `Advance(previous scaled delta)` at step 1 | `Clear()` at step 1 discarding every duration | Arch §5; Runtime.md §3.2, §7, §15; Core.md §2.7; Scripting.md §9.6 |
| D58 | `UserSettings.OutputVolume` scales the output only | `Volume` vs `MasterVolume` key and semantics | Arch §15; Runtime.md §11.3, §11.6; Audio.md §8 |
| D59 | Clip length recorded at import in a cooked `.oxclip` | Every Vorbis stream refused (push-mode length 0) | Arch §8.3, §9.2; Assets.md §2.1, §3.3, §4, §5, §7, §9, §13; Audio.md §6.4, §11, §14, §15; Export.md §4; Roadmap 3.0, 3.2, 8.3 |
| D60 | One device-wide `GPUTimerPool` (`maxTimerQueries` 1024) | A second `SceneRenderer` overflowing NVRHI's allocator | Arch §13.5; RHI.md §3.1, §6, §15; Renderer.md §3, §15, §22; Roadmap Phases 5, 6 |
| D61 | LeakSanitizer only on `unit` and `editor`; `detect_leaks=0` on device-creating labels | LSan failing every lavapipe process; library suppressions that cannot match | Arch §16.6; Testing.md T16, §2.3, §8.4, §10.1, §20; Roadmap Phase 5 |
| D62 | No identifier equals a Win32 A/W macro (`ReadEnvironmentVariable`); lint token rule | A guaranteed Windows build break in `Process.h` | Arch §4; Core.md §3.3; Testing.md §9.4; CodeStyle §1 |
| D63 | Constant `l_randomizePivot()` in `OnyxLuaUser.h` | Wall-clock pivots in `table.sort` | Arch §0, §14; Dependencies §6; Scripting.md §2, §15, §20 |
| D64 | Script import checks size and UTF-8; `project.write_file` and `asset.refresh` add `InspectScript` diagnostics | Import versus command diagnostics; unowned Phase 9 hooks | Arch §9.2; Scripting.md §5.1, §14; Automation.md §8; Roadmap 9.4 |
| D65 | Undo scope stated; `asset.set_import_settings` undoable through a `.meta` snapshot | "Undo for every edit" narrowed silently | Arch §1, §12.1; Automation.md §1, §4.1, §8; Roadmap 4.5, 12.4 |
| D66 | `ProjectSettings.Publishing {BundleIdentifier, Version, Build}` | Hardcoded `com.example.<Name>` and version 1.0 | Arch §8.3, §15, §18; Scene.md §9; Export.md §6.2, §7, V10; Roadmap 3.0, 3.4, 10.0, 10.2 |
| D67 | One known-issue file per issue, `docs/KnownIssues/KI-<WP>-<n>.md` | Parallel WPs colliding on `KnownIssues.md` and on `KI-<n>` numbers | Arch §2, §3.2, §17.1, §17.5; CodeStyle §5; Testing.md F4, F11; Roadmap §0, 2.0, 12.4; Audio.md §15; Core.md §8; RHI.md §5.1 |

### Conflicts decided

| Conflict | Decision | Why |
|---|---|---|
| Physics.md "no effect" vs Scripting.md and Runtime.md "error" for forces on Static or Kinematic bodies; Runtime.md "error" vs the others "ignored" without a body | Scripting's rule (D56) | Loud on a programming mistake, quiet on an entity that is merely inactive |
| Physics.md breaks equal-distance ray hits by Jolt handle, Scripting.md promises UUID | Ties by the owner UUID stored as body `UserData`, then sub-shape ID | The Lua promise is the contract agents read; handles are unstable across runs that create bodies differently |
| Arch "newer path" vs Assets.md "oldest mtime" keeps a duplicated handle | The byte-smaller path keeps it | Git checkouts set arbitrary mtimes; every clone must decide alike |
| Assets.md ASCII-only case folding vs Core.md's `ProjectPathSet` | `ProjectPathSet` everywhere | One folding rule |
| Model root name: "the model" (Arch), file stem (Scene.md), glTF scene name (Assets.md) | The caller's `Name`, else the file stem; `ModelData.Name` is metadata | Predictable for agents; glTF scene names are often empty or generic |
| `OnyxResources` and `OnyxPackaging` both copying license texts | `OnyxPackaging` only | Two Ninja rules for one output fail the build |
| Runtime.md `Time.GetFrame()`, `FixedStep`, `Alpha`, unbounded `TimeScale` vs Scripting.md | Scripting's API: `GetFrameCount`, `ScriptTimeInfo` exactly, `TimeScale` in [0, 100] | Scripting.md is authoritative for the Lua surface (Arch §11.3) |
| `--log-level` names differ between OnyxPlayer and OnyxEditor | Core's `LogLevel` names plus `off` for both | One flag grammar for harnesses |
| `RequestLoadScene` (void) vs `RequestSceneSwitch` (error to the caller) | `Result<void> RequestLoadScene(AssetHandle)` | The frozen interface must carry the error |
| `PhysicsSystem(…, const ProjectSettings&, …)` with one `Step` vs Runtime's `PreSync`/`Step`/`PostSync` | `const PhysicsSettings&` and one `Step(h)`, sub-steps traced | `SceneRuntime` holds only `PhysicsSettings`; one call keeps the order in Physics.md |
| `MaxStepsPerFrame` vs `MaxFixedStepsPerFrame` | `MaxFixedStepsPerFrame` | Scene.md owns `ProjectSettings` |
| `Session` naming both the editor's lock file and the runtime store | Document type and file `EditorSession` | `schema.get` and `play.get_state` no longer collide |
| `Tests/FeatureTest/ASSETS.md`, `Tests/Data/NOTICE` vs file rule F6 | `Provenance.md`, `Notice.md` | Keeps F6 without exceptions |
| Testing.md's perf workload vs Renderer.md §15's perf scene | Renderer.md §15 owns it | One scene for one budget |
| Critic: gate records in `build/Gates/` | In the git common directory (`onyx/gates/`, `onyx/reviews/`) | The orchestrator's checkout and every worktree must see the same records |
| Critic: Trifall should use the seven tetrominoes | Keep the two trominoes on an 8×16 well | Every mechanic of "a game like Tetris" is still tested (gravity, moves, rotation against walls and stack, soft and hard drop, row clears, score, top-out, restart), and the example stays an original design that does not reproduce Tetris's protected look (the seven tetrominoes on a 10×20 well were held protected expression in Tetris Holding v. Xio Interactive, 2012), which matters for a repository the user may publish. The user's own "build me a game like Tetris" at the final demo is not limited by this |

### Refinements

| Area | Decision | Affected documents |
|---|---|---|
| Ownership | `N.0` frozen sets are explicit header lists; implementing WPs own `Internal/<Area>/**`; `N.0` additive amendments named per phase (5.0 `EditorContext::GetGPU()` and `PlayerReport.h`, 6.0 viewport and renderer registration and the frame skeleton, 7.0 stub passes, 8.0 `PlayerReport` script fields, 9.0 `EditorProject::GetScripts()`, script registration, docs-export stub, 10.0 `ShippedLicenses` and the `OnyxPackaging` stub, 11.0 the GUI entry and `SetWindowCapture`); CMake target files transfer to 2.1 and are shared registration points afterwards; WP 12.4 may edit `AGENTS.md`, `CLAUDE.md` and `Decisions.md`; WP 12.1 owns `onyx-make-game` | Arch §17.4; Roadmap §0 and Phases 2–12 |
| Cross-WP tests | `OX_TEST_PENDING("N.k")` markers with automatic transfer; merge orders 3.0→3.3→3.1→3.2→3.4→3.5, 5.0→5.1→5.3→5.2→…, 6.0→6.1→6.2→6.3→6.4→6.5, 8.0→8.2→8.3→8.1→8.4, 10.0→10.2→10.1→10.3→10.4 | Roadmap §0, Phases 2–10; Testing.md T17, §2.4 |
| Unowned paths | `T/Unit/Renderer/<Area>/**`, `T/Unit/Runtime/*` per WP, `T/Data/Projects/{Empty,Scene,Play}` (4.0), `T/Data/{Core,Platform,Script}/**`, `T/Support/{Scene,Physics,Audio}/**`, command test paths per implementing WP, golden images with the calling test directory | Roadmap Phases 2–12; Testing.md §3, §6.1 |
| Player golden | Phase 6 renders the static project `Tests/Data/Projects/PlayerStatic` | Roadmap Phase 6; Testing.md §4.3, §5.3; Renderer.md §22; Runtime.md §15 |
| Data additions | `stb_vorbis.c`, `GltfSampleAssets`, Cousine's `OFL.txt` and `MiniaudioTestData` listed for approval with fallbacks; Apache-2.0 text from Vulkan-Headers | Arch §0; Dependencies §1–§3, §5 |
| CI remote | U4: a private GitHub remote with Actions from the Phase 2 gate; platform verification status in every report and the README | Arch §0, §1, §16.7, §18; Roadmap Phases 2, 12; Testing.md §12 |
| Commands | `project.create/open` accept launch-relative paths; `viewport.screenshot {Overlays}`; `play.step` `StopReason: Quit`; `player.run {ViewportWidth, ViewportHeight}`; `rpc.hello` reads a published revision mirror; `serve`, `run`, `mcp` and `docs export` are always headless; GUI polling submits `asset.refresh` | Arch §6, §9.3, §12; Automation.md A21–A24, §8, §9, §12; Editor.md §4.3, §14; Assets.md §6 |
| Interfaces | `IWindowCapture` frozen by 11.0; `PlayerReport.h` frozen by 5.0; `GetShippedLicenses()` frozen by 10.0; `GameData {Scope<IAssetDataSource>, AssetHandle StartScene}`; `GraphicsDevice::Execute`; `VulkanGetInstanceProcAddr` declared once in `Platform/Window.h`; `VK_ENABLE_BETA_EXTENSIONS` as a per-source CMake definition; `ReplaceComponent` joins Scene's FIFO | Roadmap Phases 5, 10, 11; Runtime.md §11; Renderer.md §18; Core.md §3.4; RHI.md §2; Scene.md §5.3; Scripting.md §11.1 |
| Platform | Windows `\\?\` extended-length paths; `Console::AttachToParent` touches only absent streams; no `vs2022` preset; Python ≥ 3.12; GLFW X11 build headers listed and checked; `Vendor.py` validates only selected archive members | Arch §3.1, §3.4; Core.md §3.3, §6, §9; Dependencies §7.2, §8; Testing.md §10, §16 |
| Tools and style | GLSL prefixes asserted by the reflection test and CheckFiles F12; `std::filesystem` allowed in `OnyxShaderTools`; `TempAllocatorMalloc` under `JPH_DISABLE_TEMP_ALLOCATOR`; LuaLS stub grammar test and golden excerpt replace the manual LuaLS check | Arch §4, §13.4; CodeStyle §6; RHI.md §8; Physics.md §2, §3; Scripting.md §13, §20; Roadmap Phase 9 |
| Agent paths | No example path outside the repository; `$TMP` is `build/<preset>/TestOutput/Tmp/`; user games go to `Games/` (gitignored) | Roadmap §0; Automation.md §10.3, §15; Runtime.md §11.5; Export.md E9; Arch §2, §12.2 |
| Research | The TBDs of `docs/Research/RHI.md` name their resolution or the decision that superseded them | Research/RHI.md §7, §9; Roadmap Phase 1 |

## 2026-12-01 — Phase 1 consistency review (WP 1.5)

**Context.** The 13 subsystem designs (WP 1.4) reported cross-cutting conflicts with `docs/Architecture.md`, the Roadmap
and each other. The chief architect resolved each against the research (`docs/Research/*.md`) and the pinned sources in
`.cache/research/`, and updated every affected document. Facts re-verified for this entry: glTF samples an undefined
emissive texture as 1.0 (`gltf-spec/Specification.adoc:2772`); NVRHI enables raster depth bias only for a non-zero
integer `depthBias` (`nvrhi/src/vulkan/vulkan-graphics.cpp:327`); Jolt disables its temp and custom allocators only for
ReleaseASAN/ReleaseTSAN (`jolt/Jolt/Jolt.cmake:846`); ImGuizmo culls a gizmo behind the camera with a standard-Z test
(`imguizmo/src/ImGuizmo.cpp:2862`); miniaudio's `data/` fixtures are public domain (`miniaudio/data/README`).

**Consequences.** The Phase 1 documents are consistent again; Arch §0 gains D28–D44; Roadmap owned paths and acceptance
wording changed as listed; no pin changed. One addition rides on the Phase 1 approval: `Vendor/MiniaudioTestData`
(public-domain test audio from the already pinned miniaudio archive).

### Architecture decisions (Arch §0)

| ID | Decision | Resolves | Affected documents |
|---|---|---|---|
| D28 | Module-private `<Module>/Internal/*.h` headers may include the module's third-party headers; only the module's `.cpp` files and its unit tests include them; `N.0` never freezes them | RHI `VulkanInternal.h`; Physics, Audio and Script `Internal/` | Arch §2, §4, §17.4; RHI.md R13; Physics.md §2, §11; Audio.md §3; Scripting.md S16; Testing.md §9.4; Roadmap §0, 5.0, 5.2, 8.0, 8.2, 8.3, 9.0 |
| D29 | Core reaches the OS only through link-time hooks (`Core/PlatformHooks.h`, defined in `Platform/<OS>/`); WP 2.0 ships stub definitions | Core's debugger and UTF-8 log-file needs; 2.2 merging before 2.4 | Arch §4; Core.md C1, §2.1; Testing.md L10; Roadmap 2.0, 2.4 |
| D30 | `KeyCode`/`MouseButton` (`Core/KeyCodes.h`) and the render enums `CameraProjection`, `ExposureMode`, `Tonemapper`, `TextAlignment`, `QualityPreset` (`Core/RenderTypes.h`) are Core enums | Key codes split across Core and Platform; Scene/Renderer shared enums; `RenderQuality` ownership | Arch §4; Core.md C10, §2.7, §3.4; Scene.md S11, §3.4, §9; Renderer.md §3, §23; Scripting.md §9.5; Roadmap 2.0, 5.0, 5.1 |
| D31 | One injected-input type, `InputEvent` {Frame (relative to the attach frame), Device, Action Press/Release/Tap/Move/Scroll, Key, Button, HoldFrames (Tap only, ≥ 1), Position, Scroll}; a Tap releases at F + HoldFrames | Missing mouse moves and wheel; `InputEvent` vs `InputScriptEvent` | Arch §8.3, §12.1; Core.md C13, §3.4; Runtime.md §3.7, §9; Automation.md §8 |
| D32 | `AssetHandle` is a distinct type declared in `Core/UUID.h`; reflection derives `AssetRef` from the member type | Alias versus distinct type; Core's asset-reference hook | Arch §9.1; Core.md C15, §2.4, §2.6; Assets.md A1, §2.4; Scene.md §3.5 |
| D33 | Strict readers report the caller's code: `InvalidArgument` for params and Lua, `ParseError` for file content | Bad documents reported as "invalid params" | Arch §7; Core.md C17, §2.3, §2.5; Scene.md §11; Assets.md §2.4, §10; Runtime.md §9 |
| D34 | Throwing NVRHI/vulkan.hpp calls only inside `O/RHI/` wrappers; a `vk::SystemError` after creation is device loss; `ForbiddenCalls` lint | Exceptions escaping NVRHI waits, submission and garbage collection | Arch §4, §7; RHI.md §5.2, §13; Testing.md L8 |
| D35 | glTF values are converted at import (Euler degrees, sRGB light colors, degrees, computed ranges with a 0.1 m floor, camera fields, `Scale` baked in); `InstantiateModel` maps records under one root entity | Conversion in Assets.md versus Scene.md; root entity | Arch §9.2, §10.5; Assets.md A15, §3.2; Scene.md S12, §8 |
| D36 | Script-visible audio state comes from the Onyx audio clock (unscaled delta) in every mode; only Offline PCM is bit-exact | GUI `play.step` on a device engine versus "offline audio in deterministic mode" | Arch §5, §6, §14; Audio.md A4; Scripting.md §11.1, §15; Runtime.md §7 |
| D37 | Generic migration runner `MigrateDocument` in Core; step tables in the owning modules | Asset documents could not include Scene's runner | Arch §8.2; Core.md C16, §2.5; Scene.md §6.4; Roadmap 2.2, 3.4 |
| D38 | Editor and tools use `<OS config dir>/Onyx/`; OnyxPlayer uses `<OS config dir>/<GameName>/`; log files at `<project>/.onyx/Logs/<ExeStem>.log`, `<OS config dir>/<GameName>/Logs/<ExeStem>.log` (interactive pak runs) or none (headless players) | Player log path; game settings under the engine's name | Arch §7, §8.1, §15; Core.md §2.2, §3.3, §6; Runtime.md §11.3, §13 |
| D39 | JSON Schema subset adds `exclusiveMinimum`, `minLength`, `maxLength`, `uniqueItems`; string lengths count code points; schemas accept exactly what readers accept except cross-field, reference and project-dependent rules | Schemas looser than the validator | Arch §8.2, §10.3; Core.md C9, §2.6; Scene.md §3.3 |
| D40 | Build ID computed at build time (`<12-hex commit>[-dirty]`), `OX_BUILD_ID` overrides | Stale configure-time IDs; containers without `.git` | Arch §3.2; Core.md §2.7; Export.md §15, §16; Roadmap 2.0 |
| D41 | GPU floor adds `R16G16B16A16_UNORM` sampled + linear filter | 16-bit linear PNG textures | Arch §1; RHI.md §3.1; Assets.md §11, §14 |
| D42 | Audio clips are WAV, OGG Vorbis and FLAC; MP3 compiled out (`MA_NO_MP3`); `.mp3` registers as `Other` with a warning | No redistributable MP3 fixture | Arch §1, §9.2; Assets.md A16, §2.1; Audio.md A1, §14, §15; Dependencies §3, §5 |
| D43 | `N.0` registration stubs register nothing; a command enters the registry with its handler and tests | Success-counting command coverage failing between `N.0` and its WP | Arch §12.1, §17.4; Automation.md §2.1; Roadmap §0, 4.0, 8.0 |
| D44 | Shadow depth and normal bias are applied at the receiver, never as raster bias | NVRHI's integer `depthBias` gate; per-light bias needing a pipeline per value | Arch §0, §13.5; Renderer.md §10, §23 |

### Refinements and clarifications

| Area | Decision | Affected documents |
|---|---|---|
| Synonyms | Fields carry suggestion-only `Synonyms`; `Transform.Translation` lists `Position` and `Location`, so `Postion` suggests `Translation` | Arch §8.2, §10.1; Core.md C8, §2.6; Scene.md §3.1 |
| TypeInfo API | One builder: `Units`, `Range`, `MinimumExclusive`, `Length`, `Count`, `Unique`, `Color`, `AssetType`, `Synonyms`, `Required`, `Constraint(rule, fields, predicate)`; enum names through `GetEnumNames<E>()`; kinds incl. `EntityRefList`, `StructList`, `JSONValue`, `Optional` | Core.md §2.6; Scene.md §3.5; Automation.md A5 |
| JSON writing and reading | `-0` written as `0`; the float32 magnitude `0x15AE43FD` written with 9 digits; duplicate keys are errors; `ID` is a required key; Python scripts write the canonical layout through `Scripts/OnyxJSON.py`, `Vendor.json` included | Arch §3.5, §8.2; Core.md §2.5; Dependencies §7.1; Testing.md §10.2 |
| Document types | Added `RuntimeManifest`, `Session`, `EditorPreferences`, `EditorState`, `ScriptAPI`, `CoverageDump`, `CoverageReport`, `TestSummary`, `GoldenManifest`, `LayeringRules`, `ToolVersions`, `PerfReport`, `WorkPackage`; `ShaderVariants` is read by CMake without suggestions | Arch §8.2; RHI.md §8.3 |
| Thread safety | Arch §6 lists every thread-safe type: loggers, VFS/pak/`File::ReadAt` reads (miniaudio streams through the VFS), `SecureRandom`, `Window::PostEmptyEvent`, immutable registries; automation threads include a stdio writer and answer discovery | Arch §6; Core.md §5; Automation.md §17 |
| Platform services | `IsProcessAlive`, `Console::{DetachIfSoleOwner, AttachToParent}`, `Termination::Install`, `ShowErrorDialog`, `FilePermissions::Executable`, Windows retries for directory moves and removal, `GetUserConfigDirectory(applicationName)`; Window has a vetoable close | Arch §4, §15; Core.md §3.1, §3.3, §3.4; Runtime.md §11, §13; Automation.md §10.3, §19; Export.md §14; Roadmap 2.0, 2.4 |
| Vulkan headers | Platform's GLFW window TU includes `vulkan.h` (types only); `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC` and `VK_NO_PROTOTYPES` are PRIVATE definitions of `Onyx` and `OnyxGPUTests` | Arch §3.2, §4; RHI.md §1, §13 |
| Adapter selection | `--gpu <name>` (case-insensitive substring) joins the grammar; portability enumeration on macOS only; Dist builds load only the bundled MoltenVK | Arch §0, §12.2; Runtime.md §11.4; RHI.md §2, §3 |
| Lazy headless device | `editor.get_status` never creates the device (`GPU.State: Lazy`); Phase 5 checks the lazy states, Phase 6 the llvmpipe adapter after `viewport.screenshot` | Arch §12.2; RHI.md §12, §15; Automation.md §8; Roadmap Phases 5, 6 |
| Frame bracket | `GraphicsDevice::BeginFrame()` at the start of `OnRender`, `EndFrame()` (the only garbage collection) after present | Arch §5; RHI.md §4.1; Runtime.md §2 |
| GUI commands | `GUICommandQueue` drains at the frame boundary before `automation.Pump`; panels submit through it | Arch D11, §5; Editor.md §2.2, §3 |
| Shader roots | `ox_add_shader_directory(… EXCLUDE …)`; roots `Onyx`, `OnyxEditor`, `OnyxTest` (`OnyxTestShaders`, tests only); depfiles under `<build>/ShaderDeps/`; exports pack `Engine/Shaders/Onyx/**` only; NaN tests use bit patterns | Arch §3.1, §13.4, §15; RHI.md §8.3 |
| Renderer | One `Renderer` per device, one `SceneRenderer` per output; null Emissive slot binds White; a null Normal slot skips normal mapping (`HasNormalTexture`); the asset-side `EnvironmentData` keeps its name and the renderer's record becomes `RenderEnvironment`; the background is written unscaled into the pre-exposed target; High uses 7×7 PCF | Arch §9.4, §13.5; Renderer.md §3, §4, §7, §9, §15, §23; Runtime.md §2 |
| Binding sets | Arch §13.3 "Bound by" lists debug lines, debug views and overlays; the selection mask and picking alpha-test Mask items through their material set | Arch §13.3; RHI.md §7.1; Renderer.md §4, §14; Editor.md §6.3, §7 |
| Entity IDs | `EntityID` = EnTT entity index + 1 (`Scene::GetEntityIndex`, `FindEntityByIndex`); the editor maps picks to UUIDs captured at render time | Arch §13.3; Scene.md §5; Editor.md §6.3 |
| ImGuizmo | Receives a standard-Z twin of the reverse-Z projection | Arch §13.1; Editor.md §6.2 |
| Presentation poses | `PresentationPose` spans replace `IPoseInterpolator`; `GetPresentationWorld` serves the builder and audio; frozen in `RenderSceneBuilder.h` (WP 6.0) | Renderer.md §16; Runtime.md §10; Audio.md §4.2, §7 |
| Physics | Pre-sync order: refresh, structure, create, then per body fields, shape, pose; sleeping never ends a contact (dormant pairs); a `RigidBody` without solid colliders gets an empty shape; locks are world axes, Dynamic only; raycast hits carry `Entity` (owner) and `Collider`, `OverlapSphere` returns owners; `StateHash` covers solid bodies only; Jolt traces go to WARN; sanitizer builds disable Jolt's allocators | Arch §5, §10.3, §10.4, §11.2, §11.3, §14; Physics.md §2, §6.4, §9; Runtime.md §6, §8.1; Scripting.md §9.5, §11.1; Dependencies §5 |
| Runtime | Destroy runs per subtree in phases; RigidBody field changes come before moves; a scene switch validates the target first; teardown ignores structural, switch, physics and audio requests (so every instance gets one `OnDestroy`); callback nesting ≤ 16; exit code 1 beats the `Quit` code and a pending test fails; interactive players seed from the OS, headless runs with 0; the session UUID generator serves every runtime creation; the master volume carries across switches | Arch §5, §10.5, §15; Runtime.md §3, §11.6; Scripting.md §6; Scene.md §14 |
| Session store | Runtime.md §5 owns the limits (1 MiB, 1,024 keys of 1–128 bytes, depth 16); `ScriptHost` offers validated session methods instead of `JSON&` | Runtime.md §5, §7; Scripting.md §4.3, §9.6, §11.1 |
| Scripts | Chunks load only through `AssetManager::Get<ScriptAsset>`; no watchdog clock read in deterministic runs; `Time` adds unscaled delta and time; `getmetatable`/`setmetatable`/`warn` sandbox rules and binding caps ratified; hot reload in any editor mode on change notifications; `/bigobj` and 8 MiB stacks; `Test` cases run after `OnUpdate` | Arch §3.1, §3.3, §5, §11; Scripting.md §0, §2, §4, §9.6, §16; Assets.md A17 |
| Assets | Node tree is the Model's own product; cook key = versioned SHA-256 over digests, settings, sub-asset table and glTF dependency digests (Onyx-side dependency scan); glTF materials cook to `.oxmat`; sub-asset paths are references; `AssetType Other` and the `.meta` ignore list; `Get` returns `Ref<const T>`; `AudioClipAsset {DataPath, Stream}`; `BuiltinAssets` names; prefabs read through `ReadRuntimeData` and cached by Scene's `PrefabLibrary`; registry entries use `AssetType`; packed products are `Cooked/<SHA-256>.<ext>` | Arch §8.3, §9; Assets.md §2, §5, §7, §8, §9; Scene.md §7; Export.md §4 |
| Project settings and template | `Rendering.Quality` is a `QualityPreset`; `Scripting` is `ScriptLimits` (MiB, 0 = off); `Audio.MasterVolume` is the starting master volume; the project template adds `.gitattributes`, `.claude/settings.json`, a generated `.claude/settings.local.json` and a starter `Main.oxscene` | Arch §12.2; Scene.md §9; Scripting.md §4.1; Automation.md §14; Roadmap 4.4 |
| Automation | `CommandSpec` fields and `CommandInvocation`; `Undoable: false` categories; `error.data.FailedIndex`; every editor process with a project owns `Session.json`, the MCP engine listens on TCP; CLI flags; `log.read {Since, MinLevel, Logger, Limit}`; headless `play.resume` clears `Paused`; `asset.refresh` is flagged `F`; `run --validation` fails on validation messages; in-process `editor.shutdown`; transports in `OE/Automation/Transport/`; screenshots take an optional `Path`; `scene.batch` cannot roll back script side effects in Play | Arch §12; Automation.md §2, §6, §7, §8, §12, §19, §21; Roadmap 4.2 |
| Export and player | Runtime resolved first; pak `Engine/` = shaders, environments, fonts, licenses as `LICENSES/`; `RuntimeManifest.json` in every runtime; `--version --json` adds `FormatVersions` (`O/Runtime/FormatVersions.h`); `ExportManifest` beside the distributable; macOS pak is the literal `Game.oxpak`; `/usr/bin/codesign` allowed; the OnyxEditor is a plain executable on every OS; every executable embeds `cmake/Windows/Onyx.manifest`; the bundle identifier stays `com.example.<Name>` in v1 | Arch §3.1, §8.1, §15, §16.7, §18; Export.md §5, §6, §9, §15, §16; Runtime.md §11; Editor.md §13; Automation.md §19 |
| Validation command | `ValidateProject` lives in `OT/Export/ProjectValidator.h`, frozen by WP 4.0 and implemented by 4.4 → 9.4 → 10.1 | Export.md §9; Roadmap 4.0, 4.4, 9.4, 10.0, 10.1 |
| Testing | Coverage dumps embed their universes (`Commands` from in-process tests, Lua kinds through the Feature Test harness), counted on entry after argument conversion; one golden sidecar per image; unexpected Error entries fail tests; `--onyx-helper` is the one child mechanism; the Feature Test runner quits at the fixed frame 3,000 and an editor-only error-path session covers `Log.Error` and hot reload; Feature Test scripts are `Assets/Tests/<Area>Tests.lua`; `OX_BUILD_TESTS` requires `OX_BUILD_EDITOR`; soak under `perf`; six fuzz targets; play-copy component law and GUI parity tests | Arch §3.2, §16; Testing.md §3, §5, §20; Runtime.md §15; Editor.md §16; Roadmap 9.5, 11.5, 12.2 |
| Tooling | Tidy adds `misc-use-internal-linkage`, drops `bugprone-easily-swappable-parameters` and `performance-enum-size`; `s_`/`g_` both pass at namespace scope; EnTT macro exception; enums always wrap and initializer lists always start on the next line; the `DescribeType` field-name lint (F8); sanitizer suppressions need a `KnownIssues.md` entry | Arch §3.2, §10.1, §16.6; CodeStyle §1, §2, §8 |
| Ownership | `Renderer.cpp` 6.5 → 7.4; `Application*.cpp` 5.1 → 6.5 → 8.4 with `Application.h` frozen complete in 5.0; `ScriptSystem.h` frozen by 8.0 only; `ScriptLimits.h` and `AudioClipProbe.h` frozen by 3.0; 9.0 ships a working builder and `ScriptTestHost`; `T/Unit/RHI/**` (5.2), `T/GPU/Shaders/**` (5.2, which owns the `ShaderBindings` test; corrected in revision round 2); golden images with their suites; `T/Support/{ProcessRunner,CoverageRecorder}` (4.0/4.1), `LogCapture` (2.0); `T/Golden/Player/**` (10.2); `OE/App` headers and the GUI harness (11.0/11.1); `T/GPU/EditorGUI/**` (11.5); `OnyxEditor/Resources/Layouts/` dropped; a Phase 10/11 swap adds `ExportGame` in 10.0 | Roadmap §0 and Phases 2–12; Renderer.md §2; Runtime.md §2; Editor.md §15 |
| Acceptance wording | Phase 3: an injected Scene v0 → v1 step (Core's `MigrationTest` fixtures in Phase 2); Phase 7: auto exposure +4 EV within 2 % in ≤ 120 frames and −4 EV on the analytic curve; Phase 10: "every command" means the `Commands` gate | Roadmap Phases 2, 3, 7, 10 |
| Open items | Ubuntu 24.04's validation layer and `VK_EXT_layer_settings` (decided in WP 12.3, fallback LunarG layers pinned); macOS bundle identifier (v1.x `Publishing` settings) | Arch §18; Testing.md §20 |

## 2026-12-01 — Pre-Phase-1 user decisions

**Context.** Before the design started, the user answered the brief's open questions and set the constraints the
Phase 1 design was given; this entry records them so every document can cite them (Requirements.md B4, B6, B17, B30).
The user confirms them with the Phase 1 approval; changing any of them needs the user's approval at a gate.

| Topic | Decision |
|---|---|
| Engine name (brief: "Start by asking question to determine engine name") | **Onyx**: namespace `Onyx`, macro prefix `OX_`, precompiled header `oxpch.h`, executables `OnyxEditor` (editor) and `OnyxPlayer` (runtime of exported games) |
| Scripting (brief: "Lua … can be up for discussion") | Lua 5.4 with sol2 |
| Hard rules | Never look outside the repository root on this machine (no other folders or projects, no `~/` dotfiles, no system headers or sources as reference); the internet only for official documentation and specifications, the GitHub sources of the pinned dependencies and the Hazel repository (style only), downloads under `.cache/`; code style as Hazel with `docs/CodeStyle.md` authoritative; production-grade, no hacks or shortcuts, everything tested; WP agents never commit or change git state |
| Pause rule | "PLease pause once each phase is complete. I want to decide whether to continue immediately or later" (the user's words): every phase ends at its gate and waits for the user (Roadmap §0, Arch §17.4) |
| Locked technology | C++20; CMake ≥ 3.28; GCC ≥ 13, Clang ≥ 17, MSVC 2022 17.8+, Apple Clang 15+ (U7 revisits the last); vendored sources at pinned versions built offline; NVRHI on Vulkan on every platform (MoltenVK v1.4.2 on macOS), GLSL compiled to SPIR-V; EnTT, Jolt, miniaudio, nlohmann/json for every text asset, Dear ImGui docking with ImGuizmo, spdlog, doctest with CTest |
| Pins | GLFW 3.5.1; NVRHI `648f745142a929a1a61c91799a3be1f6969bbcf8` with Vulkan-Headers `vulkan-sdk-1.4.363.0`; glm 1.0.3; miniaudio 0.11.26; Lua 5.4.9; sol2 v3.5.0; Jolt Physics v5.7.0; EnTT v3.16.0; Dear ImGui v1.93.1-docking; ImGuizmo `5b473bc30438dc128520b90b688745bca85c4a91`; spdlog v1.17.0; nlohmann/json v3.12.0; doctest v2.5.3; cgltf v1.15; stb `6b5799bae8a1fe3792691ef4b72ae26434c3e799`; MikkTSpace `3e895b49d05ea07e4c2133156cfa94369e19e409`; glslang 16.6.0 (Dependencies §2) |
| Must-have outcomes | M1–M11, derived from the brief, quoted verbatim in `docs/Requirements.md` §3 |

**Consequences.** Arch §0 and §17.1, Dependencies §1–§2, Roadmap §0 and `docs/Requirements.md` build on these
decisions; the Phase 1 gate asks only the questions the design itself raised (U1–U7 and the data additions).
