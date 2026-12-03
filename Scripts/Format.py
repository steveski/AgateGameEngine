#!/usr/bin/env python3
"""Format.py: format the Onyx-owned C and C++ sources with clang-format, or check that they are formatted.

The repository's .clang-format encodes docs/CodeStyle.md §2-§3 (docs/Design/Testing.md §9.1, T11). This script applies
it to every C and C++ source (.c .cc .cpp .cxx .h .hh .hpp .hxx .inl) under the Onyx-owned roots Onyx/, OnyxEditor/,
OnyxPlayer/, OnyxShaderTools/, OnyxTools/, Tests/ and Tools/ and under Vendor/Integration/, the Onyx-owned glue.
Third-party trees (Vendor/<Name>/) keep their upstream style and are never touched, files inside a Shaders/ directory
are left to CheckFiles.py, and everything else (Examples/, Scripts/, docs/, build trees) is out of scope. The candidate
files come from git: the tracked files plus the untracked ones that .gitignore does not exclude, read from the working
tree; symbolic links are skipped.

clang-format is looked up on PATH as clang-format-<major>, then clang-format, where <major> is Tools.ClangFormat.Major
of Scripts/ToolVersions.json (docs/Design/Testing.md §10.4); a clang-format of another major is refused with exit
code 4 ("clang-format 23 required, found 18; install it from apt.llvm.org"). Files are formatted in parallel, one
clang-format process per file, with the .clang-format nearest to each file (--style=file, never a fallback style).

Options:
  --check          Report every selected file that clang-format would change, with the first line it changes, and
                   exit 1 if there is one; nothing is written. Without --check the selected files are rewritten in
                   place (atomically, keeping their permission bits); a file that is already formatted keeps its bytes
                   and its modification time.
  --staged         Select only the files that 'git diff --cached --name-only --diff-filter=ACMR HEAD' lists (every
                   staged file while HEAD does not exist yet), as they are in the working tree.
  --changed        Select only the files that differ between the merge base of --base and HEAD and the working tree
                   (added, copied, modified and renamed files, untracked ones that .gitignore does not exclude
                   included), as they are in the working tree. Every lint selects --staged and --changed files alike
                   (Scripts/OnyxGit.py staged_files and changed_files).
  --base REF       The base revision of --changed (default: main).
  --root DIR       Work on the git work tree whose top level is DIR instead of the one that holds this script.
  PATH ...         Narrow the selection to these files and directories (relative to the current directory; they must
                   lie inside the work tree). A named file outside the selection is reported on stderr and skipped.
  --self-test      Run the offline self-test in temporary git repositories (under $TMPDIR when that names a directory
                   inside this repository, as CTest's TestOutput/Tmp does, else under build/Tmp/), which it removes
                   afterwards; it needs git and the pinned clang-format.

Usage:
    python3 Scripts/Format.py [--check] [--staged | --changed [--base REF]] [--root DIR] [PATH ...]
    python3 Scripts/Format.py --self-test

Exit codes:
    0  success: every selected file is formatted (--check) or has been formatted; the self-test passed
    1  --check found a file that is not formatted, clang-format failed on a file, a formatted file could not be
       written (each named with "<file>: error: cannot write: <reason>"; the other files are still formatted), or a
       self-test case failed
    2  usage error: bad arguments, a --base revision that does not exist or shares no history with HEAD, a PATH that
       does not exist or lies outside the work tree, a --root that is not the top level of a git work tree
    4  environment: clang-format missing or of another major than Scripts/ToolVersions.json pins, an unreadable
       Scripts/ToolVersions.json, no .clang-format at the top level, git missing, or no git work tree
"""

import argparse
import concurrent.futures
import dataclasses
import difflib
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterable, Mapping, Sequence
from pathlib import Path, PurePosixPath
from typing import Final

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/Format.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

# No bytecode beside the scripts (Arch §16.1): the sibling modules imported below are never cached in __pycache__.
sys.dont_write_bytecode = True
_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent
"""The top level of the work tree that holds this script, the default --root."""

ONYX_SOURCE_ROOTS: Final = ("Onyx", "OnyxEditor", "OnyxPlayer", "OnyxShaderTools", "OnyxTools", "Tests", "Tools")
"""The top-level directories of Onyx-owned C and C++ code (Arch §2); Vendor/Integration/ is the one other place."""

INTEGRATION_DIRECTORY: Final = PurePosixPath("Vendor/Integration")
SHADER_DIRECTORY_NAME: Final = "Shaders"
SOURCE_EXTENSIONS: Final = frozenset({".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"})
TRANSLATION_UNIT_EXTENSIONS: Final = frozenset({".c", ".cc", ".cpp", ".cxx"})
TOOL_VERSIONS_PATH: Final = PurePosixPath("Scripts/ToolVersions.json")
DEFAULT_BASE: Final = "main"

EXIT_SUCCESS: Final = 0
EXIT_FAILURE: Final = 1
EXIT_USAGE: Final = 2
EXIT_ENVIRONMENT: Final = 4

_VERSION_PATTERN: Final = re.compile(r"\bversion (\d+)\.(\d+)(?:\.(\d+))?")
_TOOL_TIMEOUT_SECONDS: Final = 600


class UsageError(Exception):
    """Bad arguments: an unknown revision, a path outside the work tree (exit code 2)."""


