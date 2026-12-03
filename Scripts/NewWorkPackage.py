#!/usr/bin/env python3
"""NewWorkPackage: creates, checks, lists and removes the worktrees of Onyx work packages (docs/Roadmap.md §0;
docs/Architecture.md §17.4, D113; docs/Design/Testing.md §10.3). The orchestrator runs create, list and remove; the
work-package agent, the reviewer and PreCommit.py check run check inside the worktree.

create N.k SLUG --owned GLOB... [--frozen-list FILE] [--target-cmake] [--preset P]
    Branches wp/N.k-SLUG from main into <main checkout>/.claude/worktrees/wp-N.k, stores OnyxWorkPackage.json (Type
    WorkPackage: the value, slug, branch, owned globs, frozen headers, OwnsTargetCMake and preset) in that worktree's
    own git directory, where no commit and no other worktree sees it, and configures preset P there (default
    linux-clang-debug). When the configure fails, the worktree and the branch are removed again (exit 3).
    - N.k: the value of an implementing or lead work package (Arch D76), never an amendment, gate or env- value.
    - SLUG: lower-case words joined by '-' (e.g. 'vendoring').
    - GLOB: a repository-relative path pattern: '*' and '?' match within one path segment, a '**' segment matches any
      number of segments, '{a,b}' matches either alternative; a leading '!' excludes what it matches. The shorthands
      of Roadmap §0 expand: O/ (Onyx/Source/Onyx/), OSh/ (Onyx/Shaders/), OT/ (OnyxTools/Source/OnyxTools/), OE/
      (OnyxEditor/Source/OnyxEditor/), OESh/ (OnyxEditor/Shaders/), OP/ (OnyxPlayer/) and T/ (Tests/). No glob may own
      a frozen header (Roadmap §0, ownership rules).
    - FILE: the frozen header list each N.0 handoff records, accumulated over the phases: one repository-relative path
      per line, never a glob; blank lines and lines starting with '#' are ignored; every path must exist on main.
    - --target-cmake: the one exception to the target CMakeLists.txt rule. WP 2.1 alone receives the target
      CMakeLists.txt files by transfer to add every Arch §3.1 link edge, so create refuses the flag for any other value.

check [--base REF] [--staged]
    Fails on every path that differs between the merge base of REF (default main) and HEAD and the working tree as
    'git add --all' stages it into a copy of the index (untracked files that are not ignored included; a rename
    counts as a deletion and an addition; every gitlink change between the two trees counts whatever
    diff.ignoreSubmodules or a submodule's ignore setting says, but while a submodule's .gitmodules entry says
    'ignore = all', git 2.56's 'git add --all' leaves its gitlink at the staged commit when the submodule's
    repository moves to another, so that move counts, as in a commit, only once 'git add --force' has staged it),
    or with --staged the staged tree ('git write-tree' of the index, the tree the pre-commit hook is about to
    commit), and is
    - a frozen header;
    - a target CMakeLists.txt ({Onyx,OnyxTools,OnyxShaderTools,OnyxEditor,OnyxPlayer,Tests}/CMakeLists.txt and
      Tools/*/CMakeLists.txt), which an implementing work package never owns, unless OnyxWorkPackage.json records
      OwnsTargetCMake (WP 2.1), which owns all of them;
    - outside the owned globs and the work package's own known-issue files docs/KnownIssues/KI-<N.k>-<n>.md (<n> a
      number from 1), unless it is a forced update (Roadmap §0, Arch D73, D75, D94): an added or modified golden image
      or manifest sidecar (Tests/Golden/Images/**/*.png and *.json), or a modified scenario
      (Tests/Scenarios/**/*.jsonl) whose change has changed lines, diffed as text whatever its content, and every one
      of them a recorded StateHash Expect ({"Expect": {"Id", "Path": "/result/StateHash" or
      "/result/Result/Report/StateHash", "Equals"}}) or the Environment directive ({"Environment": {...}}); the commit
      body must then state the reason.
    It lists the new headers under the owned globs and the forced updates it admitted.

list
    Prints every work-package worktree of the repository with its branch, path and ownership summary.

remove N.k
    Removes the worktree .claude/worktrees/wp-N.k, which must have no uncommitted change (a gitlink change counts
    whatever diff.ignoreSubmodules or a submodule's ignore setting says; its ignored build trees go with it), and
    deletes its branch when that is merged into HEAD (otherwise it keeps the branch and says so).

Usage:
    python3 Scripts/NewWorkPackage.py create N.k SLUG --owned GLOB... [--frozen-list FILE] [--target-cmake]
                                             [--preset P]
    python3 Scripts/NewWorkPackage.py check [--base REF] [--staged]
    python3 Scripts/NewWorkPackage.py list
    python3 Scripts/NewWorkPackage.py remove N.k
    python3 Scripts/NewWorkPackage.py --self-test    offline self-test in temporary repositories under $TMPDIR
                                                     (when it names a directory inside the repository) or build/Tmp/

Exit codes:
    0  success: created, the paths are allowed, listed, removed, or the self-test passed
    1  check found a path the work package may not change, remove refused a worktree with uncommitted changes, or a
       self-test case failed
    2  usage error: a bad value, slug, glob or frozen list, --target-cmake for a value other than 2.1, an existing
       worktree or branch, check outside a work-package worktree, or an unknown REF
    3  create: configuring the preset failed (the worktree and branch were removed again)
    4  environment: git missing or older than Tools.Git.Minimum of Scripts/ToolVersions.json (or that document
       unreadable), Python older than 3.12, not inside a git working tree, cmake missing
"""

import argparse
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterable, Sequence
from pathlib import Path
from typing import Any, Final

if sys.version_info < (3, 12):
    print(f"Scripts/NewWorkPackage.py needs Python 3.12 or newer, not {sys.version.split()[0]}", file=sys.stderr)
    sys.exit(4)

# Running a script must leave no Scripts/__pycache__/ behind (Arch §16.1), also outside CTest.
sys.dont_write_bytecode = True

_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

EXIT_OK: Final = 0
EXIT_FAILED: Final = 1
EXIT_USAGE: Final = 2
EXIT_CONFIGURE: Final = 3
EXIT_ENVIRONMENT: Final = 4

DEFAULT_PRESET: Final = "linux-clang-debug"
TARGET_CMAKE_WORK_PACKAGE: Final = "2.1"
WORKTREES_DIRECTORY: Final = ".claude/worktrees"
SHORTHANDS: Final = (
    ("OESh/", "OnyxEditor/Shaders/"),
    ("OSh/", "Onyx/Shaders/"),
    ("OT/", "OnyxTools/Source/OnyxTools/"),
    ("OE/", "OnyxEditor/Source/OnyxEditor/"),
    ("OP/", "OnyxPlayer/"),
    ("O/", "Onyx/Source/Onyx/"),
    ("T/", "Tests/"),
)
"""The path shorthand of Roadmap §0, longest prefix first."""

TARGET_CMAKE_GLOBS: Final = (
    "{Onyx,OnyxTools,OnyxShaderTools,OnyxEditor,OnyxPlayer,Tests}/CMakeLists.txt",
    "Tools/*/CMakeLists.txt",
)
"""The target CMakeLists.txt files of Roadmap §0 (shared registration points after WP 2.1)."""

GOLDEN_GLOBS: Final = ("Tests/Golden/Images/**/*.png", "Tests/Golden/Images/**/*.json")
SCENARIO_GLOB: Final = "Tests/Scenarios/**/*.jsonl"
STATE_HASH_PATHS: Final = ("/result/StateHash", "/result/Result/Report/StateHash")

