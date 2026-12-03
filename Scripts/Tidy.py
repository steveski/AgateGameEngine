#!/usr/bin/env python3
"""Tidy.py: run clang-tidy over the Onyx-owned translation units of a Clang build, caching each unit's diagnostics.

docs/Design/Testing.md §9.2-§9.3 (T11, T14) and Arch §16.6: the repository's .clang-tidy encodes the naming rules of
docs/CodeStyle.md §1 and the bug-prone patterns the design names, with every warning an error. This script runs it
over every translation unit of the build's compile_commands.json whose source is an Onyx-owned C or C++ file (under
Onyx/, OnyxEditor/, OnyxPlayer/, OnyxShaderTools/, OnyxTools/, Tests/ or Tools/; never Vendor/, whose third-party
code is exempt and whose Onyx-owned Vendor/Integration/ glue defines third-party macros, Arch §2), except
Tests/Lint/NamingSamples/Bad.cpp, which only --naming-samples checks. Headers are checked through the units that
include them, as .clang-tidy's HeaderFilterRegex selects them, minus every header under the work tree's Vendor/ and
build/ directories and under the build directory: Tidy.py passes that exclusion as an --exclude-header-filter
anchored at those absolute paths, because the committed ExcludeHeaderFilterRegex, which serves editors and manual
runs, matches a Vendor or build directory anywhere in a path, also above the work tree. clang-tidy reads a derived
compile database without the precompiled-header flags, so it parses oxpch.h like any header, whichever compiler
built the precompiled header.

Cache (T14): build/<preset>/TidyCache/<key>.json holds the diagnostics of one translation unit, where key is the
SHA-256 of the clang-tidy version text, the .clang-tidy files that apply, the compile commands, the source and every
header of the unit's Ninja dependency list ('ninja -t deps'). A unit is cached only while that list is current: Ninja
recorded it for every compile command of the unit, and no file in it is missing or newer than the object it was
recorded for, so a unit that Ninja never built (such as the naming samples) or whose files changed since it was built
is checked every time. A gate builds before it tests, so "Lint: tidy" always runs on current lists. Results with
compiler errors are never cached. A run over every unit removes the cache entries that no run used for 14 days.

clang-tidy is looked up on PATH as clang-tidy-<major>, then clang-tidy, where <major> is Tools.ClangTidy.Major of
Scripts/ToolVersions.json (docs/Design/Testing.md §10.4); a clang-tidy of another major is refused with exit code 4
("clang-tidy 23 required, found 18; install it from apt.llvm.org"). Ninja is the build's CMAKE_MAKE_PROGRAM, else
ninja on PATH.

Options:
  --preset P       Use the build directory build/P/ of a configured and built Clang preset (linux-clang-debug).
  --build-dir DIR  Use the build directory DIR instead (CTest passes its own build tree).
  --changed        Check only the units whose source, or a header of whose recorded dependency list, differs between
                   the merge base of --base and HEAD and the working tree (untracked files included).
  --base REF       The base revision of --changed (default: main).
  --staged         Check only the units whose source or recorded header is staged ('git diff --cached
                   --name-only --diff-filter=ACMR HEAD'; every staged file while HEAD does not exist yet). Every lint
                   selects --staged and --changed files alike (Scripts/OnyxGit.py staged_files and changed_files); a
                   selected Onyx-owned source that the compile database lacks is named on stderr.
  --fix            Apply clang-tidy's fixes first, one unit at a time (fixes in a shared header must not race),
                   formatting the fixed code with .clang-format; then check the units again and report what remains.
  --jobs N         Run N clang-tidy processes at once (default: the processors available).
  --naming-samples Check Tests/Lint/NamingSamples ("Lint: NamingSamples", Testing.md §9.3): Good.cpp must yield no
                   diagnostic, and Bad.cpp exactly the (line, kind) pairs of its "// EXPECT: <kind>" trailing
                   comments, which must cover every naming kind that .clang-tidy configures.
  --root DIR       Work on the git work tree whose top level is DIR instead of the one that holds this script.
  --self-test      Run the offline self-test in temporary git repositories with a Ninja build of stand-in objects
                   (under $TMPDIR when that names a directory inside this repository, as CTest's TestOutput/Tmp does,
                   else under build/Tmp/), which it removes afterwards; it needs git, ninja and the pinned clang-tidy.

Usage:
    python3 Scripts/Tidy.py (--preset P | --build-dir DIR) [--changed [--base REF] | --staged] [--fix] [--jobs N]
                            [--root DIR]
    python3 Scripts/Tidy.py (--preset P | --build-dir DIR) --naming-samples [--root DIR]
    python3 Scripts/Tidy.py --self-test

Exit codes:
    0  success: no diagnostic; the naming samples hold; the self-test passed
    1  a diagnostic, a unit that clang-tidy could not check, a naming-sample mismatch, or a failed self-test case
    2  usage error: bad arguments, a --base revision that does not exist or shares no history with HEAD
    4  environment: clang-tidy missing or of another major than Scripts/ToolVersions.json pins, an unreadable
       Scripts/ToolVersions.json, no compile database or no Ninja build in the build directory, a build of another
       work tree or of another compiler than Clang, no Onyx-owned unit or naming sample in the compile database, ninja
       or git missing, or no git work tree
"""

import argparse
import concurrent.futures
import dataclasses
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from collections import Counter
from collections.abc import Callable, Iterable, Mapping, Sequence
from pathlib import Path, PurePosixPath
from typing import Final

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/Tidy.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

# No bytecode beside the scripts (Arch §16.1): the sibling modules imported below are never cached in __pycache__.
sys.dont_write_bytecode = True
_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import Format  # noqa: E402
import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

from Format import (  # noqa: E402
    EXIT_ENVIRONMENT,
    EXIT_FAILURE,
    EXIT_SUCCESS,
    EXIT_USAGE,
    REPOSITORY_ROOT,
    EnvironmentProblem,
    UsageError,
)

NAMING_SAMPLES_DIRECTORY: Final = PurePosixPath("Tests/Lint/NamingSamples")
GOOD_SAMPLE: Final = NAMING_SAMPLES_DIRECTORY / "Good.cpp"
BAD_SAMPLE: Final = NAMING_SAMPLES_DIRECTORY / "Bad.cpp"
NAMING_CHECK: Final = "readability-identifier-naming"
CACHE_DIRECTORY_NAME: Final = "TidyCache"
CACHE_ENTRY_TYPE: Final = "TidyCacheEntry"
CACHE_FORMAT_VERSION: Final = 1
CACHE_RETENTION_SECONDS: Final = 14 * 24 * 60 * 60
STALE_DATABASE_SECONDS: Final = 24 * 60 * 60
COMPILE_DATABASE_NAME: Final = "compile_commands.json"
CONFIGURATION_NAME: Final = ".clang-tidy"

_TIDY_TIMEOUT_SECONDS: Final = 1800
_PRESET_PATTERN: Final = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")
_CACHE_NAME_PATTERN: Final = re.compile(r"[0-9a-f]{64}\.json")
_DATABASE_DIRECTORY_PREFIX: Final = "Database-"
_DIAGNOSTIC_PATTERN: Final = re.compile(
    r"^(?P<file>.+?):(?P<line>\d+):(?P<column>\d+): (?P<severity>warning|error|fatal error): (?P<message>.*?)"
    r"(?: \[(?P<checks>[\w.,+-]+)\])?$"
)
_DEPENDENCIES_HEADER_PATTERN: Final = re.compile(
    r"^(?P<target>.+): #deps (?P<count>\d+), deps mtime (?P<mtime>\d+) \((?P<state>VALID|STALE)\)$"
)
_CACHE_VARIABLE_PATTERN: Final = re.compile(r"^(?P<name>[A-Za-z0-9_.+-]+):(?P<type>[A-Z]+)=(?P<value>.*)$")
_COMPILER_ID_PATTERN: Final = re.compile(r'^set\(CMAKE_CXX_COMPILER_ID "(?P<identifier>[^"]*)"\)$', re.MULTILINE)
_NAMING_KIND_OPTION_PATTERN: Final = re.compile(
    r"^\s+readability-identifier-naming\.(?P<kind>[A-Za-z]+)Case:\s*\S", re.MULTILINE
)
_NAMING_MESSAGE_PATTERN: Final = re.compile(r"^invalid case style for (?P<kind>[a-z]+(?: [a-z]+)*) '[^']*'$")
_EXPECTATION_PATTERN: Final = re.compile(r"//\s*EXPECT:\s*(?P<kind>[a-z]+(?: [a-z]+)*)\s*$")
_EXPECTATION_MARKER_PATTERN: Final = re.compile(r"//\s*EXPECT:")


# ----------------------------------------------------------------------------------------------------------------------
# Build directory and compile database


def normalize(path: str | os.PathLike[str], base: Path) -> Path:
    """path made absolute against base and normalized lexically (no symbolic link is resolved)."""
    return Path(os.path.normpath(os.path.join(base, path)))