class EnvironmentProblem(Exception):
    """A missing or refused tool, an unreadable pin or configuration, no git work tree (exit code 4)."""


# ----------------------------------------------------------------------------------------------------------------------
# Scope


def is_onyx_source(relative: PurePosixPath) -> bool:
    """True for a C or C++ source under one of the Onyx-owned roots (never Vendor/), outside every Shaders/
    directory."""
    parts = relative.parts
    return (
        len(parts) > 1
        and parts[0] in ONYX_SOURCE_ROOTS
        and SHADER_DIRECTORY_NAME not in parts[1:-1]
        and relative.suffix.lower() in SOURCE_EXTENSIONS
    )


def is_format_target(relative: PurePosixPath) -> bool:
    """True for a file that Format.py formats: an Onyx-owned C or C++ source or one under Vendor/Integration/."""
    if relative.is_relative_to(INTEGRATION_DIRECTORY) and relative != INTEGRATION_DIRECTORY:
        return relative.suffix.lower() in SOURCE_EXTENSIONS
    return is_onyx_source(relative)


# ----------------------------------------------------------------------------------------------------------------------
# git


def _split_paths(output: bytes) -> list[str]:
    """Splits the NUL-terminated path list of a git '-z' command."""
    return [os.fsdecode(entry) for entry in output.split(b"\0") if entry]


def candidate_root(option: str | None) -> Path:
    """Returns the directory to act on, --root DIR or the work tree that holds this script, without asking git yet,
    so the tool checks come first (docs/Design/Testing.md §10.1 runs them before anything else)."""
    candidate = Path(option).resolve() if option is not None else REPOSITORY_ROOT
    if not candidate.is_dir():
        raise UsageError(f"--root {option}: no such directory")
    return candidate


def verify_root(candidate: Path) -> Path:
    """Checks that candidate is the top level of a git work tree and returns it."""
    try:
        top_level = OnyxGit.repository_root(candidate).resolve()
    except OnyxGit.GitError as error:
        raise EnvironmentProblem(f"{candidate} is not inside a git work tree: {error}") from None
    if top_level != candidate:
        raise UsageError(f"--root {candidate}: not the top level of a git work tree (that is {top_level})")
    return top_level


def list_candidate_files(root: Path) -> list[str]:
    """The tracked files and the untracked files that .gitignore does not exclude, repository-relative and sorted."""
    output = OnyxGit.run_git_bytes(["ls-files", "-z", "--cached", "--others", "--exclude-standard"], root)
    return sorted(set(_split_paths(output)))


def list_selected_files(root: Path, *, staged: bool, changed: bool, base: str) -> list[str]:
    """The repository-relative files of the selection mode, as every lint selects them (OnyxGit.staged_files and
    changed_files): --staged, --changed against base, or every candidate file."""
    try:
        if staged:
            return sorted(set(OnyxGit.staged_files(root)))
        if changed:
            try:
                OnyxGit.merge_base(root, base)
            except OnyxGit.GitError as error:
                raise UsageError(f"--base {base}: {error}") from None
            return sorted(set(OnyxGit.changed_files(root, base)))
        return list_candidate_files(root)
    except OnyxGit.GitError as error:
        raise EnvironmentProblem(str(error)) from None


def resolve_path_arguments(root: Path, paths: Sequence[str], current_directory: Path) -> list[PurePosixPath]:
    """Turns PATH arguments (relative to current_directory) into repository-relative paths ("." for the root)."""
    resolved: list[PurePosixPath] = []
    for argument in paths:
        absolute = (current_directory / argument).resolve()
        if not absolute.is_relative_to(root):
            raise UsageError(f"{argument}: outside the work tree {root}")
        if not absolute.exists():
            raise UsageError(f"{argument}: no such file or directory")
        resolved.append(PurePosixPath(absolute.relative_to(root).as_posix()))
    return resolved


def _is_under(relative: PurePosixPath, prefix: PurePosixPath) -> bool:
    return prefix == PurePosixPath(".") or relative == prefix or relative.is_relative_to(prefix)


def filter_files(
    root: Path,
    files: Iterable[str],
    in_scope: Callable[[PurePosixPath], bool],
    prefixes: Sequence[PurePosixPath],
) -> tuple[list[PurePosixPath], list[PurePosixPath]]:
    """Keeps the regular files (no symbolic links) of files that are in scope and, when prefixes are given, lie under
    one of them. Returns the kept files and the prefixes that name a file but select nothing."""
    kept: list[PurePosixPath] = []
    for name in files:
        relative = PurePosixPath(name)
        if not in_scope(relative):
            continue
        if prefixes and not any(_is_under(relative, prefix) for prefix in prefixes):
            continue
        path = root / relative
        if path.is_symlink() or not path.is_file():
            continue
        kept.append(relative)
    unselected = [prefix for prefix in prefixes if (root / prefix).is_file() and prefix not in kept]
    return kept, unselected


# ----------------------------------------------------------------------------------------------------------------------
# Tools (docs/Design/Testing.md §10.4)


@dataclasses.dataclass(frozen=True)
class ClangTool:
    """A located clang tool of the pinned major: its path, its version ("23.1.2") and its whole --version text."""

    path: str
    major: int
    version: str
    version_text: str