_VALUE_FORM: Final = re.compile(r"[1-9][0-9]*\.(?:0|[1-9][0-9]*)")
_SLUG_PATTERN: Final = OnyxGit.SLUG_PATTERN
_PRESET_PATTERN: Final = OnyxGit.PRESET_PATTERN
_GLOB_CHARACTERS: Final = OnyxGit.GLOB_CHARACTERS


class UsageError(Exception):
    """A wrong command-line value or a command run in the wrong place (exit 2)."""


class EnvironmentFailure(Exception):
    """Something outside the arguments prevents the command (exit 4)."""


# ----------------------------------------------------------------------------------------------------------------------
# Globs


def expand_shorthand(glob: str) -> str:
    """glob with a leading Roadmap §0 shorthand (O/, T/, ...) replaced by its path; a '!' prefix stays in front."""
    negated = glob.startswith("!")
    body = glob[1:] if negated else glob
    for short, full in SHORTHANDS:
        if body.startswith(short):
            body = full + body.removeprefix(short)
            break
    return f"!{body}" if negated else body


def compile_glob(glob: str) -> re.Pattern[str]:
    """The regular expression (for fullmatch) of a repository-relative glob without its '!' prefix; ValueError for a
    malformed glob (OnyxGit.compile_glob, which also validates the globs of OnyxWorkPackage.json)."""
    return OnyxGit.compile_glob(glob)


class Ownership:
    """Owned globs: a path is owned when a positive glob matches it and no '!' glob does."""

    def __init__(self, globs: Iterable[str]) -> None:
        self.include: list[re.Pattern[str]] = []
        self.exclude: list[re.Pattern[str]] = []
        for glob in globs:
            if glob.startswith("!"):
                self.exclude.append(compile_glob(glob[1:]))
            else:
                self.include.append(compile_glob(glob))

    def owns(self, path: str) -> bool:
        return any(pattern.fullmatch(path) for pattern in self.include) and not any(
            pattern.fullmatch(path) for pattern in self.exclude
        )


_TARGET_CMAKE: Final = Ownership(TARGET_CMAKE_GLOBS)
_GOLDENS: Final = Ownership(GOLDEN_GLOBS)
_SCENARIOS: Final = Ownership([SCENARIO_GLOB])


def is_target_cmake(path: str) -> bool:
    return _TARGET_CMAKE.owns(path)


# ----------------------------------------------------------------------------------------------------------------------
# create


def _validate_globs(globs: Sequence[str]) -> tuple[str, ...]:
    expanded: list[str] = []
    for glob in globs:
        full = expand_shorthand(glob)
        try:
            compile_glob(full.removeprefix("!"))
        except ValueError as error:
            raise UsageError(f"--owned {glob}: {error}") from None
        expanded.append(full)
    if not any(not glob.startswith("!") for glob in expanded):
        raise UsageError("--owned needs at least one glob that is not an exclusion")
    return tuple(expanded)


