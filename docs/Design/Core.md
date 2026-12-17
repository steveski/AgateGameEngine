# Core and Platform Design

Status: Phase 1 design (WP 1.4), 2026-12-01. Refines `docs/Architecture.md` (`Arch §x`, authoritative) and
`docs/Roadmap.md` for `Core` and `Platform` (Arch §4) and never contradicts them; needed changes go to the orchestrator
for a `docs/Decisions.md` entry (Arch §17.6). Built in Phase 2 (2.0 writes the headers and freezes their declarations;
2.2 implements Core and completes the template-bearing headers `Assert.h`, `Result.h`, `Reflection.h`,
`Reflection/**` and `Events/Event.h`, which transfer to it, Arch D109; 2.4 OS services and pak writer) and Phase 5
(5.0, 5.1 window and input). Research: `RHI`, `Assets`, `Sim`, `Auto`. Sketches omit includes, live
in `namespace Onyx`, and write a plain struct's fields as `{A, B}`.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| C1 | Core includes no Platform header. Its OS needs (debugger detection and break, opening a UTF-8 log file) are declared in `Core/PlatformHooks.h` and defined in `Platform/{Linux,Windows,MacOS}/`, with the log file that Linux and macOS share in `Platform/Posix/` (Arch D29); WP 2.0's stub definitions let Core link until WP 2.4 replaced them | Platform `#if`s stay in `Platform/` (Arch §4); no `main` must remember to install anything |
| C2 | `UUID()` is null and generation is explicit (`UUIDGenerator`). One xoshiro256** (`Random`, SplitMix64 seeding) serves the session RNG, UUID generators and Lua `math.random`; `Integer()` is Lua 5.4's `project` rejection (`lmathlib.c`) | Null-by-default references and no hidden RNG draws (Arch §14); `math.random(m, n)` equals `Random.Integer(m, n)` on one state |
| C3 | Loggers `Onyx`, `App`, `Script` share stderr, `LogRing` and a swappable file slot (`dist_sink_mt`); structured context rides a thread-local; repeated script errors are rate-limited by count, never by time | The editor opens the project log late; spdlog is synchronous (Arch §7), so the ring sink runs on the caller's thread; error counts must match in editor and player (Arch §14) |
| C4 | `ParseJSON`: size check → pre-scan (depth ≤ 64, duplicate keys) → `parse(s, nullptr, false)` → on failure a SAX pass for line and column | Non-throwing (Auto §8 #2); nlohmann silently keeps the last duplicate |
| C5 | Onyx-written `JSONWriter` (canonical and compact); `dump()` never produces Onyx output | nlohmann prints `0.1f` as `0.10000000149011612` and NaN as `null` (Auto §8 #1) |
| C6 | Float32-representable numbers: the digits of fmt `{}` of the float, in the notation of a double (fixed for decimal exponents −4…15, so `1e7f` → `10000000` where fmt's float form gives `1e+07`); `-0` → `0`; the magnitude `0x15AE43FD` (7.038531e-26) → `{:.9g}` | Shortest form (Arch §8.2); fixed notation up to 1e16 keeps §4 invariant 2, which fmt's float form broke: its `1.2345679e+08` for `123456792f` reads back as a double that is no float32 value, written `123456790`; nlohmann reads `-0` as integer 0; the sweep (§2.5) found exactly that value failing double rounding |
| C7 | Reflected types are aggregates; completeness = aggregate member count vs described fields; fields are addressed by offset + `FieldKind` | Exact and automatic; one generic path for JSON, schema, Lua proxies and the inspector |
| C8 | Did-you-mean: optimal-string-alignment distance ≤ 2 on ASCII-lowercased names over field names plus suggestion-only `Synonyms` | Arch §8.2's `Postion` → `Translation` is distance 6; the synonym `Position` reaches it without accepting aliases |
| C9 | Schemas use the Arch D39 subset (Auto §4.1 plus `exclusiveMinimum`, `minLength`, `maxLength`, `uniqueItems`) and accept exactly what the reader accepts, except cross-field, reference and project-dependent rules, which `description` states, and float values that round to the same float32 as a bound, which the reader judges after rounding to float32 (`KI-2.2-1`) | Agents can trust a schema; string lengths count code points, as JSON Schema does |
| C10 | `Core/KeyCodes.h` defines `KeyCode`, `MouseButton` and their name tables (Arch D30); Platform keeps only the GLFW mapping | Hazel's `Core/KeyCodes.h`; events, reflection and Lua use the names without a back-edge |
| C11 | Project paths are a portable subset; collision folding covers ASCII, Latin-1, basic Greek and Cyrillic and every directory of a path (`textures/B.png` collides with `Textures/A.png`, decision H-b of `docs/Decisions.md`, WP 2.4); VFS lookups are exact-case on every mount | A project made on Linux opens on Windows and macOS, whose case-insensitive volumes hold one file, or one directory, for two spellings; directory and pak mounts behave identically |
| C12 | `Process` pumps pipes on the calling thread (`poll`; overlapped named pipes on Windows) | No new threads (Arch §6); draining both pipes while waiting prevents deadlock |
| C13 | `InputState` ORs OS and injected levels, records every transition as an edge and applies an injected event immediately (`ApplyInjected`); Runtime's `InputPlayback` owns the frame queue and expands a `Tap` into a press at F and a release at F + HoldFrames (≥ 1) (Arch D86); positions are logical game-viewport pixels, origin top-left, mapped from framebuffer pixels by `SetViewport` (Arch D50, D89) | Press and release in one frame give both edges; one queue owner for the attach rule of Arch D52; scripts see the same coordinates in every host |
| C14 | Pak v1: header CRC, 16-byte aligned data, TOC last, per-entry CRC checked on read | Assets §6.1; detects truncation and corruption; byte-identical output |
| C15 | `AssetHandle` is a distinct type declared in `Core/UUID.h` beside `UUID` (Arch D32); `TypeInfo` derives the field kind from the member type | Asset and entity references can never be confused |
| C16 | One generic migration runner, `MigrateDocument` (`Core/Migrations.h`, Arch D37); modules own their step tables | Scene and Asset documents migrate the same way without a back-edge |
| C17 | Strict readers report the caller's code: `InvalidArgument` for command params and Lua arguments, `ParseError` for files (Arch D33) | An agent opening a broken file learns that the file is bad, not its params |

## 1. Scope

**Core** is the shared vocabulary (macros, asserts, logging, `Result`, IDs, hashes, RNG, JSON, reflection, events, time,
profiling, buffers, images, debug draw, key codes, render vocabulary, coverage dumps, build info) using only spdlog/fmt,
nlohmann, glm and stb_image_write (Arch §4), with no OS call. **Platform** makes every OS call (files, paths, VFS, pak,
CSPRNG, libraries, processes, console and signals, error dialog, window, input). Headers:
`Core/{Base,Assert,PlatformHooks,Log,Result,UUID,Hash,Random,JSON,JSONReader,JSONWriter,Migrations}.h`,
`Core/{Reflection,Timestep,Profiler,Buffer,Image,DebugDrawList,ColorSpace,KeyCodes,RenderTypes,CoverageDump,BuildInfo}.h`,
`Core/Reflection/{AggregateMembers,Declarations}.h` (the member-count probe of §2.6; the `DescribeType` and
`GetEnumNames` declarations a reflected type's own header includes), `Core/Events/Event.h` (2.0, 2.2; hooks: 2.4);
`Core/JSONOrder.h` (2.amend-6; public since 3.amend-5, §2.6);
`Platform/{FileSystem,Paths,VirtualFileSystem,PakFile,SecureRandom,DynamicLibrary,Process,Console,Termination,ErrorDialog}.h`
(2.0, 2.4), `OnyxTools/…/Pak/PakWriter.h` (2.4); `Core/Events/{WindowEvents,KeyEvents,MouseEvents}.h`,
`Platform/{Window,InputState}.h` (5.0, 5.1). **Non-goals (v1):** a job system (Arch D3), custom allocators, async I/O
and file watching (Arch §9.3 polls), pak compression, gamepads, IME, text fields (Arch §1), sockets (D27), method
reflection, plugins, and Lua or RPC access to processes, libraries, environment or files outside the project.

## 2. Core

### 2.1 Base, asserts, platform hooks

```cpp
// Core/Base.h. CMake defines one of OX_DEBUG, OX_RELEASE (Release, RelWithDebInfo), OX_DIST; one OX_PLATFORM_*
// (checked in Platform/); OX_ENABLE_ASSERTS unless OX_DIST; OX_ENABLE_PROFILING (Arch §3.2). Base.h detects nothing.
#if defined(OX_DEBUG) + defined(OX_RELEASE) + defined(OX_DIST) != 1
	#error "Exactly one of OX_DEBUG, OX_RELEASE and OX_DIST must be defined"
#endif
#define OX_BIT(x) (1u << static_cast<unsigned int>(x)) // OX_BIT(3) passes clang-tidy's bugprone-signed-bitwise
#define OX_CONCAT(a, b) OX_CONCAT_IMPL(a, b) // OX_CONCAT_IMPL is a##b, so arguments expand first
#define OX_BIND_EVENT_FN(fn) \
	[this](auto&&... args) -> decltype(auto) { return this->fn(std::forward<decltype(args)>(args)...); }
// The only control-flow macro (Arch §7): hands the Error of a failed Result to a caller that returns a Result
#define OX_TRY(expression) \
	do \
	{ \
		if (auto&& oxTryResult = (expression); !oxTryResult.IsOk()) \
			return oxTryResult.GetError(); \
	} while (false)
template<typename T>
using Scope = std::unique_ptr<T>; // CreateScope<T>(args...) wraps std::make_unique; Ref/CreateRef wrap shared_ptr
// Core/Assert.h. OX_INTERNAL_ASSERT is one void expression,
// static_cast<void>((condition) ? 0 : (Detail::ReportAssertFailure(AssertInfo {Source (Core, App), Condition, File,
// Line, Message}), 0)); the optional message is a compile-time-checked fmt string plus arguments.
// SetAssertHandler(handler) returns the previous handler and runs before other threads start; the handler runs on the
// failing thread.
#ifdef OX_ENABLE_ASSERTS
	#define OX_CORE_ASSERT(condition, ...) OX_INTERNAL_ASSERT(::Onyx::AssertSource::Core, condition, __VA_ARGS__)
	#define OX_ASSERT(condition, ...) OX_INTERNAL_ASSERT(::Onyx::AssertSource::App, condition, __VA_ARGS__)
	#define OX_CORE_VERIFY(condition, ...) OX_CORE_ASSERT(condition, __VA_ARGS__)
#else
	#define OX_CORE_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition))) // Unevaluated: no code, no
	#define OX_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition)))      // unused warnings
	#define OX_CORE_VERIFY(condition, ...) static_cast<void>(condition)            // Evaluated, unchecked
#endif
// Core/PlatformHooks.h (Onyx::Detail), defined in Platform/{Linux,Windows,MacOS,Posix}/PlatformHooks*.cpp: the only
// Core → Platform edge, at link time (Arch D29). Thread-safe. OpenFileForAppend: UTF-8, parents created, binary,
// close-on-exec; a file already at or above rolloverBytes (0 = never) is first renamed to "<path>.old", replacing an
// older one, so Core's log rollover needs no OS call of its own. First an empty path, and on POSIX one holding U+0000,
// is IOError, and on Windows a path that no Windows call can take is InvalidArgument; then, outside Dist, while
// ONYX_TEST_WRITE_ROOTS names a directory, a path that the test write guard does not find inside it ends the process
// before anything changes (§3.1); then the errors of creating the parents and of the rollover's GetInfo and Move are
// returned as they are, except a NotFound from GetInfo (no file yet) or Move (another process rolled the file over
// first), which is no error, so while rolloverBytes is not 0 a last segment "." or ".." is InvalidArgument.
bool IsDebuggerAttached();
void BreakIntoDebugger();
// FileHandle = std::unique_ptr<std::FILE, FileCloser>
Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes);
```

`OX_INTERNAL_ASSERT` expands to one void conditional expression, used as a statement, that is valid inside `constexpr`
functions (the failure branch calls a non-constexpr function only when taken, so an assertion that fails during constant
evaluation is a compile error, measured with GCC 16 and Clang 23), because EnTT runs `ENTT_ASSERT_CONSTEXPR`, mapped to
`OX_CORE_ASSERT`, in constexpr code (Scene.md §2). Unlike an `if` statement it puts no constant in a condition, so
`OX_CORE_ASSERT(false, …)` raises no MSVC C4127 under `/W4` (MSVC is not on the dev box; the `windows` and
`windows-min` CI builds check it). Asserts guard programmer errors only (CodeStyle §4); on in Debug, Release,
RelWithDebInfo, out in Dist (Arch §3.4). The default handler logs
`Assertion '<condition>' failed at <file>:<line>: <message>` at Critical, flushes, breaks if a debugger is attached
(resuming continues), else `std::abort()`s.
`Tests/Support/TestMain.cpp` installs a handler that throws `Onyx::Testing::AssertionFailure` on the doctest thread
(failing the case or meeting `CHECK_THROWS_AS`).

### 2.2 Logging (Arch §7, Auto §4.1, Auto §8 #7)

```cpp
enum class LogLevel : uint8_t { Trace = 0, Info, Warning, Error, Critical }; // JSON uses these names; command lines
                                                                            // take them in lowercase, plus off
enum class LoggerKind : uint8_t { Onyx = 0, App, Script };                   // = logger names
// LogContext {File (project path), Line (0 = unknown), Entity (null = none), Callback ("OnUpdate")}
// LogEntry, reflected for log.read: {Seq (1, 2, 3, … gap-free), TimeMs (since Log::Init; steady clock, diagnostics
// only), Frame (Log::SetFrame value), Level, Logger, Message (ring copy ≤ 4 KiB, cut at a UTF-8 boundary; each byte
// of ill-formed UTF-8 becomes U+FFFD, so every entry is valid UTF-8), Context}
// spdlog sink that copies each message (the payload is valid only inside log(), Auto §8 #7). Thread-safe.
class LogRing final : public spdlog::sinks::sink
{
public:
	static constexpr uint32_t Capacity = 10000;
	static constexpr uint32_t MaxMessageBytes = 4096; // LogEntry.Message is cut to it at a UTF-8 boundary
	static constexpr uint32_t MaxReadLimit = 500;     // Upper bound of Read's limit
	// LogReadResult {Entries (Seq order), NextCursor, Dropped}; logger nullopt = all; limit is clamped to 1–500
	LogReadResult Read(uint64_t since, LogLevel minimumLevel, std::optional<LoggerKind> logger, uint32_t limit) const;
	uint64_t GetNextSeq() const;    // Cursor that skips everything logged so far (State.LogCursor, Arch §12.1)
	uint64_t GetErrorCount() const; // Error and Critical entries since start
};
class Log // Process-wide and thread-safe; usable before Init (stderr and ring at Info)
{
public:
	static constexpr uint64_t FileRolloverBytes = 16ull * 1024 * 1024; // SetFile's rolloverBytes (16 MiB, below)
	static void Init(const LogSpecification& specification); // {MinimumLevel, StderrLevel (--log-level)}
	static void Shutdown();                                    // Flushes, closes the file; loggers live until exit
	static Result<void> SetFile(std::string_view path);        // Append; "" closes; Detail::OpenFileForAppend
	static void SetFrame(uint64_t frame);
	static void WriteWithContext(LoggerKind logger, LogLevel level, const LogContext& context, std::string_view text);
	static spdlog::logger& GetCoreLogger();                    // Also GetAppLogger, GetScriptLogger, GetRing, Flush
};
// LogRateLimiter (main thread): ShouldLog(context, message) is true for a key's (Entity, Callback, Message) first
// occurrence, ≤ MaxKeys = 1,024 keys; FlushSummaries(logger) logs "… repeated N more times" at teardown and every
// SummaryIntervalFrames = 600 frames (both static constexpr members).
#define OX_CORE_ERROR(...) ::Onyx::Log::GetCoreLogger().error(__VA_ARGS__) // _TRACE _INFO _WARN _CRITICAL alike;
#define OX_ERROR(...) ::Onyx::Log::GetAppLogger().error(__VA_ARGS__)       // OX_* use the App logger
```

- **Sinks.** Colored stderr (stdout is reserved for protocols, Arch §12.2); `LogRing`; the file slot (PID in the
  pattern, every message flushed; `Log::SetFile` opens it through `Detail::OpenFileForAppend(path, FileRolloverBytes)`,
  so a file of 16 MiB or more becomes `<name>.old` at open), opened by the process owner at the
  Arch §7 location (D38: `<project>/.onyx/Logs/<ExeStem>.log`, or `<OS config dir>/<GameName>/Logs/<ExeStem>.log` for
  interactive pak runs, none for headless players) or `--log-file`. Format strings are compile-time checked; data goes
  in as `"{}"`.
- **Rollover** (WP 2.4). The hook rolls over through Platform's `FileSystem` (`CreateDirectories`, `GetInfo`, `Move`),
  so a symbolic link at the log path is never rolled over, and a `NotFound` from the rename means that another process
  rolled the file over first. Two processes that open one log at the same moment may still both roll it over, which
  loses the first `.old` (`Core/PlatformHooks.h`); an inode-checked rollover was judged not worth its cost.
- **Ring reads.** `since` is "the next `Seq` to read" (`log.read Since`); 0 means 1; one beyond `GetNextSeq()` is
  clamped (restarted editor). `Read` returns entries with `Seq ≥ since`, `Level ≥ minimumLevel` and the requested
  logger, at most `limit`; `NextCursor` = last returned `Seq` + 1 when the limit stopped the scan, else `GetNextSeq()`;
  `Dropped` = oldest retained `Seq` − `since` when it points at evicted entries (any level or logger), else 0.

### 2.3 Result and errors (Arch §7, §12.2)

```cpp
enum class ErrorCode : uint16_t
{
	InvalidArgument = 1, NotFound, WrongMode, Conflict, Busy, ScriptError, IOError, Cancelled, Unsupported,
	Unauthorized, PathOutsideProject, ParseError, VersionTooNew, GPUError, Internal
};
std::string_view GetErrorCodeName(ErrorCode code); // "NotFound" = error.data.Kind; GetWireCode(code): table below
struct Error
{
	ErrorCode Code = ErrorCode::Internal;
	std::string Message = {};     // One sentence naming the offending file, field or entity
	std::string Pointer = {};     // Optional RFC 6901 JSON Pointer into the input that caused it
	std::string Hint = {};        // Optional: how to fix it (every member has an initializer, CodeStyle §4)
	std::string ToString() const; // "NotFound: <Message> (at <Pointer>). Hint: <Hint>"
};
template<typename T>
class [[nodiscard]] Result // Value-or-error for data and environment failures; accessors assert the state
{
public:
	Result(T value);     // static_assert: T is not Error. No converting constructor: a value that needs a
	Result(Error error); // user-defined conversion into T is converted first (return Scope<VFSFile>(CreateScope<
	                     // DirectoryFile>());), and arithmetic conversions stay at the call site for -Wconversion
	bool IsOk() const;
	T& GetValue() &;     // Also const&; GetValue() && moves out, never a dangling reference to a temporary
	const Error& GetError() const; // Storage: std::variant<T, Error> m_Storage
}; // Result<void>: Result() is ok, Result(Error), IsOk, GetError; stores std::optional<Error>
```

| `ErrorCode` | # | Wire | Typical source | | `ErrorCode` | # | Wire | Typical source |
|---|---|---|---|---|---|---|---|---|
| `InvalidArgument` | 1 | −32602 | Command params or Lua arguments fail validation (Arch D33) | | `Unsupported` | 9 | 1008 | Stub, `--gpu none`, disabled user config |
| `NotFound` | 2 | 1001 | Entity, asset, file, VFS path | | `Unauthorized` | 10 | 1009 | Missing or wrong session token |
| `WrongMode` | 3 | 1002 | Command not allowed in this mode | | `PathOutsideProject` | 11 | 1010 | `..`, absolute path, symlink |
| `Conflict` | 4 | 1003 | Same ID other content; revision; case collision | | `ParseError` | 12 | 1011 | Bad JSON or file content (any document), corrupt pak |
| `Busy` | 5 | 1004 | Human drag in progress | | `VersionTooNew` | 13 | 1012 | `FormatVersion` above supported |
| `ScriptError` | 6 | 1005 | Lua compile or runtime error | | `GPUError` | 14 | 1013 | Device or feature failure |
| `IOError` | 7 | 1006 | OS read, write or spawn failure | | `Internal` | 15 | −32603 | Bug caught at a boundary |
| `Cancelled` | 8 | 1007 | `rpc.cancel`, Stop during `play.step` | | | | | |

**Quoted input.** A message that quotes input text (an unknown key, an enum value, a malformed token) quotes at most 64
bytes, cut at a UTF-8 boundary with `...`, so it stays one short sentence however long its input, and never copies
ill-formed UTF-8, which a log entry or an RPC error could not carry (§2.5): such text is named "a string that is not
valid UTF-8". `ParseJSON` keeps at most the last 64 bytes of a token that nlohmann's reason quotes, from a UTF-8
boundary, where the error is, and writes an ill-formed byte there as `<0xNN>`. A `Pointer` names the input exactly,
whatever its length.

### 2.4 UUID, hashing, random (Arch §7, §9.1, §14)

```cpp
class UUID // 64-bit entity and asset identifier; 0 = null; JSON: 16 lowercase hex digits, null for 0 (Arch §8.2)
{
public:
	constexpr UUID() = default;
	constexpr explicit UUID(uint64_t value) : m_Value(value) {}
	constexpr uint64_t GetValue() const { return m_Value; } // Also IsNull(), operator<=>, std::hash (lookups only)
	std::string ToString() const;                            // 16 digits, also for null (logs)
	static std::optional<UUID> Parse(std::string_view text); // ^[0-9a-f]{16}$ and not all zeros
private:
	uint64_t m_Value = 0;
};
// Asset identity (Arch D32): same value semantics, JSON form and hashing as UUID, but a distinct type, so reflection
// derives AssetRef fields from the member type. 0x01-0xff built-ins, 0x100-0xffff reserved (Assets.md §2.1).
class AssetHandle
{
public:
	static constexpr uint64_t FirstBuiltin = 0x01, LastBuiltin = 0xff; // IsBuiltin() range
	static constexpr uint64_t FirstGenerated = 0x10000;
	constexpr AssetHandle() = default;
	constexpr explicit AssetHandle(uint64_t value) : m_Value(value) {}
	constexpr uint64_t GetValue() const { return m_Value; } // Also IsValid(), IsBuiltin(), operator<=>, std::hash
	std::string ToString() const;
	static std::optional<AssetHandle> Parse(std::string_view text); // ^[0-9a-f]{16}$, not all zeros
	static AssetHandle Generate();                                    // Edit-time UUIDGenerator; never < FirstGenerated
private:
	uint64_t m_Value = 0;
};
// xoshiro256**, Onyx-written distributions (std::*_distribution differs between libraries, Arch §14); one per owner
class Random
{
public:
	Random();                                          // As Random(0); not explicit, so a member takes = {}
	explicit Random(uint64_t seed);                    // State = four SplitMix64 outputs
	static Random FromState(const RandomState& state); // RandomState {Words: std::array<uint64_t, 4>}, never all zero
	uint64_t NextUInt64();
	double Value();                                    // [0, 1) = (x >> 11) * 2^-53, as Lua's math.random()
	double Range(double minimum, double maximum);      // [min, max), clamped below max; asserts min ≤ max
	int64_t Integer(int64_t minimum, int64_t maximum); // Inclusive, unbiased: lmathlib.c 'project' rejection
	RandomState GetState() const;                      // StateHash input; SetState(state) restores
};
// Lua math.random (Arch §11.1): () → Value; (0) → 64 bits; (m) → Integer(1, m); (m, n) → Integer(m, n). Draws once
// before checking arguments, like lmathlib.c; errors "interval is empty" and "wrong number of arguments".
Result<std::variant<int64_t, double>> LuaMathRandom(Random& random, std::span<const int64_t> arguments);
```

| Declarations (abridged) | Contract |
|---|---|
| `UUIDGenerator` (declared in `Core/Random.h`, which includes `UUID.h`; in `UUID.h` it would make an include cycle): `UUIDGenerator(const RandomState&)`, `UUID Next()`, `GetState`/`SetState`; `static InitializeEditTime(state)`, `static UUIDGenerator& GetEditTime()` | Never null, never below `0x10000` (built-in handle range, Arch §9.1): redraws. The edit-time instance (editor, importers, tools) is seeded once per process from `SecureRandom::GenerateRandomState()` (tests: fixed state, Arch §16.1); `GetEditTime` asserts initialization. Main thread |
| `FNV1a64`: `Update(bytes)`, `Update(std::string_view)`, `UpdateString(text)`, `UpdateUInt32/64(value)`, `GetHash()`; `CRC32`: `Update`, `GetValue`; `SHA256`: `Update`, `Finalize()` → 32 bytes; `ToHex`, `ToHex64`, `ParseHex64` | FNV-1a 64 (`StateHash`, `CommandsHash`, sub-asset handles): basis `0xcbf29ce484222325`, prime `0x100000001b3`, integers little-endian on every host, `UpdateString` prefixes a u64 length so tuples are unambiguous. CRC-32 IEEE (reflected `0xEDB88320`, init and final XOR `0xFFFFFFFF`, slicing-by-8) for paks; SHA-256 (FIPS 180-4) for cook keys and manifests; lowercase hex |

### 2.5 JSON (Arch §8.2, Auto §8 #1–#2, Dependencies §5)

```cpp
using JSON = nlohmann::json; // JSON.h: only public nlohmann include; std::map objects; AppendJSONPointer (RFC 6901)
// JSONParseOptions {SourceName = "input" (file path or "params"), MaxBytes = 64 MiB (uint64_t; RPC lines: 16 MiB),
// MaxDepth = 64}. Never throws; every failure is ParseError "<SourceName>:<line>:<column>: <reason>", with a Pointer
// when known.
Result<JSON> ParseJSON(std::string_view text, const JSONParseOptions& options = {});
// Core/Migrations.h (Arch D37). Upgrades a document from version N to N + 1; pure: no I/O, globals or clocks.
using MigrationStep = Result<JSON> (*)(JSON document);
struct DocumentMigrations
{
	std::string_view Type = {};                // Root "Type" (Arch §8.2)
	uint32_t CurrentVersion = 1;
	uint32_t OldestVersion = 1;                // Steps[i] upgrades OldestVersion + i
	std::span<const MigrationStep> Steps = {}; // Empty for every v1 document type
};
// Checks Type (else ParseError) and FormatVersion (missing or below OldestVersion: ParseError; above CurrentVersion:
// VersionTooNew), applies the steps in order, logs "Migrated <sourceName> from vN to vN+1" and writes FormatVersion.
// A failing step's error is returned unchanged. Every document reader calls it first. Asserts that Steps has
// CurrentVersion - OldestVersion entries (a wrong table is a programmer error).
Result<JSON> MigrateDocument(JSON document, const DocumentMigrations& migrations, std::string_view sourceName);
// Smallest OSA distance ≤ 2 on ASCII-lowercased text; ties go to the earlier candidate
std::optional<std::string_view> FindClosestName(std::string_view name, std::span<const std::string_view> candidates);
// Python tools write the same canonical bytes through Scripts/OnyxJSON.py, numbers included: a float that is exactly a
// float32 takes fmt's shortest float32 digits, any other the shortest double digits, both fixed for exponents
// −4…15, -0 is 0 and 0x15AE43FD keeps 9 digits, so 611.0 is written 611, not repr()'s 611.0 (the digits match
// fmt 12.1.0's over 7,204,186 float32 and 600,183 double values).
// JSONObjectReader(object, pointer, ownerName, code), for document envelopes: Read(key, value[, min, max]) for bool,
// int64_t, float, std::string, UUID; ReadColor; Require(key) (absent: "<ownerName> needs '<key>'", for identity keys
// such as ID); Take(key); Finish() → first unread key with pointer and suggestion. A float lies within
// ±3.4028235e38 and meets its bounds after rounding to float32, as strict reading's Numbers row says.
// Canonical text (rules below): the same JSON gives the same bytes. NaN, Inf or ill-formed UTF-8 → InvalidArgument
// with the value's Pointer. WriteJSONCompact: same rules on one line, no whitespace, no final LF (NDJSON, hashes).
Result<std::string> WriteJSON(const JSON& value);
Result<std::string> WriteJSONCompact(const JSON& value);
// Document envelope (Arch §8.2) around reflected data (§2.6): ToDocument writes ToJSON(type, instance) plus the root
// "FormatVersion" (migrations.CurrentVersion) and "Type" (migrations.Type); FromDocument runs MigrateDocument, removes
// those two root keys and calls FromJSON with ParseError. Every reflected document (CoverageDump, PlayerReport, …)
// is written and read through them, so no TypeInfo describes envelope keys.
JSON ToDocument(const TypeInfo& type, const void* instance, const DocumentMigrations& migrations);
Result<void> FromDocument(const TypeInfo& type, JSON document, void* instance, const DocumentMigrations& migrations,
	std::string_view sourceName, const JSONReadOptions& options = {});
// The document's JSON Schema, which schema.get serves (Arch D39): GenerateJSONSchema(type) (§2.6) plus the required
// root "FormatVersion" (integer, migrations.OldestVersion to CurrentVersion) and "Type" (enum [migrations.Type]), so
// a real file validates against it.
JSON GenerateDocumentSchema(const TypeInfo& type, const DocumentMigrations& migrations);
```

**Parsing.** (1) Size ≤ `MaxBytes`. (2) Pre-scan: skip one BOM, track strings, escapes and RFC 8259's grammar, and fail
on nesting above `MaxDepth` (root = 1), a repeated key in an object (compared unescaped) or an integer literal (no
fraction or exponent) outside −2^63 … 2^64 − 1, which nlohmann would read as a rounded double, with line, column
(1-based, bytes) and pointer; at a syntax error it stops without a finding, so errors come in document order. (3)
`JSON::parse(text, nullptr, false)`; nlohmann ends its input at a NUL byte, so where it accepts a text in which the
pre-scan met a syntax error (`[1]`, a NUL byte, more text), that byte fails as "unexpected byte 0x00". (4) If discarded,
`JSON::sax_parse` with an event-ignoring `json_sax` handler recovers position and reason. nlohmann rejects comments, bad
UTF-8, lone surrogates and overflow (`1e999`).

**Strict reading** (Arch §8.2), with the caller's code (Arch D33: `InvalidArgument` for command params and Lua
arguments, `ParseError` for documents):

| Case | Rule | Example message (Pointer) |
|---|---|---|
| Unknown key | Error with a suggestion from field names and synonyms | `Transform has no field 'Postion'; did you mean 'Translation'?` (`/Postion`) |
| Missing key | Keeps the instance's value (callers start from defaults); `Required` fields fail | `asset.import needs 'Sources'` (`/Sources`) |
| Strings | Valid UTF-8; `Length` counts Unicode code points (JSON Schema semantics); `Unique` list elements | `Tag.Tags[1] has 70 characters; at most 64` |
| Optional | `null` or absent = `std::nullopt` (command params that mean "unchanged") | — |
| Numbers | Float: any number within ±3.4028235e38 (FLT_MAX's shortest float32 text, so the canonical text of ±FLT_MAX reads back) and `Range`, rounded to float32; the bounds are compared as float32 values after the rounding, so every stored value lies within them (a schema states the declared bounds, `KI-2.2-1`). Int/UInt: integer or integral value (`2.0`, JSON Schema 2020-12) in type ∩ `Range`; 64-bit within ±(2^53 − 1) | `RigidBody.Mass must be in 0.001–1000000 kg, not 0` |
| Vectors, colors | Exactly N numbers (booleans for `BVec3`); colors also `"#RRGGBB"` (alpha 1) or `"#RRGGBBAA"` (Color4), any hex case, 0–1 | `Transform.Scale must have 3 elements, not 2` |
| Enum | Exact enumerator name, with a suggestion | `BodyType has no value 'Kinematik'; did you mean 'Kinematic'?` |
| References | `null`, 16 lowercase hex, asset path or `$name` (through resolvers) | `Expected null, a 16-digit lowercase hex handle or a path` |

**Canonical writing** (byte-exact; one function writes every Onyx document):

| Element | Rule |
|---|---|
| Layout | One tab per level; `"Key": value`; members and multi-line elements end with `,` LF except the last; one LF after the root |
| Objects | Keys in ascending UTF-8 byte order (nlohmann's `std::map`); `{}` when empty; otherwise always multi-line |
| Arrays | `[]` when empty; one line `[1, 0.5, "a"]` when every element is a scalar (null, bool, number, string); else multi-line |
| Integers | Decimal, verbatim (`-12`, `18446744073709551615`) |
| Floats | Exactly float32 → the digits of `fmt::format("{}", float)` (shortest round trip); otherwise those of `fmt::format("{}", double)`; both in the double's notation: fixed for decimal exponents −4…15, else exponent form, so a float32 from 1e7 up to 1e16 in magnitude, an integer, is its digits followed by zeros (fmt's float form switches to exponent form at 1e7), and the text of every number reads back as a value that is written as the same text (§4 invariant 2); `-0` → `0`; magnitude `0x15AE43FD` → `{:.9g}`; NaN/Inf → error. Examples: `0.1f` → `0.1`, `1.0f` → `1`, `100000.0f` → `100000`, `1e7f` → `10000000`, `123456792.0f` → `123456790`, `1e16f` → `1e+16`, `1.5e-5f` → `1.5e-05`, `1.0f / 3.0f` → `0.33333334`, `7.038531e-26f` → `7.03853069e-26`, double `0.1 + 0.2` → `0.30000000000000004`, double `1e16` → `1e+16` |
| Strings | UTF-8 verbatim; escapes `\"` `\\` `\b` `\f` `\n` `\r` `\t`, other U+0000–U+001F as `\u00xx` (lowercase); `/`, U+007F and non-ASCII unescaped |

Example (`→` = tab; compact form `{"A":[1,0.5],"B":[{}],"C":"x\ty"}`):
```
{
→"A": [1, 0.5],
→"B": [
→→{}
→],
→"C": "x\ty"
}
```
**The sweep** pushed all 4,278,190,080 finite float32 values through fmt 12.1.0 `{}`, `strtod` and a cast back: only
`0x15AE43FD` and its negative failed (double rounding), hence the `{:.9g}` rule; it is a test (§9). Doubles that are
exactly float32 values (such as `(double)0.1f` in script `Fields`) take the float32 form: byte-stable, not bit-exact.

### 2.6 Reflection: `TypeInfo` (Arch D4, §10.1)

| `FieldKind` | C++ member | JSON | Schema (Arch D39 subset) |
|---|---|---|---|
| `Bool`, `Float` | `bool`, `float` | `true`, number | `{"type":"boolean"}`; `number` + `minimum` (or `exclusiveMinimum` with `MinimumExclusive`)/`maximum` |
| `Int`, `UInt` | `int32_t`, `int64_t`; `uint32_t`, `uint64_t` | integer | `integer` + `minimum`/`maximum` (type ∩ `Range`; 64-bit ±(2^53 − 1)); `exclusiveMinimum` with `MinimumExclusive` |
| `Vec2`/`Vec3`/`Vec4`, `BVec3` | `glm::vec2/3/4`, `glm::bvec3` | `[x, y, z]` | `array`, `items`, `minItems` = `maxItems` = N |
| `Color3`, `Color4` | `glm::vec3/vec4` + `.Color()` | sRGB 0–1 array (D15) | `array` of `number` 0–1; hex form in `description` |
| `String`, `StringList` | `std::string`, `std::vector<std::string>` | `"…"`, `["…"]` | `string` + `minLength`/`maxLength`; `array` of it + `minItems`/`maxItems`, `uniqueItems` |
| `Enum` | `enum class` dense from 0 with a `GetEnumNames<E>()` specialization | name | `{"type":"string","enum":[…]}` |
| `AssetRef`, `AssetRefList` | `AssetHandle`, `std::vector<AssetHandle>`; optional `.AssetType("Mesh")` restricts the type | handle, path or `null` | `{"type":["string","null"]}`; `array` of `string` |
| `EntityRef`, `EntityRefList` | `UUID`, `std::vector<UUID>` | handle, `$name` (batch refs) or `null` | as above |
| `Struct`, `StructList` | reflected aggregate `S`, `std::vector<S>` | object, `[{…}]` | nested object schema (inline); `array` of it |
| `JSONObject`, `JSONValue` | `JSON` (Script `Fields`, command payloads) | object; any | `{"type":"object"}`; `{}` |
| `Optional` | `std::optional<T>` of any kind above except lists, structs and `JSON` | value or `null` | the value's schema with `"null"` added to `type` (and `enum`) |

```cpp
struct FieldInfo // Generic code reaches the member through Offset + Kind (+ ValueSize: Int, UInt, Enum widths)
{
	std::string Name = {}, Documentation = {}; // PascalCase key = Lua property = C++ member; one-sentence doc
	FieldKind Kind = FieldKind::Float;
	FieldKind OptionalKind = FieldKind::Float; // Kind of the wrapped value when Kind is Optional
	std::string Units = {};                    // The unit's short symbol (FieldBuilder::Units below); "" for none
	std::optional<double> Minimum = {}, Maximum = {}; // Inclusive, per component; MinimumExclusive: "> 0" (Arch §10.3)
	bool MinimumExclusive = false, Required = false;  // Required: a missing key is an error (command params)
	std::optional<uint32_t> MinimumLength = {}, MaximumLength = {}; // Code points; per element for StringList
	std::optional<uint32_t> MinimumCount = {}, MaximumCount = {};   // List elements
	bool Unique = false;                       // List elements are distinct
	std::vector<std::string> EnumNames = {};   // Index = enumerator value
	std::vector<std::string> Synonyms = {};    // Did-you-mean only, never accepted
	std::string AssetType = {};                // AssetRef(List): "Mesh", "Material", …; empty = any (checked by Asset)
	const TypeInfo* StructType = nullptr;   // Struct(List)
	size_t Offset = 0, ValueSize = 0;
	// Generated by TypeBuilder::Field<M> from the member type, so generic code never assumes a library's layout:
	// List (every *List kind): GetSize(member), Resize(member, count), GetElement(member, index) → element address,
	// GetConstElement(member, index) → const element address (asserts index < size).
	// Optional: HasValue(member), GetValue(member) → value address or null, Emplace(member) → address of a
	// default-constructed value, Reset(member). Null for kinds without that shape.
	const ListOperations* List = nullptr;
	const OptionalOperations* Optional = nullptr;
};
// TypeInfo: one reflected aggregate (component, asset, settings, command params or result), built once, then immutable
// (thread-safe reads): GetName, GetDocumentation, GetFields (declaration = inspector order), FindField, GetConstraints
// (ConstraintInfo {Rule, Fields, IsValid}), GetDefaultInstance, GetAggregateMemberCount (= GetFields().size()) and the
// type-erased CreateInstance() and CloneInstance(source) (→ ReflectedInstance, a std::unique_ptr<void> whose deleter
// destroys the instance) and CopyInstance(source, destination).
template<typename T>
class TypeBuilder
{
public:
	TypeBuilder& Name(std::string_view name);     // Name rules asserted; also Documentation(text)
	template<typename M>
	FieldBuilder Field(std::string_view name, M T::*member, std::string_view documentation); // Kind from M
	// Cross-field rule checked after reading (FarClip > NearClip). The sentence joins the schema description and every
	// error; the first field gets the JSON Pointer, and Lua write errors name the others and the order to write in.
	TypeBuilder& Constraint(std::string_view rule, std::initializer_list<std::string_view> fields,
		bool (*isValid)(const T&));
};
// FieldBuilder (each returns *this): Units(text) (the short symbol that the design tables give, for example "m", "kg",
// "deg", "s", "lux", "cd", "cd/m²", "EV", "px", "em", "m/s²" or "texels"; docs/Decisions.md, WP 3.4, V-ae),
// Range(min, max) (an infinite bound leaves that side open), MinimumExclusive(), Length(min, max) (code points; per
// element for StringList), Count(min, max), Unique(), Color(), AssetType(name), Synonyms({…}), Required(). Kind, enum
// names and struct types come from the member type; a modifier that does not fit the kind asserts.
template<typename T>
void DescribeType(TypeBuilder<T>& type); // Specialization declared next to T, defined in its .cpp (Arch §10.1)
template<typename E>
std::span<const std::string_view> GetEnumNames(); // One specialization per enum; index = enumerator value
template<typename T>
const TypeInfo& GetTypeInfo();           // First call builds it and asserts completeness
// JSONReadOptions {Code (InvalidArgument; ParseError for documents), PointerPrefix,
// ResolveAssetPath(path, assetType) → Result<AssetHandle>, ResolveEntityReference("$name") → Result<UUID>}
JSON ToJSON(const TypeInfo& type, const void* instance); // Every field, defaults included (Arch §8.2)
Result<void> FromJSON(const TypeInfo& type, const JSON& json, void* instance, const JSONReadOptions& options = {});
std::vector<Error> ValidateJSON(const TypeInfo& type, const JSON& json, const JSONReadOptions& options = {}); // ≤ 32
JSON GenerateJSONSchema(const TypeInfo& type);
std::string MakeDisplayName(std::string_view name, std::string_view units); // "Vertical Field Of View (deg)"
```

- **Completeness.** `Reflection/AggregateMembers.h` counts members by probing brace-initialization with a value
  convertible to anything (Boost.PFR's technique, Onyx-written) on base-less aggregates; repeated offsets or names
  assert and the count must equal the described fields. A type the probe cannot count fails to compile, never silently.
- **Names** match `^[A-Z][A-Za-z0-9]*$`; words split before a capital after a lowercase letter or digit and before an
  acronym's last capital (`UIText` → UI Text). A name that contains a listed acronym in another casing at a word
  boundary (`UuidSeed`, `GpuError`, `IoError`) asserts at registration (Arch D87). The list is `Scripts/Acronyms.json`
  (CodeStyle §1), from which `cmake/OnyxCompilerSettings.cmake` generates `<build>/Generated/Acronyms.inc` at configure
  time (`string(JSON)`, a `CMAKE_CONFIGURE_DEPENDS` entry), so Core's check and lint rule F14 read one list.
- **JSON.** `FromJSON` assigns present keys only and may leave a partly updated instance on error (callers read into a
  temporary); `ValidateJSON` reads into a default instance. Without `ResolveAssetPath`, asset paths fail. `Unique`
  compares string, handle and UUID elements by their values, and struct-list elements as the JSON values they were
  read from, through `Utils::CompareJSON` (`Core/JSONOrder.h`, a public Core API since 3.amend-5, Q-u), an exact total
  order under which two values are equivalent exactly when JSON Schema 2020-12 calls the instances equal (its
  `uniqueItems` equality): `1` repeats `1.0` and `-0` repeats `0`, while `18446744073709551615` and `-1`, or
  `9007199254740993` and `9007199254740992.0`, are distinct (docs/Decisions.md, 2.amend-6, N-a; never nlohmann's own
  `<`, Arch §1).
- **Schema.** Object root, `additionalProperties: false`, `required` only when non-empty, `default` from the default
  instance; keywords of the Arch D39 subset (`type`, `properties`, `required`, `additionalProperties`, `enum`,
  `minimum`, `maximum`, `exclusiveMinimum`, `items`, `minItems`, `maxItems`, `minLength`, `maxLength`, `uniqueItems`,
  `description`, `default`); `description` adds units and what the subset cannot express (cross-field constraints, hex
  colors, reference forms, project-dependent rules such as layer names). No `$ref` or combinators (Auto §2.2); canonical
  output keeps `CommandsHash` stable.

### 2.7 Events, time, profiler, buffers, images, debug draw

| Type | Declarations (abridged) | Contract |
|---|---|---|
| `Profiler` | `Init()`, `BeginScope(const char*)`, `EndScope()`, `EndFrame(frame)` (asserts that no scope is open), `Summarize(frames)`, `GetFrames(count)`; `OX_PROFILE_SCOPE(name)` = `ProfileScope OX_CONCAT(oxProfileScope, __LINE__)(name)`, `OX_PROFILE_FUNCTION()` = scope named `OX_FUNCTION_SIGNATURE` (`__FUNCSIG__` or `__PRETTY_FUNCTION__`) | Profiles the thread that called `Init` (main); other threads' scopes are ignored. Per-frame scope tree, identical siblings aggregated, ≤ 1,024 nodes per frame (excess counted), last 300 frames; `Summarize` gives mean and max ms per scope path (`editor.get_stats`). Steady clock, never feeding simulation, `StateHash` or assertions (Arch §14). Macros are empty without `OX_ENABLE_PROFILING` |
| `Event`, `EventDispatcher`, `Timestep` (Hazel) | `virtual GetEventType()`, `GetName()`, `GetCategoryFlags()` (`EventCategory`, an `enum class` of `OX_BIT` flags Application, Input, Keyboard, Mouse, MouseButton with constexpr `\|` and `&`; `IsInCategory(category)`), `ToString()`; `bool Handled`; `OX_EVENT_CLASS_TYPE`/`_CATEGORY`; `EventDispatcher(event).Dispatch<T>(handler)`; `Timestep(float seconds)`, `GetSeconds()`, `GetMilliseconds()`, implicit `float` | Synchronous on the main thread; a handler `bool OnXxx(XxxEvent& e)` (bound with `OX_BIND_EVENT_FN`) runs on a type match and its result ORs into `Handled`. Deterministic code passes exact timesteps, never clock reads |
| 5.0 events | `WindowClose`, `WindowFocus(bool)`, `WindowResize` (window coordinates), `FramebufferResize` (pixels, swapchain extent), `WindowContentScale(x, y)`, `FileDrop` (UTF-8 absolute paths), `KeyPressed(KeyCode, IsRepeat)`, `KeyReleased`, `KeyTyped` (code point), `MouseButtonPressed/Released(MouseButton)`, `MouseMoved` (framebuffer pixels), `MouseScrolled` (wheel steps) | Each `<Name>Event` lives in `Core/Events/{Window,Key,Mouse}Events.h` |
| `Buffer` | `Buffer()` (empty; not explicit, so a `Buffer` member of an aggregate takes `= {}`, CodeStyle §4), `explicit Buffer(size_t size)` (uninitialized), `static Copy(span)`, `static Copy(std::string_view text)`, `GetBytes()`, `GetSize()`, `GetText()`; members `std::unique_ptr<std::byte[]> m_Data`, `size_t m_Size` | Owning and move-only (Hazel's is a non-owning POD; raw pointers never own, CodeStyle §4); data aligned to ≥ 16; a moved-from buffer is empty |
| `Image` | `Image(width, height, ImageFormat {RGBA8, RGBA16F, RGBA32F})`, `GetBytesPerPixel(format)` (4, 8 or 16), `MaxDimension` (16384), `GetWidth/Height/Format/RowPitch/Pixels()`, `Result<Buffer> EncodePNG() const` | Top row first, tightly packed, ≤ 16384², zero-filled, move-only. PNG: RGBA8 only (asserted), `stbi_write_png_to_func` with stb defaults and no process-global setters (Auto §8 #8); identical pixels give identical bytes |
| `DebugDrawList` | `AddLine(from, to, color, duration = 0, xRay = false)`, `AddBox(center, halfExtents, rotation, …)`, `AddSphere(center, radius, …)`, `Advance(seconds)`, `GetLines/Boxes/Spheres()` (spans of the aggregates `DebugLine`, `DebugBox` and `DebugSphere`, each with a double `RemainingDuration`), `GetDroppedCount()`, `Clear()` | World space, metres, sRGB colors (D15), read by the renderer's `DebugRenderer`; `Advance(s)` subtracts `s` from every remaining duration (accumulated in double) and removes primitives at ≤ 0, so duration 0 = one rendered frame; the runtime calls it at step 1 of the next frame with the previous scaled delta, after that frame rendered (Arch D57), and never `Clear()` during play; NaN input or more than 65,536 primitives are dropped and counted. Main thread |
| `KeyCodes.h` (Arch D30) | `KeyCode`, `MouseButton` (listed in §3.4) and `GetEnumNames` specializations | Pure data: the names are the JSON, Lua and docs names (`Key.Left`); the GLFW mapping lives in `Platform/Window.cpp` |
| `RenderTypes.h` (Arch D30) | `CameraProjection {Perspective, Orthographic}`, `ExposureMode {Manual, Automatic}`, `Tonemapper {None, PBRNeutral, AgX}`, `TextAlignment {Left, Center, Right}`, `QualityPreset {Low, Medium, High, Test}`, each with `GetEnumNames` | Shared by Scene components, `ProjectSettings`, `UserSettings` and the Renderer, which cannot include each other; members named like the type use the qualified type (CodeStyle §1) |
| `ColorSpace.h` | `float SRGBToLinear(float)`, `float LinearToSRGB(float)`, `glm::vec3`/`glm::vec4` overloads (alpha untouched) | The exact piecewise sRGB EOTF/OETF (IEC 61966-2-1) in float; one implementation for the Renderer, glTF import and tests (D15) |
| `CoverageDump.h` | `CoverageDump {Kind (Commands, LuaBindings, ComponentFields, Components; Arch D53), Producer, Project, TestCase, BuildID, Pid, Entries (sorted id → count, zeros included), Asserted (sorted id → count of entries inside passing cases with checks, Arch D78; empty for Commands), UniverseHash}`, reflected (Type `CoverageDump`); `Entries` and `Asserted` are `JSONObject` members (objects of ID → non-negative integer, which `FromDocument` callers check), so no map `FieldKind` exists; `ToDocument`/`FromDocument` (§2.5) add and strip the `FormatVersion`/`Type` envelope and are its only serialization, with `GetCoverageDumpMigrations()` (Type `CoverageDump`, version 1, no steps); `ComputeCoverageUniverseHash(entries)` gives `UniverseHash` (FNV-1a 64 over the IDs in key order joined by `\n`, 16 lowercase hex digits) | The coverage-gate record (Arch §16.5, D101, Testing.md §6.2), produced by Script, `OnyxEditorLib` and `OnyxPlayer` and carried in-band (`script.get_api_coverage`, `PlayerReport.Coverage`); Core writes no file: `Tests/Support`'s `CoverageRecorder` writes and reads dump files through Platform's `FileSystem` (C1) |
| `BuildInfo.h` | `BuildInfo {EngineVersion, BuildID, Configuration (Debug, Release, RelWithDebInfo, Dist), Platform (Linux, Windows, macOS), Architecture (x86-64, arm64), Compiler (ID and major version: `GCC 16`, `Clang 23`, `AppleClang 16`, `MSVC 1938`)}`, `const BuildInfo& GetBuildInfo()` | `EngineVersion`, `BuildID` and `Configuration` compiled from `<build>/Generated/BuildInfo.inc` (Arch D40), `Architecture` and `Compiler` from the compiler's predefined macros, and `Platform` from `Core/BuildInfo<OS>.cpp`, which `ox_filter_platform_sources` compiles only for its OS (Arch D88), since lint L5 allows no OS `#if` in Core; `--version`, `editor.get_status`, reports, manifests and the scenario `Environment` directive (Arch D94, Automation.md §13) |

## 3. Platform

Classes that own OS state (`File`, `AtomicFileWriter`, `DynamicLibrary`, `Process`, `VirtualFileSystem`) hold it as
`struct Implementation; Scope<Implementation> m_Implementation;`, defined in their `.cpp`, so no OS handle type reaches
a public header and WP 2.0's stubs carry no raw handle member, which clang 23 rejects under `-Wall -Wextra -Werror`
(`-Wunused-private-field`). `File`, `AtomicFileWriter`, `DynamicLibrary`, `Process` and `PakFile` keep their default
constructor private, so only their static factory (`OpenRead`, `Create`, `Open`, `Start`, `Open`) creates one; the
factory makes it as `Scope<T>(new T())` or `Ref<PakFile>(new PakFile())`, because `std::make_unique` and
`std::make_shared` cannot reach a private constructor (CodeStyle §4). WP 2.0's stubs (Arch D109) returned
`Unsupported` from every function that returns a `Result` and neutral values from the others until WP 2.4 replaced
them. The rules that every OS shares, and Windows' extended-length path rules, live in OS-independent code, so the Linux
tests prove them for Windows and macOS too: the files `FileSystem.cpp`, `Paths.cpp`, `Process.cpp`, `SecureRandom.cpp`,
`VirtualFileSystem.cpp` and `PakFile.cpp` and the module-private `ASCII`, `ProcessOutput`, `ExtendedLengthPath` and
`VFS/` of `Platform/Internal/` (Arch D28). That code reaches the OS behind module-private interfaces
(`Internal/NativeFileSystem.h`, `NativePaths.h`, and `ProcessPosix.h` for what Linux and macOS do differently); the OS
calls live in `Platform/{Linux,Windows,MacOS}/` and in `Platform/Posix/`, which Linux and macOS share (Arch D88).
Windows code calls the explicit `…W` functions and converts between UTF-8 and UTF-16 in one helper, `Windows/UTF16.h`.

### 3.1 Files and project paths (Arch §8.1)

Paths are UTF-8 strings with `/` on every OS (`C:\x` input becomes `C:/x`). No Platform file builds a
`std::filesystem::path` (WP 2.4): `FileSystem.cpp` holds the rules that every OS shares, and `Posix/FileSystemPosix.cpp`
and `Windows/FileSystemWindows.cpp` make single native calls behind `Internal/NativeFileSystem.h` (POSIX calls; the `…W`
functions on `\\?\` paths, §6), because never following a link needs `lstat`, `O_NOFOLLOW` and reparse tags, timestamps
count nanoseconds from 1970 (`directory_entry::last_write_time` follows a link, so a dangling one fails, and libstdc++'s
`file_clock` is 6,437,664,000 s off the Unix epoch), messages carry the OS's text and Windows retries. The functions
that act on the entry at a path itself (`GetInfo`, `Exists`, `ListDirectory`, `Remove`, `RemoveAll`, `Move`) ignore a
trailing `/`, as `CreateDirectories` does, so `Link/` names the link, and they refuse a path whose last segment is `.`
or `..`, alone or before a trailing `/`, with `InvalidArgument` on every OS, as `rm` refuses it (`Exists` is false):
such a segment names a directory by an alias that the OSes resolve differently, POSIX through a link before it (`Link/.`
is the link's target, `Link/..` the target's parent) and Windows as text (`Link/.` is the link, `Link/..` its parent),
so `RemoveAll` could empty a link's target. A `.` or `..` before the last segment is still resolved by the OS. Never
`setlocale` (Assets A1).

| `ValidateProjectPath` rule | Rejected | Code |
|---|---|---|
| Relative: no leading `/`, drive (`C:`) or `//`; no `.` or `..` segment | `/etc/passwd`, `C:/x`, `Assets/../x` | `PathOutsideProject` |
| Non-empty, ≤ 1,024 bytes, segments ≤ 255 bytes; `/` only; no empty segment or trailing `/`; well-formed UTF-8 without U+0000–U+001F, U+007F or `< > : " \| ? *` | `Assets\A.lua`, `a//b`, `Assets/`, `a:b` | `InvalidArgument` |
| No segment ending in `.` or space; no device names (CON PRN AUX NUL COM1–9 COM¹–³ LPT1–9 LPT¹–³, any case, any extension; Microsoft's "Naming Files, Paths, and Namespaces", updated 2025-04-11) | `nul.txt`, `a.`, `COM¹.txt` | `InvalidArgument` |
| Unique under folding within a `ProjectPathSet` (ASCII, Latin-1 Supplement, Greek U+0391–U+03A9, Cyrillic U+0400–U+042F), every directory of the paths included (decision H-b) | `assets/a.lua` beside `Assets/A.lua`; `textures/B.png` beside `Textures/A.png` | `Conflict` |

The rules apply in the table's order: empty, then root, drive, `.` and `..`, the 1,024 bytes, the characters, the
segments. A drive is a letter and `:` alone or before a separator, so `C:` and `C:/x` are `PathOutsideProject` while
`a:b` is `InvalidArgument` for its `:`; a leading `\` is absolute; a device name matches with spaces before its first
`.` ignored (`nul .txt`), and the superscript digits ¹, ² and ³ (U+00B9, U+00B2, U+00B3) are COM and LPT digits too,
while `COM0`, `LPT0` and `COM⁴` name no device. Folding skips U+00D7 and the unassigned U+03A2 and keeps every
sequence's length. A `ProjectPathSet` also holds each directory of its paths, under its folded form with `/` appended,
in the one spelling that the set allows: `Insert` and `ValidateProjectPath(path, set)` fail with `Conflict` naming both
spellings, of the path or of its directory, a file and a directory that differ only in case included, while a path
spelled exactly like a directory of the set passes (whether a path may also be a directory is the caller's to decide:
`PakFile::Open`, `MountMemory` and `PakWriter` refuse it); `Contains` stays exact for inserted paths, and
`FindEquivalent` returns the set's spelling of the path itself (a path or a directory of one), else that of the longest
directory of the path that the set holds when it is spelled otherwise there, and `nullopt` for a path that fails
`ValidateProjectPath`. Messages quote a path with its control characters and ill-formed bytes as `\xNN`, cut at 4,096
bytes.

```cpp
// Thread-safe free functions that never throw; errors name the path, and IOError carries the OS message
namespace FileSystem {
	// A file larger than maxSize fails with ParseError, naming both sizes, before anything is allocated
	Result<Buffer> ReadFile(std::string_view path, uint64_t maxSize = UINT64_MAX);
	// FilePermissions {Default, OwnerOnly}: OwnerOnly = mode 0600 / owner-only DACL (.onyx/EditorSession.json, Arch §12.2)
	Result<void> WriteFileAtomic(std::string_view path, std::span<const std::byte> data,
		FilePermissions permissions = FilePermissions::Default);
	// DirectoryEntry {Path (relative), Type (FileType: File, Directory, Symlink, Other), Size, ModificationTime
	// (int64_t nanoseconds since 1970-01-01 UTC at the file system's resolution, so Assets.md §6's 2 s racy-clean rule
	// holds on every OS)}; GetInfo(path) returns FileInfo {Type, Size, ModificationTime}
	Result<std::vector<DirectoryEntry>> ListDirectory(std::string_view path, bool recursive); // Sorted by Path bytes
	// Also GetInfo and Exists (never follow symlinks), CreateDirectories, Remove (NotFound when nothing is there),
	// RemoveAll (never follows symlinks; nothing at the path succeeds), Move, Copy (one regular file, atomically as
	// WriteFileAtomic, with the given permissions), MakeAbsolute (CLI arguments only; data lookup never uses the CWD).
	// GetInfo, Exists, ListDirectory, Remove, RemoveAll and Move ignore a trailing '/' ("Link/" is the link) and refuse
	// a last segment "." or ".." with InvalidArgument on every OS; a recursive listing opens each subdirectory relative
	// to its open parent (openat with O_NOFOLLOW; by its path on Windows, KI-2.4-6). Remove, RemoveAll and Move also
	// refuse a file-system root, a drive's working directory and every Windows device path with InvalidArgument, by
	// the text rules of every OS at once, and outside Dist every call that changes the tree passes the test write guard
	// first (below; Testing.md §2.3)
}
// FilePermissions {Default (0644), OwnerOnly (0600 / owner-only DACL), Executable (0755; no-op on Windows)}.
// Move and RemoveAll retry Windows sharing, access and lock violations like atomic writes (20 × 50 ms), then IOError.
class AtomicFileWriter; // Create(path, permissions), Write(span), Close(), Commit(); Close flushes and releases the
                        // file, keeping the temp file for Commit; destroyed before the rename → temp removed
class File;             // OpenRead(path) → Result<Scope<File>>; ReadAt(offset, span) is thread-safe (pread, OVERLAPPED)
class ProjectPathSet;   // Case-folded index of paths and their directories; Insert(path): Conflict naming spellings
// ProjectPathSet::FindEquivalent(path): the set's spelling of path (a path or a directory of one; itself when alike),
// else of the longest directory of path that the set holds, when spelled otherwise, else nullopt (also for an invalid
// path); Contains is exact for inserted paths
Result<void> ValidateProjectPath(std::string_view path); // Overload (path, const ProjectPathSet&) adds collisions
// Pure '/' string helpers: JoinPath, GetParentPath, GetFileName, GetExtension, GetStem
```

**Atomic writes** create `.<name>.<pid>-<counter>.tmp` beside the target (dot-prefixed, so scanners skip it), flush,
rename and make the rename durable; a failure before the rename removes the temp file and leaves the old file untouched.
Bytes are written as given (LF). A test-only fault hook, `Detail::SetAtomicWriteFaultHook(bool (*)(AtomicWriteStep))`,
declared only without `OX_DIST`, runs before each step (`Create`, `Write`, `Flush`, `Replace`, `SyncDirectory`) of every
atomic write (`WriteFileAtomic`, `AtomicFileWriter`, `Copy`): returning true fails the step with `IOError`, and a helper
child may `_Exit` inside it. Its `Write` step runs before every `AtomicFileWriter::Write`, once for `WriteFileAtomic`
and before each 1 MiB block of `Copy`, which copies the size its source had when it was opened and fails with `IOError`
if the source shrinks. `AtomicFileWriter::Close` runs the `Flush` step and closes the temporary file, which stays for
`Commit`; a `Commit` after `Close` runs only the `Replace` and `SyncDirectory` steps, so a caller that stages many files
before it commits them holds one open at a time (`AssetCooker`, Assets.md §3.1). A `Close` that fails, with the `Flush`
step's error or with an earlier `Write`'s, which it returns, removes the temporary file at once, and a writer destroyed
before its rename removes it whether or not it was closed (docs/Decisions.md, 3.amend-5, Q-f). A temporary name carries
at most 200 bytes of the target's name, cut at a UTF-8 boundary, and a taken one (a stale file of an earlier process
with the same ID) moves on to the next counter, at most 100 times. When only making the rename durable fails
(`SyncDirectory`), the target already holds the new bytes and the error is returned. A reader that holds the old file
open keeps reading the old bytes, on Windows too (decision H-a), where every Onyx reader shares deletion.

| Step | Linux, macOS | Windows |
|---|---|---|
| Create | `open(O_CREAT \| O_EXCL \| O_WRONLY \| O_CLOEXEC)`, mode 0644, 0600 or 0755 less the umask | `CreateFileW(CREATE_NEW)`, shared for reading only; owner-only DACL for `OwnerOnly` |
| Flush | `fsync` (on macOS not `F_FULLFSYNC`: the contract covers process and OS crashes, not power loss) | `FlushFileBuffers` |
| Replace, make durable | `rename`, then `fsync` of the directory (`EINVAL`, `ENOTSUP` ignored) | `SetFileInformationByHandle(FileRenameInfoEx)` with `FILE_RENAME_FLAG_REPLACE_IF_EXISTS \| FILE_RENAME_FLAG_POSIX_SEMANTICS` on the temporary file (for `Move`, the source file or file link) opened with `DELETE` access, `FILE_FLAG_OPEN_REPARSE_POINT` (a link itself is renamed) and `FILE_FLAG_WRITE_THROUGH`, which replaces a target that readers hold open with `FILE_SHARE_DELETE` and makes the rename durable: a write-through request "also causes NTFS to flush any metadata changes, such as a time stamp update or a rename operation" (CreateFileW, "Caching Behavior"); only when that call refuses POSIX semantics (`ERROR_INVALID_PARAMETER`, `ERROR_NOT_SUPPORTED` or `ERROR_INVALID_FUNCTION`, as a volume without them such as FAT32, its driver or the OS does; the one refusal set of decision K-a, which refines H-a's, while any other error is returned) does it fall back to `MoveFileExW(REPLACE_EXISTING \| WRITE_THROUGH)`, with retries of its own, which cannot replace a target that another handle holds open (`KI-2.4-4`); a directory or directory link moves with `MoveFileExW(WRITE_THROUGH)` to an absent target; up to 20 retries 50 ms apart on sharing, access or lock violations (indexers, antivirus) |

**Errors, links and removal** (WP 2.4). `NotFound` means that nothing is at the path (for a removal only `ENOENT` and,
on Windows, the not-found errors, so a failed `rmdir` is never taken for "already gone"); writes and OS refusals are
`IOError`, a path holding U+0000 and `MakeAbsolute("")` `InvalidArgument`. The empty path is `NotFound` for reads and
`IOError` for writes, `RemoveAll("")` succeeds and `Exists("")` is false. `CreateDirectories` accepts an existing link
to a directory, as `mkdir -p` does, and makes directories with mode 0755 less the umask. `ListDirectory` follows a link
that is the listed path itself, never one inside, and skips entries that vanish meanwhile. A recursive listing walks
depth first and holds open every directory from the listed one down to the current one
(`NativeFileSystem::OpenDirectory`, `OpenSubdirectory`, `ReadOpenedDirectory`): POSIX opens each subdirectory relative
to its open parent (`openat(O_DIRECTORY | O_NOFOLLOW)`), so no directory that another process swaps for a link is listed
through, before or after the listing entered it; Win32 opens nothing relative to a handle, so Windows opens each
subdirectory by its path with `FILE_FLAG_OPEN_REPARSE_POINT`, which guards only the subdirectory's own name, and a
directory above it that is swapped for a link after the listing entered it is followed (`KI-2.4-6`). A subdirectory that
is gone, or has become anything but a directory, when the listing reaches it is skipped. `RemoveAll` walks the tree
through open directories (`NativeFileSystem::RemoveTree`): POSIX opens each with `openat(O_DIRECTORY | O_NOFOLLOW)`,
lists it once with `fstatat(AT_SYMLINK_NOFOLLOW)` and removes its entries with `unlinkat`; Windows holds each directory
open without `FILE_SHARE_DELETE`, enumerates it with `GetFileInformationByHandleEx(FileFullDirectoryInfo)` and deletes
each entry by handle (`FILE_FLAG_OPEN_REPARSE_POINT`, after clearing `FILE_ATTRIBUTE_READONLY`), retrying
`ERROR_DIR_NOT_EMPTY` of delete-pending entries too. A link is thus removed and never followed, also one that replaces a
directory during the removal. The test-only hook `NativeFileSystem::SetTreeWalkHook` (module-private, absent in Dist)
runs after `RemoveTree` or a recursive `ListDirectory` has listed a directory and before the work below it. `Remove`
calls `unlink` or `rmdir` after `lstat` on POSIX; on Windows it opens its one entry itself, with
`FILE_FLAG_OPEN_REPARSE_POINT` and with `FILE_WRITE_ATTRIBUTES` only for a read-only entry, whose attribute it clears,
and deletes it by handle as `RemoveAll` deletes, without retries. Windows deletes with POSIX semantics (decision K-a,
`3.amend-2`), as it renames (decision H-a): `SetFileInformationByHandle(FileDispositionInfoEx)` with
`FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS` takes the entry's name out of its directory when
the deleting handle closes, while readers that share deletion, as every Onyx reader does, keep reading the file until
they close it, so, as after `unlink`, a new file can take the name at once and the directory can be removed. Only when
that call refuses POSIX semantics (`ERROR_INVALID_PARAMETER`, `ERROR_NOT_SUPPORTED` or `ERROR_INVALID_FUNCTION`: FAT32,
for example; the renames share this refusal set) does it fall back to `FileDispositionInfo`, with the same retries (none
for `Remove`), which leaves a file that a reader holds open delete-pending until the reader closes it, so its name stays
taken and its directory cannot be removed meanwhile (`KI-2.4-4`); any other error is returned. FIFOs and devices are
refused without blocking (`O_NONBLOCK`); `File::OpenRead` and `ReadFile` follow links, and only `Copy` refuses a link
at its source.

**Roots and the test write guard** (docs/Decisions.md, 2.amend-4, I-a and I-b). `Remove`, `RemoveAll` and `Move` (both
of its paths) refuse three kinds of path with `InvalidArgument` before any OS call changes anything (a relative path is
first made absolute, which reads the working directory, and an error of that read is returned): such a path names no
entry of its own, or can name a whole volume or share, so removing or renaming it could take one. The text rules of
every OS apply at once, so the Linux tests prove the Windows forms (`NativeFileSystem::GetRootForm`, pure, in
`FileSystem.cpp`): `/` and `\` both separate, and `.` and `..` resolve as text and never above the root.
- The root of a file system ("it names the root of a file system, never an entry of its own"): `/` in every spelling
  (`//`, `///`, `/.`, `/..`, `/x/..`, `\`; on Windows the current drive's root), the drive roots (`C:/`, `c:\`,
  `C:/x/..`), the share roots (`//server/share`, `//server`, `\\server\share\`) and an extended-length path that ends at
  the root of the drive, share or volume that its first segment names (`\\?\C:\`, `\\?\C:`, `//?/c:/`,
  `\\?\UNC\server\share\`, `\\?\Volume{...}\`); entries below such a root (`\\?\C:\x`) stay allowed.
- A drive without a separator whose last segment is empty, `.` or `..` (`C:`, `C:.`, `C:x/..`), which names that
  drive's working directory or a directory above it ("name the directory itself").
- Every path in the Windows device or NT namespace ("it lies in the Windows device or NT namespace"): every path that
  starts with `\\.\` or `\??\` (either separator), roots and entries below them alike, and every `\\?\` path whose first
  segment is no drive, no `Volume{...}` and no `UNC` (`\\?\GLOBALROOT\...`, `\\?\Global\...`). Win32 and the NT object
  manager let such paths name a volume or share by forms that the text rules do not model: `\\.\C:\ ` is `C:\` once
  Win32 trims the space, `\\.\X:\..\UNC\server\share` is a share, and so are `\\?\GLOBALROOT\Device\Mup\server\share\`
  and `\\?\GLOBALROOT\??\UNC\server\share\`.

`RefuseRoot` then checks the absolute form that the OS call resolves (`getcwd`; `GetFullPathNameW` for a rootless
Windows path, which also trims trailing dots and spaces and makes a device name a device path, `NUL` becoming
`\\.\NUL`), so a relative path with enough `../` is refused as well. A rootless drive path that names the drive's
working directory only once Windows trims it (`C: `) is refused only when that directory is a root. A path whose last
segment is `.` or `..` meets the refusal above first, so there the root refusal is a second layer; the functions that
only read still accept all these paths.

In every build but Dist, each function that changes the tree also passes the test write guard before its OS call
(Testing.md §2.3, `Platform/TestWriteGuard.h`): while `ONYX_TEST_WRITE_ROOTS` names a directory, `WriteFileAtomic`,
`Copy` (its target), `CreateDirectories` (each level before its `mkdir`), `Remove`, `RemoveAll`, `Move` (both paths),
`AtomicFileWriter`'s `Create` and `Commit`, Core's log-file hook `Detail::OpenFileForAppend` and `Termination::Install`
check that the path, resolved as the OS call will resolve it, lies inside that directory, and a change outside it logs
one Critical line, flushes the log and calls `std::abort()` before it happens. `RemoveAll` checks the entry that it
removes, since its walk follows no link. Unset or empty, the variable confines nothing; CTest and TestMain set it for
tests, whose children inherit it, so outside tests the editor, players and tools run unconfined.

### 3.2 VFS and pak (Arch §8.1, Assets §6.1)

```cpp
// Read-only virtual paths "<Root>/<project path>" (roots Assets, Builtin, Engine). Directory, pak and memory mounts
// behave identically: exact-case lookups, sorted listings, same errors. Mount and Unmount on the main thread with no
// reader active; every read is thread-safe (miniaudio streams through the VFS bridge, Arch §6).
class VirtualFileSystem
{
public:
	Result<void> MountDirectory(std::string_view root, std::string_view directory); // Conflict if root is mounted
	Result<void> MountPak(std::string_view root, Ref<const PakFile> pak, std::string_view prefix);
	Result<void> MountMemory(std::string_view root, std::map<std::string, Buffer> files); // Builtin/, tests
	bool Exists(std::string_view path) const;                                      // Also Unmount(root)
	Result<Buffer> ReadFile(std::string_view path, uint64_t maxSize = UINT64_MAX) const;
	Result<Scope<VFSFile>> OpenFile(std::string_view path) const;                  // Random access: ReadAt, GetSize
	Result<std::vector<VFSEntry>> List(std::string_view directory, bool recursive) const; // {Path, IsDirectory, Size}
	// GetModificationTime(path): directory mounts only (hot-reload polling), Unsupported elsewhere
};
// VFSFile is abstract (virtual ReadAt(offset, span) and GetSize()); OpenFile and PakFile::OpenStream return its
// implementations
class PakFile // Immutable after Open, which validates header and TOC; positional reads are thread-safe
{
public:
	// static constexpr format constants (table below): Magic, FormatVersion (1), HeaderSize (64), TocEntrySize (32),
	// DataAlignment (16)
	static Result<Ref<PakFile>> Open(std::string_view path);
	std::span<const PakEntry> GetEntries() const;        // PakEntry {Path, Offset, Size, CRC32}, sorted by Path bytes
	const PakEntry* Find(std::string_view path) const;   // Binary search, exact bytes
	Result<Buffer> Read(const PakEntry& entry) const;    // CRC checked on every read
	Result<Scope<VFSFile>> OpenStream(const PakEntry& entry) const; // CRC checked once, then random access
	Result<void> VerifyAll() const;                      // Every CRC and every padding byte
};
// OnyxTools/Pak/PakWriter.h: AddFile(path, Buffer) (validated; Conflict for a duplicate, a case collision or a file
// that is also a directory, InvalidArgument beyond 2^32 − 1 entries or 4 GiB of path bytes; a failed call leaves the
// writer unchanged), Write(outputPath) const (through AtomicFileWriter), GetFileCount()
```

Directory mounts resolve each segment against a cached listing revalidated by the directory's modification time, so
`assets/a.lua` is `NotFound` on every OS (with a hint) and symlinks are refused (`PathOutsideProject`).

**VFS details** (WP 2.4). A cached listing is trusted only when it began at least `SettleTime` (2 s, Assets.md §6's
racy-clean value) after the directory's modification time, since a change within one tick of a coarse file-system clock
keeps that time; otherwise the directory is listed again. The time of a listing comes from `std::chrono::system_clock`:
it decides only whether a cached listing is reused, never what a lookup returns, and no simulation reads it (Arch §14);
the case on it sets the directory's time an hour into the past or the future, so it reads no clock. A directory mount
lists only regular files and directories whose virtual paths pass `ValidateProjectPath`; a lookup through a link is
`PathOutsideProject`, and devices, sockets and pipes are `NotFound`. It opens a file without following a link at its own
name (`OpenForReading` with `O_NOFOLLOW`; `FILE_FLAG_OPEN_REPARSE_POINT`), so a file that another process replaces with
a link after the lookup is `PathOutsideProject`, while a directory on the path that is swapped for a link between the
lookup and the open is still followed (`KI-2.4-6`). `List` reads a fresh listing, whose sizes the cache does not hold.
`MountDirectory` of a link is `PathOutsideProject` and of something that is no directory `NotFound`, passes on the other
errors of `FileSystem::GetInfo` (`InvalidArgument` for a directory whose last segment is `.` or `..`, §3.1), and a
relative directory asserts; `MountPak` and `MountMemory` validate each `<root>/<path>` (`InvalidArgument` beyond 1,024
bytes), and `MountMemory` refuses a file that is also a directory (`Conflict`). Reading a directory, and listing a file,
is `NotFound`; `Exists(root)` is true; an unknown root is `NotFound` with a hint naming the mounted roots; case hints
come from `ProjectPathSet::FindEquivalent` and name only a whole path that the lookup folds equal to (a pak or memory
mount drops the colliding directory that it reports for a deeper path, decision H-b), so they read the same on every
mount kind. `GetModificationTime` also answers for directories, and pak and memory mounts return `Unsupported` without
checking the path.

Pak format v1, little-endian, data from offset 64, zero padding, no timestamps:

| Header (64 bytes) | Content | | TOC entry (32 bytes), then the path table | Content |
|---|---|---|---|---|
| 0 `char[8]` | `"OXPAK\0\0\0"` | | 0 `u64 Offset` | 16-byte aligned, ≥ previous entry's end |
| 8 `u32 FormatVersion`, 12 `u32 EntryCount` | 1 (higher → `VersionTooNew`); entries in path byte order | | 8 `u64 Size` | `Offset + Size ≤ TocOffset` |
| 16 `u64 TocOffset`, 24 `u64 TocSize` | TOC is last: `TocOffset + TocSize = FileSize` | | 16 `u32 CRC32` | CRC-32 of the data |
| 32 `u32 TocCRC32`, 36 `u32` 0 | CRC-32 of the TOC and path table | | 20 `u32 PathOffset`, 24 `u32 PathLength` | UTF-8 in the path table, no terminator |
| 40 `u64 FileSize`, 48 `u8[12]` 0, 60 `u32 HeaderCRC32` | truncation check; CRC-32 of bytes 0–59 | | 28 `u32` | 0 |

`Open` fails with `ParseError` on bad magic or CRCs, a size mismatch, a `FormatVersion` of 0, nonzero reserved bytes
(header bytes 36–39 and 48–59, entry bytes 28–31), unsorted or duplicate paths, invalid project paths, case collisions
(of directories too), a file that is also another entry's directory, and overlapping, misaligned or out-of-range
entries (checked arithmetic). It checks the version before the header CRC, so a newer layout reads as `VersionTooNew`.
`VerifyAll` reads the header again; `Read` and `OpenStream` assert by address that an entry is the pak's own. Where the
format leaves room (WP 2.4), `PakWriter` stores the paths contiguously in entry order and puts the TOC at the next
16-byte boundary after the last entry's data (an empty pak is the header with its TOC at 64); the reader accepts any
TOC offset at or after the last entry's end, checks only that each path lies inside the path table and lets zero-size
entries share an offset, and `VerifyAll` checks that every gap, the one before the TOC included, is zero.

### 3.3 Directories, CSPRNG, libraries, processes

| Declarations (abridged) | Contract |
|---|---|
| `Paths::GetExecutablePath()`, `GetExecutableDirectory()` → `Result<std::string>`; `ReadEnvironmentVariable(name)` → `std::optional<std::string>` (`Process.h`) | Absolute, symlinks resolved, never from the CWD (Assets §6.1); environment values are UTF-8 on every OS, and a name that cannot exist (empty, or holding `=` or U+0000) reads as `nullopt`. Never named `GetEnvironmentVariable`: `<windows.h>` defines that name as a macro (A/W), which is active in every Windows Platform TU and in every RHI TU that includes `vulkan.h` (NVRHI's PUBLIC `VK_USE_PLATFORM_WIN32_KHR`), so the declaration would be renamed (Arch D62, lint L9) |
| `WriteEnvironmentVariable(name, std::optional<std::string_view> value)` → `Result<void>`; `uint32_t GetCurrentProcessID()` (both `Process.h`) | Sets `name` (non-empty, without `=` or U+0000; asserted) to `value` in this process's environment, or removes it for `nullopt`, so children started later inherit it; main thread, before other threads start (the environment is process-wide and unsynchronized). A value holding U+0000 (on Windows also a name or value that is not well-formed UTF-8) is `InvalidArgument`, and a change that the C library or the OS refuses is `IOError`; Windows writes `_wputenv_s` and then `SetEnvironmentVariableW`, so an empty value stays set for children. TestMain gives each doctest process its own `ONYX_SETTINGS_DIR`, `TestOutput/Settings/<pid>`, through it (Testing.md §2.3). Never named `SetEnvironmentVariable`, a Win32 A/W macro (Arch D62). The process ID fills `CoverageDump` and session-file `Pid` fields and per-process `TestOutput` names (`Settings/<pid>`, `TempDirectory`) |
| `Paths::GetUserConfigDirectory(applicationName)`, `Paths::DisableUserConfig()`, `Paths::SettingsDirectoryVariable` (`"ONYX_SETTINGS_DIR"`) | `<base>/<applicationName>`, with `<base>` = `ONYX_SETTINGS_DIR` (absolute) if set, else the OS config directory (§6); `applicationName` is `Onyx` for the editor and tools and the sanitized game name for OnyxPlayer (Arch D38); not created. A relative `ONYX_SETTINGS_DIR` fails with `InvalidArgument`, an empty one too, so tests never fall back to the user's directory, and a missing OS config directory with `NotFound` (a relative `XDG_CONFIG_HOME` is ignored, as the XDG specification says, and a missing or relative `HOME` is `NotFound`); `applicationName` must be one valid path segment (asserted); after `DisableUserConfig` (headless modes, Arch §8.1) it returns `Unsupported` |
| `SecureRandom::Fill(span)` → `Result<void>`, `SecureRandom::GenerateRandomState()` → `Result<RandomState>` | OS CSPRNG, thread-safe, never a PRNG fallback (a failure is `IOError`); states are redrawn if all zero |
| `DynamicLibrary::Open(nameOrPath, LibrarySearch {ExactPath, System})`, `void* GetSymbol(name)`, destructor | `System` = System32 only on Windows (RHI §7); `ExactPath` takes an absolute path and `System` a bare name (both asserted), and Windows loads an `ExactPath` with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR \| LOAD_LIBRARY_SEARCH_DEFAULT_DIRS` under `SetThreadErrorMode(SEM_FAILCRITICALERRORS)`; `GetSymbol` returns nullptr when absent, and callers cast the address to the symbol's type; the destructor unloads |
| `bool IsProcessAlive(uint32_t pid)` (`Process.h`) | `kill(pid, 0)` (`EPERM` = alive; false for 0 and for pids above `INT_MAX`); Windows `OpenProcess` + `STILL_ACTIVE`, confirmed with a zero wait, and `ERROR_ACCESS_DENIED` counts as alive. Session-file liveness (Automation.md §10.3) |
| `std::string GetMathLibraryVersion()` (`Process.h`) | The C math library the process runs on, the last part of a recorded hash's environment (Arch D94): Linux `glibc <gnu_get_libc_version()>` (Platform's Linux code needs glibc 2.34 and Arch §1's floor is 2.39, so no other libc applies), macOS `macOS <kern.osproductversion>` (libSystem ships with the OS; `macOS unknown` when the `sysctl` fails), Windows `UCRT <Windows SDK version>` (with `/MT[d]`, Arch D20, the math functions come from the static UCRT, `libucrt.lib`, of the Windows SDK the build used, not from the compiler: `Onyx/CMakeLists.txt` defines `OX_WINDOWS_SDK_VERSION` from the `UCRTVersion` that `vcvarsall.bat` sets, and configure fails outside a Visual Studio developer environment and, naming the value, when `UCRTVersion` is no version number such as `10.0.22621.0`) |
| `Console::DetachIfSoleOwner()`, `Console::AttachToParent()` (`Console.h`) | Windows: `FreeConsole` when the process is its console's only one (the GUI editor launched from Explorer, Auto §5). `AttachToParent` first checks stdin, stdout and stderr: a stream is absent when `GetStdHandle` returns null or `INVALID_HANDLE_VALUE` or `GetFileType` returns `FILE_TYPE_UNKNOWN`. Only if one is absent does it call `AttachConsole(ATTACH_PARENT_PROCESS)` and reopen exactly the absent streams on `CONIN$`/`CONOUT$`; a redirected handle (a pipe from the exporter's `--version --json` probe or `player.run`, a file) is never touched, so a `WIN32_EXECUTABLE` player prints `--version`, `--help` and usage to a parent console and still to pipes. `ERROR_ACCESS_DENIED` from `AttachConsole` (a console exists already) still reopens the absent streams, and a reopen updates the C stream, its descriptor (0, 1 or 2) and the Win32 handle. No-ops elsewhere |
| `Termination::Install(std::vector<std::string> filesToRemove, int exitCode)` → `Result<void>` (`Termination.h`) | SIGINT, SIGTERM and SIGHUP (POSIX) or console control events (Windows) remove the given files (async-signal-safe `unlink`, precomputed paths) and exit with `exitCode` at once; no other shutdown work (Claude Code escalates after 100 + 400 ms, Auto §2.2). The editor passes its session file. `IOError` when the handlers cannot be installed. Before anything is installed the files are checked one after another: on Windows each is first converted, and one that is empty, not well-formed UTF-8 or holds U+0000 is `InvalidArgument`; then, outside Dist, while `ONYX_TEST_WRITE_ROOTS` names a directory, a file that the test write guard does not find inside it, or cannot resolve (an empty one on POSIX), ends the process (§3.1). A later call replaces the files and the code. POSIX takes over SIGINT, SIGTERM and SIGHUP also when one was inherited as ignored and keeps every installed state until exit; Windows also calls `SetConsoleCtrlHandler(nullptr, FALSE)`, since a process started with `CREATE_NEW_PROCESS_GROUP` ignores Ctrl+C until it says otherwise, and ends the process with `TerminateProcess`, so no DLL detach or CRT shutdown runs |
| `ShowErrorDialog(std::string_view title, std::string_view message)` (`ErrorDialog.h`) | Modal native message box for startup failures before a device exists (Arch §15): `MessageBoxW` on Windows, `CFUserNotificationDisplayAlert` on macOS, nothing on Linux (stderr and the log carry it); main thread; returns when dismissed. Ill-formed UTF-8 shows a fixed notice on Windows and is decoded as Latin-1 on macOS |

```cpp
// ProcessSpecification {Executable (absolute, no PATH search), Arguments (verbatim; CommandLineToArgvW quoting on
// Windows), WorkingDirectory (absolute; empty runs the child in this process's working directory), Environment
// ({Name, Value or unset} over the parent's), MaxOutputBytes (64 MiB per stream, of the output buffered and not yet
// taken)}; ProcessExit {Kind (Exited, Signaled, TimedOut, Killed), Code}. Only the 3 pipes are inherited.
class Process
{
public:
	static Result<Scope<Process>> Start(const ProcessSpecification& specification); // IOError only if not created
	~Process();                                               // Kills the tree unless the child is reaped; reaps
	Result<void> WriteStdin(std::span<const std::byte> data); // Drains output while writing; also CloseStdin()
	bool Pump(uint32_t timeoutMs);                            // Moves output; true once exited, pipes ended, reaped
	std::optional<std::string> TakeStdoutLine();              // NDJSON clients; also TakeStdout, TakeStderr, Kill
	std::optional<ProcessExit> GetExit() const;               // A child's exit code is data, never an Error
	uint32_t GetPid() const;                                  // The child's process ID
	bool IsOutputTruncated() const;                           // A stream exceeded MaxOutputBytes
};
// ProcessResult {Exit, Stdout, Stderr, OutputTruncated}; timeoutMs 0 = none
Result<ProcessResult> RunProcess(const ProcessSpecification& specification, uint32_t timeoutMs);
```

**Processes** (WP 2.4). `Pump` learns of the child's exit as soon as it sees it (`waitid` with `WNOWAIT` on POSIX, so
the unreaped child keeps its pid and process group reserved; the process handle on Windows) and reaps the child only
once both pipes have ended; `GetExit` has the exit only from then on, as `Pump`'s true does, so a caller that waits for
the exit loses no output that a descendant still writes. Windows reaps nothing: there the child counts as reaped once
its exit has been seen and both pipes have closed, which `Pump`, or a `WriteStdin` that sees the end, observes. `Kill`
and the destructor act until the child is reaped: `Kill` sends `SIGKILL` to the group and to the child
(`TerminateJobObject` with exit code 1 on Windows) also after the child's own exit, so descendants that hold the pipes
end too, and the next `Pump` reads and closes a killed child's pipes and reaps it; an exit that an earlier `Pump` or
`WriteStdin` had seen keeps its kind, and one seen after `Kill` is `Killed`. Once the child is reaped, `Kill` and the
POSIX destructor signal nothing, since its pid and group ID may belong to other processes, so a descendant that stayed
in the group without holding the pipes outlives the `Process`, while the Windows destructor still ends what is left of
the tree by closing the job (`KI-2.4-2`). `Killed` and `TimedOut` report code 0. `Start` restores the default action of
an inherited ignored `SIGCHLD` (or clears `SA_NOCLDWAIT`), process-wide, keeping an installed handler, so children wait
to be reaped and `Pump` never loses an exit; a NUL byte in a specification is `IOError`, and an absolute
`WorkingDirectory` and valid environment names are asserted. POSIX children start with every signal at its default
action and an empty signal mask, the pipe ends moved to descriptors 3 and above and every other descriptor closed
(`posix_spawn_file_actions_addclosefrom_np` on Linux, `POSIX_SPAWN_CLOEXEC_DEFAULT` on macOS); writes to a pipe whose
reader has gone avoid `SIGPIPE` (Linux blocks and consumes it, macOS sets `F_SETNOSIGPIPE`). Windows children start
suspended until they are in the job, with `CREATE_NEW_PROCESS_GROUP`, `CREATE_NO_WINDOW` only when this process has no
console, an environment block sorted by name without case and uniquely named overlapped pipes. On POSIX a descendant
that leaves the child's process group outlives `Kill` and the destructor (`KI-2.4-2`).

### 3.4 Window, input, key codes (RHI §6, Auto §4.1, Arch §5)

```cpp
// WindowSpecification {Title, Width = 1600, Height = 900 (logical pixels = the client size in screen coordinates,
// Arch D89), Resizable, Fullscreen (borderless), Visible, Platform (Auto, Null for tests, X11, Wayland, Win32, Cocoa),
// VulkanGetInstanceProcAddr (RHI D3)}. Auto on Linux (Arch D80): X11 whenever DISPLAY is set (XWayland included), else
// Wayland when built and WAYLAND_DISPLAY is set, else X11 (Unsupported without a display); it is passed explicitly as
// glfwInitHint(GLFW_PLATFORM, …), so GLFW's XDG_SESSION_TYPE preference for Wayland never applies. The environment
// variable ONYX_WINDOW_PLATFORM (Auto, X11, Wayland, Win32, Cocoa, Null; Arch §3.2) replaces Auto, so tests run a
// windowed player on GLFW Null; an unknown value is a startup error naming the accepted values.
// Declared once here and reused by RHI's VulkanLoader (RHI sits above Platform, Arch §4); no Vulkan type is named:
using VulkanVoidFunction = void (*)();
using VulkanGetInstanceProcAddr = VulkanVoidFunction (*)(void* instance, const char* name);
// The one OS window (GLFW 3.5.1, GLFW_NO_API), main thread only except PostEmptyEvent. Create runs glfwInitHint(
// GLFW_PLATFORM), glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE), glfwInitVulkanLoader, glfwInit once (Assets
// §6.1, RHI §6); window hints GLFW_SCALE_TO_MONITOR, GLFW_SCALE_FRAMEBUFFER.
class Window
{
public:
	static Result<Scope<Window>> Create(const WindowSpecification& specification); // No display → Unsupported
	void SetEventCallback(const std::function<void(Event&)>& callback);
	void PollEvents();                     // Dispatches through the callback; also WaitEvents(timeoutSeconds)
	// Vetoable close: a WindowCloseEvent marked Handled keeps the window open (the editor's unsaved-changes dialog);
	// ShouldClose() reports only unhandled close requests, which Application turns into Close(0).
	static void PostEmptyEvent();          // Any thread (automation arrivals, Auto §5)
	glm::uvec2 GetFramebufferSize() const; // Pixels, 0 × 0 while minimized; also GetWindowSize, GetContentScale,
	float GetPixelRatio() const;           // max(content scale x, framebuffer width / window width) (Arch D89)
	void SetCursorMode(CursorMode mode);   // ShouldClose, SetTitle, SetFullscreen; Normal/Hidden/Captured/Disabled
	// RHI glue with opaque handles (VkInstance, VkPhysicalDevice as void*; VkSurfaceKHR as uint64_t, RHI-owned):
	// GetRequiredVulkanInstanceExtensions(), GetPresentationSupport(instance, physicalDevice, queueFamily)
	Result<uint64_t> CreateVulkanSurface(void* instance) const; // GetNativeHandle(): GLFWwindow* for imgui_impl_glfw
};
// The one injected-input type (Arch D31): play.step Input[], input.inject Events[] and .oxinput (InputScript,
// Runtime.md §9). Reflected; the canonical writer emits every field, so the combination rules are rules on values,
// never on key presence (table below), and FromJSON(ToJSON(e)) == e for every valid event.
struct InputEvent
{
	uint64_t Frame = 0;                         // Relative to the attach frame (call start, file start, next frame)
	InputDevice Device = InputDevice::Keyboard; // Keyboard, Mouse
	InputAction Action = InputAction::Press;    // Press, Release, Tap; Move and Scroll (mouse only)
	KeyCode Key = KeyCode::Unknown;             // Keyboard: required
	MouseButton Button = MouseButton::Left;     // Mouse Press, Release and Tap
	uint32_t HoldFrames = 1;                    // Tap only: 1–1,000,000
	std::optional<glm::vec2> Position = {};     // Mouse, game-viewport pixels, top-left origin: required for Move,
	                                            // optional with a button action (applied first)
	std::optional<glm::vec2> Scroll = {};       // Scroll: wheel steps (x, y); required for Scroll
};
// One consumer's keyboard and mouse (runtime scene, editor viewport); no global Input. Main thread. Queries also:
// WasKeyPressed, WasKeyReleased, the MouseButton trio, GetMouseDelta, GetScrollDelta; Reset drops everything. It keeps
// no frame queue: Runtime's InputPlayback owns pending injected events and Tap expansion (Arch D86, Runtime.md §9).
class InputState
{
public:
	void OnEvent(Event& event);                   // OS key, button, cursor, scroll and focus events
	// Applies one injected Press, Release, Move or Scroll now (a Tap asserts: InputPlayback expands it). Injected
	// levels are tracked apart from OS levels.
	void ApplyInjected(const InputEvent& event);
	void EndFrame();                              // Clears edges, mouse delta and scroll (Arch §5)
	// Maps framebuffer positions inside [origin, origin + size) onto [0, logicalSize): the windowed player's pixel
	// ratio (Arch D89) and the editor's letterboxed game view (Arch D50) are the same mapping.
	void SetViewport(const glm::vec2& origin, const glm::vec2& size, const glm::vec2& logicalSize);
	bool IsKeyDown(KeyCode key) const;
	glm::vec2 GetMousePosition() const;           // Viewport pixels, origin top-left; may lie outside the viewport
};
// Core/KeyCodes.h (Arch D30): dense from 0; enumerator names are the JSON and Lua names (Key.Left); the GLFW tables
// live in Platform/Window.cpp
enum class KeyCode : uint16_t
{
	Unknown = 0, Space, Apostrophe, Comma, Minus, Period, Slash, D0, /* … D9 */ Semicolon, Equal, A, /* … Z */
	LeftBracket, Backslash, RightBracket, GraveAccent, Escape, Enter, Tab, Backspace, Insert, Delete, Right, Left, Down,
	Up, PageUp, PageDown, Home, End, CapsLock, ScrollLock, NumLock, PrintScreen, Pause, F1, /* … F12 */ KP0, /* … KP9 */
	KPDecimal, KPDivide, KPMultiply, KPSubtract, KPAdd, KPEnter, KPEqual, LeftShift, LeftControl, LeftAlt, LeftSuper,
	RightShift, RightControl, RightAlt, RightSuper, Menu, Count
};
enum class MouseButton : uint8_t { Left = 0, Right, Middle, Button3, Button4, Button5, Button6, Button7, Count };
// GetEnumNames<KeyCode>() and GetEnumNames<MouseButton>() (§2.6): index = value
```

| Rule | Definition |
|---|---|
| `InputEvent` values | Checked after reading, with a JSON Pointer to the offending field. `HoldFrames` differs from 1 only with `Tap` (1–1,000,000). `Keyboard`: `Action` is `Press`, `Release` or `Tap`; `Key` ≠ `Unknown`; `Button` = `Left` (the default, ignored); `Position` and `Scroll` null. `Mouse`: `Key` = `Unknown`; `Press`, `Release`, `Tap`: any `Button` (absent = `Left`), `Position` optional, `Scroll` null; `Move`: `Position` non-null, `Scroll` null, `Button` = `Left`; `Scroll`: `Scroll` non-null, `Position` null, `Button` = `Left` |
| Frame, levels, edges | `EndFrame` (previous frame) → OS events from `PollEvents` → Runtime's `InputPlayback` calls `ApplyInjected` for the events due at F (Runtime.md §9) → scripts read → `EndFrame`. `IsKeyDown` = OS-held OR injected-held after the frame's events; every up→down change sets Pressed and every down→up sets Released, so both can hold in one frame |
| Injection | `ApplyInjected`: `Press` sets the injected level down, `Release` up; `Move`: position = `Position` (logical pixels), adds to the delta; `Scroll`: adds `Scroll`; a button event with `Position` moves first. Frames, Tap expansion (down at F, up at F + HoldFrames) and the per-frame order (Tap-generated releases first, then submission order) belong to `InputPlayback` |
| OS input | Key repeats make no edge; cursor positions become viewport-relative; focus loss releases OS-held keys and buttons; key codes name physical keys for the US layout (as GLFW); text comes from `KeyTypedEvent` |

## 4. Invariants

1. Core includes only Core headers, spdlog/fmt (`Log.h`), nlohmann (`JSON.h`), glm and stb_image_write (`.cpp`), with no
   platform `#if` (lint, Arch §4), and reaches the OS only through `PlatformHooks.h` (D29); Platform includes only Core
   and Platform headers plus GLFW and, in the window TU, `vulkan.h` (types only).
2. `WriteJSON(ParseJSON(WriteJSON(x)))` = `WriteJSON(x)`; float32 fields round-trip bit-exactly (`-0` becomes `+0`); for
   every reflected type, fields = aggregate members, `ToJSON(x)` passes `ValidateJSON` and `FromJSON(ToJSON(x))` = `x`.
3. `Random` and `UUIDGenerator` depend only on their state (`UUIDGenerator` never yields 0 or < `0x10000`); Core reads a
   clock only for log timestamps and the profiler, and Platform the wall clock only for the directory mounts' listing
   cache (§3.2), which decides reuse, never a result; none of them feeds simulation or `StateHash` (Arch §14).
4. Project data reaches the disk only through validated paths; no reader leaves a mount through a symlink of the
   project (a directory that another process swaps for a link during a lookup, or during a Windows recursive listing
   that has entered it, is followed, `KI-2.4-6`); atomic writes expose old or new bytes, never a mix, and a reader of
   the old file keeps reading it (decision H-a), as a reader of a removed file does while its name, and with
   `RemoveAll` its directories, go at once (decision K-a); mounts of one tree read identically; paks depend only on
   their input.
5. `LogRing` sequence numbers are gap-free and resuming with `NextCursor` never repeats or silently skips an entry;
   `InputState` edges last exactly one frame, and an injected event changes state exactly when `ApplyInjected` runs.

## 5. Threading (Arch §6) and error handling (Arch §7)

**Thread-safe:** `Log`, its sinks and `LogRing` (spdlog `_mt` sinks, ring mutex); the assert handler (set before threads
start); `TypeInfo` reads after the first build; `FileSystem` functions, `SecureRandom`, `File::ReadAt`, `PakFile` and
`VirtualFileSystem` reads (listing cache under a mutex; mounts on the main thread with no reader active);
`Window::PostEmptyEvent`. **Main thread:** `Random`, `UUIDGenerator`, `LogRateLimiter`, `Profiler`, `DebugDrawList`,
`Buffer`, `Image`, `InputState`, `Window`. **One owning thread:** `Process`, `AtomicFileWriter`, `DynamicLibrary`.

**Errors.** Data and environment failures return `Result` with one sentence naming the file, field or entity, a JSON
Pointer for JSON input and a hint when known; Core and Platform never log errors they return (the caller that gives up
logs once). No exception crosses Core or Platform (`std::error_code` overloads, non-throwing nlohmann, compile-time fmt
checks, spdlog catches internally); `std::bad_alloc` is fatal. GLFW errors reach `OX_CORE_ERROR`, except
`GLFW_FEATURE_UNAVAILABLE` and `GLFW_FEATURE_UNIMPLEMENTED`, which are benign platform limits (Wayland cannot set a
window icon, position, opacity or cursor position, and a compositor may lack pointer lock or confinement): they log one
warning per distinct message (Arch D80), so a game never exits 1 for them, and `Window` skips position and icon calls
when `glfwGetPlatform()` is Wayland. A failed `glfwInit` makes `Window::Create` return `Unsupported`.

## 6. Platform notes

| Topic | Linux | Windows | macOS |
|---|---|---|---|
| UTF-8 paths | Bytes as-is | UTF-16 through one helper (`Windows/UTF16.h`); a drive or UNC path is normalized as text (`Internal/ExtendedLengthPath.cpp`, unit-tested on Linux) and given the `\\?\` extended-length prefix (UNC: `\\?\UNC\`) before every Win32 call, which lifts `MAX_PATH` without the machine-wide `LongPathsEnabled` value (the `longPathAware` manifest alone needs it, and it is 0 by default); `GetFullPathNameW`, whose input is limited to `MAX_PATH` by default, resolves only rootless paths (`x`, `\x`, `C:x`), and a trailing `.` or space of a segment stays, where Win32 would drop it | Bytes as-is; APFS is normalization-insensitive |
| Executable path | `readlink("/proc/self/exe")` | `GetModuleFileNameW`, growing buffer, then `GetFinalPathNameByHandleW` (that path itself when the file system cannot resolve it) | `_NSGetExecutablePath` + `realpath` |
| User config (`<base>/<application>`, D38) | `$XDG_CONFIG_HOME`, else `$HOME/.config` | `SHGetKnownFolderPath(FOLDERID_RoamingAppData)` (`shell32`, `ole32` and `uuid` linked through `#pragma comment(lib)`) | `$HOME/Library/Application Support` |
| Executables | Mode 0755 through `FilePermissions::Executable` | Every Onyx executable embeds `cmake/Windows/Onyx.manifest` (UTF-8 code page, `longPathAware`); paths beyond `MAX_PATH` work through the `\\?\` form above on every machine | — |
| CSPRNG | `getrandom`, looping on `EINTR` and short reads | `BCryptGenRandom(BCRYPT_USE_SYSTEM_PREFERRED_RNG)` (`bcrypt` linked through `#pragma comment(lib)`) | `arc4random_buf` |
| Libraries | `dlopen(RTLD_NOW \| RTLD_LOCAL)` | `LoadLibraryExW`; `System` = `LOAD_LIBRARY_SEARCH_SYSTEM32` | `dlopen` (bundled MoltenVK path, Arch §0) |
| Files | `open`, `openat`, `fstatat`, `unlinkat`, `renameat2(RENAME_NOREPLACE)` for a directory move; modes less the umask; `O_NONBLOCK` refuses FIFOs and devices without waiting; a recursive listing opens each subdirectory with `openat` relative to its open parent | Readers share reading, writing and deletion, temporary files reading only; a file replaces another by handle with POSIX semantics (`FileRenameInfoEx`, §3.1, decision H-a), and `Remove` and `RemoveAll` delete each entry by handle with POSIX semantics (`FileDispositionInfoEx`, §3.1, decision K-a); `OwnerOnly` sets the protected DACL `D:P(A;;FA;;;OW)` (one OWNER RIGHTS full-access entry); `FILE_ATTRIBUTE_READONLY` is cleared before a removal; a directory moves only to an absent target, and `Move` refuses a directory at the target before any retry; a recursive listing opens each subdirectory by its path, since Win32 opens nothing relative to a handle (`KI-2.4-6`); reparse points that are no name surrogates (deduplicated or cloud files) count as files or directories | As Linux; `renamex_np(RENAME_EXCL)` for a directory move |
| Log file (`OpenFileForAppend`) | `open(O_WRONLY \| O_CREAT \| O_APPEND \| O_CLOEXEC, 0644)` under `fdopen` | `CreateFileW(FILE_APPEND_DATA)`, shared for reading, writing and deletion and not inheritable, under `_open_osfhandle` and `_fdopen` | As Linux |
| Processes | `posix_spawn`, `O_CLOEXEC` pipes, `poll`, own process group, `SIGKILL` to the group; `waitid(WNOWAIT)` sees the exit, `waitpid` reaps once the pipes have ended | `CreateProcessW` + `STARTUPINFOEX` handle list, overlapped named pipes, Job object `KILL_ON_JOB_CLOSE`; NTSTATUS ≥ `0xC0000000` → `Signaled`; `CREATE_SUSPENDED` until the child is in the job; the executable and the working directory reach `CreateProcessW` in plain form, so `MAX_PATH` applies to those two paths | As Linux |
| Debugger hooks | `TracerPid` in `/proc/self/status`; `raise(SIGTRAP)` | `IsDebuggerPresent`; `__debugbreak` | `sysctl` `P_TRACED`; `__builtin_debugtrap` |
| Window | X11 whenever `DISPLAY` is set; Wayland (when built, `OX_GLFW_WAYLAND`) only without it (Arch D80); `Window.cpp` includes `vulkan.h` (types only) before `glfw3.h` (Dependencies §5) | Per-monitor DPI v2 set by GLFW | `GLFW_COCOA_CHDIR_RESOURCES` off; Retina framebuffer 2× |

## 7. Exposure to the editor, Lua and automation

| Consumer | Uses |
|---|---|
| Automation (Arch §12) | `log.read` = `LogRing::Read` (`Since`, `MinLevel`, `Logger`, `Limit` → `Entries`, `NextCursor`, `Dropped`); `State.LogCursor` and `NewErrorCount` from `GetNextSeq` and `GetErrorCount`; params checked by `ValidateJSON` (pointers → `error.data.Pointer`), codes by `GetWireCode`; `inputSchema`, `schema.get`, `component.list_types` from `GenerateJSONSchema`; `CommandsHash` = FNV-1a 64 of `WriteJSONCompact(specs)`; the session token is 32 `SecureRandom` bytes, its file `WriteFileAtomic(OwnerOnly)`, its liveness `IsProcessAlive`, its removal on signals `Termination::Install`; sandboxed paths through `ValidateProjectPath`; `play.step` and `input.inject` through `InputEvent` and `SceneRuntime::InjectInput` (Runtime's `InputPlayback`, Arch D86); screenshots through `Image::EncodePNG` and `WriteFileAtomic`; `editor.get_stats` from `Profiler`; `player.run` through `Process`; coverage through `CoverageDump` |
| Lua (Arch §11; names in `Design/Scripting.md`) | `Log.*` and `print` → the Script logger with `LogContext` and `LogRateLimiter`; `Random.*` and `math.random` → the session `Random` (`LuaMathRandom`); `Input.*`, `Key.*`, `MouseButton.*` → `InputState` and the enumerator names; `Debug.Draw*` → `DebugDrawList`; component properties → `FieldInfo`; entity IDs as 16-hex strings. No file, process, environment or library access |
| Editor GUI | Inspector widgets from `FieldInfo` (`MakeDisplayName`, units, ranges, sRGB pickers, enum combos); console from `LogRing`; stats from `Profiler`; import from `FileDropEvent`; the unsaved-changes dialog vetoes `WindowCloseEvent`; the editor camera reads ImGui's IO (Editor.md §6.1), and the game view's own `InputState` receives OS events only while it has focus |

## 8. Risks and open items

| Risk | Mitigation and resolution |
|---|---|
| The aggregate member probe on MSVC 19.38 and Apple Clang 16 | Fails at compile time, never silently; the `windows-min` CI job builds the completeness test with MSVC 19.38 and the `macos` job with Xcode 16.0's Apple Clang 16 (the macOS floor, U7, Arch D104), both from the Phase 2 gate, when WP 2.2's `unit` tests join (Arch D108); a failure is fixed at that gate or recorded in a `KI-2-<n>` file that the user accepts as `NotVerified` |
| Windows paths (overlapped pipes, the POSIX-semantics renames and deletions, their `MoveFileExW` and `FileDispositionInfo` fallbacks and their retries, DACL, long paths), macOS hooks and other CRTs' `strtod` are untestable here | The same `unit` tests, `JSONWriter: 100,000 random float32 values round-trip exactly` included, run in the `windows`, `windows-min` and `macos` CI jobs from the Phase 2 gate (Arch D108), the POSIX-semantics deletions of decision K-a and their cases from the first push after `3.amend-2` (`KI-2.4-7`); the fallbacks run only on a volume that refuses POSIX semantics, which no CI runner is known to have (`KI-2.4-4`); the exhaustive sweep (label `fuzz`) runs on Linux only; a failure is fixed at its gate or recorded in a `KI-2-<n>` file that the user accepts as `NotVerified`; review checklist (Arch §17.3) |
| Folding misses non-ASCII letters beyond Latin-1, Greek and Cyrillic, and Unicode normalization | Known-issue file `KI-2.4-1` (Arch D67); extend only with a tested table. Directories that differ only in case collide since WP 2.4 (decision H-b), which closed `KI-2.4-5` |
| The Windows and macOS Platform code and test branches have never been compiled before the Phase 2 gate push (MSVC 19.38, Apple Clang 16), nor the runner assumptions tried (a console shared with children, the symbolic-link privilege, no just-in-time debugger) | `KI-2.4-3`: the `windows`, `windows-min` and `macos` jobs build them and run `unit` at the Phase 2 gate push; each failure is fixed there by an orchestrator amendment or recorded in a `KI-2-<n>` file that the user accepts. `OX_WINDOWS_SDK_VERSION`, without which `ProcessWindows.cpp` stops with an `#error`, comes from orchestrator amendment `2.amend-3` |
| On POSIX, `Kill` and the destructor end a child's descendants only in its process group and only until `Pump` has reaped the child, so a descendant that left the group, or that stayed in it without holding the pipes, outlives the `Process` | `KI-2.4-2`: no fix in Phase 2; WP 4.1 (`ProcessRunner`) and the WP that implements `player.run` revisit it, for example with `PR_SET_PDEATHSIG` |
| On a Windows volume without POSIX semantics (FAT32), a replace fails while a reader holds the target open, and a removed file that a reader holds keeps its name, so `RemoveAll` of its directory fails, until the reader closes it | `KI-2.4-4`: no fix planned, projects belong on NTFS, which replaces and removes at once (decisions H-a, K-a); the Windows CI jobs verify the NTFS rename path from the Phase 2 gate and the deletion path from the first push after `3.amend-2`. Both fall back only on the refusals `ERROR_INVALID_PARAMETER`, `ERROR_NOT_SUPPORTED` and `ERROR_INVALID_FUNCTION` (K-a's one set), so a volume that refused with another code would fail the replace or removal with `IOError` instead |
| On Windows, `RemoveAll` of a directory failed while a reader held a file below it, which the legacy delete (`FileDispositionInfo`) left pending | `KI-2.4-7`: decision K-a (`3.amend-2`) deletes by handle with `FILE_DISPOSITION_FLAG_POSIX_SEMANTICS`, as H-a renames, unverified until the `windows` and `windows-min` CI jobs of the first push after `3.amend-2` run it. There `FileSystem: RemoveAll removes a tree while a reader holds one of its files` is K-a's regression test (the legacy delete fails it) and `FileSystem: Remove frees the name of a file that a reader holds` checks `Remove`'s contract, which the old `DeleteFileW` may already have met (unverified); their first pass there closes the issue |
| A directory that another process swaps for a link is followed by a directory mount between a lookup and the open, and on Windows by a recursive listing that has entered it | `KI-2.4-6`: no fix in Phase 2; a WP that must hold against concurrent processes walks the mount through directory descriptors, as `RemoveTree` and the POSIX listings do, and opens each Windows directory relative to its parent's handle (`NtCreateFile` with a `RootDirectory`) or checks its file ID against the parent's listing |
| Wayland reports content scale 1 and framebuffer scale 2 (RHI §6) | `Window` exposes both; the editor scales its UI by their product (Phase 11) |

## 9. Tests

Files mirror sources (`Tests/Unit/<Module>/<Type>Tests.cpp`, `TEST_SUITE("<Module>")`, cases `"<Type>: <behaviour>"`
without `*`, `?` or `;`, Testing.md §2.4, Arch §16.1); fixtures in `Tests/Data/{Core,Platform}/`; helper children run
`OnyxUnitTests --onyx-helper <Name>` (`Exit`, `Echo`, `Spam`, `Sleep`, `Env`, `Crash`, `AtomicWrite`, `Signal`,
`FailCoreAssertion`: `OX_TEST_HELPER` registers each under its C++ identifier, PascalCase by the naming lint, and
`TestMain`, which WP 2.0 ships with the throwing assert handler, dispatches it; Testing.md §3; WP 2.4 adds
`PrintProcessID`, `PrintWorkingDirectory`, `PrintExecutablePath`, `CheckInheritance`, `SleepThenPrint`,
`StartGrandchild`, `StartGrandchildAndExit`, `StartLateWriterAndExit`, `RunWithIgnoredChildSignal`, `Trap`,
`ReportDebugger`, `ErrorDialog` and `ConsoleStreams`). `Crash` calls `abort()` on POSIX, whose `SIGABRT` ASan and TSan
leave alone, and raises `EXCEPTION_ACCESS_VIOLATION` on Windows. Label `unit` unless noted; a case that names an OS runs
on that OS only.

| WP | Cases |
|---|---|
| 2.2 Base types | `Assert: a failed OX_CORE_ASSERT throws AssertionFailure under the test hook`; `Assert: OX_CORE_ASSERT compiles inside a constexpr function`; `Assert: OX_CORE_VERIFY evaluates its condition once`; `Result: accessors assert the wrong state`; `KeyCodes: every name is unique and round-trips`; `RenderTypes: enumerator names equal the JSON names`; `ColorSpace: the EOTF and OETF match double-precision references within 1 ulp`; `CoverageDump: canonical round trip, Asserted included`; `Result: OX_TRY returns the first error`; `ErrorCode: names and wire codes match Arch section 12.2`; `EventDispatcher: the matching handler runs and sets Handled`; `Profiler: nested scopes form a tree, siblings aggregate, 300 frames kept`; `Buffer: a moved-from buffer is empty`; `Image: EncodePNG decodes to identical pixels and is byte-stable`; `DebugDrawList: duration 0 lives one Advance, while overflow and NaN are dropped and counted` |
| 2.2 Log | `LogRing: NextCursor resumes without duplicates or gaps`; `LogRing: Dropped counts the 50 entries evicted after cursor 1 when 10,050 are logged`; `LogRing: MinLevel filters while NextCursor passes filtered entries`; `LogRing: a cursor beyond the head is clamped`; `Log: WriteWithContext fills Context`; `Log: 8 threads x 10,000 messages give gap-free Seq`; `LogRateLimiter: 1,000 identical errors log once plus one summary` (`Log: SetFile appends and reopens` needs 2.4's append-file hook and lives in 2.4's tests, below) |
| 2.2 UUID, hash, random | `UUID: ToString and Parse round-trip, while uppercase, 15 digits and all zeros are rejected`; `UUIDGenerator: same state same sequence, never below 0x10000`; `FNV1a64: "", "a", "foobar" give cbf29ce484222325, af63dc4c8601ec8c, 85944171f73967e8`; `CRC32: "123456789" gives cbf43926 for every split`; `SHA256: NIST vectors` ("", "abc", the 448-bit message, 1,000,000 × "a"; every split point); `Random: state {1,2,3,4} yields 11520, 0, 1509978240, 1215971899390074240`; `Random: SetState resumes the sequence`; `Random: Integer over 6 buckets passes chi-square at 1,000,000 draws`; `LuaMathRandom: argument forms, empty interval, pre-check draw` |
| 2.2 JSON | `MigrateDocument: the MigrationTest V0 -> V1 -> V2 fixtures migrate, a missing Type is ParseError and a newer version is VersionTooNew` (`Tests/Data/Migrations/MigrationTest/V<N>.json`, test-only type, PascalCase per F6); `JSONWriter: writes 0.1f as 0.1` (every §2.5 example); `JSONWriter: 100,000 random float32 values round-trip exactly` (seed 1234, finite bit patterns incl. subnormals); `JSONWriter: Canonical.json and its compact form match byte for byte`; `JSONWriter: a rewrite keeps the text of every number` (§4 invariant 2 without exception, decision F-b); `JSONWriter: NaN, Inf and invalid UTF-8 fail with pointers`; `Sweep: every finite float32 round-trips` (the sweep, a helper test registered by `ox_add_helper_test`, Testing.md §2.2; opt-in label `fuzz`, release gate); `ParseJSON: depth 64 parses, 65 fails with line, column and pointer`; `ParseJSON: a duplicate key fails with its pointer`; `ParseJSON: the size limit fails before parsing`; `ParseJSON: syntax errors report line and column`; `JSONObjectReader: an unknown key fails with pointer and suggestion` |
| 2.2 Reflection | `Reflection: {"Postion": ...} fails with pointer /Postion and suggests Translation through the synonym Position`; `Reflection: a synonym suggests its field and is never accepted`; `Reflection: AssetHandle members are AssetRef and UUID members EntityRef`; `Reflection: optional fields read null and absent as nullopt`; `Reflection: Length counts code points, while MinimumExclusive, Count and Unique fail with pointers`; `Reflection: a Constraint names its fields`; `Reflection: every test type is complete`; `Reflection: missing keys keep defaults, while type, range, enum and Required errors carry pointers`; `Reflection: colors accept arrays and #RRGGBB[AA]`; `Reflection: GenerateJSONSchema equals the fixtures in Tests/Data/Core/Schemas`; `Reflection: ToJSON output passes ValidateJSON`; `Reflection: name rules assert`; `Reflection: a mis-cased acronym from Acronyms.json (UuidSeed, GpuError) asserts and the listed casing passes` |
| 2.4 Files | `FileSystem: ValidateProjectPath accepts and rejects the section 3.1 cases with their codes`; `FileSystem: ProjectPathSet reports Assets/A.lua vs assets/a.LUA and non-ASCII names that differ only in case`; `FileSystem: an interrupted atomic write leaves the old file intact` (child `_Exit` at each step; an in-process failure also removes the temp file); `FileSystem: listings are sorted and symlinks never followed`; `FileSystem: non-ASCII paths round-trip`; `FileSystem: OwnerOnly creates mode 0600`; beyond the design (WP 2.4): `FileSystem: ProjectPathSet reports directories that differ only in case, nested ones included` (decision H-b: file-versus-file, directory, nested-directory and file-versus-directory collisions, while identical spellings pass); `FileSystem: an atomic write replaces a file that a reader holds open` (decision H-a: the reader keeps the old bytes and a new open reads the new ones; it proves H-a in the Windows CI jobs); `FileSystem: a trailing '/' after a link names the link, which RemoveAll removes without its target`; `FileSystem: a path that ends in '.' or '..' is refused, so no link before it is followed` (every call that changes the tree gets only paths inside the case's `TempDirectory`); `FileSystem: RemoveAll never follows a directory swapped for a link during the removal`; `FileSystem: a recursive listing never follows a directory swapped for a link during the listing` (Linux and macOS; on Windows `KI-2.4-6`; both through `NativeFileSystem::SetTreeWalkHook`); `FileSystem: a file that another handle holds is replaced, moved and removed`; `FileSystem: the path helpers split and join '/' paths`; `FileSystem: ReadFile and File::ReadAt read whole files, ranges and the size limit`; `FileSystem: CreateDirectories, Remove, RemoveAll, Move and Copy report their errors`; `FileSystem: MakeAbsolute normalizes paths against the working directory`; `ExtendedLengthPath: drive and share paths gain the extended-length prefix, normalized, and lose it` (the Windows text rules, run on Linux) |
| 2.4 VFS, pak | `PakWriter: two writes of the same input are byte-identical` (`Tests/Unit/Tools/Pak/`); `PakFile: bad magic, header CRC, TOC CRC, entry CRC, truncation and overlaps each fail`; `VirtualFileSystem: directory, pak and memory mounts of Tests/Data/Platform/VFSTree give identical Exists, ReadFile, List and errors`; `VirtualFileSystem: lookups are exact-case`; `VirtualFileSystem: 4 threads read concurrently`; beyond the design (WP 2.4): `PakWriter: the bytes follow format v1 exactly`; `PakWriter: a writer without files writes a valid empty pak`; `PakWriter: AddFile refuses invalid paths, duplicates, case collisions and files that are also directories`; `PakFile: misaligned, out-of-range, unsorted, duplicate, invalid and colliding entries fail`; `PakFile: a newer format version is VersionTooNew, while version 0 is corrupt`; `PakFile: a written pak finds and reads every entry, also as a stream`; `PakFile: VerifyAll finds a nonzero padding byte that reads leave alone`; `PakFile: a missing pak is NotFound`; `VirtualFileSystem: a mounted root is Conflict, while Unmount frees it`; `VirtualFileSystem: a root of more than one segment and a relative directory assert`; `VirtualFileSystem: MountMemory refuses invalid paths, case collisions and files that are also directories`; `VirtualFileSystem: MountPak mounts the entries below a prefix`; `VirtualFileSystem: GetModificationTime reads directory mounts, while pak and memory mounts are Unsupported`; `VirtualFileSystem: a directory mount sees files added, removed and renamed after a lookup`; `VirtualFileSystem: a directory mount reuses a listing only while the directory's settled modification time is unchanged` (it sets the directory's time an hour away, so it reads no clock); `VirtualFileSystem: a directory mount refuses symbolic links`; `VirtualFileSystem: a directory mount refuses a file replaced by a link after its lookup` |
| 2.4 OS services | `Process: ReadEnvironmentVariable returns UTF-8 values and nullopt for an unset name` (helper child `Env`); `Console: AttachToParent reopens only absent streams and leaves a redirected stdout writing to its pipe` (Windows CI; elsewhere it is a no-op test); `FileSystem: a 300-character absolute path is created, read, moved and removed` (Windows CI proves the `\\?\` form without `LongPathsEnabled`); `Log: SetFile appends and reopens` (UTF-8 through the platform hook; here because 2.4 merges after 2.2, Roadmap Phase 2); `Log: SetFile renames a log file of 16 MiB or more to .old` (a 16 MiB file and one byte less, an older `.old` replaced); `Process: IsProcessAlive is true for a child until it is reaped`; `Termination: SIGTERM removes the listed file and exits with the given code` (helper child; Windows: console control event); `FileSystem: Executable creates mode 0755`; `Process: exit codes 0, 1, 2, 3, 4 and 77 are reported`; `Process: a crashing child is Signaled`; `Process: a timeout kills the child`; `Process: 16 MiB on stdout and stderr do not deadlock`; `Process: environment changes reach the child`; `Process: only the three pipes are inherited`; `SecureRandom: two 1 MiB draws differ and are not all zero`; `Paths: the executable path is absolute and exists`; `Process: GetMathLibraryVersion names glibc and its version on Linux` (Linux); `Paths: ONYX_SETTINGS_DIR wins, and disabled user config is Unsupported`; `DynamicLibrary: a missing library fails with the OS message`; `AssertHandler: the default handler logs the failure at Critical and aborts` (helper child `FailCoreAssertion`, which keeps Core's default handler; 2.2 writes it with `OX_TEST_PENDING("2.4")`, and `T/Unit/Core/AssertHandlerTests.cpp` transfers to 2.4, Roadmap Phase 2); per OS (WP 2.4): `Process: GetMathLibraryVersion names macOS and its version on macOS`, `Process: GetMathLibraryVersion names the UCRT and the Windows SDK version on Windows`, `ErrorDialog: ShowErrorDialog returns at once without output on Linux`, and on Linux and macOS `PlatformHooks: BreakIntoDebugger without a debugger ends the process with SIGTRAP` and `Termination: SIGINT and SIGHUP end the process as SIGTERM does`; beyond the design (WP 2.4): `Process: a timeout kills descendants that hold the pipes after the child has exited`; `Process: Kill after the child's own exit ends descendants that hold the pipes`; `Process: GetExit stays empty until Pump has reaped the child, so no late output is lost`; `Process: an inherited SIGCHLD of SIG_IGN does not lose the child's exit`; `Process: Kill ends the child with its descendants and reports Killed`; `Process: the destructor kills a running child and reaps it`; `Process: MaxOutputBytes discards the rest of each stream and reports the truncation`; `Process: WriteStdin reaches the child while TakeStdoutLine splits its output into lines`; `Process: WriteEnvironmentVariable sets, replaces, empties and removes a variable`; `Process: GetPid is the child's GetCurrentProcessID`; `Process: a working directory is used, and an empty one keeps this process's`; `Process: a missing executable fails to start with IOError naming it`; `SecureRandom: GenerateRandomState draws a state that is not all zero`; `Termination: a later Install replaces the files and the code`; `DynamicLibrary: a system library resolves an exported function, and nullptr stands for an absent one`; `DynamicLibrary: a relative path for ExactPath and a path for System are asserted`; `PlatformHooks: OpenFileForAppend creates parent directories and appends bytes unchanged`; `PlatformHooks: OpenFileForAppend opens the file close-on-exec`; `PlatformHooks: OpenFileForAppend rolls a file over at rolloverBytes or more, and never with 0`; `PlatformHooks: OpenFileForAppend fails with IOError naming a directory at the path`; `PlatformHooks: IsDebuggerAttached is false in a process that no debugger traces`; `Log: SetFile keeps the previous file when another cannot be opened` |
| 2.amend-4 Roots and the test write guard | `FileSystem: Remove, RemoveAll and Move refuse roots and Windows device paths` (`NativeFileSystem::GetRootForm` over every form of §3.1, the Windows forms and the device and NT namespaces included, run on Linux; the calls themselves run in the doctest child `FileSystem: child that passes roots and empty paths to the changing calls`, whose write root and working directory lie in the case's `TempDirectory` and which `REQUIRE`s the test write guard active below the test output directory and installs a tree-walk hook that calls `std::abort()` before its first call, Testing.md §3 S3: `Remove`, `RemoveAll` and `Move` (both paths) refuse each form, device paths below a root included, and relative paths that climb to `/` (on Windows also `NUL`, whose absolute form is a device path), with `InvalidArgument` and their messages, while the empty path keeps its old results); `TestWriteGuard: a tree change outside the write root ends the process before it happens` (the helper child `TestWriteGuardProbe` calls `FileSystem::WriteFileAtomic`, `Copy`, `CreateDirectories`, `Remove`, `RemoveAll`, `Move` from and to, `AtomicFileWriter::Create` and `Commit`, `Detail::OpenFileForAppend` and `Termination::Install` on an entry outside its write root, spelled directly, through a link and through `..`, with the write root and the outside target in one `TempDirectory`: the child aborts with one Critical line that names the function, the path as given, its resolved form, the resolved root and the variable's value, and the outside target is unchanged; likewise `RemoveAll` of the write root itself, `CreateDirectories` that reaches a missing parent above the root, the log file's open through a link to an outside file, and a write root that cannot be resolved); `TestWriteGuard: the guarded functions change the tree inside the write root` (each of them succeeds there, `Remove` of a link takes only the link, and `CreateDirectories` may create the root itself); `TestWriteGuard: a path resolves as the OS call will resolve it` (links before and at the path, `.` and `..`, a trailing `/`, which POSIX resolves through a link and Windows drops unless the input already has the `\\?\` form, a part that does not exist yet, a link that the log file's open would follow, a relative path, and the errors that count as outside: the empty path, U+0000, a dangling link that the open would follow and, on POSIX, a `.` or `..` after a part that does not exist yet); `TestWriteGuard: ResolveRoot resolves an absolute directory through its links` (a relative, empty or dangling root is `InvalidArgument`, on Windows also, since 3.amend-1, one that is not well-formed UTF-8 and a `\\?\` path whose rest starts neither with `UNC` in upper case and a separator, nor with a drive letter, `:` and a separator, nor with a separator: `\\?\C:`, `\\?\unc\server\share`, `\\?\Volume{...}\` and `\\?\GLOBALROOT\...`); `TestWriteGuard: IsAtOrBelow compares whole segments`; `TestWriteGuard: an unset or empty ONYX_TEST_WRITE_ROOTS confines nothing` (a helper child started under a write root in its `TempDirectory` unsets or empties the variable, then writes outside that root in the same `TempDirectory`; since 3.amend-1 another child does the same and then lets the guard check alone, which changes nothing, pass every kind of change at a path in the repository root, outside the preset's build tree, that nothing creates or inspects, so no directory of that tree stands in for the variable) |
| 2.amend-6 JSON order | `CompareJSON: arrays and objects whose elements differ only in value are ordered by those values` (the two waypoints of `Reflection: ToJSON output passes ValidateJSON` included); `CompareJSON: numbers compare by their exact values, whatever their representation` (1, 1u and 1.0 alike, and -0 and 0; 2^64 - 1 against -1; 2^53 + 1, ±2^63 and 2^64 - 1 against the doubles beside them; fractions on both sides of 0; ±infinity; NaN against NaN and every representation); `CompareJSON: types order null to discarded, and every pair of a sorted corpus agrees` (34 classes of equivalent values from null to a discarded value, every value against every value); `Reflection: a Unique struct list repeats only elements that JSON Schema calls equal` (`ValidateJSON` and `FromJSON` of `TestNested.Waypoints`); each `CompareJSON` case logs the standard library, `__cpp_lib_three_way_comparison`, nlohmann's effective `JSON_HAS_THREE_WAY_COMPARISON` and the category of `JSON <=> JSON` with a failure (decisions N-a and N-c) |
| 3.amend-2 POSIX-semantics deletion | `FileSystem: RemoveAll removes a tree while a reader holds one of its files` (decision K-a: a `File`, a directory mount's `VFSFile` and a `PakFile` hold files in subdirectories one and two levels below the removed directory, `RemoveAll` succeeds, nothing is left in the case's `TempDirectory`, and each reader still reads the bytes it opened); `FileSystem: Remove frees the name of a file that a reader holds` (the name is gone at once, a new file takes it while the reader keeps the old bytes, and the emptied directory goes while the reader lives); `FileSystem: Remove and RemoveAll remove read-only files` (`FILE_ATTRIBUTE_READONLY` on Windows, which both clear through the deleting handle, `Remove` on a handle that asks for `FILE_WRITE_ATTRIBUTES` only for a read-only entry; mode 0444 on POSIX). They pass on Linux, where `unlink` and `rmdir` behave so; the `macos`, `windows` and `windows-min` CI jobs first run them at the first push after `3.amend-2`. On Windows the first is K-a's regression test (the legacy delete leaves the held files in their directories, so `RemoveAll` fails), the second checks `Remove`'s contract, which the old `DeleteFileW` may already have met (unverified), and the third, which the old code passes too, guards `Remove`'s new handle path |
| 3.amend-1 Shared ASCII rule | `IsASCIILetter: exactly the 52 letters A-Z and a-z pass, among all 256 byte values` (the module-private `Platform/Internal/ASCII.h`, whose one definition `FileSystem.cpp`, `TestWriteGuard.cpp`, `Internal/ExtendedLengthPath.cpp` and `Windows/FileSystemWindows.cpp` share; also at compile time) |
| 3.amend-5 `AtomicFileWriter::Close` | `FileSystem: AtomicFileWriter::Close releases the file and Commit still publishes` (the fault hook's steps are `Create`, `Write`, `Write`, `Flush` after `Close` and add only `Replace` and `SyncDirectory` at `Commit`; the closed temporary file holds the bytes beside the unchanged target, on Windows no handle of the writer is left, `Write` after `Close`, a second `Close` and `Close` after `Commit` assert, and 200 files staged and closed before their commits fit below an open-file soft limit of 128 on POSIX); `FileSystem: a failed step of a closed AtomicFileWriter leaves the old file and no temporary file` (each step failed through `Detail::SetAtomicWriteFaultHook`: a failed `Write` or `Flush` makes `Close` return it and removes the temporary file at once, and `Commit` returns that first error); `FileSystem: a closed AtomicFileWriter destroyed before Commit removes its temporary file` (an existing target keeps its bytes, a new target is not created, and a writer closed without a byte written leaves nothing; decision Q-f) |
| 3.amend-1 Hook contracts | `PlatformHooks: OpenFileForAppend returns the rollover's InvalidArgument for a last segment ".."` (`GetInfo`'s refusal, returned as it is, while without a rollover the open fails with `IOError` on the directory); `PlatformHooks: OpenFileForAppend refuses a path no OS call can take before the test write guard` (U+0000: `IOError` on POSIX, `InvalidArgument` on Windows, where a path that is not well-formed UTF-8 is `InvalidArgument` too); `TestWriteGuard: OpenFileForAppend, and Install on Windows, refuse an empty path before the guard` (helper children confined to the case's `TempDirectory`: the hook's `IOError`, on Windows `Termination::Install`'s `InvalidArgument`, while on POSIX `Install` leaves the empty path to the guard, which ends the child); and the WP 2.4 case `PlatformHooks: OpenFileForAppend rolls a file over at rolloverBytes or more, and never with 0` now first opens a missing file with a limit, which the open creates, since `GetInfo`'s `NotFound` is no error |
| 3.amend-10 Helper numbers | `Process: CheckInheritance reads 20-digit numbers and refuses 21 digits and values above uint64_t` (`KI-2-2`, decision Y-a: the helpers' `ParseNumber` reads every `uint64_t` in 1 to 20 digits and refuses empty text, a sign, a space, any other non-digit, 21 digits and every value above 18446744073709551615; the helper `CheckInheritance`, given 20-digit numbers that no open file has, on POSIX the device 10000000000000000000 and the inode 18446744073709551615 and on Windows the handle value 10000000000000000000, parses them and reports `not inherited`, while 18446744073709551616 and a 21-digit value end it with exit code 1 and one `CheckInheritance: Argument <n> of the helper is no number`); and the WP 2.4 case `Process: only the three pipes are inherited` now shows the child's standard error when it fails |
| 5.1 Input | `InputState: ApplyInjected Press then Release gives one Pressed and one Released edge`; `InputEvent: forbidden value combinations (HoldFrames 3 on Press, Move with a null Position, Key Left on Mouse) fail with pointers`; `InputEvent: every valid event round-trips through the canonical writer and the strict reader` (all fields written, defaults included); `InputState: press and release in one frame give both edges`; `InputState: OS and injected levels combine, and focus loss releases OS keys`; `InputState: SetViewport maps framebuffer positions to logical pixels (pixel ratio 2, letterbox offset), and delta and scroll reset at EndFrame`; `KeyCodes: every enumerator maps to a unique GLFW key` (Tap semantics and frame scheduling are Runtime's `InputPlayback` tests, Runtime.md §15) |
| 5.1 Window (`unit`, GLFW Null, no Vulkan) | `Window: the Null platform reports window size, framebuffer size, content scale and pixel ratio`; `Window: a resize on Null emits WindowResize and FramebufferResize`; `Window: Auto selects X11 when DISPLAY is set, also with XDG_SESSION_TYPE=wayland and WAYLAND_DISPLAY set` (platform resolution as a pure function of the environment); `Window: ONYX_WINDOW_PLATFORM=Null selects GLFW Null and an unknown value fails naming the accepted ones`; `Window: GLFW_FEATURE_UNAVAILABLE and GLFW_FEATURE_UNIMPLEMENTED log one warning per message and no error, while other GLFW errors log errors`; the RHI's surface and 150-frame swapchain tests with two live resizes run on this `Window` in WP 5.2, which merges after 5.1 (Phase 5 acceptance) |

These cover every Phase 2 acceptance item for Core and Platform (Roadmap Phase 2); all run in
`RunTests.py --gate wp` and under `linux-clang-asan`.