def read_major_pin(root: Path, tool_key: str) -> int:
    """Returns Tools.<tool_key>.Major of root's Scripts/ToolVersions.json; raises EnvironmentProblem when the document
    is missing or does not hold that pin."""
    path = root / TOOL_VERSIONS_PATH
    try:
        document = OnyxJSON.read_file(path)
        reader = OnyxJSON.ObjectReader(document, "ToolVersions", source=str(path))
        document_type = reader.get("Type", str)
        if document_type != "ToolVersions":
            raise reader.error(f"Type is '{document_type}', not 'ToolVersions'", "Type")
        format_version = reader.get("FormatVersion", int)
        if format_version != 1:
            raise reader.error(f"FormatVersion {format_version} is not supported (1 is)", "FormatVersion")
        tools = OnyxJSON.ObjectReader(reader.get("Tools", dict), "Tools", pointer="/Tools", source=str(path))
        tool = OnyxJSON.ObjectReader(
            tools.get(tool_key, dict), f"Tools.{tool_key}", pointer=tools.child(tool_key), source=str(path)
        )
        major = tool.get("Major", int)
    except FileNotFoundError:
        raise EnvironmentProblem(f"{path} does not exist; it pins the clang tool majors") from None
    except (OSError, OnyxJSON.JSONError) as error:
        raise EnvironmentProblem(f"cannot read the {tool_key} pin: {error}") from None
    if major <= 0:
        raise EnvironmentProblem(f"{path}: /Tools/{tool_key}/Major must be a positive integer, not {major}")
    return major