def read_frozen_list(path: Path, tracked: set[str]) -> tuple[str, ...]:
    """The frozen header paths of a --frozen-list file (blank lines and '#' comments ignored); UsageError for a glob, a
    malformed path or a path that main does not track."""
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as error:
        raise UsageError(f"--frozen-list {path}: {error}") from None
    headers: list[str] = []
    for number, raw_line in enumerate(lines, 1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        where = f"--frozen-list {path}:{number}"
        if _GLOB_CHARACTERS & set(line):
            raise UsageError(f"{where}: '{line}' is a glob; the frozen list names each header explicitly")
        if line.startswith("/") or "\\" in line or any(part in ("", ".", "..") for part in line.split("/")):
            raise UsageError(f"{where}: '{line}' is not a repository-relative path")
        if line not in tracked:
            raise UsageError(f"{where}: '{line}' does not exist on main")
        if line not in headers:
            headers.append(line)
    return tuple(headers)


def _work_package_branches(root: Path, value: str) -> list[str]:
    """The local branches wp/<value>-* (whatever their slug)."""
    output = OnyxGit.run_git(["for-each-ref", "--format=%(refname:short)", f"refs/heads/wp/{value}-*"], root)
    return output.split()


def _remove_worktree(root: Path, worktree: Path, branch: str) -> None:
    OnyxGit.run_git(["worktree", "remove", "--force", os.fspath(worktree)], root, check=False)
    OnyxGit.run_git(["branch", "-D", "--", branch], root, check=False)


def command_create(root: Path, value: str, slug: str, owned: Sequence[str], frozen_list: Path | None,
                   target_cmake: bool, preset: str) -> int:
    if _VALUE_FORM.fullmatch(value) is None:
        raise UsageError(f"'{value}' is not an N.k work-package value (Arch D76); amendments, gates and env- refreshes "
                         "get no worktree")
    if _SLUG_PATTERN.fullmatch(slug) is None:
        raise UsageError(f"the slug '{slug}' must be lower-case words joined by '-'")
    if _PRESET_PATTERN.fullmatch(preset) is None:
        raise UsageError(f"'{preset}' is not a preset name")
    if target_cmake and value != TARGET_CMAKE_WORK_PACKAGE:
        raise UsageError(
            f"--target-cmake is refused for {value}: only WP {TARGET_CMAKE_WORK_PACKAGE} receives the target "
            "CMakeLists.txt files (Roadmap §0); any other change to them is an orchestrator amendment"
        )
    globs = _validate_globs(owned)
    main = OnyxGit.resolve_commit(root, "main")
    if main is None:
        raise UsageError("the repository has no main branch to branch from")
    tracked = set(OnyxGit.run_git(["ls-tree", "-r", "-z", "--name-only", main], root).split("\0")) - {""}
    frozen = read_frozen_list(frozen_list, tracked) if frozen_list else ()
    ownership = Ownership(globs)
    owned_frozen = [header for header in frozen if ownership.owns(header)]
    if owned_frozen:
        raise UsageError(f"the owned globs include the frozen headers {', '.join(owned_frozen)}; an owned glob never "
                         "includes a frozen header (Roadmap §0), so exclude them with '!' globs")
    branch = f"wp/{value}-{slug}"
    worktree = OnyxGit.main_worktree_root(root) / WORKTREES_DIRECTORY / f"wp-{value}"
    if os.path.lexists(worktree):
        raise UsageError(f"{worktree} already exists")
    if OnyxGit.resolve_commit(root, f"refs/heads/{branch}") is not None:
        raise UsageError(f"the branch {branch} already exists")
    existing = _work_package_branches(root, value)
    if existing:
        raise UsageError(f"work package {value} already has the branch {existing[0]}")
    cmake = shutil.which("cmake")
    if cmake is None:
        raise EnvironmentFailure(f"cmake is not on PATH, so preset {preset} cannot be configured")
    worktree.parent.mkdir(parents=True, exist_ok=True)
    OnyxGit.run_git(["worktree", "add", "--quiet", "-b", branch, os.fspath(worktree), main], root)
    document = OnyxGit.WorkPackageDocument(value, slug, branch, globs, frozen, target_cmake, preset)
    try:
        OnyxJSON.write_file(OnyxGit.work_package_document_path(worktree), document.to_json())
        print(f"NewWorkPackage: created {worktree} on {branch} from main ({main[:12]}); configuring {preset}",
              flush=True)
        status = subprocess.run([cmake, "--preset", preset], cwd=worktree, check=False).returncode
    except BaseException:
        _remove_worktree(root, worktree, branch)
        raise
    if status != 0:
        _remove_worktree(root, worktree, branch)
        print(f"NewWorkPackage: 'cmake --preset {preset}' failed (exit {status}); removed {worktree} and {branch}",
              file=sys.stderr)
        return EXIT_CONFIGURE
    print(f"NewWorkPackage: work package {value} is ready: {len(globs)} owned globs, {len(frozen)} frozen headers, "
          f"OwnsTargetCMake {'yes' if target_cmake else 'no'}")
    return EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# check


def admissible_scenario_line(text: str) -> bool:
    """True for a recorded StateHash Expect line or an Environment directive (Design/Automation.md §13)."""
    try:
        value = OnyxJSON.loads(text)
    except OnyxJSON.JSONError:
        return False
    if not isinstance(value, dict) or len(value) != 1:
        return False
    if "Environment" in value:
        return isinstance(value["Environment"], dict)
    expect = value.get("Expect")
    return (
        isinstance(expect, dict)
        and set(expect) == {"Id", "Path", "Equals"}
        and expect["Path"] in STATE_HASH_PATHS
    )


def _changed_lines(root: Path, old: str, new: str, path: str) -> list[str]:
    """Every removed and added line of path between the trees, diffed as text whatever its attributes or content (a
    NUL byte or a binary attribute would otherwise give a diff without hunks, hiding every change)."""
    diff = OnyxGit.run_git(
        ["diff", "--no-color", "--no-ext-diff", "--no-textconv", "--text", "--no-renames", "--unified=0", old, new,
         "--", path],
        root,
    )
    lines: list[str] = []
    in_hunk = False
    for line in diff.split("\n"):
        if line.startswith("@@"):
            in_hunk = True
        elif in_hunk and line[:1] in ("+", "-"):
            lines.append(line[1:])
    return lines


def is_forced_scenario_update(root: Path, old: str, new: str, path: str) -> bool:
    """True when the modified scenario's change consists of changed lines only, each a recorded StateHash Expect or
    the Environment directive (a change without changed lines is no forced update)."""
    lines = _changed_lines(root, old, new, path)
    return bool(lines) and all(admissible_scenario_line(line) for line in lines)


def is_own_known_issue(path: str, work_package: str) -> bool:
    """True for docs/KnownIssues/KI-<work_package>-<n>.md with <n> a number from 1 (docs/KnownIssues/README.md)."""
    return re.fullmatch(rf"docs/KnownIssues/KI-{re.escape(work_package)}-[1-9][0-9]*\.md", path) is not None


def check_paths(root: Path, document: OnyxGit.WorkPackageDocument, old: str, new: str) -> tuple[list[str], list[str]]:
    """(violations, notes) of the change from tree old to tree new under document's ownership; every gitlink change
    counts ('--ignore-submodules=none': 'diff.ignoreSubmodules' or a submodule's 'ignore' setting would hide one)."""
    ownership = Ownership(document.owned_globs)
    frozen = set(document.frozen_headers)
    output = OnyxGit.run_git(
        ["diff", "--name-status", "-z", "--no-renames", "--ignore-submodules=none", old, new, "--"], root
    )
    fields = [field for field in output.split("\0") if field]
    violations: list[str] = []
    notes: list[str] = []
    for status, path in zip(fields[0::2], fields[1::2]):
        if path in frozen:
            violations.append(f"{path}: a frozen header; a change needs an orchestrator amendment (Roadmap §0)")
        elif is_target_cmake(path):
            if not document.owns_target_cmake:
                violations.append(f"{path}: a target CMakeLists.txt, never owned by an implementing work package "
                                  "(Roadmap §0); a change needs an orchestrator amendment")
        elif ownership.owns(path) or is_own_known_issue(path, document.work_package):
            if status == "A" and path.endswith(".h"):
                notes.append(f"new header: {path}")
        elif _GOLDENS.owns(path) and status in ("A", "M"):
            notes.append(f"forced update (golden image or sidecar; the commit body states the reason): {path}")
        elif _SCENARIOS.owns(path) and status == "M" and is_forced_scenario_update(root, old, new, path):
            notes.append(f"forced update (StateHash expectations or Environment directive; the commit body states "
                         f"the reason): {path}")
        else:
            violations.append(f"{path}: outside the owned globs of {document.work_package}")
    return violations, notes


def command_check(root: Path, base: str, staged: bool) -> int:
    try:
        document = OnyxGit.read_work_package_document(root)
    except OnyxJSON.JSONError as error:
        raise UsageError(f"{OnyxGit.WORK_PACKAGE_FILE_NAME} is invalid: {error}") from None
    if document is None:
        raise UsageError(f"{root} is not a work-package worktree: its git directory has no "
                         f"{OnyxGit.WORK_PACKAGE_FILE_NAME} (NewWorkPackage.py create makes one)")
    if OnyxGit.resolve_commit(root, base) is None:
        raise UsageError(f"--base {base} names no commit")
    base_commit = OnyxGit.merge_base(root, base)
    old = OnyxGit.commit_tree(root, base_commit) if base_commit else OnyxGit.empty_tree(root)
    new = OnyxGit.staged_tree_hash(root) if staged else OnyxGit.working_tree_hash(root)
    violations, notes = check_paths(root, document, old, new)
    for note in notes:
        print(f"NewWorkPackage check: {note}")
    for violation in violations:
        print(f"NewWorkPackage check: {violation}", file=sys.stderr)
    if violations:
        print(f"NewWorkPackage check: {len(violations)} paths that work package {document.work_package} may not change",
              file=sys.stderr)
        return EXIT_FAILED
    print(f"NewWorkPackage check: every changed path is allowed for work package {document.work_package}")
    return EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# list and remove


def _worktrees(root: Path) -> list[tuple[Path, OnyxGit.WorkPackageDocument]]:
    found: list[tuple[Path, OnyxGit.WorkPackageDocument]] = []
    for line in OnyxGit.run_git(["worktree", "list", "--porcelain"], root).splitlines():
        if not line.startswith("worktree "):
            continue
        path = Path(line.removeprefix("worktree "))
        if not path.is_dir():
            continue
        try:
            document = OnyxGit.read_work_package_document(path)
        except (OnyxGit.GitError, OnyxJSON.JSONError):
            continue
        if document is not None:
            found.append((path, document))
    return found


def command_list(root: Path) -> int:
    worktrees = _worktrees(root)
    if not worktrees:
        print("NewWorkPackage: no work-package worktrees")
    for path, document in worktrees:
        owns = "yes" if document.owns_target_cmake else "no"
        print(f"{document.work_package}  {document.branch}  {path}  owned globs: {len(document.owned_globs)}, frozen "
              f"headers: {len(document.frozen_headers)}, OwnsTargetCMake: {owns}")
    return EXIT_OK


def command_remove(root: Path, value: str) -> int:
    if _VALUE_FORM.fullmatch(value) is None:
        raise UsageError(f"'{value}' is not an N.k work-package value")
    worktree = OnyxGit.main_worktree_root(root) / WORKTREES_DIRECTORY / f"wp-{value}"
    if not worktree.is_dir():
        raise UsageError(f"work package {value} has no worktree at {worktree}")
    if root.resolve() == worktree.resolve():
        raise UsageError("run remove from another checkout, not from the worktree it removes")
    try:
        document = OnyxGit.read_work_package_document(worktree)
    except OnyxJSON.JSONError as error:
        raise UsageError(f"{worktree}'s {OnyxGit.WORK_PACKAGE_FILE_NAME} is invalid, so its branch is unknown: "
                         f"{error}") from None
    if document is None:
        raise UsageError(f"{worktree} was not made by NewWorkPackage.py; remove it with 'git worktree remove'")
    # '--ignore-submodules=none': 'diff.ignoreSubmodules' or a submodule's 'ignore' setting would hide a gitlink whose
    # repository moved on, and 'worktree remove --force' would delete its new commits with the worktree.
    if OnyxGit.run_git(["status", "--porcelain", "--ignore-submodules=none"], worktree).strip():
        print(f"NewWorkPackage: {worktree} has uncommitted changes; commit them through the gate or discard them "
              "first", file=sys.stderr)
        return EXIT_FAILED
    OnyxGit.run_git(["worktree", "remove", "--force", os.fspath(worktree)], root)
    deleted = OnyxGit.run_git(["branch", "-d", "--", document.branch], root, check=False)
    if OnyxGit.resolve_commit(root, f"refs/heads/{document.branch}") is None:
        print(f"NewWorkPackage: removed {worktree} and the merged branch {document.branch}")
    else:
        print(f"NewWorkPackage: removed {worktree}; kept the branch {document.branch}, which is not merged into HEAD "
              f"{deleted.strip()}".rstrip())
    return EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# Self-test

_FAKE_CMAKE_SOURCE: Final = '''"""Stand-in for cmake in 'NewWorkPackage.py --self-test': logs its arguments and working
directory; '--preset P' creates build/P/CMakeCache.txt unless $ONYX_NEWWORKPACKAGE_SELF_TEST_EXIT_CMAKE names a failing
exit code."""
import os
import sys
from pathlib import Path

arguments = sys.argv[1:]
log = os.environ.get("ONYX_NEWWORKPACKAGE_SELF_TEST_LOG")
if log:
    with open(log, "a", encoding="utf-8") as stream:
        stream.write(" ".join(["cmake", *arguments, "in", os.getcwd()]) + "\\n")
status = int(os.environ.get("ONYX_NEWWORKPACKAGE_SELF_TEST_EXIT_CMAKE", "0"))
if status == 0 and "--preset" in arguments:
    build = Path.cwd() / "build" / arguments[arguments.index("--preset") + 1]
    build.mkdir(parents=True, exist_ok=True)
    (build / "CMakeCache.txt").write_text("# self-test stand-in\\n", encoding="utf-8")
sys.exit(status)
'''

_SCENARIO: Final = (
    '{"Environment":{"Architecture":"x86-64","Compiler":"Clang 23","MathLibrary":"glibc 2.44","Platform":"Linux"}}\n'
    '{"jsonrpc":"2.0","id":1,"method":"play.step","params":{"Frames":10}}\n'
    '{"Expect":{"Id":1,"Path":"/result/StateHash","Equals":"00000000000000aa"}}\n'
    '{"Expect":{"Id":1,"Path":"/result/Frame","Equals":10}}\n'
)

_FROZEN: Final = ("Onyx/Source/Onyx/Core/Base.h", "Onyx/Source/Onyx/Core/Log.h", "Tests/Support/Testing.h")


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


class _Harness:
    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.counter = 0
        self.log = scratch / "Calls.log"
        self.fake_bin = scratch / "FakeBin"
        self.fake_bin.mkdir()
        (self.fake_bin / "cmake.py").write_text(_FAKE_CMAKE_SOURCE, encoding="utf-8")
        cmake = self.fake_bin / "cmake"
        cmake.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{self.fake_bin / "cmake.py"}" "$@"\n', encoding="utf-8")
        cmake.chmod(cmake.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        self.frozen_list = scratch / "Frozen.txt"
        self.frozen_list.write_text("# WP 2.0's frozen headers\n" + "\n".join(_FROZEN) + "\n\n", encoding="utf-8")
        self._repository: Path | None = None

    def git(self, repository: Path, *args: str, check: bool = True) -> str:
        return OnyxGit.run_git([*OnyxGit.SELF_TEST_GIT_OPTIONS, *args], repository, check=check)

    def write(self, repository: Path, relative: str, content: str | bytes) -> None:
        path = repository / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode("utf-8"))

    def run(self, cwd: Path, *args: str, extra: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
        environment = dict(os.environ)
        environment.update(extra or {})
        return subprocess.run([sys.executable, os.fspath(_SCRIPTS_DIRECTORY / "NewWorkPackage.py"), *args], cwd=cwd,
                              env=environment, capture_output=True, text=True, stdin=subprocess.DEVNULL, check=False)

    def repository(self) -> Path:
        """A fresh repository with main holding the files the path rules distinguish."""
        self.counter += 1
        repository = self.scratch / f"{self.counter:02d}-Repository"
        repository.mkdir()
        self.git(repository, "init", "--quiet")
        self.write(repository, ".gitignore", "/build/\n/.claude/worktrees/\n")
        for relative in ("CMakeLists.txt", "Onyx/CMakeLists.txt", "OnyxEditor/CMakeLists.txt", "Tests/CMakeLists.txt",
                         "Tools/OnyxCooker/CMakeLists.txt", "Vendor/CMakeLists.txt"):
            self.write(repository, relative, f"# {relative}\n")
        for relative in _FROZEN:
            self.write(repository, relative, "#pragma once\n")
        self.write(repository, "Onyx/Source/Onyx/Core/Log.cpp", "// log\n")
        self.write(repository, "Onyx/Source/Onyx/Core/Internal/Detail.h", "#pragma once\n")
        self.write(repository, "Tests/Golden/Images/Renderer/Lighting/SphereGrid.png", b"\x89PNG\r\n\x1a\n0")
        self.write(repository, "Tests/Golden/Images/Renderer/Lighting/SphereGrid.json", '{"Type": "GoldenManifest"}\n')
        self.write(repository, "Tests/Scenarios/Play/Flow.jsonl", _SCENARIO)
        self.write(repository, "Vendor/Doctest/doctest.h", "// doctest\n")
        self.write(repository, "docs/Design.md", "design\n")
        self.git(repository, "add", "--all")
        self.git(repository, "commit", "--quiet", "-m", "Docs: Add the fixture")
        return repository

    def worktree(self, repository: Path, value: str) -> Path:
        return repository / ".claude" / "worktrees" / f"wp-{value}"

    def create(self, repository: Path, value: str, slug: str, *arguments: str,
               extra: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
        return self.run(repository, "create", value, slug, *arguments, extra=extra)

    def check(self, worktree: Path) -> subprocess.CompletedProcess[str]:
        return self.run(worktree, "check")

    def reset(self, worktree: Path) -> None:
        self.git(worktree, "reset", "--quiet", "--hard")
        self.git(worktree, "clean", "--quiet", "-fd")


def _output(result: subprocess.CompletedProcess[str]) -> str:
    return f"{result.stdout}{result.stderr}"


def _expect_status(result: subprocess.CompletedProcess[str], status: int, what: str, fragment: str = "") -> None:
    _expect(result.returncode == status,
            f"{what}: exit code {result.returncode}, expected {status}:\n{_output(result)}")
    _expect(fragment in _output(result), f"{what}: expected '{fragment}' in:\n{_output(result)}")


def _case_globs(harness: _Harness) -> None:
    del harness
    cases = (
        ("Onyx/Source/Onyx/Core/**/*.cpp", "Onyx/Source/Onyx/Core/Log.cpp", True),
        ("Onyx/Source/Onyx/Core/**/*.cpp", "Onyx/Source/Onyx/Core/Internal/A/B.cpp", True),
        ("Onyx/Source/Onyx/Core/**/*.cpp", "Onyx/Source/Onyx/Core/Log.h", False),
        ("Onyx/Source/Onyx/Core/**/*.cpp", "Onyx/Source/Onyx/CoreX/Log.cpp", False),
        ("Vendor/**", "Vendor/Asio/include/asio.hpp", True),
        ("Vendor/**", "Vendor", False),
        ("Scripts/*.json", "Scripts/LayeringRules.json", True),
        ("Scripts/*.json", "Scripts/Ci/Jobs.json", False),
        ("Scripts/{RunTests,Format}.py", "Scripts/Format.py", True),
        ("Scripts/{RunTests,Format}.py", "Scripts/Tidy.py", False),
        ("Onyx/Source/Onyx/Platform/{FileSystem,Paths}*.cpp", "Onyx/Source/Onyx/Platform/FileSystemWindows.cpp", True),
        ("Tests/Unit/Cor?/**", "Tests/Unit/Core/X.cpp", True),
        ("**/Tests.cmake", "Tests/Lint/PreCommit/Tests.cmake", True),
        ("**/Tests.cmake", "Tests.cmake", True),
    )
    for glob, path, owned in cases:
        _expect_equal(Ownership([glob]).owns(path), owned, f"'{glob}' owns '{path}'")
    _expect_equal(expand_shorthand("O/Core/**/*.cpp"), "Onyx/Source/Onyx/Core/**/*.cpp", "the O/ shorthand")
    _expect_equal(expand_shorthand("OESh/**"), "OnyxEditor/Shaders/**", "the OESh/ shorthand")
    _expect_equal(expand_shorthand("!T/Unit/Core/Old.cpp"), "!Tests/Unit/Core/Old.cpp", "a shorthand after '!'")
    _expect_equal(expand_shorthand("Onyx/O/x"), "Onyx/O/x", "a shorthand only at the start")
    exclusion = Ownership(["Vendor/**", "!Vendor/Doctest/**"])
    _expect(exclusion.owns("Vendor/Asio/x.hpp") and not exclusion.owns("Vendor/Doctest/doctest.h"), "'!' excludes")
    for bad in ("", "/Onyx/**", "Onyx/../x", "Onyx//x", "a**/b", "a/**b", "{a}", "a{b,c", "a/[x]", "x\\y", "{a/b,c}"):
        try:
            compile_glob(bad)
        except ValueError:
            continue
        raise _CaseFailure(f"the malformed glob {bad!r} was accepted")
    _expect(is_target_cmake("Onyx/CMakeLists.txt") and is_target_cmake("Tools/OnyxCooker/CMakeLists.txt"), "targets")
    _expect(not is_target_cmake("CMakeLists.txt") and not is_target_cmake("Vendor/CMakeLists.txt"), "not targets")


def _case_create(harness: _Harness) -> None:
    repository = harness.repository()
    harness.log.unlink(missing_ok=True)
    result = harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp", "T/Unit/Core/**",
                            "--frozen-list", os.fspath(harness.frozen_list))
    _expect_status(result, EXIT_OK, "create 2.2")
    worktree = harness.worktree(repository, "2.2")
    _expect_equal(harness.git(worktree, "branch", "--show-current").strip(), "wp/2.2-core", "the branch")
    _expect_equal(harness.git(worktree, "rev-parse", "HEAD"), harness.git(repository, "rev-parse", "main"), "the base")
    document = OnyxGit.read_work_package_document(worktree)
    expected = OnyxGit.WorkPackageDocument("2.2", "core", "wp/2.2-core",
                                           ("Onyx/Source/Onyx/Core/**/*.cpp", "Tests/Unit/Core/**"), _FROZEN, False,
                                           DEFAULT_PRESET)
    _expect_equal(document, expected, "OnyxWorkPackage.json")
    _expect_equal(OnyxGit.work_package_document_path(worktree).parent, OnyxGit.git_dir(worktree), "the document's dir")
    _expect_equal(OnyxGit.current_work_package(repository), None, "the main checkout has no work package")
    log = harness.log.read_text(encoding="utf-8")
    _expect(f"cmake --preset {DEFAULT_PRESET} in {worktree}" in log, f"the preset is configured in the worktree: {log}")
    _expect((worktree / "build" / DEFAULT_PRESET / "CMakeCache.txt").is_file(), "build/linux-clang-debug configured")
    _expect_equal(harness.git(worktree, "status", "--porcelain"), "", "the new worktree is clean")
    other = harness.create(repository, "2.4", "platform", "--owned", "O/Platform/**", "--preset", "linux-gcc-debug")
    _expect_status(other, EXIT_OK, "create 2.4 with --preset linux-gcc-debug")
    _expect((harness.worktree(repository, "2.4") / "build" / "linux-gcc-debug" / "CMakeCache.txt").is_file(), "preset")


def _case_target_cmake(harness: _Harness) -> None:
    repository = harness.repository()
    result = harness.create(repository, "2.1", "vendoring", "--owned", "Vendor/**", "--target-cmake")
    _expect_status(result, EXIT_OK, "create 2.1 --target-cmake")
    document = OnyxGit.read_work_package_document(harness.worktree(repository, "2.1"))
    _expect(document is not None and document.owns_target_cmake, "OwnsTargetCMake is recorded")
    refused = harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp", "--target-cmake")
    _expect_status(refused, EXIT_USAGE, "create 2.2 --target-cmake", "--target-cmake is refused for 2.2")
    _expect(not harness.worktree(repository, "2.2").exists(), "no worktree after the refusal")
    _expect_equal(harness.git(repository, "branch", "--list", "wp/2.2-*"), "", "no branch after the refusal")


def _case_create_refusals(harness: _Harness) -> None:
    repository = harness.repository()
    _expect_status(harness.create(repository, "2.3", "tooling", "--owned", "Scripts/**"), EXIT_OK, "create 2.3")
    frozen_glob = harness.scratch / "FrozenGlob.txt"
    frozen_glob.write_text("Onyx/Source/Onyx/Core/*.h\n", encoding="utf-8")
    frozen_missing = harness.scratch / "FrozenMissing.txt"
    frozen_missing.write_text("Onyx/Source/Onyx/Core/Missing.h\n", encoding="utf-8")
    for arguments, fragment in (
        (["2.amend-1", "fix", "--owned", "Scripts/**"], "not an N.k work-package value"),
        (["2.gate", "gate", "--owned", "docs/**"], "not an N.k work-package value"),
        (["env-2026-12-03", "env", "--owned", "Tests/**"], "not an N.k work-package value"),
        (["2.5", "Bad_Slug", "--owned", "Scripts/**"], "lower-case words"),
        (["2.3", "again", "--owned", "Scripts/**"], "already exists"),
        (["2.6", "core", "--owned", "O/Core/**"], "include the frozen headers"),
        (["2.6", "core", "--owned", "O/Core/**", "!O/Core/Base.h", "--frozen-list", os.fspath(harness.frozen_list)],
         "Onyx/Source/Onyx/Core/Log.h"),
        (["2.6", "core", "--owned", "a**/b"], "whole path segment"),
        (["2.6", "core", "--owned", "!Scripts/**"], "at least one glob"),
        (["2.6", "core", "--owned", "O/Core/**/*.cpp", "--frozen-list", os.fspath(frozen_glob)], "is a glob"),
        (["2.6", "core", "--owned", "O/Core/**/*.cpp", "--frozen-list", os.fspath(frozen_missing)], "does not exist"),
    ):
        if "--frozen-list" not in arguments and arguments[2:4] == ["--owned", "O/Core/**"]:
            arguments = [*arguments, "--frozen-list", os.fspath(harness.frozen_list)]
        result = harness.create(repository, *arguments)
        _expect_status(result, EXIT_USAGE, f"create {' '.join(arguments)}", fragment)
    _expect_equal(_work_package_branches(repository, "2.3"), ["wp/2.3-tooling"], "the created branch")
    _expect_equal(harness.git(repository, "for-each-ref", "--format=%(refname:short)", "refs/heads/wp/").split(),
                  ["wp/2.3-tooling"], "no branch of a refused work package")
    failed = harness.create(repository, "2.7", "broken", "--owned", "Scripts/**",
                            extra={"ONYX_NEWWORKPACKAGE_SELF_TEST_EXIT_CMAKE": "1"})
    _expect_status(failed, EXIT_CONFIGURE, "create with a failing configure", "removed")
    _expect(not harness.worktree(repository, "2.7").exists(), "the worktree is removed after a failed configure")
    _expect_equal(harness.git(repository, "branch", "--list", "wp/2.7-*"), "", "the branch is removed as well")


def _case_check_rules(harness: _Harness) -> None:
    repository = harness.repository()
    frozen = ["--frozen-list", os.fspath(harness.frozen_list)]
    _expect_status(harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp", "O/Core/Internal/**",
                                  *frozen), EXIT_OK, "create 2.2")
    worktree = harness.worktree(repository, "2.2")
    _expect_status(harness.check(worktree), EXIT_OK, "check without changes")
    harness.write(worktree, "Onyx/Source/Onyx/Core/Log.cpp", "// changed\n")
    harness.write(worktree, "Onyx/Source/Onyx/Core/Hash.cpp", "// new, untracked\n")
    harness.write(worktree, "Onyx/Source/Onyx/Core/Internal/HashDetail.h", "#pragma once\n")
    harness.write(worktree, "docs/KnownIssues/KI-2.2-1.md", "# KI-2.2-1\n")
    result = harness.check(worktree)
    _expect_status(result, EXIT_OK, "owned changes, a new private header and an own known-issue file")
    _expect("new header: Onyx/Source/Onyx/Core/Internal/HashDetail.h" in result.stdout, "the new header is listed")
    for relative, content, fragment in (
        ("docs/Design.md", "changed\n", "docs/Design.md: outside the owned globs"),
        ("Onyx/Source/Onyx/Core/Log.h", "#pragma once\n// changed\n", "a frozen header"),
        ("Tests/Support/Testing.h", "#pragma once\n// changed\n", "a frozen header"),
        ("Onyx/CMakeLists.txt", "# changed\n", "a target CMakeLists.txt"),
        ("Tools/OnyxCooker/CMakeLists.txt", "# changed\n", "a target CMakeLists.txt"),
        ("docs/KnownIssues/KI-2.1-1.md", "# not 2.2's\n", "outside the owned globs"),
        ("docs/KnownIssues/KI-2.2-notes.md", "# no number\n", "KI-2.2-notes.md: outside the owned globs"),
        ("docs/KnownIssues/KI-2.2-01.md", "# a leading zero\n", "KI-2.2-01.md: outside the owned globs"),
        ("Onyx/Source/Onyx/Scene/Scene.cpp", "// untracked, unowned\n", "outside the owned globs"),
    ):
        harness.write(worktree, relative, content)
        _expect_status(harness.check(worktree), EXIT_FAILED, f"a change of {relative}", fragment)
        harness.reset(worktree)
    (worktree / "Onyx/Source/Onyx/Scene").mkdir(parents=True)
    harness.git(worktree, "mv", "Onyx/Source/Onyx/Core/Log.cpp", "Onyx/Source/Onyx/Scene/Log.cpp")
    _expect_status(harness.check(worktree), EXIT_FAILED, "a rename out of the owned globs", "Scene/Log.cpp")
    harness.reset(worktree)
    _expect_status(harness.create(repository, "2.1", "vendoring", "--owned", "Vendor/**", "!Vendor/Doctest/**",
                                  "--target-cmake"), EXIT_OK, "create 2.1")
    vendoring = harness.worktree(repository, "2.1")
    harness.write(vendoring, "Onyx/CMakeLists.txt", "# every link edge\n")
    harness.write(vendoring, "Tools/OnyxCooker/CMakeLists.txt", "# every link edge\n")
    harness.write(vendoring, "Vendor/Asio/asio.hpp", "// asio\n")
    _expect_status(harness.check(vendoring), EXIT_OK, "the target CMakeLists.txt files with OwnsTargetCMake")
    harness.write(vendoring, "Vendor/Doctest/doctest.h", "// changed\n")
    _expect_status(harness.check(vendoring), EXIT_FAILED, "a path a '!' glob excludes", "Vendor/Doctest/doctest.h")


def _case_forced_updates(harness: _Harness) -> None:
    repository = harness.repository()
    _expect_status(harness.create(repository, "6.5", "goldens", "--owned", "O/Renderer/**"), EXIT_OK, "create 6.5")
    worktree = harness.worktree(repository, "6.5")
    golden = "Tests/Golden/Images/Renderer/Lighting/SphereGrid"
    harness.write(worktree, f"{golden}.png", b"\x89PNG\r\n\x1a\n1")
    harness.write(worktree, f"{golden}.json", '{"Type": "GoldenManifest", "Width": 256}\n')
    harness.write(worktree, "Tests/Golden/Images/Renderer/Lighting/New.png", b"\x89PNG\r\n\x1a\n2")
    harness.write(worktree, "Tests/Golden/Images/Renderer/Lighting/New.json", '{"Type": "GoldenManifest"}\n')
    rehashed = _SCENARIO.replace('"00000000000000aa"', '"00000000000000bb"').replace("glibc 2.44", "glibc 2.45")
    harness.write(worktree, "Tests/Scenarios/Play/Flow.jsonl", rehashed)
    result = harness.check(worktree)
    _expect_status(result, EXIT_OK, "golden images, sidecars and recorded expectations of other suites")
    _expect(result.stdout.count("forced update") == 5, f"the five forced updates are listed:\n{result.stdout}")
    harness.reset(worktree)
    for relative, content, fragment in (
        ("Tests/Scenarios/Play/Flow.jsonl", _SCENARIO.replace('"Frames":10', '"Frames":11'), "Flow.jsonl"),
        ("Tests/Scenarios/Play/Flow.jsonl", _SCENARIO.replace('"Frames":10', '"Frames":99') + "\0\n", "Flow.jsonl"),
        ("Tests/Scenarios/Play/Flow.jsonl", _SCENARIO.replace('"Equals":10', '"Equals":11'), "Flow.jsonl"),
        ("Tests/Scenarios/Play/Flow.jsonl",
         _SCENARIO + '{"Expect":{"Id":1,"Path":"/result/StateHash","Equals":"cc","Extra":1}}\n', "Flow.jsonl"),
        ("Tests/Scenarios/Play/New.jsonl", '{"Environment":{}}\n', "New.jsonl"),
        ("Tests/Golden/Images/Renderer/Lighting/Notes.txt", "notes\n", "Notes.txt"),
    ):
        harness.write(worktree, relative, content)
        _expect_status(harness.check(worktree), EXIT_FAILED, f"the change of {relative}", fragment)
        harness.reset(worktree)
    (worktree / f"{golden}.png").unlink()
    _expect_status(harness.check(worktree), EXIT_FAILED, "a deleted golden image", "SphereGrid.png")
    harness.reset(worktree)
    harness.git(worktree, "update-index", "--chmod=+x", "Tests/Scenarios/Play/Flow.jsonl")
    _expect_status(harness.run(worktree, "check", "--staged"), EXIT_FAILED, "a scenario change without changed lines",
                   "Flow.jsonl")
    harness.git(worktree, "update-index", "--chmod=-x", "Tests/Scenarios/Play/Flow.jsonl")
    _expect(admissible_scenario_line('{"Expect":{"Id":3,"Path":"/result/Result/Report/StateHash","Equals":"aa"}}'),
            "a player.run StateHash Expect is admissible")
    _expect(not admissible_scenario_line('{"Comment":"x"}'), "a comment line is not admissible")


def _case_check_staged(harness: _Harness) -> None:
    """check --staged judges the index (the tree the pre-commit hook commits), the plain check the working tree."""
    repository = harness.repository()
    _expect_status(harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp"), EXIT_OK, "create 2.2")
    worktree = harness.worktree(repository, "2.2")
    harness.write(worktree, "docs/Design.md", "changed and staged\n")
    harness.git(worktree, "add", "docs/Design.md")
    harness.write(worktree, "docs/Design.md", "design\n")
    _expect_status(harness.check(worktree), EXIT_OK, "the working tree no longer changes docs/Design.md")
    _expect_status(harness.run(worktree, "check", "--staged"), EXIT_FAILED, "an unowned change that is staged",
                   "docs/Design.md: outside the owned globs")
    harness.reset(worktree)
    harness.write(worktree, "Onyx/Source/Onyx/Core/Log.cpp", "// staged, owned\n")
    harness.git(worktree, "add", "Onyx/Source/Onyx/Core/Log.cpp")
    harness.write(worktree, "docs/Unrelated.md", "an unstaged, unowned file\n")
    _expect_status(harness.run(worktree, "check", "--staged"), EXIT_OK,
                   "an owned staged change beside an unstaged file")
    _expect_status(harness.check(worktree), EXIT_FAILED, "the working tree with the unowned file", "docs/Unrelated.md")


def _case_check_gitlinks(harness: _Harness) -> None:
    """check sees a gitlink change at an unowned path although diff.ignoreSubmodules=all hides it from a plain name
    diff: an embedded repository in the working tree, then staged as a gitlink for check --staged. remove sees a
    committed gitlink whose repository moved on, which that setting or 'ignore = all' in .gitmodules hides from a plain
    'git status'. A gitlink of main whose .gitmodules entry says 'ignore = all' and whose repository moves on in the
    worktree counts in check as 'git add --all' stages it (git 2.56's leaves the staged commit), and in check --staged
    and check once 'git add --force' has staged it."""
    repository = harness.repository()
    _expect_status(harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp"), EXIT_OK, "create 2.2")
    worktree = harness.worktree(repository, "2.2")
    harness.git(repository, "config", "diff.ignoreSubmodules", "all")
    library = worktree / "Lib"
    library.mkdir()
    harness.git(library, "init", "--quiet")
    harness.write(library, "Inner.txt", "inner\n")
    harness.git(library, "add", "--all")
    harness.git(library, "commit", "--quiet", "--no-verify", "-m", "Inner")
    _expect_status(harness.check(worktree), EXIT_FAILED, "an embedded repository at an unowned path",
                   "Lib: outside the owned globs")
    harness.git(worktree, "-c", "advice.addEmbeddedRepo=false", "add", "Lib")
    _expect_equal(harness.git(worktree, "diff", "--cached", "--name-only", "HEAD"), "",
                  "diff.ignoreSubmodules=all hides the staged gitlink from a plain name diff")
    _expect_status(harness.run(worktree, "check", "--staged"), EXIT_FAILED, "a staged gitlink at an unowned path",
                   "Lib: outside the owned globs")
    harness.git(worktree, "commit", "--quiet", "--no-verify", "-m", "Lib")
    harness.write(library, "Inner.txt", "moved\n")
    harness.git(library, "commit", "--quiet", "--no-verify", "-a", "-m", "Moved")
    for setting in ("diff.ignoreSubmodules=all", "ignore = all in .gitmodules"):
        if setting.startswith("ignore"):
            harness.git(repository, "config", "--unset", "diff.ignoreSubmodules")
            harness.write(worktree, ".gitmodules", '[submodule "Lib"]\n\tpath = Lib\n\turl = ../Lib\n\tignore = all\n')
            harness.git(worktree, "add", ".gitmodules")
            harness.git(worktree, "commit", "--quiet", "--no-verify", "-m", "Gitmodules")
        _expect_equal(harness.git(worktree, "status", "--porcelain"), "",
                      f"{setting} hides the moved gitlink from a plain 'git status'")
        _expect_status(harness.run(repository, "remove", "2.2"), EXIT_FAILED,
                       f"remove a worktree whose gitlink moved, under {setting}", "uncommitted")
        _expect((library / "Inner.txt").is_file(), f"the worktree and the moved repository stay, under {setting}")
    repository = harness.repository()
    library = repository / "Lib"
    library.mkdir()
    harness.git(library, "init", "--quiet")
    harness.write(library, "Inner.txt", "inner\n")
    harness.git(library, "add", "--all")
    harness.git(library, "commit", "--quiet", "--no-verify", "-m", "Inner")
    harness.write(repository, ".gitmodules", '[submodule "Lib"]\n\tpath = Lib\n\turl = ./Lib\n\tignore = all\n')
    harness.git(repository, "-c", "advice.addEmbeddedRepo=false", "add", "--all")
    harness.git(repository, "commit", "--quiet", "--no-verify", "-m", "Lib")
    _expect_status(harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp"), EXIT_OK,
                   "create 2.2 from a main with a gitlink")
    worktree = harness.worktree(repository, "2.2")
    clone = worktree / "Lib"  # the checkout left the submodule's directory empty
    harness.git(repository, "clone", "--quiet", os.fspath(library), os.fspath(clone))
    harness.write(clone, "Inner.txt", "moved\n")
    harness.git(clone, "commit", "--quiet", "--no-verify", "-a", "-m", "Moved")
    moved = harness.git(clone, "rev-parse", "HEAD").strip()
    _expect_equal(harness.git(worktree, "status", "--porcelain", "--ignore-submodules=none").strip(), "M Lib",
                  "the gitlink of main moved in the worktree")
    added = harness.git(worktree, "ls-tree", "--object-only", OnyxGit.working_tree_hash(worktree), "--", "Lib")
    _expect_status(harness.check(worktree), EXIT_FAILED if added.strip() == moved else EXIT_OK,
                   "check of a gitlink moved under a .gitmodules ignore, as 'git add --all' staged it")
    harness.git(worktree, "add", "--force", "--", "Lib")
    _expect_status(harness.run(worktree, "check", "--staged"), EXIT_FAILED,
                   "check --staged of a moved gitlink that 'git add --force' staged", "Lib: outside the owned globs")
    _expect_status(harness.check(worktree), EXIT_FAILED, "check of a moved gitlink that 'git add --force' staged",
                   "Lib: outside the owned globs")


def _case_check_outside(harness: _Harness) -> None:
    repository = harness.repository()
    _expect_status(harness.check(repository), EXIT_USAGE, "check in the main checkout", "not a work-package worktree")
    _expect_status(harness.create(repository, "2.2", "core", "--owned", "O/Core/**/*.cpp"), EXIT_OK, "create 2.2")
    worktree = harness.worktree(repository, "2.2")
    _expect_status(harness.run(worktree, "check", "--base", "no-such-ref"), EXIT_USAGE, "check --base unknown",
                   "names no commit")
    path = OnyxGit.work_package_document_path(worktree)
    valid = OnyxJSON.read_file(path)
    OnyxJSON.write_file(path, valid | {"OwnsTargetCMake": "yes"})
    _expect_status(harness.check(worktree), EXIT_USAGE, "check with an invalid document", "is invalid")
    OnyxJSON.write_file(path, valid | {"OwnedGlobs": ["a**/b"]})
    _expect_status(harness.check(worktree), EXIT_USAGE, "check with a malformed owned glob", "malformed glob")
    OnyxJSON.write_file(path, valid | {"Branch": "-D"})
    _expect_status(harness.run(repository, "remove", "2.2"), EXIT_USAGE, "remove with a crafted branch", "is invalid")
    _expect(worktree.is_dir(), "the worktree stays when its document is invalid")


def _case_list_and_remove(harness: _Harness) -> None:
    repository = harness.repository()
    _expect_status(harness.run(repository, "list"), EXIT_OK, "list without work packages", "no work-package worktrees")
    for value, slug in (("2.1", "vendoring"), ("2.2", "core")):
        _expect_status(harness.create(repository, value, slug, "--owned", "Vendor/**"), EXIT_OK, f"create {value}")
    listing = harness.run(repository, "list")
    _expect_status(listing, EXIT_OK, "list")
    for value, slug in (("2.1", "vendoring"), ("2.2", "core")):
        _expect(f"{value}  wp/{value}-{slug}  {harness.worktree(repository, value)}" in listing.stdout,
                f"list shows {value}:\n{listing.stdout}")
    worktree = harness.worktree(repository, "2.1")
    harness.write(worktree, "Vendor/Asio/asio.hpp", "// uncommitted\n")
    _expect_status(harness.run(repository, "remove", "2.1"), EXIT_FAILED, "remove a dirty worktree", "uncommitted")
    _expect(worktree.is_dir(), "the dirty worktree stays")
    harness.reset(worktree)
    _expect_status(harness.run(worktree, "remove", "2.1"), EXIT_USAGE, "remove from inside the worktree", "another")
    _expect_status(harness.run(repository, "remove", "2.1"), EXIT_OK, "remove a clean worktree", "merged branch")
    _expect(not worktree.exists(), "the worktree and its ignored build tree are gone")
    _expect_equal(harness.git(repository, "branch", "--list", "wp/2.1-vendoring"), "", "the merged branch is deleted")
    other = harness.worktree(repository, "2.2")
    harness.write(other, "Vendor/Asio/asio.hpp", "// committed on the branch only\n")
    harness.git(other, "add", "--all")
    harness.git(other, "commit", "--quiet", "--no-verify", "-m", "Vendor: Add asio")
    _expect_status(harness.run(repository, "remove", "2.2"), EXIT_OK, "remove with an unmerged branch", "kept")
    _expect("wp/2.2-core" in harness.git(repository, "branch", "--list", "wp/2.2-core"), "the unmerged branch stays")
    _expect_status(harness.run(repository, "remove", "2.9"), EXIT_USAGE, "remove an unknown work package",
                   "no worktree")


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="NewWorkPackageSelfTest-", dir=OnyxGit.scratch_parent()))
    home = scratch / "Home"
    home.mkdir()
    harness = _Harness(scratch)
    overrides = OnyxGit.isolated_git_environment(home)
    overrides["ONYX_NEWWORKPACKAGE_SELF_TEST_LOG"] = os.fspath(harness.log)
    overrides["ONYX_NEWWORKPACKAGE_SELF_TEST_EXIT_CMAKE"] = None
    overrides["PATH"] = os.pathsep.join([os.fspath(harness.fake_bin), os.environ.get("PATH", "")])
    cases: list[tuple[str, Callable[[_Harness], None]]] = [
        ("globs: *, ?, ** and {a,b}; '!' exclusions; Roadmap shorthands; target CMakeLists.txt files", _case_globs),
        ("create: branch from main, worktree, OnyxWorkPackage.json in its git dir, configured preset", _case_create),
        ("create --target-cmake: accepted for 2.1, refused for 2.2", _case_target_cmake),
        ("create refuses bad values, slugs, globs, frozen lists, existing work packages; rolls back a failed configure",
         _case_create_refusals),
        ("check: owned paths, new headers, own known issues pass; unowned, frozen, target CMake and renames fail",
         _case_check_rules),
        ("check: forced updates of golden images, sidecars, StateHash expectations and Environment directives; a "
         "binary or empty scenario change is none", _case_forced_updates),
        ("check --staged: the staged tree, not the working tree", _case_check_staged),
        ("check: a gitlink at an unowned path fails, in the working tree and staged, under diff.ignoreSubmodules=all; "
         "remove refuses a worktree whose gitlink moved, also under a .gitmodules ignore; a gitlink moved under that "
         "ignore counts as 'git add --all' stages it and fails once 'git add --force' staged it", _case_check_gitlinks),
        ("check: outside a work-package worktree, an unknown base and an invalid document are usage errors",
         _case_check_outside),
        ("list shows the work-package worktrees; remove refuses dirty ones and keeps unmerged branches",
         _case_list_and_remove),
    ]
    failures = 0
    try:
        with OnyxGit.applied_environment(overrides):
            for name, case in cases:
                try:
                    case(harness)
                except _CaseFailure as failure:
                    failures += 1
                    print(f"FAIL {name}: {failure}", flush=True)
                except Exception as error:  # an unexpected exception fails the case, not the whole self-test
                    failures += 1
                    print(f"FAIL {name}: unexpected {type(error).__name__}: {error}", flush=True)
                else:
                    print(f"PASS {name}", flush=True)
    finally:
        OnyxGit.remove_tree(scratch)
    print(f"NewWorkPackage self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return EXIT_FAILED if failures else EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# Command line


class _Parser(argparse.ArgumentParser):
    def error(self, message: str) -> Any:  # argparse's own usage errors exit 2, as the documentation says
        self.print_usage(sys.stderr)
        self.exit(EXIT_USAGE, f"{self.prog}: error: {message}\n")


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = _Parser(
        prog="NewWorkPackage.py",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Usage:" + documentation.partition("\nUsage:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    commands = parser.add_subparsers(dest="command", metavar="COMMAND", parser_class=_Parser)
    create = commands.add_parser("create", help="create a work-package worktree")
    create.add_argument("value", metavar="N.k", help="the work package's Work-Package value")
    create.add_argument("slug", metavar="SLUG", help="lower-case words joined by '-'")
    create.add_argument("--owned", nargs="+", required=True, metavar="GLOB", help="owned path globs ('!' excludes)")
    create.add_argument("--frozen-list", type=Path, metavar="FILE", help="the frozen header list, one path per line")
    create.add_argument("--target-cmake", action="store_true", help="WP 2.1 only: own the target CMakeLists.txt files")
    create.add_argument("--preset", default=DEFAULT_PRESET, metavar="P", help=f"preset to configure ({DEFAULT_PRESET})")
    check = commands.add_parser("check", help="check the changed paths of this work-package worktree")
    check.add_argument("--base", default="main", metavar="REF", help="compare with the merge base of REF and HEAD")
    check.add_argument("--staged", action="store_true",
                       help="check the staged tree (the index, as the pre-commit hook sees it), not the working tree")
    commands.add_parser("list", help="list the work-package worktrees")
    remove = commands.add_parser("remove", help="remove a work-package worktree")
    remove.add_argument("value", metavar="N.k", help="the work package whose worktree to remove")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.command is not None:
            parser.error("--self-test takes no command")
        return _run_self_test()
    if arguments.command is None:
        parser.error("a command is required: create, check, list or remove (or --self-test)")
    try:
        OnyxGit.require_git_version()
        root = OnyxGit.repository_root(Path.cwd())
        if arguments.command == "create":
            return command_create(root, arguments.value, arguments.slug, arguments.owned, arguments.frozen_list,
                                  arguments.target_cmake, arguments.preset)
        if arguments.command == "check":
            return command_check(root, arguments.base, arguments.staged)
        if arguments.command == "list":
            return command_list(root)
        return command_remove(root, arguments.value)
    except UsageError as error:
        print(f"NewWorkPackage.py: error: {error}", file=sys.stderr)
        return EXIT_USAGE
    except EnvironmentFailure as error:
        print(f"NewWorkPackage.py: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT
    except OnyxGit.GitError as error:
        print(f"NewWorkPackage.py: git: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT


if __name__ == "__main__":
    sys.exit(main())