def read_cmake_cache(build_directory: Path) -> dict[str, str]:
    """The variables of the build's CMakeCache.txt, or nothing when there is none."""
    path = build_directory / "CMakeCache.txt"
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except FileNotFoundError:
        return {}
    except OSError as error:
        raise EnvironmentProblem(f"cannot read {path}: {error}") from None
    variables: dict[str, str] = {}
    for line in lines:
        match = _CACHE_VARIABLE_PATTERN.match(line)
        if match is not None:
            variables[match.group("name")] = match.group("value")
    return variables


def read_compiler_identifier(build_directory: Path) -> str | None:
    """The C++ compiler identifier CMake detected for the build ("Clang", "GNU"), or None when it is not recorded."""
    for path in sorted(build_directory.glob("CMakeFiles/*/CMakeCXXCompiler.cmake")):
        try:
            match = _COMPILER_ID_PATTERN.search(path.read_text(encoding="utf-8", errors="replace"))
        except OSError:
            continue
        if match is not None:
            return match.group("identifier")
    return None


def inspect_build_directory(root: Path, build_directory: Path) -> str:
    """Checks that build_directory is a Ninja build of root with Clang and a compile database; returns ninja's path."""
    database = build_directory / COMPILE_DATABASE_NAME
    if not database.is_file():
        raise EnvironmentProblem(
            f"{database} does not exist: configure and build the Clang preset first (for example 'cmake --preset "
            "linux-clang-debug' and 'cmake --build --preset linux-clang-debug')"
        )
    if not (build_directory / "build.ninja").is_file():
        raise EnvironmentProblem(f"{build_directory} is not a Ninja build: Tidy.py reads Ninja's dependency lists")
    cache = read_cmake_cache(build_directory)
    home = cache.get("CMAKE_HOME_DIRECTORY")
    if home and Path(home).resolve() != root:
        raise EnvironmentProblem(f"{build_directory} is a build of {home}, not of {root}")
    identifier = read_compiler_identifier(build_directory)
    if identifier is not None and identifier != "Clang":
        raise EnvironmentProblem(
            f"{build_directory} is a {identifier} build; clang-tidy runs over Clang presets' builds only "
            "(docs/Design/Testing.md §2.1)"
        )
    for ninja in (cache.get("CMAKE_MAKE_PROGRAM"), shutil.which("ninja")):
        if ninja and Path(ninja).is_file():
            return ninja
    raise EnvironmentProblem("ninja is not available: neither the build's CMAKE_MAKE_PROGRAM nor PATH has it")


@dataclasses.dataclass(frozen=True)
class CompileCommand:
    """One entry of a compile database: absolute directory, file and output, and the compiler's arguments."""

    directory: Path
    arguments: tuple[str, ...]
    file: Path
    output: Path | None

    @property
    def tidy_arguments(self) -> tuple[str, ...]:
        """The arguments without the precompiled-header flags (-Xclang -include-pch -Xclang <pch>, -include-pch
        <pch>): the cmake_pch.hxx that '-include' still names brings oxpch.h in as text, so clang-tidy parses it and
        checks its headers, and a precompiled header of another compiler version cannot fail the run."""
        kept: list[str] = []
        index = 0
        arguments = self.arguments
        while index < len(arguments):
            argument = arguments[index]
            if (
                argument == "-Xclang"
                and index + 3 < len(arguments)
                and arguments[index + 1] == "-include-pch"
                and arguments[index + 2] == "-Xclang"
            ):
                index += 4
                continue
            if argument == "-include-pch" and index + 1 < len(arguments):
                index += 2
                continue
            kept.append(argument)
            index += 1
        return tuple(kept)


def _output_from_arguments(arguments: Sequence[str]) -> str | None:
    for index, argument in enumerate(arguments):
        if argument == "-o" and index + 1 < len(arguments):
            return arguments[index + 1]
        if argument.startswith("-o") and len(argument) > 2:
            return argument[2:]
    return None


def load_compile_commands(build_directory: Path) -> list[CompileCommand]:
    """Reads the build's compile_commands.json strictly (the JSON compilation database of clang's documentation:
    directory, file, and arguments or a POSIX-shell command; output optional)."""
    path = build_directory / COMPILE_DATABASE_NAME
    try:
        document = OnyxJSON.read_file(path)
        if not isinstance(document, list):
            raise OnyxJSON.JSONError("a compile database must be an array", source=str(path), pointer="")
        commands: list[CompileCommand] = []
        for index, entry in enumerate(document):
            reader = OnyxJSON.ObjectReader(entry, "compile command", pointer=f"/{index}", source=str(path))
            directory = Path(reader.get("directory", str))
            if not directory.is_absolute():
                raise reader.error("directory must be an absolute path", "directory")
            arguments_value = reader.get("arguments", list, None)
            command_value = reader.get("command", str, None)
            if arguments_value is not None:
                if not arguments_value or not all(isinstance(argument, str) for argument in arguments_value):
                    raise reader.error("arguments must be a non-empty array of strings", "arguments")
                arguments = tuple(arguments_value)
            elif command_value is not None:
                arguments = tuple(shlex.split(command_value))
            else:
                raise reader.error("a compile command needs 'arguments' or 'command'")
            file = normalize(reader.get("file", str), directory)
            output_value = reader.get("output", str, None) or _output_from_arguments(arguments)
            output = normalize(output_value, directory) if output_value else None
            commands.append(CompileCommand(directory=normalize(directory, directory), arguments=arguments,
                                           file=file, output=output))
    except FileNotFoundError:
        raise EnvironmentProblem(f"{path} does not exist") from None
    except (OSError, OnyxJSON.JSONError, ValueError) as error:
        raise EnvironmentProblem(f"cannot read the compile database: {error}") from None
    return commands


@dataclasses.dataclass
class TranslationUnit:
    """An Onyx-owned source with every compile command the database holds for it (a source compiled into several
    targets, such as Tests/Support/TestMain.cpp, has one per target)."""

    source: Path
    relative: PurePosixPath
    commands: list[CompileCommand]


def collect_units(root: Path, commands: Iterable[CompileCommand]) -> list[TranslationUnit]:
    """Groups the compile commands of Onyx-owned sources by source; Vendor/ and generated sources are left out."""
    units: dict[Path, TranslationUnit] = {}
    for command in commands:
        real = Path(os.path.realpath(command.file))
        if not real.is_relative_to(root):
            continue
        relative = PurePosixPath(real.relative_to(root).as_posix())
        if not Format.is_onyx_source(relative) or relative.suffix.lower() not in Format.TRANSLATION_UNIT_EXTENSIONS:
            continue
        unit = units.get(command.file)
        if unit is None:
            unit = units[command.file] = TranslationUnit(source=command.file, relative=relative, commands=[])
        unit.commands.append(command)
    return sorted(units.values(), key=lambda unit: unit.relative)


# ----------------------------------------------------------------------------------------------------------------------
# Ninja dependency lists


@dataclasses.dataclass(frozen=True)
class RecordedDependencies:
    """What 'ninja -t deps' recorded for one output: the output's modification time then, and the files it read."""

    mtime_ns: int
    valid: bool
    paths: tuple[Path, ...]