def find_clang_tool(name: str, major: int) -> ClangTool:
    """Looks up name-<major>, then name, on PATH and checks the major of the first one found; raises
    EnvironmentProblem with the message of docs/Design/Testing.md §10.4 when it is missing or of another major."""
    located = None
    for candidate in (f"{name}-{major}", name):
        located = shutil.which(candidate)
        if located is not None:
            break
    if located is None:
        raise EnvironmentProblem(
            f"{name} {major} required, but neither {name}-{major} nor {name} is on PATH; install it from apt.llvm.org"
        )
    try:
        completed = subprocess.run(
            [located, "--version"], capture_output=True, text=True, check=False, timeout=_TOOL_TIMEOUT_SECONDS
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise EnvironmentProblem(f"cannot run '{located} --version': {error}") from None
    match = _VERSION_PATTERN.search(completed.stdout)
    if completed.returncode != 0 or match is None:
        raise EnvironmentProblem(f"cannot read the version of {located} from '{located} --version'")
    found_major = int(match.group(1))
    if found_major != major:
        raise EnvironmentProblem(f"{name} {major} required, found {found_major}; install it from apt.llvm.org")
    version = ".".join(part for part in match.groups() if part is not None)
    return ClangTool(path=located, major=found_major, version=version, version_text=completed.stdout.strip())


def counted(count: int, noun: str) -> str:
    """count with noun in its singular or plural form: "1 file", "2 files"."""
    return f"{count} {noun}" if count == 1 else f"{count} {noun}s"


def default_jobs() -> int:
    """The number of tool processes to run at once: the processors this process may use."""
    try:
        return max(1, len(os.sched_getaffinity(0)))
    except AttributeError:
        return max(1, os.cpu_count() or 1)


# ----------------------------------------------------------------------------------------------------------------------
# Formatting


@dataclasses.dataclass(frozen=True)
class FormatOutcome:
    """The result of formatting one file: its bytes before and after, or the reason clang-format failed."""

    relative: PurePosixPath
    original: bytes = b""
    formatted: bytes = b""
    error: str = ""

    @property
    def changed(self) -> bool:
        return not self.error and self.original != self.formatted


def format_source(tool: ClangTool, root: Path, relative: PurePosixPath) -> FormatOutcome:
    """Runs clang-format on the working-tree content of one file and returns the formatted bytes; nothing is written."""
    path = root / relative
    try:
        original = path.read_bytes()
    except OSError as error:
        return FormatOutcome(relative, error=f"cannot read the file: {error.strerror or error}")
    command = [tool.path, "--style=file", "--fallback-style=none", f"--assume-filename={path}"]
    try:
        completed = subprocess.run(
            command, input=original, capture_output=True, check=False, timeout=_TOOL_TIMEOUT_SECONDS
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return FormatOutcome(relative, original=original, error=f"cannot run clang-format: {error}")
    if completed.returncode != 0:
        message = os.fsdecode(completed.stderr).strip() or f"exit code {completed.returncode}"
        return FormatOutcome(relative, original=original, error=f"clang-format failed: {message}")
    return FormatOutcome(relative, original=original, formatted=completed.stdout)


def describe_difference(original: bytes, formatted: bytes) -> tuple[int, int]:
    """Returns the first line that formatting changes (1-based) and the number of lines it changes."""
    before = original.split(b"\n")
    after = formatted.split(b"\n")
    matcher = difflib.SequenceMatcher(a=before, b=after, autojunk=False)
    first_line = 0
    changed_lines = 0
    for tag, first_before, last_before, first_after, last_after in matcher.get_opcodes():
        if tag == "equal":
            continue
        if first_line == 0:
            first_line = min(first_before + 1, len(before))
        changed_lines += max(last_before - first_before, last_after - first_after)
    return max(first_line, 1), changed_lines


def _run(arguments: argparse.Namespace) -> int:
    root = candidate_root(arguments.root)
    tool = find_clang_tool("clang-format", read_major_pin(root, "ClangFormat"))
    root = verify_root(root)
    if not (root / ".clang-format").is_file():
        raise EnvironmentProblem(f"{root / '.clang-format'} does not exist")
    prefixes = resolve_path_arguments(root, arguments.paths, Path.cwd())
    candidates = list_selected_files(root, staged=arguments.staged, changed=arguments.changed, base=arguments.base)
    files, unselected = filter_files(root, candidates, is_format_target, prefixes)
    for prefix in unselected:
        print(
            f"Format.py: skipping {prefix}: not a selected C or C++ source under the Onyx-owned roots or "
            "Vendor/Integration/",
            file=sys.stderr,
        )
    if not files:
        print("Format.py: no C or C++ source selected")
        return EXIT_SUCCESS

    with concurrent.futures.ThreadPoolExecutor(max_workers=default_jobs()) as executor:
        outcomes = list(executor.map(lambda relative: format_source(tool, root, relative), files))

    failures = [outcome for outcome in outcomes if outcome.error]
    for outcome in failures:
        print(f"{outcome.relative}: error: {outcome.error}")
    changed = [outcome for outcome in outcomes if outcome.changed]
    unwritten: list[str] = []
    for outcome in changed:
        first_line, changed_lines = describe_difference(outcome.original, outcome.formatted)
        if arguments.check:
            print(f"{outcome.relative}:{first_line}: not formatted (clang-format {tool.version} changes "
                  f"{counted(changed_lines, 'line')})")
            continue
        try:
            OnyxJSON.write_bytes_atomic(root / outcome.relative, outcome.formatted)
        except OSError as error:
            # A read-only file or directory, or on Windows a file another process holds open: the file keeps its
            # bytes, and the other files are still formatted.
            print(f"{outcome.relative}: error: cannot write: {error.strerror or error}")
            unwritten.append(str(outcome.relative))
            continue
        print(f"{outcome.relative}: formatted")

    if arguments.check:
        if changed:
            print(f"Format.py: {len(changed)} of {counted(len(files), 'file')} not formatted; "
                  "run 'python3 Scripts/Format.py' to format them")
        else:
            print(f"Format.py: {counted(len(files), 'file')} formatted (clang-format {tool.version})")
    else:
        print(f"Format.py: formatted {len(changed) - len(unwritten)} of {counted(len(files), 'file')} (clang-format "
              f"{tool.version})")
    if failures:
        print(f"Format.py: clang-format failed on {counted(len(failures), 'file')}")
    if unwritten:
        print(f"Format.py: {counted(len(unwritten), 'file')} could not be written")
    return EXIT_FAILURE if failures or unwritten or (arguments.check and changed) else EXIT_SUCCESS


# ----------------------------------------------------------------------------------------------------------------------
# Self-test support, shared with Tidy.py's self-test


def self_test_environment(scratch: Path) -> dict[str, str]:
    """The environment of every process a self-test starts: OnyxGit.isolated_git_environment's (no inherited GIT_*
    variable such as a hook's GIT_INDEX_FILE, no user or system git configuration, ignore or attributes file, the Onyx
    Self-Test identity, init.defaultBranch=main, commit.gpgsign=false, no automatic maintenance, no bytecode), with
    HOME inside scratch, and git never searching above scratch for a repository."""
    home = scratch / "Home"
    home.mkdir(exist_ok=True)
    overrides = OnyxGit.isolated_git_environment(home)
    overrides["GIT_CEILING_DIRECTORIES"] = str(scratch)
    environment = dict(os.environ)
    for key, value in overrides.items():
        if value is None:
            environment.pop(key, None)
        else:
            environment[key] = value
    return environment


class CaseFailure(Exception):
    """A self-test case found a wrong result."""


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise CaseFailure(message)


@dataclasses.dataclass(frozen=True)
class ProcessResult:
    exit_code: int
    stdout: str
    stderr: str

    def describe(self) -> str:
        return f"exit code {self.exit_code}\n--- stdout\n{self.stdout}--- stderr\n{self.stderr}"


def run_process(command: Sequence[str], cwd: Path, environment: Mapping[str, str]) -> ProcessResult:
    completed = subprocess.run(
        list(command), cwd=cwd, env=dict(environment), capture_output=True, text=True, check=False,
        timeout=_TOOL_TIMEOUT_SECONDS,
    )
    return ProcessResult(completed.returncode, completed.stdout, completed.stderr)


def self_test_git(repository: Path, environment: Mapping[str, str], *arguments: str) -> str:
    """Runs git in a self-test repository without any user or system configuration; a failure fails the case."""
    command = ["git", *OnyxGit.SELF_TEST_GIT_OPTIONS, *arguments]
    result = run_process(command, repository, environment)
    expect(result.exit_code == 0, f"'{' '.join(command)}' failed: {result.stderr.strip()}")
    return result.stdout


def write_text(path: Path, text: str) -> None:
    """Writes a fixture file with LF line endings, creating its directories."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))


def write_fake_tool(directory: Path, name: str, version_text: str, echo_input: bool) -> None:
    """Writes an executable stand-in for a clang tool: it prints version_text for --version and, when echo_input is
    true, copies its standard input to its standard output (an identity formatter); otherwise it exits 3."""
    body = (
        "import sys\n"
        "if sys.argv[1:] == ['--version']:\n"
        f"    print({version_text!r})\n"
        "    sys.exit(0)\n"
        + ("sys.stdout.buffer.write(sys.stdin.buffer.read())\nsys.exit(0)\n" if echo_input else "sys.exit(3)\n")
    )
    directory.mkdir(parents=True, exist_ok=True)
    if os.name == "nt":
        (directory / f"{name}.py").write_text(body, encoding="utf-8")
        (directory / f"{name}.cmd").write_text(f'@"{sys.executable}" "%~dp0{name}.py" %*\r\n', encoding="utf-8")
        return
    tool = directory / name
    tool.write_text(f"#!{sys.executable}\n{body}", encoding="utf-8")
    tool.chmod(0o755)


def link_tool(directory: Path, name: str) -> None:
    """Makes the real tool name (git, ninja) reachable from a PATH that holds nothing but stand-in tools."""
    tool = shutil.which(name)
    expect(tool is not None, f"{name} is not on PATH")
    assert tool is not None
    directory.mkdir(parents=True, exist_ok=True)
    if os.name == "nt":
        (directory / f"{name}.cmd").write_text(f'@"{tool}" %*\r\n', encoding="utf-8")
    else:
        (directory / name).symlink_to(tool)


def run_cases(title: str, cases: Sequence[tuple[str, Callable[[], None]]]) -> int:
    """Runs self-test cases, printing one PASS or FAIL line per case and a summary; returns the exit code."""
    failures = 0
    for name, case in cases:
        try:
            case()
        except CaseFailure as failure:
            failures += 1
            print(f"FAIL {name}: {failure}")
        except Exception as error:  # an unexpected exception fails the case, not the whole self-test
            failures += 1
            print(f"FAIL {name}: unexpected {type(error).__name__}: {error}")
        else:
            print(f"PASS {name}")
    print(f"{title}: {len(cases) - failures} of {len(cases)} cases passed")
    return EXIT_FAILURE if failures else EXIT_SUCCESS


# ----------------------------------------------------------------------------------------------------------------------
# Self-test

_MISFORMATTED_SOURCE: Final = (
    "namespace Onyx {\n"
    "int Twice(int value) { return value*2; }\n"
    "}\n"
)

_STAGED_ONLY_SOURCE: Final = "namespace Onyx {\nint Thrice(int value) { return value*3; }\n}\n"

# CodeStyle §3: the include groups, as .clang-format regroups them for Onyx/Source/Onyx/Scene/Scene.cpp.
_SHUFFLED_INCLUDES: Final = (
    "#include <vector>\n"
    '#include "Onyx/Core/Log.h"\n'
    "#include <glm/glm.hpp>\n"
    '#include "Onyx/Scene/Scene.h"\n'
    "#include <cstdint>\n"
    '#include "oxpch.h"\n'
    '#include "Onyx/Asset/AssetManager.h"\n'
    "#include <windows.h>\n"
)
_GROUPED_INCLUDES: Final = (
    '#include "oxpch.h"\n'
    "\n"
    '#include "Onyx/Scene/Scene.h"\n'
    "\n"
    '#include "Onyx/Asset/AssetManager.h"\n'
    '#include "Onyx/Core/Log.h"\n'
    "\n"
    "#include <glm/glm.hpp>\n"
    "#include <windows.h>\n"
    "\n"
    "#include <cstdint>\n"
    "#include <vector>\n"
)


def _code_style_example() -> str:
    """The C++ example of docs/CodeStyle.md §2, the formatting that .clang-format must reproduce (T11)."""
    text = (REPOSITORY_ROOT / "docs" / "CodeStyle.md").read_text(encoding="utf-8")
    section = text.partition("\n## 2. Formatting\n")[2].partition("\n## 3.")[0]
    match = re.search(r"^```cpp\n(.*?)^```$", section, re.DOTALL | re.MULTILINE)
    expect(match is not None, "docs/CodeStyle.md §2 has no ```cpp example")
    assert match is not None
    return match.group(1)


def _mangle(example: str) -> str:
    """The CodeStyle example with its indentation removed, the class brace attached and the reference bound to the
    name, so formatting it must restore every one of these rules."""
    lines = [line.lstrip("\t ") for line in example.split("\n")]
    mangled = "\n".join(lines).replace("class Scene\n{", "class Scene {")
    return mangled.replace("std::string& name", "std::string &name")


class _FormatSelfTest:
    """Fixtures of the Format.py self-test: temporary repositories with the repository's .clang-format."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.environment = self_test_environment(scratch)
        self.major = read_major_pin(REPOSITORY_ROOT, "ClangFormat")
        self.example = _code_style_example()
        self.counter = 0

    def repository(self, *, commit: bool = True) -> Path:
        """A fresh repository holding a formatted file, an unformatted one and files outside Format.py's scope."""
        self.counter += 1
        repository = self.scratch / f"Repository{self.counter}"
        repository.mkdir()
        self.git(repository, "init", "--quiet")
        shutil.copyfile(REPOSITORY_ROOT / ".clang-format", repository / ".clang-format")
        write_text(
            repository / TOOL_VERSIONS_PATH,
            OnyxJSON.dumps(
                {"FormatVersion": 1, "Tools": {"ClangFormat": {"Major": self.major}}, "Type": "ToolVersions"}
            ),
        )
        write_text(repository / ".gitignore", "/build/\n")
        write_text(repository / "Onyx/Source/Onyx/Core/Scene.h", self.example)
        write_text(repository / "Onyx/Source/Onyx/Core/Twice.cpp", _MISFORMATTED_SOURCE)
        # Out of scope although unformatted: upstream code, a shader directory, other roots, an ignored build tree.
        write_text(repository / "Vendor/Upstream/upstream.cpp", _MISFORMATTED_SOURCE)
        write_text(repository / "Onyx/Shaders/Include/Mirror.h", _MISFORMATTED_SOURCE)
        write_text(repository / "Onyx/Shaders/Lit/Lit.frag", "void main() { gl_FragColor=vec4(1.0); }\n")
        write_text(repository / "Examples/Game/Main.cpp", _MISFORMATTED_SOURCE)
        write_text(repository / "Scripts/Tool.cpp", _MISFORMATTED_SOURCE)
        write_text(repository / "build/Generated/Ignored.cpp", _MISFORMATTED_SOURCE)
        # In scope: the Onyx-owned glue next to the vendored trees.
        write_text(repository / "Vendor/Integration/Glue.cpp", _MISFORMATTED_SOURCE)
        if commit:
            self.git(repository, "add", "-A")
            self.git(repository, "commit", "--quiet", "-m", "Base")
        return repository

    def git(self, repository: Path, *arguments: str) -> str:
        return self_test_git(repository, self.environment, *arguments)

    def format(self, repository: Path, *arguments: str, path_variable: str | None = None) -> ProcessResult:
        environment = dict(self.environment)
        if path_variable is not None:
            environment["PATH"] = path_variable
        command = [sys.executable, "-B", str(Path(__file__).resolve()), "--root", str(repository), *arguments]
        return run_process(command, repository, environment)

    def reported(self, result: ProcessResult) -> set[str]:
        """The files that a --check run lists as not formatted."""
        return {line.split(":", 1)[0] for line in result.stdout.splitlines() if ": not formatted (" in line}

    def expect_reported(self, result: ProcessResult, expected: set[str], exit_code: int) -> None:
        expect(result.exit_code == exit_code, f"expected exit code {exit_code}, got {result.describe()}")
        reported = self.reported(result)
        expect(reported == expected, f"expected {sorted(expected)} to be reported, got {sorted(reported)}")


def _case_check_scope(test: _FormatSelfTest) -> None:
    repository = test.repository()
    write_text(repository / "Tests/Unit/Core/Untracked.cpp", _MISFORMATTED_SOURCE)
    result = test.format(repository, "--check")
    test.expect_reported(
        result,
        {"Onyx/Source/Onyx/Core/Twice.cpp", "Vendor/Integration/Glue.cpp", "Tests/Unit/Core/Untracked.cpp"},
        EXIT_FAILURE,
    )
    expect("Onyx/Source/Onyx/Core/Twice.cpp:2: not formatted" in result.stdout, "the first changed line is not 2")


def _case_code_style_example(test: _FormatSelfTest) -> None:
    repository = test.repository()
    test.git(repository, "rm", "--quiet", "Onyx/Source/Onyx/Core/Twice.cpp", "Vendor/Integration/Glue.cpp")
    result = test.format(repository, "--check")
    test.expect_reported(result, set(), EXIT_SUCCESS)
    mangled = repository / "Onyx/Source/Onyx/Core/Mangled.h"
    write_text(mangled, _mangle(test.example))
    result = test.format(repository, "Onyx/Source/Onyx/Core/Mangled.h")
    expect(result.exit_code == EXIT_SUCCESS, f"formatting failed: {result.describe()}")
    expect(mangled.read_text(encoding="utf-8") == test.example, "the mangled CodeStyle §2 example was not restored")


def _case_include_groups(test: _FormatSelfTest) -> None:
    repository = test.repository()
    source = repository / "Onyx/Source/Onyx/Scene/Scene.cpp"
    write_text(source, _SHUFFLED_INCLUDES)
    result = test.format(repository, "Onyx/Source/Onyx/Scene")
    expect(result.exit_code == EXIT_SUCCESS, f"formatting failed: {result.describe()}")
    formatted = source.read_text(encoding="utf-8")
    expect(formatted == _GROUPED_INCLUDES, f"the includes are not in the CodeStyle §3 groups:\n{formatted}")


def _case_format_rewrites(test: _FormatSelfTest) -> None:
    repository = test.repository()
    untouched = {
        relative: ((repository / relative).read_bytes(), (repository / relative).stat().st_mtime_ns)
        for relative in ("Onyx/Source/Onyx/Core/Scene.h", "Vendor/Upstream/upstream.cpp", "Examples/Game/Main.cpp")
    }
    result = test.format(repository)
    expect(result.exit_code == EXIT_SUCCESS, f"formatting failed: {result.describe()}")
    expect("Format.py: formatted 2 of 3 files" in result.stdout, f"unexpected summary: {result.stdout}")
    for relative, (content, modified) in untouched.items():
        path = repository / relative
        expect(path.read_bytes() == content and path.stat().st_mtime_ns == modified, f"{relative} was rewritten")
    expect(
        (repository / "Onyx/Source/Onyx/Core/Twice.cpp").read_text(encoding="utf-8")
        == "namespace Onyx {\n\n\tint Twice(int value)\n\t{\n\t\treturn value * 2;\n\t}\n\n}\n",
        "Twice.cpp is not in the CodeStyle §2 layout",
    )
    test.expect_reported(test.format(repository, "--check"), set(), EXIT_SUCCESS)


def _case_unwritable(test: _FormatSelfTest) -> None:
    repository = test.repository()
    locked = repository / "Onyx/Source/Onyx/Locked"
    write_text(locked / "Twice.cpp", _MISFORMATTED_SOURCE)
    # POSIX renames over a read-only file, so the directory is made read-only there; Windows refuses to replace a
    # read-only file. Root ignores both permissions on POSIX, so the case cannot seed the failure for it.
    target = locked if os.name == "posix" else locked / "Twice.cpp"
    if os.name == "posix" and os.geteuid() == 0:
        return
    original = stat.S_IMODE(target.stat().st_mode)
    target.chmod(stat.S_IREAD | stat.S_IEXEC if target.is_dir() else stat.S_IREAD)
    try:
        result = test.format(repository)
    finally:
        target.chmod(original)
    expect(result.exit_code == EXIT_FAILURE, f"an unwritable file must fail the run: {result.describe()}")
    expect("Onyx/Source/Onyx/Locked/Twice.cpp: error: cannot write: " in result.stdout,
           f"the unwritable file is named with its reason: {result.stdout}")
    expect("Traceback" not in result.stdout + result.stderr, f"no traceback: {result.describe()}")
    expect("Onyx/Source/Onyx/Core/Twice.cpp: formatted" in result.stdout, "the other files are still formatted")
    expect(not any(path.name.endswith(".tmp") for path in locked.iterdir()), "no temporary file stays behind")
    expect((locked / "Twice.cpp").read_text(encoding="utf-8") == _MISFORMATTED_SOURCE,
           "the locked file keeps its bytes")


def _case_staged(test: _FormatSelfTest) -> None:
    repository = test.repository()
    test.git(repository, "rm", "--quiet", "Onyx/Source/Onyx/Core/Twice.cpp", "Vendor/Integration/Glue.cpp")
    test.git(repository, "commit", "--quiet", "-m", "Formatted")
    write_text(repository / "Onyx/Source/Onyx/Core/Staged.cpp", _STAGED_ONLY_SOURCE)
    write_text(repository / "Onyx/Source/Onyx/Core/Unstaged.cpp", _MISFORMATTED_SOURCE)
    test.git(repository, "add", "Onyx/Source/Onyx/Core/Staged.cpp")
    result = test.format(repository, "--check", "--staged")
    test.expect_reported(result, {"Onyx/Source/Onyx/Core/Staged.cpp"}, EXIT_FAILURE)


def _case_staged_without_head(test: _FormatSelfTest) -> None:
    repository = test.repository(commit=False)
    test.git(repository, "add", "Onyx/Source/Onyx/Core/Twice.cpp", "Onyx/Source/Onyx/Core/Scene.h")
    result = test.format(repository, "--check", "--staged")
    test.expect_reported(result, {"Onyx/Source/Onyx/Core/Twice.cpp"}, EXIT_FAILURE)


def _case_changed(test: _FormatSelfTest) -> None:
    repository = test.repository()
    test.git(repository, "switch", "--quiet", "-c", "wp/9.9-sample")
    write_text(repository / "Onyx/Source/Onyx/Core/Committed.cpp", _MISFORMATTED_SOURCE)
    test.git(repository, "add", "Onyx/Source/Onyx/Core/Committed.cpp")
    test.git(repository, "commit", "--quiet", "-m", "Branch work")
    with (repository / "Onyx/Source/Onyx/Core/Scene.h").open("a", encoding="utf-8") as stream:
        stream.write("int Extra( );\n")
    write_text(repository / "Tests/Unit/Core/New.cpp", _MISFORMATTED_SOURCE)
    expected = {"Onyx/Source/Onyx/Core/Committed.cpp", "Onyx/Source/Onyx/Core/Scene.h", "Tests/Unit/Core/New.cpp"}
    test.expect_reported(test.format(repository, "--check", "--changed"), expected, EXIT_FAILURE)
    test.expect_reported(test.format(repository, "--check", "--changed", "--base", "main"), expected, EXIT_FAILURE)


def _case_paths(test: _FormatSelfTest) -> None:
    repository = test.repository()
    result = test.format(repository, "--check", "Vendor", "Scripts/Tool.cpp")
    test.expect_reported(result, {"Vendor/Integration/Glue.cpp"}, EXIT_FAILURE)
    expect("skipping Scripts/Tool.cpp" in result.stderr, f"the out-of-scope PATH was not reported: {result.stderr}")


def _case_usage_errors(test: _FormatSelfTest) -> None:
    repository = test.repository()
    outside = test.scratch / "Outside.cpp"
    write_text(outside, _MISFORMATTED_SOURCE)
    for arguments in (
        ("--check", "--base", "main"),
        ("--check", "--staged", "--changed"),
        ("--check", "--changed", "--base", "no-such-branch"),
        ("--check", str(outside)),
        ("--check", "Onyx/Missing.cpp"),
        ("--self-test", "--check"),
    ):
        result = test.format(repository, *arguments)
        expect(result.exit_code == EXIT_USAGE, f"{' '.join(arguments)}: expected exit code 2, got {result.describe()}")


def _case_major_refused(test: _FormatSelfTest) -> None:
    repository = test.repository()
    tools = test.scratch / "OtherMajor"
    other = test.major - 5
    link_tool(tools, "git")
    write_fake_tool(tools, "clang-format", f"clang-format version {other}.1.8", echo_input=True)
    result = test.format(repository, "--check", path_variable=str(tools))
    message = f"clang-format {test.major} required, found {other}; install it from apt.llvm.org"
    expect(result.exit_code == EXIT_ENVIRONMENT and message in result.stderr, f"no refusal: {result.describe()}")


def _case_lookup_order(test: _FormatSelfTest) -> None:
    repository = test.repository()
    test.git(repository, "rm", "--quiet", "Onyx/Source/Onyx/Core/Twice.cpp", "Vendor/Integration/Glue.cpp")
    tools = test.scratch / "LookupOrder"
    other = test.major - 5
    link_tool(tools, "git")
    write_fake_tool(tools, f"clang-format-{test.major}", f"clang-format version {test.major}.1.0", echo_input=True)
    write_fake_tool(tools, "clang-format", f"clang-format version {other}.1.8", echo_input=True)
    result = test.format(repository, "--check", path_variable=str(tools))
    expect(result.exit_code == EXIT_SUCCESS, f"clang-format-{test.major} was not preferred: {result.describe()}")
    for name in (f"clang-format-{test.major}", f"clang-format-{test.major}.py", f"clang-format-{test.major}.cmd"):
        (tools / name).unlink(missing_ok=True)
    write_fake_tool(tools, "clang-format", f"clang-format version {test.major}.2.0", echo_input=True)
    result = test.format(repository, "--check", path_variable=str(tools))
    expect(result.exit_code == EXIT_SUCCESS, f"the plain clang-format was not used: {result.describe()}")


def _case_tool_missing(test: _FormatSelfTest) -> None:
    repository = test.repository()
    empty = test.scratch / "NoTools"
    link_tool(empty, "git")
    result = test.format(repository, "--check", path_variable=str(empty))
    expected = f"neither clang-format-{test.major} nor clang-format is on PATH"
    expect(result.exit_code == EXIT_ENVIRONMENT and expected in result.stderr, f"not refused: {result.describe()}")


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="FormatSelfTest-", dir=OnyxGit.scratch_parent()))
    try:
        try:
            test = _FormatSelfTest(scratch)
        except (CaseFailure, EnvironmentProblem, OSError) as error:
            print(f"FAIL self-test setup: {error}")
            return EXIT_FAILURE
        cases: list[tuple[str, Callable[[], None]]] = [
            ("--check lists unformatted Onyx sources and Vendor/Integration/, untracked files included; upstream "
             "trees, shaders, other roots and ignored files are skipped", lambda: _case_check_scope(test)),
            ("the CodeStyle §2 example is formatted, and formatting a mangled copy restores it",
             lambda: _case_code_style_example(test)),
            ("formatting regroups includes as CodeStyle §3 orders them", lambda: _case_include_groups(test)),
            ("formatting rewrites only unformatted files; then --check passes", lambda: _case_format_rewrites(test)),
            ("a file that cannot be written is named with its reason, the others are formatted, exit 1",
             lambda: _case_unwritable(test)),
            ("--staged checks only the staged files", lambda: _case_staged(test)),
            ("--staged without a HEAD checks every staged file", lambda: _case_staged_without_head(test)),
            ("--changed checks commits since the merge base with main, modified and untracked files",
             lambda: _case_changed(test)),
            ("PATH arguments narrow the selection; an out-of-scope file is reported", lambda: _case_paths(test)),
            ("usage errors exit 2", lambda: _case_usage_errors(test)),
            ("another clang-format major is refused with exit code 4 (Testing.md §10.4)",
             lambda: _case_major_refused(test)),
            ("clang-format-<major> is looked up before clang-format", lambda: _case_lookup_order(test)),
            ("a missing clang-format exits 4", lambda: _case_tool_missing(test)),
        ]
        return run_cases("Format self-test", cases)
    finally:
        OnyxGit.remove_tree(scratch)


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="Format.py",
        usage="%(prog)s [--check] [--staged | --changed [--base REF]] [--root DIR] [PATH ...]\n"
        "       %(prog)s --self-test",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + documentation.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--check", action="store_true", help="report unformatted files instead of rewriting them")
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--staged", action="store_true", help="select the staged files (git diff --cached HEAD)")
    selection.add_argument(
        "--changed", action="store_true", help="select the files changed since the merge base of --base and HEAD"
    )
    parser.add_argument("--base", metavar="REF", help=f"the base revision of --changed (default: {DEFAULT_BASE})")
    parser.add_argument("--root", metavar="DIR", help="the top level of the git work tree to work on")
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    parser.add_argument("paths", nargs="*", metavar="PATH", help="files and directories that narrow the selection")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.check or arguments.staged or arguments.changed or arguments.base or arguments.root or (
            arguments.paths
        ):
            parser.error("--self-test takes no other option")
        return _run_self_test()
    if arguments.base is not None and not arguments.changed:
        parser.error("--base needs --changed")
    if arguments.base is None:
        arguments.base = DEFAULT_BASE
    try:
        return _run(arguments)
    except UsageError as error:
        print(f"Format.py: error: {error}", file=sys.stderr)
        return EXIT_USAGE
    except EnvironmentProblem as error:
        print(f"Format.py: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT


if __name__ == "__main__":
    sys.exit(main())