def read_ninja_dependencies(ninja: str, build_directory: Path) -> dict[Path, RecordedDependencies]:
    """Every dependency list in the build's Ninja log ('ninja -t deps'), keyed by the absolute output path."""
    try:
        completed = subprocess.run(
            [ninja, "-C", str(build_directory), "-t", "deps"], capture_output=True, check=False,
            timeout=_TIDY_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise EnvironmentProblem(f"cannot run '{ninja} -t deps': {error}") from None
    if completed.returncode != 0:
        message = os.fsdecode(completed.stderr).strip() or f"exit code {completed.returncode}"
        raise EnvironmentProblem(f"'{ninja} -C {build_directory} -t deps' failed: {message}")
    recorded: dict[Path, RecordedDependencies] = {}
    target: Path | None = None
    mtime_ns = 0
    valid = False
    paths: list[Path] = []

    def flush() -> None:
        if target is not None:
            recorded[target] = RecordedDependencies(mtime_ns=mtime_ns, valid=valid, paths=tuple(paths))

    for raw_line in os.fsdecode(completed.stdout).splitlines():
        if raw_line.startswith("    ") and target is not None:
            paths.append(normalize(raw_line[4:], build_directory))
            continue
        match = _DEPENDENCIES_HEADER_PATTERN.match(raw_line)
        if match is None:
            continue
        flush()
        target = normalize(match.group("target"), build_directory)
        mtime_ns = int(match.group("mtime"))
        valid = match.group("state") == "VALID"
        paths = []
    flush()
    return recorded


class FileFacts:
    """Modification times and SHA-256 digests of files, each read at most once per run; safe for worker threads."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._mtimes: dict[Path, int | None] = {}
        self._digests: dict[Path, str] = {}

    def mtime_ns(self, path: Path) -> int | None:
        with self._lock:
            if path in self._mtimes:
                return self._mtimes[path]
        try:
            value: int | None = os.stat(path).st_mtime_ns
        except OSError:
            value = None
        with self._lock:
            self._mtimes[path] = value
        return value

    def digest(self, path: Path) -> str:
        with self._lock:
            cached = self._digests.get(path)
        if cached is not None:
            return cached
        with open(path, "rb") as stream:
            value = hashlib.file_digest(stream, "sha256").hexdigest()
        with self._lock:
            self._digests[path] = value
        return value


def current_dependencies(
    unit: TranslationUnit, recorded: Mapping[Path, RecordedDependencies], facts: FileFacts
) -> list[Path] | None:
    """The unit's dependency list when it is current (see the module documentation), else None: never cached."""
    union: set[Path] = set()
    for command in unit.commands:
        dependencies = recorded.get(command.output) if command.output is not None else None
        if dependencies is None or not dependencies.valid:
            return None
        for path in dependencies.paths:
            modified = facts.mtime_ns(path)
            if modified is None or modified > dependencies.mtime_ns:
                return None
            union.add(path)
    if unit.source not in union:
        return None
    return sorted(union)


def recorded_paths(unit: TranslationUnit, recorded: Mapping[Path, RecordedDependencies]) -> set[Path]:
    """Every file that any recorded dependency list of the unit names, current or not."""
    paths: set[Path] = {unit.source}
    for command in unit.commands:
        if command.output is not None and command.output in recorded:
            paths.update(recorded[command.output].paths)
    return paths


# ----------------------------------------------------------------------------------------------------------------------
# Diagnostics


@dataclasses.dataclass(frozen=True)
class Diagnostic:
    """One clang-tidy diagnostic: where, how severe, what and by which check, with its notes and source excerpt."""

    file: str
    line: int
    column: int
    severity: str
    message: str
    check: str
    text: str

    @property
    def identity(self) -> tuple[str, int, int, str, str]:
        return (self.file, self.line, self.column, self.check, self.message)


def parse_diagnostics(output: str, directory: Path) -> list[Diagnostic]:
    """The diagnostics of clang-tidy's standard output; notes and excerpts stay in the text of their diagnostic."""
    diagnostics: list[Diagnostic] = []
    header: re.Match[str] | None = None
    block: list[str] = []

    def flush() -> None:
        if header is None:
            return
        checks = [name for name in (header.group("checks") or "").split(",") if name and not name.startswith("-")]
        diagnostics.append(
            Diagnostic(
                file=str(normalize(header.group("file"), directory)),
                line=int(header.group("line")),
                column=int(header.group("column")),
                severity=header.group("severity"),
                message=header.group("message"),
                check=checks[0] if checks else "clang-diagnostic-error",
                text="\n".join(block),
            )
        )

    for line in output.splitlines():
        match = _DIAGNOSTIC_PATTERN.match(line)
        if match is not None:
            flush()
            header = match
            block = [line]
        elif header is not None:
            block.append(line)
    flush()
    return diagnostics


def display_text(root: Path, text: str) -> str:
    """text with the work tree's absolute path removed from the start of its lines (repository-relative paths)."""
    return re.sub(r"^" + re.escape(f"{root}{os.sep}"), "", text, flags=re.MULTILINE)


def display_path(root: Path, path: str) -> str:
    candidate = Path(path)
    return candidate.relative_to(root).as_posix() if candidate.is_relative_to(root) else path


# ----------------------------------------------------------------------------------------------------------------------
# Cache


class TidyCache:
    """build/<preset>/TidyCache/: one canonical JSON document per key (Type TidyCacheEntry), written atomically, so
    concurrent runs of the same build share it safely."""

    def __init__(self, directory: Path) -> None:
        self.directory = directory

    def path(self, key: str) -> Path:
        return self.directory / f"{key}.json"

    def load(self, key: str) -> list[Diagnostic] | None:
        """The cached diagnostics of key, or None when there is no valid entry; a hit refreshes the entry's age."""
        path = self.path(key)
        try:
            reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), CACHE_ENTRY_TYPE, source=str(path))
            if reader.get("Type", str) != CACHE_ENTRY_TYPE or reader.get("FormatVersion", int) != CACHE_FORMAT_VERSION:
                return None
            if reader.get("Key", str) != key:
                return None
            reader.get("Source", str)
            diagnostics: list[Diagnostic] = []
            for index, value in enumerate(reader.get("Diagnostics", list)):
                item = OnyxJSON.ObjectReader(value, "Diagnostic", pointer=reader.child("Diagnostics", index))
                diagnostics.append(
                    Diagnostic(
                        file=item.get("File", str),
                        line=item.get("Line", int),
                        column=item.get("Column", int),
                        severity=item.get("Severity", str),
                        message=item.get("Message", str),
                        check=item.get("Check", str),
                        text=item.get("Text", str),
                    )
                )
                item.finish()
            reader.finish()
        except (OSError, OnyxJSON.JSONError):
            return None
        try:
            os.utime(path)
        except OSError:
            pass
        return diagnostics

    def store(self, key: str, unit: TranslationUnit, diagnostics: Sequence[Diagnostic]) -> None:
        self.directory.mkdir(parents=True, exist_ok=True)
        document = {
            "Diagnostics": [
                {
                    "Check": diagnostic.check,
                    "Column": diagnostic.column,
                    "File": diagnostic.file,
                    "Line": diagnostic.line,
                    "Message": diagnostic.message,
                    "Severity": diagnostic.severity,
                    "Text": diagnostic.text,
                }
                for diagnostic in diagnostics
            ],
            "FormatVersion": CACHE_FORMAT_VERSION,
            "Key": key,
            "Source": unit.relative.as_posix(),
            "Type": CACHE_ENTRY_TYPE,
        }
        OnyxJSON.write_file(self.path(key), document)

    def prune(self, now: float) -> int:
        """Removes the entries no run used for CACHE_RETENTION_SECONDS and the derived compile databases that a killed
        run left behind; returns the number of entries removed."""
        removed = 0
        try:
            children = list(self.directory.iterdir())
        except OSError:
            return 0
        for child in children:
            try:
                age = now - child.stat().st_mtime
            except OSError:
                continue
            if child.is_file() and _CACHE_NAME_PATTERN.fullmatch(child.name) and age > CACHE_RETENTION_SECONDS:
                child.unlink(missing_ok=True)
                removed += 1
            elif child.is_dir() and child.name.startswith(_DATABASE_DIRECTORY_PREFIX) and age > STALE_DATABASE_SECONDS:
                shutil.rmtree(child, ignore_errors=True)
        return removed


# ----------------------------------------------------------------------------------------------------------------------
# Running clang-tidy


def llvm_regex_escape(text: str) -> str:
    """text as a literal in an LLVM (POSIX extended) regular expression."""
    return re.sub(r"([.\[\](){}*+?|^$\\])", r"\\\1", text)


def header_exclusion(root: Path, build_directory: Path) -> str:
    """The root-anchored --exclude-header-filter: the work tree's Vendor/ and build/ and the build directory, in
    their given and their resolved spellings."""
    prefixes: list[str] = []
    for directory in (root / "Vendor", root / "build", build_directory):
        for spelling in (os.path.normpath(directory), os.path.realpath(directory)):
            prefix = f"{spelling}{os.sep}"
            if prefix not in prefixes:
                prefixes.append(prefix)
    return "^(" + "|".join(llvm_regex_escape(prefix) for prefix in prefixes) + ")"


def configuration_files(root: Path, relative: PurePosixPath) -> list[Path]:
    """The .clang-tidy files from the unit's directory up to the work tree's top level, nearest first."""
    files: list[Path] = []
    directory = root / relative.parent
    while True:
        candidate = directory / CONFIGURATION_NAME
        if candidate.is_file():
            files.append(candidate)
        if directory == root or directory.parent == directory:
            return files
        directory = directory.parent


@dataclasses.dataclass
class TidyContext:
    """Everything a run of clang-tidy over units needs."""

    root: Path
    tool: Format.ClangTool
    database_directory: Path
    tidy_options: tuple[str, ...]
    cache: TidyCache
    recorded: Mapping[Path, RecordedDependencies]
    facts: FileFacts = dataclasses.field(default_factory=FileFacts)

    def cache_key(self, unit: TranslationUnit, dependencies: Sequence[Path]) -> str:
        material = {
            "CacheFormatVersion": CACHE_FORMAT_VERSION,
            "ClangTidy": self.tool.version_text,
            "Commands": sorted(
                (
                    {"Arguments": list(command.tidy_arguments), "Directory": str(command.directory),
                     "File": str(command.file)}
                    for command in unit.commands
                ),
                key=OnyxJSON.dumps_compact,
            ),
            "Configuration": {
                str(path): self.facts.digest(path) for path in configuration_files(self.root, unit.relative)
            },
            "Inputs": {str(path): self.facts.digest(path) for path in dependencies},
            "Options": list(self.tidy_options),
        }
        return hashlib.sha256(OnyxJSON.dumps_compact(material).encode("utf-8")).hexdigest()

    def cached_key(self, unit: TranslationUnit) -> str | None:
        """The unit's cache key while its dependency list is current, else None."""
        dependencies = current_dependencies(unit, self.recorded, self.facts)
        if dependencies is None:
            return None
        try:
            return self.cache_key(unit, dependencies)
        except OSError:
            return None


@dataclasses.dataclass(frozen=True)
class UnitResult:
    unit: TranslationUnit
    diagnostics: tuple[Diagnostic, ...] = ()
    from_cache: bool = False
    failure: str = ""


def write_database(directory: Path, units: Iterable[TranslationUnit]) -> None:
    """Writes the derived compile database that clang-tidy reads: the units' commands without precompiled headers."""
    entries = []
    for unit in units:
        for command in unit.commands:
            entry: dict[str, OnyxJSON.JSONValue] = {
                "arguments": list(command.tidy_arguments),
                "directory": str(command.directory),
                "file": str(command.file),
            }
            if command.output is not None:
                entry["output"] = str(command.output)
            entries.append(entry)
    OnyxJSON.write_file(directory / COMPILE_DATABASE_NAME, entries)


def run_clang_tidy(context: TidyContext, unit: TranslationUnit, *, fix: bool) -> UnitResult:
    """Runs clang-tidy on one unit and parses its diagnostics; a run that ends otherwise than with exit code 0, or
    with exit code 1 and at least one diagnostic, is a failure."""
    command = [context.tool.path, "-p", str(context.database_directory), "--quiet", *context.tidy_options]
    if fix:
        command += ["--fix", "--format-style=file"]
    command.append(str(unit.source))
    try:
        completed = subprocess.run(
            command, cwd=context.root, capture_output=True, text=True, errors="replace", check=False,
            timeout=_TIDY_TIMEOUT_SECONDS,
        )
    except subprocess.TimeoutExpired:
        return UnitResult(unit, failure=f"clang-tidy did not finish within {_TIDY_TIMEOUT_SECONDS} s")
    except OSError as error:
        return UnitResult(unit, failure=f"cannot run clang-tidy: {error}")
    diagnostics = tuple(parse_diagnostics(completed.stdout, unit.commands[0].directory))
    if completed.returncode == 0 or (completed.returncode == 1 and diagnostics):
        return UnitResult(unit, diagnostics=diagnostics)
    output = (completed.stdout + completed.stderr).strip()
    return UnitResult(unit, diagnostics=diagnostics,
                      failure=f"clang-tidy exited with code {completed.returncode}:\n{output}")


def check_unit(context: TidyContext, unit: TranslationUnit) -> UnitResult:
    """The unit's diagnostics from the cache, or from clang-tidy, stored in the cache when the unit is cacheable."""
    key = context.cached_key(unit)
    if key is not None:
        cached = context.cache.load(key)
        if cached is not None:
            return UnitResult(unit, diagnostics=tuple(cached), from_cache=True)
    result = run_clang_tidy(context, unit, fix=False)
    compiler_error = any(diagnostic.check.startswith("clang-diagnostic-") for diagnostic in result.diagnostics)
    if key is not None and not result.failure and not compiler_error:
        try:
            context.cache.store(key, unit, result.diagnostics)
        except (OSError, OnyxJSON.JSONError) as error:
            # A cache that cannot be written costs time, never correctness.
            print(f"Tidy.py: cannot write the cache entry of {unit.relative}: {error}", file=sys.stderr)
    return result


def check_units(context: TidyContext, units: Sequence[TranslationUnit], jobs: int) -> list[UnitResult]:
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as executor:
        return list(executor.map(lambda unit: check_unit(context, unit), units))


def apply_fixes(context: TidyContext, units: Sequence[TranslationUnit]) -> None:
    """Runs clang-tidy --fix on each unit that is not known to be clean, one at a time."""
    for unit in units:
        key = context.cached_key(unit)
        if key is not None:
            cached = context.cache.load(key)
            if cached is not None and not cached:
                continue
        result = run_clang_tidy(context, unit, fix=True)
        if result.failure:
            print(f"{unit.relative}: clang-tidy --fix failed: {result.failure}")
        elif result.diagnostics:
            print(f"{unit.relative}: clang-tidy --fix ran on {Format.counted(len(result.diagnostics), 'diagnostic')}")


def report(root: Path, tool: Format.ClangTool, results: Sequence[UnitResult]) -> int:
    """Prints every distinct diagnostic once (a header's appear in every unit that includes it) and a summary."""
    unique: dict[tuple[str, int, int, str, str], Diagnostic] = {}
    for result in results:
        for diagnostic in result.diagnostics:
            unique.setdefault(diagnostic.identity, diagnostic)
    for diagnostic in sorted(unique.values(), key=lambda item: (display_path(root, item.file), item.line,
                                                                 item.column, item.check)):
        print(display_text(root, diagnostic.text))
    failures = [result for result in results if result.failure]
    for result in failures:
        print(f"{result.unit.relative}: error: {display_text(root, result.failure)}")
    hits = sum(1 for result in results if result.from_cache)
    scope = f"{Format.counted(len(results), 'translation unit')} ({hits} from the cache), clang-tidy {tool.version}"
    if unique or failures:
        files = len({diagnostic.file for diagnostic in unique.values()})
        problems = [f"{Format.counted(len(unique), 'diagnostic')} in {Format.counted(files, 'file')}"]
        if failures:
            problems.append(f"{Format.counted(len(failures), 'unit')} that clang-tidy could not check")
        print(f"Tidy.py: {', '.join(problems)}; {scope}")
        return EXIT_FAILURE
    print(f"Tidy.py: no diagnostic; {scope}")
    return EXIT_SUCCESS


# ----------------------------------------------------------------------------------------------------------------------
# Naming samples (docs/Design/Testing.md §9.3)


def kind_text(option_kind: str) -> str:
    """The kind text of clang-tidy's naming diagnostics for a configuration kind: PrivateMember -> private member."""
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", " ", option_kind).lower()


def configured_naming_kinds(tool: Format.ClangTool, root: Path, source: Path) -> set[str]:
    """The kind texts of every readability-identifier-naming.<Kind>Case option in the configuration of source."""
    try:
        completed = subprocess.run(
            [tool.path, "--dump-config", str(source), "--"], cwd=root, capture_output=True, text=True,
            errors="replace", check=False, timeout=_TIDY_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise EnvironmentProblem(f"cannot run '{tool.path} --dump-config': {error}") from None
    if completed.returncode != 0:
        raise EnvironmentProblem(f"'{tool.path} --dump-config {source}' failed: {completed.stderr.strip()}")
    return {kind_text(match.group("kind")) for match in _NAMING_KIND_OPTION_PATTERN.finditer(completed.stdout)}


def read_expectations(path: Path, relative: PurePosixPath, kinds: set[str]) -> tuple[Counter[tuple[int, str]],
                                                                                         list[str]]:
    """The (line, kind) pairs of the trailing "// EXPECT: <kind>" comments of a sample, and the problems of malformed
    or unknown ones; lines that hold only a comment are prose and never expectations."""
    expectations: Counter[tuple[int, str]] = Counter()
    problems: list[str] = []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        if line.lstrip().startswith("//") or _EXPECTATION_MARKER_PATTERN.search(line) is None:
            continue
        match = _EXPECTATION_PATTERN.search(line)
        if match is None:
            problems.append(f"{relative}:{number}: malformed expectation; write '// EXPECT: <kind>' at the line's end")
            continue
        kind = match.group("kind")
        if kind not in kinds:
            problems.append(f"{relative}:{number}: '{kind}' is no naming kind that .clang-tidy configures")
            continue
        expectations[(number, kind)] += 1
    return expectations, problems


def evaluate_naming_samples(
    root: Path,
    good: UnitResult,
    bad: UnitResult,
    expectations: Counter[tuple[int, str]],
    kinds: set[str],
) -> list[str]:
    """The problems of a naming-sample run: any diagnostic of Good.cpp, any diagnostic of Bad.cpp but the expected
    naming ones, an expectation without its diagnostic, and a configured kind that no expectation covers."""
    problems: list[str] = []
    for result in (good, bad):
        if result.failure:
            problems.append(f"{result.unit.relative}: clang-tidy could not check it: {result.failure}")
    for diagnostic in good.diagnostics:
        problems.append(f"{display_path(root, diagnostic.file)}:{diagnostic.line}: unexpected diagnostic: "
                        f"{diagnostic.message} [{diagnostic.check}]")
    actual: Counter[tuple[int, str]] = Counter()
    for diagnostic in bad.diagnostics:
        match = _NAMING_MESSAGE_PATTERN.match(diagnostic.message)
        if diagnostic.file == str(bad.unit.source) and diagnostic.check == NAMING_CHECK and match is not None:
            actual[(diagnostic.line, match.group("kind"))] += 1
        else:
            problems.append(f"{display_path(root, diagnostic.file)}:{diagnostic.line}: unexpected diagnostic: "
                            f"{diagnostic.message} [{diagnostic.check}]")
    relative = bad.unit.relative
    for line, kind in sorted((expectations - actual).elements()):
        problems.append(f"{relative}:{line}: expected a '{kind}' naming diagnostic, but clang-tidy reported none")
    for line, kind in sorted((actual - expectations).elements()):
        problems.append(f"{relative}:{line}: unexpected '{kind}' naming diagnostic (no '// EXPECT: {kind}' there)")
    covered = {kind for _, kind in expectations}
    for kind in sorted(kinds - covered):
        problems.append(f"{relative}: no line expects a '{kind}' diagnostic, but .clang-tidy configures that kind")
    return problems


def check_naming_samples(context: TidyContext, good: TranslationUnit, bad: TranslationUnit) -> int:
    kinds = configured_naming_kinds(context.tool, context.root, bad.source)
    problems: list[str] = []
    if not kinds:
        problems.append(f"{CONFIGURATION_NAME} configures no readability-identifier-naming kind")
    expectations, annotation_problems = read_expectations(bad.source, bad.relative, kinds)
    problems += annotation_problems
    good_result, bad_result = check_units(context, [good, bad], jobs=2)
    problems += evaluate_naming_samples(context.root, good_result, bad_result, expectations, kinds)
    for problem in problems:
        print(display_text(context.root, problem))
    expected = sum(expectations.values())
    if problems:
        print(f"Tidy.py: the naming samples do not hold: {Format.counted(len(problems), 'problem')} "
              f"(clang-tidy {context.tool.version})")
        return EXIT_FAILURE
    print(f"Tidy.py: the naming samples hold: {good.relative} has no diagnostic, and {bad.relative} has exactly its "
          f"{expected} expected naming diagnostics, covering all {len(kinds)} configured kinds "
          f"(clang-tidy {context.tool.version})")
    return EXIT_SUCCESS


# ----------------------------------------------------------------------------------------------------------------------
# Runs


def select_units(
    root: Path,
    units: Sequence[TranslationUnit],
    recorded: Mapping[Path, RecordedDependencies],
    arguments: argparse.Namespace,
) -> list[TranslationUnit]:
    """The units that --changed or --staged selects (all units without either): those whose source or recorded header
    changed, and every unit below a changed .clang-tidy. A selected Onyx-owned source that the compile database does
    not hold is named on stderr."""
    if not arguments.changed and not arguments.staged:
        return list(units)
    files = Format.list_selected_files(root, staged=arguments.staged, changed=arguments.changed, base=arguments.base)
    changed = {Path(os.path.normpath(root / name)) for name in files}
    configurations = [PurePosixPath(name).parent for name in files if PurePosixPath(name).name == CONFIGURATION_NAME]

    def is_selected(unit: TranslationUnit) -> bool:
        for directory in configurations:
            if directory == PurePosixPath(".") or unit.relative.is_relative_to(directory):
                return True
        return not changed.isdisjoint(recorded_paths(unit, recorded))

    selected = [unit for unit in units if is_selected(unit)]
    known = {unit.relative for unit in units} | {BAD_SAMPLE}
    for name in files:
        relative = PurePosixPath(name)
        if (
            Format.is_onyx_source(relative)
            and relative.suffix.lower() in Format.TRANSLATION_UNIT_EXTENSIONS
            and relative not in known
            and (root / relative).is_file()
        ):
            print(f"Tidy.py: {relative} is not in the compile database (not compiled in this preset, or built before "
                  "it existed), so it is not checked", file=sys.stderr)
    return selected


def resolve_build_directory(root: Path, arguments: argparse.Namespace) -> Path:
    if arguments.build_dir is not None:
        directory = Path(arguments.build_dir).resolve()
        if not directory.is_dir():
            raise UsageError(f"--build-dir {arguments.build_dir}: no such directory")
        return directory
    if _PRESET_PATTERN.fullmatch(arguments.preset) is None:
        raise UsageError(f"--preset {arguments.preset}: not a preset name")
    return root / "build" / arguments.preset


def _run(arguments: argparse.Namespace) -> int:
    root = Format.candidate_root(arguments.root)
    tool = Format.find_clang_tool("clang-tidy", Format.read_major_pin(root, "ClangTidy"))
    root = Format.verify_root(root)
    build_directory = resolve_build_directory(root, arguments)
    ninja = inspect_build_directory(root, build_directory)
    units = collect_units(root, load_compile_commands(build_directory))
    cache = TidyCache(build_directory / CACHE_DIRECTORY_NAME)

    if arguments.naming_samples:
        samples = {unit.relative: unit for unit in units if unit.relative in (GOOD_SAMPLE, BAD_SAMPLE)}
        for sample in (GOOD_SAMPLE, BAD_SAMPLE):
            if sample not in samples:
                raise EnvironmentProblem(
                    f"the compile database of {build_directory} has no command for {sample}: OnyxNamingSamples "
                    "(Tests/Lint/NamingSamples/Tests.cmake) exists in Clang presets; reconfigure the build"
                )
        selected = [samples[GOOD_SAMPLE], samples[BAD_SAMPLE]]
    else:
        units = [unit for unit in units if unit.relative != BAD_SAMPLE]
        if not units:
            raise EnvironmentProblem(f"the compile database of {build_directory} holds no Onyx-owned translation unit")
        selected = []

    recorded = read_ninja_dependencies(ninja, build_directory)
    if not arguments.naming_samples:
        selected = select_units(root, units, recorded, arguments)
        if not selected:
            print("Tidy.py: no translation unit selected")
            return EXIT_SUCCESS

    try:
        cache.directory.mkdir(parents=True, exist_ok=True)
        database_directory = Path(tempfile.mkdtemp(prefix=_DATABASE_DIRECTORY_PREFIX, dir=cache.directory))
    except OSError as error:
        raise EnvironmentProblem(f"cannot create a directory under {cache.directory}: {error}") from None
    try:
        try:
            write_database(database_directory, selected)
        except OSError as error:
            raise EnvironmentProblem(f"cannot write the derived compile database: {error}") from None
        context = TidyContext(
            root=root,
            tool=tool,
            database_directory=database_directory,
            tidy_options=(f"--exclude-header-filter={header_exclusion(root, build_directory)}",),
            cache=cache,
            recorded=recorded,
        )
        if arguments.naming_samples:
            return check_naming_samples(context, selected[0], selected[1])
        if arguments.fix:
            apply_fixes(context, selected)
            context.facts = FileFacts()
        status = report(root, tool, check_units(context, selected, arguments.jobs))
    finally:
        shutil.rmtree(database_directory, ignore_errors=True)
    if not arguments.changed and not arguments.staged:
        cache.prune(time.time())
    return status


# ----------------------------------------------------------------------------------------------------------------------
# Self-test

# The stand-in compiler of the self-test build: it writes the object and a Makefile depfile that lists the source
# and the headers it is given, so Ninja records exactly that dependency list ('deps = gcc').
_FAKE_COMPILER: Final = r'''import sys
from pathlib import Path


def escape(path: str) -> str:
    return path.replace("\\", "\\\\").replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")


output, depfile, source, *headers = sys.argv[1:]
Path(output).parent.mkdir(parents=True, exist_ok=True)
Path(output).write_bytes(b"object\n")
Path(depfile).write_text(escape(output) + ": " + " ".join(escape(path) for path in [source, *headers]) + "\n",
                         encoding="utf-8")
'''

_WRAPPER: Final = '''\
import os
import sys

if sys.argv[1:] != ["--version"]:
    with open({log!r}, "a", encoding="utf-8") as stream:
        stream.write(" ".join(sys.argv[1:]) + "\\n")
os.execv({tool!r}, [{tool!r}, *sys.argv[1:]])
'''

_WIDGET_HEADER: Final = """#pragma once

namespace Onyx {

	int GetWidgetCount();

}
"""

_WIDGET_SOURCE: Final = """#include "Onyx/Sample/Widget.h"

#include "Generated.h"

namespace Onyx {

	int GetWidgetCount()
	{
		return generated_value();
	}

}
"""

_WIDGET_SOURCE_WITH_ERROR: Final = """#include "Onyx/Sample/Widget.h"

#include "Generated.h"

namespace {

	int bad_function()
	{
		return 1;
	}

}

namespace Onyx {

	int GetWidgetCount()
	{
		return generated_value() + bad_function();
	}

}
"""

_GADGET_HEADER: Final = """#pragma once

namespace Onyx {

	int GetGadgetCount();

}
"""

_GADGET_HEADER_WITH_ERROR: Final = """#pragma once

namespace Onyx {

	int GetGadgetCount();

	inline int bad_header_function()
	{
		return 2;
	}

}
"""

_GADGET_SOURCE: Final = """#include "Onyx/Sample/Gadget.h"

#include <upstream/Values.h>

namespace Onyx {

	int GetGadgetCount()
	{
		return upstream_value();
	}

}
"""

_CLEAN_SOURCE: Final = """namespace {

	[[maybe_unused]] int Answer()
	{
		return 42;
	}

}
"""

# Misnamed code that Tidy.py must never report: upstream sources and headers, the Onyx-owned glue, generated headers
# in the build directory (the generated header is included through -I, so only the header exclusion hides it).
_MISNAMED_SOURCE: Final = "int upstream_function()\n{\n\treturn 0;\n}\n"
_MISNAMED_HEADER: Final = "#pragma once\n\ninline int upstream_value()\n{\n\treturn 1;\n}\n"
_GENERATED_HEADER: Final = "#pragma once\n\ninline int generated_value()\n{\n\treturn 3;\n}\n"


@dataclasses.dataclass(frozen=True)
class _UnitSpecification:
    """A translation unit of a self-test build: its source, the headers its stand-in compile records, whether Ninja
    builds it, and whether its compile database entry uses "command" instead of "arguments"."""

    source: str
    headers: tuple[str, ...] = ()
    built: bool = True
    shell_command: bool = False


_SAMPLE_UNITS: Final = (
    _UnitSpecification("Onyx/Source/Onyx/Sample/Widget.cpp",
                       ("Onyx/Source/Onyx/Sample/Widget.h", "build/Self/Generated/Generated.h")),
    _UnitSpecification("Onyx/Source/Onyx/Sample/Gadget.cpp",
                       ("Onyx/Source/Onyx/Sample/Gadget.h", "Vendor/Upstream/include/upstream/Values.h"),
                       shell_command=True),
    _UnitSpecification("Onyx/Source/Onyx/Sample/Unbuilt.cpp", built=False),
    _UnitSpecification("Vendor/Upstream/upstream.cpp"),
    _UnitSpecification("Vendor/Integration/Glue.cpp"),
    _UnitSpecification(str(GOOD_SAMPLE), built=False),
    _UnitSpecification(str(BAD_SAMPLE), built=False),
)


def _ninja_path(path: str) -> str:
    """A path as Ninja's build statements write it."""
    return path.replace("$", "$$").replace(" ", "$ ").replace(":", "$:")


class _TidySelfTest:
    """Fixtures of the Tidy.py self-test: repositories with a Ninja build of stand-in objects, in a directory named
    build/Vendor/, so the committed ExcludeHeaderFilterRegex alone would hide every header of them."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.environment = Format.self_test_environment(scratch)
        self.major = Format.read_major_pin(REPOSITORY_ROOT, "ClangTidy")
        self.real_tool = Format.find_clang_tool("clang-tidy", self.major)
        ninja = shutil.which("ninja")
        Format.expect(ninja is not None, "ninja is not on PATH")
        assert ninja is not None
        self.ninja = ninja
        self.compiler = scratch / "FakeCompiler.py"
        self.compiler.write_text(_FAKE_COMPILER, encoding="utf-8")
        self.log = scratch / "ClangTidyCalls.log"
        self.tools = scratch / "Tools"
        Format.link_tool(self.tools, "git")
        Format.link_tool(self.tools, "ninja")
        wrapper = self.tools / "clang-tidy"
        wrapper.write_text(f"#!{sys.executable}\n" + _WRAPPER.format(log=str(self.log), tool=self.real_tool.path),
                           encoding="utf-8")
        wrapper.chmod(0o755)
        self.counter = 0

    def repository(self, files: Mapping[str, str], *, configure_cache: bool = True) -> Path:
        """A committed repository with the given files, the repository's .clang-tidy and .clang-format, the pin, and
        build/Self/ holding a compile database and a Ninja build of every built unit of _SAMPLE_UNITS."""
        self.counter += 1
        root = self.scratch / "build" / "Vendor" / f"Repository{self.counter}"
        root.mkdir(parents=True)
        shutil.copyfile(REPOSITORY_ROOT / CONFIGURATION_NAME, root / CONFIGURATION_NAME)
        shutil.copyfile(REPOSITORY_ROOT / ".clang-format", root / ".clang-format")
        Format.write_text(root / ".gitignore", "/build/\n")
        Format.write_text(
            root / Format.TOOL_VERSIONS_PATH,
            OnyxJSON.dumps({"FormatVersion": 1, "Tools": {"ClangTidy": {"Major": self.major}}, "Type": "ToolVersions"}),
        )
        defaults = {
            "Onyx/Source/Onyx/Sample/Widget.h": _WIDGET_HEADER,
            "Onyx/Source/Onyx/Sample/Widget.cpp": _WIDGET_SOURCE,
            "Onyx/Source/Onyx/Sample/Gadget.h": _GADGET_HEADER,
            "Onyx/Source/Onyx/Sample/Gadget.cpp": _GADGET_SOURCE,
            "Onyx/Source/Onyx/Sample/Unbuilt.cpp": _CLEAN_SOURCE,
            "Vendor/Upstream/upstream.cpp": _MISNAMED_SOURCE,
            "Vendor/Upstream/include/upstream/Values.h": _MISNAMED_HEADER,
            "Vendor/Integration/Glue.cpp": _MISNAMED_SOURCE,
            str(GOOD_SAMPLE): (REPOSITORY_ROOT / GOOD_SAMPLE).read_text(encoding="utf-8"),
            str(BAD_SAMPLE): (REPOSITORY_ROOT / BAD_SAMPLE).read_text(encoding="utf-8"),
            "build/Self/Generated/Generated.h": _GENERATED_HEADER,
        }
        for relative, text in {**defaults, **files}.items():
            Format.write_text(root / relative, text)
        self.git(root, "init", "--quiet")
        self.git(root, "add", "-A")
        self.git(root, "commit", "--quiet", "-m", "Base")
        self._write_build(root, configure_cache)
        self.build(root)
        self.log.unlink(missing_ok=True)
        return root

    def _write_build(self, root: Path, configure_cache: bool) -> None:
        build = root / "build" / "Self"
        database: list[OnyxJSON.JSONValue] = []
        python = shlex.quote(sys.executable).replace("$", "$$")
        compiler = shlex.quote(str(self.compiler)).replace("$", "$$")
        statements = [
            "ninja_required_version = 1.10",
            "rule compile",
            f"  command = {python} -B {compiler} $out $out.d $in $headers",
            "  depfile = $out.d",
            "  deps = gcc",
            "  description = Compiling $in",
        ]
        for unit in _SAMPLE_UNITS:
            source = root / unit.source
            output = f"Objects/{unit.source}.o"
            arguments = ["clang++", "-std=c++20", f"-I{root / 'Onyx/Source'}", f"-I{root / 'Vendor/Upstream/include'}",
                         f"-I{build / 'Generated'}", "-c", str(source), "-o", output]
            entry: dict[str, OnyxJSON.JSONValue] = {"directory": str(build), "file": str(source), "output": output}
            if unit.shell_command:
                entry["command"] = shlex.join(arguments)
            else:
                entry["arguments"] = arguments
            database.append(entry)
            if unit.built:
                headers = " ".join(shlex.quote(str(root / header)) for header in unit.headers).replace("$", "$$")
                statements.append(f"build {_ninja_path(output)}: compile {_ninja_path(str(source))}")
                statements.append(f"  headers = {headers}")
        Format.write_text(build / "build.ninja", "\n".join(statements) + "\n")
        OnyxJSON.write_file(build / COMPILE_DATABASE_NAME, database)
        if configure_cache:
            Format.write_text(
                build / "CMakeCache.txt",
                f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\nCMAKE_MAKE_PROGRAM:FILEPATH={self.ninja}\n"
                "CMAKE_GENERATOR:INTERNAL=Ninja\n",
            )
            Format.write_text(build / "CMakeFiles/4.4.3/CMakeCXXCompiler.cmake",
                              'set(CMAKE_CXX_COMPILER "/usr/bin/clang++")\nset(CMAKE_CXX_COMPILER_ID "Clang")\n')

    def build(self, root: Path) -> None:
        result = Format.run_process([self.ninja, "-C", str(root / "build" / "Self")], root, self.environment)
        Format.expect(result.exit_code == 0, f"the stand-in Ninja build failed: {result.describe()}")

    def git(self, root: Path, *arguments: str) -> str:
        return Format.self_test_git(root, self.environment, *arguments)

    def tidy(self, root: Path, *arguments: str, path_variable: str | None = None) -> Format.ProcessResult:
        environment = dict(self.environment)
        environment["PATH"] = str(self.tools) if path_variable is None else path_variable
        command = [sys.executable, "-B", str(Path(__file__).resolve()), "--root", str(root),
                   "--build-dir", str(root / "build" / "Self"), *arguments]
        return Format.run_process(command, root, environment)

    def calls(self) -> list[str]:
        """The clang-tidy runs since the last call (each line names the unit it checked), then forgets them."""
        if not self.log.exists():
            return []
        lines = [line for line in self.log.read_text(encoding="utf-8").splitlines() if line]
        self.log.unlink()
        return lines


def _reported(result: Format.ProcessResult) -> set[tuple[str, int, str]]:
    """The (file, line, message) of every diagnostic a Tidy.py run printed."""
    reported: set[tuple[str, int, str]] = set()
    for line in result.stdout.splitlines():
        match = _DIAGNOSTIC_PATTERN.match(line)
        if match is not None:
            reported.add((match.group("file"), int(match.group("line")), match.group("message")))
    return reported


def _checked_units(calls: Sequence[str]) -> list[str]:
    """The sources of the clang-tidy runs, repository-relative from their Onyx/ or Tests/ root."""
    names: list[str] = []
    for call in calls:
        source = call.rsplit(" ", 1)[-1]
        match = re.search(r"/((?:Onyx|Tests)/.*)$", source)
        names.append(match.group(1) if match else source)
    return sorted(names)


def _case_seeded_errors(test: _TidySelfTest) -> None:
    root = test.repository({"Onyx/Source/Onyx/Sample/Widget.cpp": _WIDGET_SOURCE_WITH_ERROR,
                            "Onyx/Source/Onyx/Sample/Gadget.h": _GADGET_HEADER_WITH_ERROR})
    result = test.tidy(root)
    expected = {
        ("Onyx/Source/Onyx/Sample/Widget.cpp", 7, "invalid case style for function 'bad_function'"),
        ("Onyx/Source/Onyx/Sample/Gadget.h", 7, "invalid case style for function 'bad_header_function'"),
    }
    Format.expect(result.exit_code == EXIT_FAILURE, f"expected exit code 1, got {result.describe()}")
    Format.expect(_reported(result) == expected, f"expected {sorted(expected)}, got {sorted(_reported(result))}")
    checked = _checked_units(test.calls())
    Format.expect(
        checked == ["Onyx/Source/Onyx/Sample/Gadget.cpp", "Onyx/Source/Onyx/Sample/Unbuilt.cpp",
                    "Onyx/Source/Onyx/Sample/Widget.cpp", str(GOOD_SAMPLE)],
        f"clang-tidy checked {checked}, not the four Onyx-owned units without Bad.cpp and Vendor/",
    )
    # The control: the committed configuration alone hides the header's diagnostic in this checkout.
    plain = Format.run_process(
        [test.real_tool.path, "-p", str(root / "build" / "Self"), "--quiet",
         str(root / "Onyx/Source/Onyx/Sample/Gadget.cpp")],
        root, test.environment,
    )
    Format.expect(plain.exit_code == 0 and "bad_header_function" not in plain.stdout,
                  f"the control run with only the committed filter did not hide the header's diagnostic, so this case "
                  f"proves nothing: {plain.describe()}")


def _case_cache(test: _TidySelfTest) -> None:
    root = test.repository({})
    first = test.tidy(root)
    Format.expect(first.exit_code == EXIT_SUCCESS, f"the clean tree failed: {first.describe()}")
    Format.expect(len(test.calls()) == 4, "the first run did not check every unit")
    cache = root / "build" / "Self" / CACHE_DIRECTORY_NAME
    entries = sorted(path.name for path in cache.glob("*.json"))
    Format.expect(len(entries) == 2, f"expected the two built units in the cache, found {entries}")
    second = test.tidy(root)
    Format.expect(second.exit_code == EXIT_SUCCESS and "(2 from the cache)" in second.stdout,
                  f"the second run did not use the cache: {second.describe()}")
    checked = _checked_units(test.calls())
    Format.expect(checked == ["Onyx/Source/Onyx/Sample/Unbuilt.cpp", str(GOOD_SAMPLE)],
                  f"the second run checked {checked}, not only the units Ninja never built")
    Format.expect(not any(cache.glob(f"{_DATABASE_DIRECTORY_PREFIX}*")), "a derived compile database was left behind")


def _case_invalidation(test: _TidySelfTest) -> None:
    root = test.repository({})
    test.tidy(root)
    test.calls()
    header = root / "Onyx/Source/Onyx/Sample/Widget.h"
    objects = root / "build/Self/Objects/Onyx/Source/Onyx/Sample"
    built = (objects / "Widget.cpp.o").stat().st_mtime_ns
    header.write_text(_WIDGET_HEADER.replace("GetWidgetCount();", "GetWidgetCount(); // The number of widgets."),
                      encoding="utf-8")
    test.build(root)
    Format.expect((objects / "Widget.cpp.o").stat().st_mtime_ns > built,
                  "Ninja did not rebuild Widget.cpp.o after its header changed (coarse file-system timestamps?)")
    result = test.tidy(root)
    checked = _checked_units(test.calls())
    Format.expect(result.exit_code == EXIT_SUCCESS and checked == [
        "Onyx/Source/Onyx/Sample/Unbuilt.cpp", "Onyx/Source/Onyx/Sample/Widget.cpp", str(GOOD_SAMPLE)],
        f"after the header change clang-tidy checked {checked}, not Widget.cpp and the units never built")
    test.tidy(root)
    checked = _checked_units(test.calls())
    Format.expect(checked == ["Onyx/Source/Onyx/Sample/Unbuilt.cpp", str(GOOD_SAMPLE)],
                  f"the rebuilt Widget.cpp was not cached: clang-tidy checked {checked}")
    # A header edited after the build makes the dependency list outdated: never cached until Ninja rebuilds.
    header.write_text(_WIDGET_HEADER + "\n", encoding="utf-8")
    future = (objects / "Widget.cpp.o").stat().st_mtime_ns + 2_000_000_000
    os.utime(header, ns=(future, future))
    for run in ("first", "second"):
        test.tidy(root)
        checked = _checked_units(test.calls())
        Format.expect("Onyx/Source/Onyx/Sample/Widget.cpp" in checked,
                      f"the {run} run after an unbuilt header change took Widget.cpp from the cache")


def _case_prune(test: _TidySelfTest) -> None:
    root = test.repository({})
    cache = root / "build" / "Self" / CACHE_DIRECTORY_NAME
    unused = cache / f"{'a' * 64}.json"
    recent = cache / f"{'b' * 64}.json"
    unrelated = cache / "Notes.txt"
    stale_database = cache / f"{_DATABASE_DIRECTORY_PREFIX}Stale"
    for path in (unused, recent, unrelated, stale_database / COMPILE_DATABASE_NAME):
        Format.write_text(path, "[]\n")
    now = time.time()
    for path, age in ((unused, CACHE_RETENTION_SECONDS + 3600), (recent, CACHE_RETENTION_SECONDS - 3600),
                      (unrelated, CACHE_RETENTION_SECONDS + 3600), (stale_database, STALE_DATABASE_SECONDS + 3600)):
        os.utime(path, (now - age, now - age))
    (root / "Onyx/Source/Onyx/Sample/Widget.h").write_text(_WIDGET_HEADER + "\n", encoding="utf-8")
    result = test.tidy(root, "--changed")
    Format.expect(result.exit_code == EXIT_SUCCESS and unused.exists() and stale_database.exists(),
                  f"a --changed run pruned the cache: {result.describe()}")
    result = test.tidy(root)
    Format.expect(result.exit_code == EXIT_SUCCESS, f"the full run failed: {result.describe()}")
    Format.expect(not unused.exists() and not stale_database.exists(),
                  "the full run kept an entry unused for 14 days or a stale derived compile database")
    Format.expect(recent.exists() and unrelated.exists(), "the full run removed a recent entry or a foreign file")


def _case_changed_and_staged(test: _TidySelfTest) -> None:
    # Without a CMakeCache.txt, Tidy.py takes ninja from PATH.
    root = test.repository({}, configure_cache=False)
    header = root / "Onyx/Source/Onyx/Sample/Widget.h"
    header.write_text(_WIDGET_HEADER + "\n", encoding="utf-8")
    result = test.tidy(root, "--changed")
    checked = _checked_units(test.calls())
    Format.expect(result.exit_code == EXIT_SUCCESS and checked == ["Onyx/Source/Onyx/Sample/Widget.cpp"],
                  f"--changed after a header change checked {checked}: {result.describe()}")
    test.git(root, "checkout", "--", "Onyx/Source/Onyx/Sample/Widget.h")
    gadget = root / "Onyx/Source/Onyx/Sample/Gadget.cpp"
    gadget.write_text(_GADGET_SOURCE + "\n", encoding="utf-8")
    Format.write_text(root / "Onyx/Source/Onyx/Sample/Untracked.cpp", _CLEAN_SOURCE)
    test.git(root, "add", "Onyx/Source/Onyx/Sample/Gadget.cpp", "Onyx/Source/Onyx/Sample/Untracked.cpp")
    result = test.tidy(root, "--staged")
    checked = _checked_units(test.calls())
    Format.expect(result.exit_code == EXIT_SUCCESS and checked == ["Onyx/Source/Onyx/Sample/Gadget.cpp"],
                  f"--staged checked {checked}: {result.describe()}")
    Format.expect("Untracked.cpp is not in the compile database" in result.stderr,
                  f"the staged source outside the compile database was not reported: {result.stderr}")
    # A changed .clang-tidy selects every unit below it.
    root = test.repository({})
    with (root / CONFIGURATION_NAME).open("a", encoding="utf-8") as stream:
        stream.write("# A changed configuration.\n")
    result = test.tidy(root, "--changed")
    checked = _checked_units(test.calls())
    Format.expect(result.exit_code == EXIT_SUCCESS and checked == [
        "Onyx/Source/Onyx/Sample/Gadget.cpp", "Onyx/Source/Onyx/Sample/Unbuilt.cpp",
        "Onyx/Source/Onyx/Sample/Widget.cpp", str(GOOD_SAMPLE)],
        f"--changed after a .clang-tidy change checked {checked}: {result.describe()}")


def _case_naming_samples(test: _TidySelfTest) -> None:
    root = test.repository({})
    result = test.tidy(root, "--naming-samples")
    Format.expect(result.exit_code == EXIT_SUCCESS and "the naming samples hold" in result.stdout,
                  f"the repository's naming samples failed in a copy: {result.describe()}")
    bad = root / BAD_SAMPLE
    original = bad.read_text(encoding="utf-8")
    union_line = re.compile(r"(union number_bits)\s*// EXPECT: union$", re.MULTILINE)
    Format.expect(union_line.search(original) is not None, "Bad.cpp has no 'union number_bits // EXPECT: union' line")
    mutations = {
        "an annotation removed": union_line.sub(r"\1", original),
        "a clean line annotated": original.replace("\t\t\tint Signed;", "\t\t\tint Signed; // EXPECT: union", 1),
        "a kind left uncovered": union_line.sub("union NumberBits", original).replace("number_bits bits",
                                                                                      "NumberBits bits"),
        "an unknown kind": union_line.sub(r"\1 // EXPECT: onion", original),
    }
    expected_messages = {
        "an annotation removed": "unexpected 'union' naming diagnostic",
        "a clean line annotated": "expected a 'union' naming diagnostic, but clang-tidy reported none",
        "a kind left uncovered": "no line expects a 'union' diagnostic",
        "an unknown kind": "'onion' is no naming kind that .clang-tidy configures",
    }
    for name, text in mutations.items():
        bad.write_text(text, encoding="utf-8")
        result = test.tidy(root, "--naming-samples")
        Format.expect(result.exit_code == EXIT_FAILURE and expected_messages[name] in result.stdout,
                      f"Bad.cpp with {name}: {result.describe()}")
    bad.write_text(original, encoding="utf-8")
    (root / GOOD_SAMPLE).write_text(
        (root / GOOD_SAMPLE).read_text(encoding="utf-8").replace("int g_ShapeCount", "int shapeCount").replace(
            "g_ShapeCount", "shapeCount"), encoding="utf-8")
    result = test.tidy(root, "--naming-samples")
    Format.expect(result.exit_code == EXIT_FAILURE and "unexpected diagnostic: invalid case style for global "
                  "variable 'shapeCount'" in result.stdout, f"a misnamed Good.cpp passed: {result.describe()}")


def _case_fix(test: _TidySelfTest) -> None:
    root = test.repository({"Onyx/Source/Onyx/Sample/Widget.cpp": _WIDGET_SOURCE_WITH_ERROR})
    result = test.tidy(root, "--fix")
    source = (root / "Onyx/Source/Onyx/Sample/Widget.cpp").read_text(encoding="utf-8")
    Format.expect(result.exit_code == EXIT_SUCCESS, f"the fixed tree is not clean: {result.describe()}")
    Format.expect("int BadFunction()" in source and "+ BadFunction();" in source and "bad_function" not in source,
                  f"the rename was not applied:\n{source}")


def _case_major_refused(test: _TidySelfTest) -> None:
    root = test.repository({})
    tools = test.scratch / "OtherMajor"
    other = test.major - 5
    Format.link_tool(tools, "git")
    Format.write_fake_tool(tools, "clang-tidy", f"LLVM (http://llvm.org/):\n  LLVM version {other}.1.8", False)
    result = test.tidy(root, path_variable=str(tools))
    message = f"clang-tidy {test.major} required, found {other}; install it from apt.llvm.org"
    Format.expect(result.exit_code == EXIT_ENVIRONMENT and message in result.stderr,
                  f"another major was not refused: {result.describe()}")


def _case_environment(test: _TidySelfTest) -> None:
    root = test.repository({})
    build = root / "build" / "Self"
    (build / COMPILE_DATABASE_NAME).rename(build / "Moved.json")
    result = test.tidy(root)
    Format.expect(result.exit_code == EXIT_ENVIRONMENT and "configure and build the Clang preset first"
                  in result.stderr, f"a missing compile database: {result.describe()}")
    (build / "Moved.json").rename(build / COMPILE_DATABASE_NAME)
    compiler = build / "CMakeFiles/4.4.3/CMakeCXXCompiler.cmake"
    compiler.write_text('set(CMAKE_CXX_COMPILER_ID "GNU")\n', encoding="utf-8")
    result = test.tidy(root)
    Format.expect(result.exit_code == EXIT_ENVIRONMENT and "is a GNU build" in result.stderr,
                  f"a GCC build was not refused: {result.describe()}")


def _case_usage_errors(test: _TidySelfTest) -> None:
    root = test.repository({})
    script = str(Path(__file__).resolve())
    for arguments in (
        (),
        ("--preset", "linux-clang-debug", "--build-dir", str(root / "build" / "Self")),
        ("--preset", "../outside"),
        ("--build-dir", str(root / "build" / "Self"), "--naming-samples", "--changed"),
        ("--build-dir", str(root / "build" / "Self"), "--jobs", "0"),
        ("--build-dir", str(root / "build" / "Self"), "--base", "main"),
        ("--build-dir", str(root / "build" / "Self"), "--changed", "--base", "no-such-branch"),
        ("--self-test", "--fix"),
    ):
        environment = dict(test.environment)
        environment["PATH"] = str(test.tools)
        result = Format.run_process([sys.executable, "-B", script, "--root", str(root), *arguments], root, environment)
        Format.expect(result.exit_code == EXIT_USAGE,
                      f"{' '.join(arguments) or '(no arguments)'}: expected exit code 2, got {result.describe()}")


def _case_regex_escape() -> None:
    Format.expect(llvm_regex_escape("/a+b/(c)[d]{e}.f*g?h|i^j$k\\l-m~n") ==
                  "/a\\+b/\\(c\\)\\[d\\]\\{e\\}\\.f\\*g\\?h\\|i\\^j\\$k\\\\l-m~n", "an LLVM regex literal is wrong")


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="TidySelfTest-", dir=OnyxGit.scratch_parent()))
    try:
        try:
            test = _TidySelfTest(scratch)
        except (Format.CaseFailure, EnvironmentProblem, OSError) as error:
            print(f"FAIL self-test setup: {error}")
            return EXIT_FAILURE
        cases: list[tuple[str, Callable[[], None]]] = [
            ("a seeded naming error in a source and in a repository header is found below build/Vendor/ (the "
             "root-anchored header exclusion), while Vendor/, Vendor/Integration/, generated headers and Bad.cpp are "
             "not checked", lambda: _case_seeded_errors(test)),
            ("cache hit: a second run starts clang-tidy only for the units Ninja never built",
             lambda: _case_cache(test)),
            ("cache invalidation: a rebuilt header change reruns exactly its units; an unbuilt one is never cached",
             lambda: _case_invalidation(test)),
            ("a full run removes cache entries unused for 14 days and stale derived databases; --changed prunes "
             "nothing", lambda: _case_prune(test)),
            ("--changed and --staged check the units whose source or recorded header changed, and every unit "
             "below a changed .clang-tidy",
             lambda: _case_changed_and_staged(test)),
            ("--naming-samples passes the repository's samples and fails a missing, extra, uncovered or unknown "
             "expectation and a misnamed Good.cpp", lambda: _case_naming_samples(test)),
            ("--fix applies clang-tidy's rename and the check after it is clean", lambda: _case_fix(test)),
            ("another clang-tidy major is refused with exit code 4 (Testing.md §10.4)",
             lambda: _case_major_refused(test)),
            ("a missing compile database and a GCC build exit 4", lambda: _case_environment(test)),
            ("usage errors exit 2", lambda: _case_usage_errors(test)),
            ("header exclusions escape LLVM regular-expression syntax", _case_regex_escape),
        ]
        return Format.run_cases("Tidy self-test", cases)
    finally:
        OnyxGit.remove_tree(scratch)


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="Tidy.py",
        usage="%(prog)s (--preset P | --build-dir DIR) [--changed [--base REF] | --staged] [--fix] [--jobs N] "
        "[--root DIR]\n       %(prog)s (--preset P | --build-dir DIR) --naming-samples [--root DIR]\n"
        "       %(prog)s --self-test",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + documentation.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    build = parser.add_mutually_exclusive_group()
    build.add_argument("--preset", metavar="P", help="use build/P/ of a configured and built Clang preset")
    build.add_argument("--build-dir", metavar="DIR", help="use the build directory DIR")
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--changed", action="store_true", help="check the units changed since the merge base")
    selection.add_argument("--staged", action="store_true", help="check the units of the staged files")
    parser.add_argument(
        "--base", metavar="REF", help=f"the base revision of --changed (default: {Format.DEFAULT_BASE})"
    )
    parser.add_argument("--fix", action="store_true", help="apply clang-tidy's fixes, then check again")
    parser.add_argument("--jobs", metavar="N", type=int, help="clang-tidy processes at once (default: processors)")
    parser.add_argument("--naming-samples", action="store_true", help="check Tests/Lint/NamingSamples")
    parser.add_argument("--root", metavar="DIR", help="the top level of the git work tree to work on")
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        others = (arguments.preset, arguments.build_dir, arguments.base, arguments.jobs, arguments.root)
        if arguments.changed or arguments.staged or arguments.fix or arguments.naming_samples or any(
            value is not None for value in others
        ):
            parser.error("--self-test takes no other option")
        return _run_self_test()
    if arguments.preset is None and arguments.build_dir is None:
        parser.error("one of --preset and --build-dir is required")
    if arguments.base is not None and not arguments.changed:
        parser.error("--base needs --changed")
    if arguments.naming_samples and (arguments.changed or arguments.staged or arguments.fix):
        parser.error("--naming-samples takes no --changed, --staged or --fix")
    if arguments.jobs is not None and arguments.jobs < 1:
        parser.error("--jobs needs a positive number")
    if arguments.base is None:
        arguments.base = Format.DEFAULT_BASE
    if arguments.jobs is None:
        arguments.jobs = Format.default_jobs()
    try:
        return _run(arguments)
    except UsageError as error:
        print(f"Tidy.py: error: {error}", file=sys.stderr)
        return EXIT_USAGE
    except EnvironmentProblem as error:
        print(f"Tidy.py: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT


if __name__ == "__main__":
    sys.exit(main())
