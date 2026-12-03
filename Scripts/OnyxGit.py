#!/usr/bin/env python3
"""OnyxGit: the git helpers shared by the Onyx scripts of the commit gate (docs/Architecture.md §17.3, D47, D76, D113;
docs/Design/Testing.md §10.2-§10.3).

The commit gate binds tests and reviews to content, never to commits:

- A GateRecord (RunTests.py --gate) names the tree hash of the tested working tree, and a ReviewRecord
  (PreCommit.py record-review) the patch-id of the reviewed change. Both stage the working tree into a temporary
  index: a copy of the real index under <git-common-dir>/onyx/tmp/ (GIT_INDEX_FILE), then 'git add -A', so the real
  index stays untouched and untracked files that are not ignored count, as they will in the commit. 'git add -A'
  also decides whether a moved gitlink counts: while a submodule's .gitmodules entry says 'ignore = all', git 2.56's
  leaves the gitlink at its staged commit when the submodule's repository moves to another (only 'git add --force'
  stages the new one; 'diff.ignoreSubmodules' and 'submodule.<name>.ignore' change nothing there), so the staged
  working tree, like a commit staged with 'git add -A', holds that move only once 'git add --force' has staged it.
- The records live under <git-common-dir>/onyx/gates/ and <git-common-dir>/onyx/reviews/, which every worktree of
  the repository shares; nothing there is ever committed. A gate run writes its GateRecord through
  store_gate_record(): a passed run as <TreeHash>-<gate>.json (removing <TreeHash>-<gate>.failed.json), a failed run
  as <TreeHash>-<gate>.failed.json beside it, so a later failing run of a tree never replaces the passed record that
  a commit's Tests: trailer names, and the .failed.json file says that the newest run of the tree failed.
- The commit-msg hook compares them with the staged tree ('git write-tree') and the staged patch, and 'PreCommit.py
  audit' compares the trailers it wrote with each commit's own tree and patch, in any clone.

Patch-ids. A patch-id is 'git patch-id --stable' of the diff between two trees: the merge base and the staged
working tree (record-review), HEAD and the staged index (commit-msg), a commit's first parent, or the empty tree, and
the commit (audit). Every one of them comes from the same command, 'git diff <old tree> <new tree>' with the fixed
options PATCH_DIFF_OPTIONS, the fixed configuration PATCH_DIFF_CONFIGURATION ('-c core.quotePath=true',
'-c core.attributesFile=<null device>', '-c core.bigFileThreshold=512m', '-c diff.suppressBlankEmpty=false'),
'diff.<driver>.binary=auto' for every such key that a configuration sets, and '--attr-source=<new tree>', run with
GIT_ATTR_NOSYSTEM=1 and without GIT_DIFF_OPTS. In a default git configuration that diff is the one
'git diff --cached HEAD' and 'git show <commit>' print, so for text changes the patch-id equals the design's
'git show <commit> | git patch-id --stable'; the fixed command makes it the same in every clone, whatever
configuration, environment and replacement refs (below) its user has, and at any later time:
- '--full-index': patch-id hashes the blob names of a binary change as the diff prints them, and the default
  abbreviation grows with the number of objects in a repository, so a clone could compute another value;
- '--attr-source=<new tree>', an empty user attributes file and GIT_ATTR_NOSYSTEM=1 (no $(prefix)/etc/gitattributes):
  whether a file is diffed as binary follows the .gitattributes of the tree itself, not of today's working tree, the
  user's or the system's attributes file. git also reads $GIT_DIR/info/attributes, which no option turns off, so
  tree_patch_id() refuses to compute a patch-id (GitError) while that file of the common directory holds an attribute
  line (comments and blank lines are harmless);
- binary detection keeps git's defaults beyond the attributes: 'core.bigFileThreshold' stays 512 MiB (above it a
  file counts as binary), and every 'diff.<driver>.binary' that a configuration sets, of the 'default' driver of every
  file without a diff attribute too, is reset to 'auto', so the content decides as in a clone without that
  configuration ('--config-env' carries each key, since '-c' would split a driver name that holds '=');
- 'diff.suppressBlankEmpty' stays false: set, git prints an empty context line without its leading space, and
  'git patch-id' then misreads the hunk and hashes the next hunk or file header into it;
- '--ignore-submodules=none': 'diff.ignoreSubmodules' and a submodule's 'ignore' setting (its .gitmodules entry or
  'submodule.<name>.ignore') would hide a gitlink change;
- prefixes, relative paths, algorithm, context, rename detection, colour, external diff tools and textconv filters
  are fixed against the user's diff.* and color.* configuration ('diff.mnemonicPrefix' alone changes every patch-id
  of 'git diff --cached'), and the context also against GIT_DIFF_OPTS, which git lets override '--unified', so the
  diff runs without it.
The other settings of a diff change no patch-id: 'diff.orderFile' reorders files, which '--stable' ignores; the
hunk-header settings ('diff.<driver>.xfuncname') change only the '@@' lines, which patch-id skips; the colour,
statistics and word-diff settings stay unused; and '--stable' overrides 'patchid.stable' and 'patchid.verbatim'.
The name diffs of staged_files() and changed_files() pass '--ignore-submodules=none' as well, so they list every
gitlink change between their two trees whatever 'diff.ignoreSubmodules' or a submodule's 'ignore' setting says, as
NewWorkPackage.py check does; the staged working tree of changed_files() holds a moved gitlink as 'git add -A' stages
it (above).
patch-id ignores line numbers and whitespace but hashes the three context lines around each hunk, so a review stays
valid across a rebase only while the rebased base leaves those lines alone. Mode changes, renames and binary changes
take part in the patch-id. The global option 'git --attr-source=<tree>' arrived in git 2.41 (its release notes), so
the oldest git these scripts accept is the Tools.Git.Minimum of Scripts/ToolVersions.json, the one place that names
it (docs/Dependencies.md §8): require_git_version() reads it there (minimum_git_version()) and refuses an older git.
The self-test pins the patch-ids of a fixed change (a text edit, a binary change, a mode change, a rename and an
added file) as git 2.56 computes them, so every git that runs it checks that it computes the same values;
docs/KnownIssues/KI-2.3-1.md records that no git older than 2.56 has run it yet.

Trailers. A commit's trailers are the "Key: value" lines of the last paragraph of its message, which must not be the
first paragraph (the subject) and must consist of such lines only; a line starting with a space or tab continues the
previous value. One parser serves the hook, the audit and every script that reads 'Work-Package:' values, so they
never disagree, and no git trailer configuration influences it.

Every git process these helpers start runs without ONYX_CI_TOKEN in its environment: no git process needs the CI
token of RunTests.py --fetch-ci (docs/Design/Testing.md §10.1), so it never reaches a hook or a log. Each also runs
with GIT_NO_REPLACE_OBJECTS=1 and so reads every object as stored: a replacement ref ('git replace', also '--graft')
is a local ref that no clone fetches by default, and honoured, it would change, in this clone alone, the patch-id of
a change whose blob it replaces and the tree, parents and message of a commit it replaces.

API: run_git, run_git_bytes, GitError, git_version, minimum_git_version (TOOL_VERSIONS_PATH), require_git_version,
repository_root, main_worktree_root, git_dir, common_dir, records_dir (GATES, REVIEWS), gate_record_path,
failed_gate_record_path, store_gate_record, is_record_id, review_record_path, resolve_commit, head_commit,
commit_tree, empty_tree, merge_base, working_tree_hash, working_tree_patch_id, working_tree_state (WorkingTreeState),
staged_tree_hash, staged_patch_id, tree_patch_id, commit_patch_id, staged_files, changed_files, commit_message,
commit_log (CommitEntry), message_paragraphs, trailer_block, parse_trailers, commit_trailers, merged_work_packages,
WORK_PACKAGE_PATTERN, is_work_package, work_package_kind, phase_of, SLUG_PATTERN, PRESET_PATTERN, compile_glob,
WorkPackageDocument, work_package_document_path, read_work_package_document, current_work_package, and for self-tests
scratch_parent, remove_tree, isolated_git_environment, applied_environment and SELF_TEST_GIT_OPTIONS. Scripts import
it as a sibling module: 'import OnyxGit' from Scripts/.

Usage:
    python3 Scripts/OnyxGit.py --self-test    run the self-test (offline; its temporary repositories lie under $TMPDIR
                                              when that names a directory inside the repository, else under
                                              build/Tmp/, and never read a user or system git configuration)

Exit codes:
    0  the self-test passed
    1  a self-test case failed
    2  usage error
    4  environment: Python older than 3.12
"""

import argparse
import contextlib
import datetime
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterator, Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any, BinaryIO, Final

if sys.version_info < (3, 12):
    print(f"Scripts/OnyxGit.py needs Python 3.12 or newer, not {sys.version.split()[0]}", file=sys.stderr)
    sys.exit(4)

# Running a script must leave no Scripts/__pycache__/ behind (Arch §16.1), also outside CTest.
sys.dont_write_bytecode = True

_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared JSON module lives next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxJSON  # noqa: E402

_REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent

TOOL_VERSIONS_PATH: Final = "Scripts/ToolVersions.json"
"""The tool requirements (docs/Design/Testing.md §10.4): Tools.Git.Minimum is the oldest git that the scripts accept,
the release that added the global option '--attr-source', which every patch-id needs (docs/Dependencies.md §8)."""

GATES: Final = "gates"
REVIEWS: Final = "reviews"
RECORD_KINDS: Final = (GATES, REVIEWS)
GATE_NAMES: Final = ("wp", "phase", "release")
GATE_RESULTS: Final = ("Passed", "Failed")
FAILED_RECORD_SUFFIX: Final = ".failed.json"

CI_TOKEN_VARIABLE: Final = "ONYX_CI_TOKEN"
"""The GitHub token of RunTests.py --fetch-ci and --check-origin; no git process ever receives it."""

_NO_REPLACE_VARIABLE: Final = "GIT_NO_REPLACE_OBJECTS"
"""Set for every git process: git then ignores replacement refs ('git replace') and reads each object as stored."""

WORK_PACKAGE_FILE_NAME: Final = "OnyxWorkPackage.json"
WORK_PACKAGE_TYPE: Final = "WorkPackage"
WORK_PACKAGE_FORMAT_VERSION: Final = 1

SLUG_PATTERN: Final = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")
"""A work package's slug: lower-case words joined by '-' (the branch is wp/<N.k>-<slug>)."""

PRESET_PATTERN: Final = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")
"""A configure preset name as NewWorkPackage.py create accepts it."""

GLOB_CHARACTERS: Final = frozenset("*?{}[]!")
"""Characters that make a path a glob; a frozen header path holds none of them."""

PATCH_DIFF_OPTIONS: Final = (
    "--no-color",
    "--no-ext-diff",
    "--no-textconv",
    "--full-index",
    "--src-prefix=a/",
    "--dst-prefix=b/",
    "--no-relative",
    "--submodule=short",
    "--ignore-submodules=none",
    "--diff-algorithm=myers",
    "--indent-heuristic",
    "--unified=3",
    "--inter-hunk-context=0",
    "--find-renames=50%",
    "-l1000",
)
"""The diff options of every patch-id: git's defaults (every gitlink change, rename limit 1000, 50 % similarity, three
context lines), fixed against configuration, plus '--full-index' (see the module documentation)."""

PATCH_DIFF_CONFIGURATION: Final = (
    ("core.quotePath", "true"),
    ("core.attributesFile", os.devnull),
    ("core.bigFileThreshold", "512m"),
    ("diff.suppressBlankEmpty", "false"),
)
"""The configuration of every patch-id diff, given with '-c', which git reads after every configuration file, every
GIT_CONFIG_COUNT entry and every '-c' that the caller passed down, so it wins (see the module documentation): quoted
paths, no user attributes file, and git's defaults for the size above which a file counts as binary (512 MiB) and for
empty context lines (printed with their leading space)."""

WORK_PACKAGE_PATTERN: Final = re.compile(
    r"\A(?:(?P<phase>[1-9][0-9]*)\.(?:(?P<index>0|[1-9][0-9]*)|amend-(?P<amendment>[1-9][0-9]*)|(?P<gate>gate))"
    r"|env-(?P<year>[0-9]{4})-(?P<month>[0-9]{2})-(?P<day>[0-9]{2}))\Z"
)
"""The 'Work-Package:' grammar of Arch D76: N.k (a work package's squash), N.amend-<k> (the k-th orchestrator
amendment of phase N, k >= 1), N.gate (the phase-N gate commit) and env-<YYYY-MM-DD> (an environment refresh). N has
no leading zero. An env- value is valid only when its date is a calendar date, which is_work_package() also checks."""

_SELF_TEST_CONFIGURATION: Final = (
    ("init.defaultBranch", "main"),
    ("commit.gpgsign", "false"),
    ("maintenance.auto", "false"),
)
"""The configuration of every git process of a self-test: isolated_git_environment() exports it as GIT_CONFIG_COUNT
entries and SELF_TEST_GIT_OPTIONS repeats it as '-c' options. maintenance.auto=false keeps git from starting automatic
maintenance, which would outlive the command that started it (see isolated_git_environment())."""

SELF_TEST_GIT_OPTIONS: Final = tuple(
    option for key, value in _SELF_TEST_CONFIGURATION for option in ("-c", f"{key}={value}")
)
"""Options every self-test passes to git in its temporary repositories: init.defaultBranch=main, commit.gpgsign=false
and maintenance.auto=false."""

_TRAILER_PATTERN: Final = re.compile(r"(?P<key>[A-Za-z0-9][A-Za-z0-9-]*):[ \t]*(?P<value>.*)")
_OBJECT_NAME_PATTERN: Final = re.compile(r"[0-9a-f]{40}(?:[0-9a-f]{24})?")
_RECORD_ID_PATTERN: Final = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*\.json")
_VERSION_PATTERN: Final = re.compile(r"(\d+)\.(\d+)(?:\.(\d+))?")
_SELF_TEST_DATE: Final = "2026-12-03T12:00:00+00:00"

_git_version_cache: tuple[int, int, int] | None = None


class GitError(RuntimeError):
    """A git command failed, or git is missing, too old or was asked for something that does not exist.

    command is the argument list after "git" (empty when git could not be started), returncode the exit code (None
    when git could not be started), stdout and stderr the captured output.
    """

    def __init__(
        self,
        message: str,
        *,
        command: Sequence[str] = (),
        returncode: int | None = None,
        stdout: str = "",
        stderr: str = "",
    ) -> None:
        super().__init__(message)
        self.command = list(command)
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


# ----------------------------------------------------------------------------------------------------------------------
# Running git


def _merged_environment(overrides: Mapping[str, str | None] | None) -> dict[str, str]:
    """os.environ without ONYX_CI_TOKEN, with LC_ALL=C (git's messages stay untranslated), GIT_NO_REPLACE_OBJECTS=1
    (objects read as stored, see the module documentation) and overrides applied; a None value removes the
    variable."""
    environment = dict(os.environ)
    environment.pop(CI_TOKEN_VARIABLE, None)
    environment["LC_ALL"] = "C"
    environment[_NO_REPLACE_VARIABLE] = "1"
    if overrides:
        for key, value in overrides.items():
            if value is None:
                environment.pop(key, None)
            else:
                environment[key] = value
    return environment


def _decode(data: bytes) -> str:
    return data.decode("utf-8", errors="surrogateescape")


def _run(
    args: Sequence[str],
    cwd: str | os.PathLike[str],
    env: Mapping[str, str | None] | None,
    input: str | bytes | None,
    *,
    stdin: BinaryIO | None = None,
    stdout: BinaryIO | None = None,
) -> subprocess.CompletedProcess[bytes]:
    """git <args> in cwd; input, else the file stdin, else the null device is its standard input; its standard output
    goes to the file stdout or is captured; standard error is always captured."""
    data = input.encode("utf-8") if isinstance(input, str) else input
    try:
        return subprocess.run(
            ["git", *args],
            cwd=cwd,
            env=_merged_environment(env),
            input=data,
            stdin=None if data is not None else (stdin if stdin is not None else subprocess.DEVNULL),
            stdout=stdout if stdout is not None else subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
    except (FileNotFoundError, NotADirectoryError):
        if not os.path.isdir(cwd):
            raise GitError(f"'{os.fspath(cwd)}' is not a directory", command=args) from None
        raise GitError(f"git was not found on PATH; {_install_hint()}") from None


def _raise_on_failure(args: Sequence[str], completed: subprocess.CompletedProcess[bytes]) -> None:
    if completed.returncode == 0:
        return
    stderr = _decode(completed.stderr).strip()
    shown = " ".join(args) if len(args) <= 12 else " ".join([*args[:12], "..."])
    raise GitError(
        f"'git {shown}' failed with exit code {completed.returncode}" + (f": {stderr}" if stderr else ""),
        command=args,
        returncode=completed.returncode,
        stdout=_decode(completed.stdout or b""),
        stderr=stderr,
    )


def run_git_bytes(
    args: Sequence[str],
    cwd: str | os.PathLike[str],
    *,
    env: Mapping[str, str | None] | None = None,
    input: str | bytes | None = None,
    check: bool = True,
) -> bytes:
    """Runs 'git <args>' in cwd and returns its standard output unchanged.

    env holds overrides applied to os.environ (a None value removes a variable); LC_ALL is C unless env sets it.
    input (str as UTF-8, or bytes) is the standard input, otherwise the null device, so git never reads the caller's
    standard input (a pre-push hook's). With check, a non-zero exit raises GitError carrying the exit code and stderr.
    """
    completed = _run(args, cwd, env, input)
    if check:
        _raise_on_failure(args, completed)
    return completed.stdout


def run_git(
    args: Sequence[str],
    cwd: str | os.PathLike[str],
    *,
    env: Mapping[str, str | None] | None = None,
    input: str | bytes | None = None,
    check: bool = True,
) -> str:
    """run_git_bytes() decoded as UTF-8 (undecodable bytes kept as surrogate escapes); the trailing newline stays."""
    return _decode(run_git_bytes(args, cwd, env=env, input=input, check=check))


def git_version() -> tuple[int, int, int]:
    """The version of the git on PATH as (major, minor, patch); "2.39.3 (Apple Git-145)" reads as (2, 39, 3)."""
    global _git_version_cache
    if _git_version_cache is None:
        output = run_git(["--version"], _SCRIPTS_DIRECTORY)
        match = _VERSION_PATTERN.search(output)
        if match is None:
            raise GitError(f"cannot read the git version from '{output.strip()}'")
        _git_version_cache = (int(match[1]), int(match[2]), int(match[3] or 0))
    return _git_version_cache


def _version_text(version: Sequence[int]) -> str:
    return ".".join(str(part) for part in version)


def minimum_git_version(root: str | os.PathLike[str] | None = None) -> tuple[int, ...]:
    """Tools.Git.Minimum of root's Scripts/ToolVersions.json (default: the work tree that holds this script) as
    (major, minor) or (major, minor, patch). That document is the one source of the git minimum (Testing.md §10.4,
    docs/Dependencies.md §8). GitError when it is missing or unreadable, is no ToolVersions document of FormatVersion 1
    or names no version there."""
    path = Path(root if root is not None else _REPOSITORY_ROOT) / TOOL_VERSIONS_PATH
    source = os.fspath(path)
    try:
        reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "ToolVersions", source=source)
        document_type = reader.get("Type", str)
        if document_type != "ToolVersions":
            raise reader.error(f"Type is '{document_type}', not 'ToolVersions'", "Type")
        format_version = reader.get("FormatVersion", int)
        if format_version != 1:
            raise reader.error(f"FormatVersion {format_version} is not supported (1 is)", "FormatVersion")
        tools = OnyxJSON.ObjectReader(
            reader.get("Tools", dict), "Tools", pointer=reader.child("Tools"), source=source
        )
        git = OnyxJSON.ObjectReader(tools.get("Git", dict), "Tools.Git", pointer=tools.child("Git"), source=source)
        text = git.get("Minimum", str)
    except FileNotFoundError:
        raise GitError(
            f"{source} does not exist; its Tools.Git.Minimum names the oldest git that the scripts accept"
        ) from None
    except (OSError, OnyxJSON.JSONError) as error:
        raise GitError(f"cannot read the git minimum (Tools.Git.Minimum): {error}") from None
    match = _VERSION_PATTERN.fullmatch(text)
    if match is None:
        raise GitError(f"{source}: /Tools/Git/Minimum '{text}' is not a version such as 2.41")
    return tuple(int(part) for part in match.groups() if part is not None)


def _install_hint() -> str:
    """How to get a usable git: the minimum of Scripts/ToolVersions.json, or where it is named when that cannot be
    read."""
    try:
        return f"install git {_version_text(minimum_git_version())} or newer"
    except GitError:
        return f"install git (its minimum is Tools.Git.Minimum of {TOOL_VERSIONS_PATH})"


def require_git_version(minimum: Sequence[int] | None = None) -> None:
    """Raises GitError when the git on PATH is older than minimum, by default minimum_git_version() (Tools.Git.Minimum
    of Scripts/ToolVersions.json), or when that minimum cannot be read; the callers exit 4 (environment)."""
    wanted = tuple(minimum) if minimum is not None else minimum_git_version()
    version = git_version()
    width = max(len(version), len(wanted))
    if version + (0,) * (width - len(version)) < wanted + (0,) * (width - len(wanted)):
        raise GitError(
            f"git {_version_text(wanted)} or newer is required (found {_version_text(version)}; {TOOL_VERSIONS_PATH} "
            "Tools.Git.Minimum): patch-ids need 'git --attr-source'"
        )


# ----------------------------------------------------------------------------------------------------------------------
# Repository locations and records


def repository_root(start: str | os.PathLike[str]) -> Path:
    """The top-level directory of the working tree that contains start (a directory); GitError outside one."""
    return Path(run_git(["rev-parse", "--show-toplevel"], start).strip())


def main_worktree_root(root: str | os.PathLike[str]) -> Path:
    """The main working tree of the repository that root belongs to (the first entry of 'git worktree list')."""
    for line in run_git(["worktree", "list", "--porcelain"], root).splitlines():
        if line.startswith("worktree "):
            return Path(line.removeprefix("worktree "))
    raise GitError(f"'git worktree list' named no working tree for {os.fspath(root)}")


def git_dir(root: str | os.PathLike[str]) -> Path:
    """The absolute git directory of the working tree at root: <common>/worktrees/<name> for a linked worktree."""
    return Path(run_git(["rev-parse", "--path-format=absolute", "--git-dir"], root).strip())


def common_dir(root: str | os.PathLike[str]) -> Path:
    """The absolute git common directory ('git rev-parse --git-common-dir'), shared by every worktree."""
    return Path(run_git(["rev-parse", "--path-format=absolute", "--git-common-dir"], root).strip())


def records_dir(root: str | os.PathLike[str], kind: str) -> Path:
    """<common>/onyx/<kind>, created on demand; kind is "gates" (GateRecords) or "reviews" (ReviewRecords)."""
    if kind not in RECORD_KINDS:
        raise ValueError(f"unknown record kind '{kind}'; expected one of {', '.join(RECORD_KINDS)}")
    directory = common_dir(root) / "onyx" / kind
    directory.mkdir(parents=True, exist_ok=True)
    return directory


def _gate_record_name(tree_hash: str, gate: str, failed: bool) -> str:
    if _OBJECT_NAME_PATTERN.fullmatch(tree_hash) is None:
        raise ValueError(f"'{tree_hash}' is not a full tree hash")
    if gate not in GATE_NAMES:
        raise ValueError(f"unknown gate '{gate}'; expected one of {', '.join(GATE_NAMES)}")
    return f"{tree_hash}-{gate}{FAILED_RECORD_SUFFIX if failed else '.json'}"


def gate_record_path(root: str | os.PathLike[str], tree_hash: str, gate: str) -> Path:
    """<common>/onyx/gates/<TreeHash>-<gate>.json, the GateRecord of a passed gate run on that tree (Testing.md
    §10.2)."""
    return records_dir(root, GATES) / _gate_record_name(tree_hash, gate, failed=False)


def failed_gate_record_path(root: str | os.PathLike[str], tree_hash: str, gate: str) -> Path:
    """<common>/onyx/gates/<TreeHash>-<gate>.failed.json, the GateRecord of the newest gate run on that tree when that
    run failed (Testing.md §10.2)."""
    return records_dir(root, GATES) / _gate_record_name(tree_hash, gate, failed=True)


def store_gate_record(directory: str | os.PathLike[str], document: Mapping[str, Any]) -> Path:
    """Writes the GateRecord document of a gate run into the gates directory and returns its path (Testing.md §10.2):
    a passed run (Result "Passed") as <TreeHash>-<gate>.json, removing <TreeHash>-<gate>.failed.json; a failed run as
    <TreeHash>-<gate>.failed.json, leaving a passed record of the tree untouched, so the record that a commit's Tests:
    trailer names is never replaced by a later failing run of its tree (a fresh worktree's baseline gate, a rerun after
    a toolchain update). ValueError for a document without a full TreeHash, a known Gate and Result Passed or
    Failed."""
    tree_hash, gate, result = document.get("TreeHash"), document.get("Gate"), document.get("Result")
    if not isinstance(tree_hash, str) or not isinstance(gate, str) or result not in GATE_RESULTS:
        raise ValueError("a GateRecord names its TreeHash and Gate and has Result Passed or Failed")
    folder = Path(directory)
    folder.mkdir(parents=True, exist_ok=True)
    passed = result == "Passed"
    path = folder / _gate_record_name(tree_hash, gate, failed=not passed)
    OnyxJSON.write_file(path, document)
    if passed:
        (folder / _gate_record_name(tree_hash, gate, failed=True)).unlink(missing_ok=True)
    return path


def is_record_id(record_id: str) -> bool:
    """True for a ReviewRecord id: a plain file name ending in ".json" (letters, digits, ".", "_" and "-")."""
    return _RECORD_ID_PATTERN.fullmatch(record_id) is not None and ".." not in record_id


def review_record_path(root: str | os.PathLike[str], record_id: str) -> Path:
    """<common>/onyx/reviews/<record_id>: a ReviewRecord's file name is its id, which 'Reviewed-by:' names."""
    if not is_record_id(record_id):
        raise ValueError(f"'{record_id}' is not a review record id")
    return records_dir(root, REVIEWS) / record_id


# ----------------------------------------------------------------------------------------------------------------------
# Commits, trees and patch-ids


def resolve_commit(root: str | os.PathLike[str], rev: str) -> str | None:
    """The full hash of the commit rev names, or None when it names none (an unborn HEAD, a missing branch, a tree):
    'git rev-parse --verify --quiet' exits 1 then. Any other failure, such as a repository that git refuses for its
    ownership ('detected dubious ownership', exit 128), raises GitError, so no caller mistakes an unusable git for an
    empty history."""
    args = ["rev-parse", "--verify", "--quiet", "--end-of-options", f"{rev}^{{commit}}"]
    completed = _run(args, root, None, None)
    if completed.returncode == 1:
        return None
    _raise_on_failure(args, completed)
    output = _decode(completed.stdout).strip()
    return output or None


def head_commit(root: str | os.PathLike[str]) -> str | None:
    """The commit HEAD names, or None before the first commit."""
    return resolve_commit(root, "HEAD")


def commit_tree(root: str | os.PathLike[str], rev: str) -> str:
    """The tree hash of the commit rev names ('git rev-parse <rev>^{tree}')."""
    return run_git(["rev-parse", "--verify", "--end-of-options", f"{rev}^{{tree}}"], root).strip()


def empty_tree(root: str | os.PathLike[str]) -> str:
    """The hash of the empty tree in the repository's object format, the base of a root commit's patch."""
    return run_git(["hash-object", "-t", "tree", "--stdin"], root, input=b"").strip()


def merge_base(root: str | os.PathLike[str], base: str) -> str | None:
    """The merge base of base and HEAD, or None while HEAD is unborn (the change is then the whole tree). GitError when
    base names no commit or the two histories share none."""
    base_commit = resolve_commit(root, base)
    if base_commit is None:
        raise GitError(f"'{base}' names no commit, so the change has no base")
    head = head_commit(root)
    if head is None:
        return None
    args = ["merge-base", base_commit, head]
    completed = _run(args, root, None, None)
    if completed.returncode == 1:
        raise GitError(f"'{base}' and HEAD have no common ancestor")
    _raise_on_failure(args, completed)
    output = _decode(completed.stdout).strip()
    if not output:
        raise GitError(f"'git merge-base' named no common ancestor of '{base}' and HEAD")
    return output


@contextlib.contextmanager
def _temporary_directory(root: str | os.PathLike[str], prefix: str) -> Iterator[Path]:
    """A new directory under <common>/onyx/tmp/ (inside the git directory, never committed), removed afterwards."""
    temporary_root = common_dir(root) / "onyx" / "tmp"
    temporary_root.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix=prefix, dir=temporary_root))
    try:
        yield directory
    finally:
        shutil.rmtree(directory, ignore_errors=True)


@contextlib.contextmanager
def _temporary_index(root: str | os.PathLike[str]) -> Iterator[dict[str, str | None]]:
    """Yields the environment override that points GIT_INDEX_FILE at a copy of the real index (the one GIT_INDEX_FILE
    already names inside a hook) under <common>/onyx/tmp/; the copy keeps the original's modification time, so git's
    racy-entry detection works as it would on the real index. The copy is removed afterwards."""
    real_index = Path(root) / run_git(["rev-parse", "--path-format=absolute", "--git-path", "index"], root).strip()
    with _temporary_directory(root, "index-") as directory:
        index = directory / "index"
        if real_index.is_file():
            shutil.copy2(real_index, index)
        yield {"GIT_INDEX_FILE": str(index)}


def _stage_working_tree(root: str | os.PathLike[str]) -> str:
    with _temporary_index(root) as index_environment:
        run_git(["add", "--all"], root, env=index_environment)
        return run_git(["write-tree"], root, env=index_environment).strip()


def working_tree_hash(root: str | os.PathLike[str]) -> str:
    """'git write-tree' of the working tree staged into a temporary index (a copy of the real index, then
    'git add -A'): the GateRecord's TreeHash. The real index is untouched; untracked files that are not ignored
    count."""
    return _stage_working_tree(root)


@dataclass(frozen=True)
class WorkingTreeState:
    """The staged working tree and its change: tree_hash as working_tree_hash(), patch_id the patch-id of the diff
    from base_commit (the merge base, None while HEAD is unborn: the empty tree) to that tree ("" for no change)."""

    tree_hash: str
    patch_id: str
    base_commit: str | None


def working_tree_state(root: str | os.PathLike[str], base: str = "main") -> WorkingTreeState:
    """Stages the working tree once into a temporary index and returns its tree hash and the patch-id of its change
    against the merge base of base and HEAD (the ReviewRecord's TreeHash and PatchId)."""
    require_git_version()
    base_commit = merge_base(root, base)
    tree_hash = _stage_working_tree(root)
    old_tree = commit_tree(root, base_commit) if base_commit else empty_tree(root)
    return WorkingTreeState(tree_hash, tree_patch_id(root, old_tree, tree_hash), base_commit)


def working_tree_patch_id(root: str | os.PathLike[str], base: str = "main") -> str:
    """The patch-id of the working tree staged into a temporary index against the merge base of base and HEAD; the
    empty string when nothing changed."""
    return working_tree_state(root, base).patch_id


def staged_tree_hash(root: str | os.PathLike[str]) -> str:
    """'git write-tree' of the real index (the one GIT_INDEX_FILE names inside a commit hook): the staged tree."""
    return run_git(["write-tree"], root).strip()


_AUTO_VARIABLE: Final = "ONYX_PATCH_DIFF_AUTO"
"""The variable whose value 'auto' the patch-id diff's '--config-env' options give each configured diff.<driver>.binary
key."""

_PATCH_DIFF_ENVIRONMENT: Final[Mapping[str, str | None]] = {
    "GIT_ATTR_NOSYSTEM": "1",
    "GIT_ATTR_SOURCE": None,
    "GIT_DIFF_OPTS": None,
    _AUTO_VARIABLE: "auto",
}
"""The patch-id diff reads no system attributes file, only its --attr-source names the attribute tree, no GIT_DIFF_OPTS
overrides its context, and _AUTO_VARIABLE holds the value of its '--config-env' options."""

_DRIVER_BINARY_KEYS: Final = r"^diff\..+\.binary$"
"""The configuration keys diff.<driver>.binary, as 'git config --get-regexp' matches them (driver names keep their
case, the section and the variable are lower case)."""


def _driver_binary_resets(root: str | os.PathLike[str]) -> list[str]:
    """'--config-env=<key>=ONYX_PATCH_DIFF_AUTO' for every diff.<driver>.binary key that a configuration of root sets
    (system, global, repository, worktree, include files, GIT_CONFIG_COUNT and '-c' alike), so that the patch-id diff,
    which gets _PATCH_DIFF_ENVIRONMENT, resets each to 'auto', git's default: the content decides whether a file is
    binary, as in a clone without that configuration. '--config-env' splits at its last '=', so a driver name that
    holds '=' (a .gitattributes value 'diff=a=b') stays whole, where '-c' would split at the first."""
    args = ["config", "--null", "--name-only", "--get-regexp", _DRIVER_BINARY_KEYS]
    completed = _run(args, root, _PATCH_DIFF_ENVIRONMENT, None)
    if completed.returncode == 1:  # 'git config --get-regexp' found no such key
        return []
    _raise_on_failure(args, completed)
    keys = sorted({key for key in _decode(completed.stdout).split("\0") if key})
    return [f"--config-env={key}={_AUTO_VARIABLE}" for key in keys]


def repository_attributes_problem(root: str | os.PathLike[str]) -> str | None:
    """Why $GIT_DIR/info/attributes (of the common directory, which every worktree shares) would change patch-ids, or
    None when it is missing or holds only blank and comment lines. git applies that file on top of the attributes of
    every tree, also under --attr-source, so a patch-id computed here would differ from the one any clone computes."""
    path = Path(run_git(["rev-parse", "--path-format=absolute", "--git-path", "info/attributes"], root).strip())
    try:
        text = path.read_bytes().decode("utf-8", errors="surrogateescape")
    except FileNotFoundError:
        return None
    except OSError as error:
        return f"{path} cannot be read ({error.strerror or error})"
    lines = [line.strip() for line in text.splitlines()]
    attribute_lines = [line for line in lines if line and not line.startswith("#")]
    if not attribute_lines:
        return None
    return (
        f"{path} holds the attribute line '{attribute_lines[0]}': git applies it to every diff, also under "
        "--attr-source, so the patch-ids of this checkout would differ from every clone's (Arch §17.3); move such "
        "lines into a committed .gitattributes or remove them"
    )


def tree_patch_id(root: str | os.PathLike[str], old: str, new: str) -> str:
    """'git patch-id --stable' of the diff from tree old to tree new with the fixed options of PATCH_DIFF_OPTIONS, the
    configuration of PATCH_DIFF_CONFIGURATION, every configured diff.<driver>.binary reset to 'auto', no GIT_DIFF_OPTS
    and the attributes of new alone (see the module documentation); the empty string when the trees are equal.
    GitError while $GIT_DIR/info/attributes holds an attribute line (repository_attributes_problem)."""
    require_git_version()
    problem = repository_attributes_problem(root)
    if problem is not None:
        raise GitError(f"no patch-id can be computed: {problem}")
    configuration = [option for key, value in PATCH_DIFF_CONFIGURATION for option in ("-c", f"{key}={value}")]
    diff_args = [
        *configuration,
        *_driver_binary_resets(root),
        f"--attr-source={new}",
        "diff",
        *PATCH_DIFF_OPTIONS,
        old,
        new,
        "--",
    ]
    # The diff goes through a file, never through memory: a vendoring change diffs thousands of files.
    with _temporary_directory(root, "patch-") as directory:
        diff_path = directory / "diff"
        with open(diff_path, "wb") as stream:
            _raise_on_failure(diff_args, _run(diff_args, root, _PATCH_DIFF_ENVIRONMENT, None, stdout=stream))
        if diff_path.stat().st_size == 0:
            return ""
        with open(diff_path, "rb") as stream:
            completed = _run(["patch-id", "--stable"], root, None, None, stdin=stream)
    _raise_on_failure(["patch-id", "--stable"], completed)
    fields = _decode(completed.stdout).split()
    if not fields:
        raise GitError(f"'git patch-id' found no patch in the diff from {old} to {new}")
    return fields[0]


def staged_patch_id(root: str | os.PathLike[str]) -> str:
    """The patch-id of the staged change: 'git diff --cached HEAD' (against the empty tree before the first commit)."""
    head = head_commit(root)
    old_tree = commit_tree(root, head) if head else empty_tree(root)
    return tree_patch_id(root, old_tree, staged_tree_hash(root))


def commit_patch_id(root: str | os.PathLike[str], rev: str) -> str:
    """The patch-id of a commit: its diff from its first parent (from the empty tree for a root commit), as
    'git show <commit> | git patch-id --stable' computes it with the fixed options."""
    fields = run_git(["rev-list", "--parents", "-n", "1", "--end-of-options", rev], root).split()
    if not fields:
        raise GitError(f"'{rev}' names no commit")
    old_tree = commit_tree(root, fields[1]) if len(fields) > 1 else empty_tree(root)
    return tree_patch_id(root, old_tree, commit_tree(root, fields[0]))


def _diff_names(root: str | os.PathLike[str], args: Sequence[str]) -> list[str]:
    """The names that 'git diff --name-only' lists for args, renames as a deletion and an addition, and every gitlink
    change ('--ignore-submodules=none': 'diff.ignoreSubmodules' or a submodule's 'ignore' setting would hide one)."""
    output = run_git(
        ["-c", "core.quotePath=true", "diff", "--name-only", "-z", "--no-renames", "--ignore-submodules=none", *args],
        root,
    )
    return [name for name in output.split("\0") if name]


def _filter_options(diff_filter: str | None) -> list[str]:
    return [f"--diff-filter={diff_filter}"] if diff_filter else []


def staged_files(root: str | os.PathLike[str], diff_filter: str | None = "ACMR") -> list[str]:
    """The files that 'git diff --cached --name-only --diff-filter=<diff_filter> HEAD' lists (every staged file
    before the first commit), repository-relative with "/" separators: what a lint's --staged option checks, reading
    each file from the working tree. Renames count as a deletion and an addition, and a gitlink change counts whatever
    the submodule configuration says; diff_filter None lists every change, deletions included."""
    head = head_commit(root)
    base = commit_tree(root, head) if head else empty_tree(root)
    return _diff_names(root, ["--cached", *_filter_options(diff_filter), base, "--"])


def changed_files(root: str | os.PathLike[str], base: str = "main", diff_filter: str | None = "ACMR") -> list[str]:
    """The files that differ between the merge base of base and HEAD and the working tree staged into a temporary
    index (untracked files that are not ignored count), filtered by diff_filter (None: every change): what a lint's
    --changed [--base REF] option checks. Renames count as a deletion and an addition, and every gitlink change
    between the two trees counts whatever the submodule configuration says (an embedded repository included, which
    'git add -A' stages as a gitlink); a gitlink whose submodule's repository moved to another commit counts as
    'git add -A' stages it, which under a .gitmodules 'ignore = all' (git 2.56) is only once 'git add --force' has
    staged it (see the module documentation)."""
    base_commit = merge_base(root, base)
    old_tree = commit_tree(root, base_commit) if base_commit else empty_tree(root)
    return _diff_names(root, [*_filter_options(diff_filter), old_tree, _stage_working_tree(root), "--"])


# ----------------------------------------------------------------------------------------------------------------------
# Commit messages and trailers


@dataclass(frozen=True)
class CommitEntry:
    """One commit of commit_log(): its hash, its parents' hashes and its message."""

    commit: str
    parents: tuple[str, ...]
    message: str


def commit_message(root: str | os.PathLike[str], rev: str) -> str:
    """The message of the commit rev names (subject and body), re-encoded as UTF-8."""
    commit = resolve_commit(root, rev)
    if commit is None:
        raise GitError(f"'{rev}' names no commit")
    return run_git(["log", "-1", "--no-show-signature", "--format=%B", commit], root)


def commit_log(root: str | os.PathLike[str], rev: str, *, exclude: Sequence[str] = ()) -> list[CommitEntry]:
    """Every commit reachable from rev and from none of exclude, oldest first in topological order."""
    commit = resolve_commit(root, rev)
    if commit is None:
        raise GitError(f"'{rev}' names no commit")
    excluded: list[str] = []
    for name in exclude:
        excluded_commit = resolve_commit(root, name)
        if excluded_commit is None:
            raise GitError(f"'{name}' names no commit")
        excluded.append(f"^{excluded_commit}")
    output = run_git(
        ["log", "-z", "--no-show-signature", "--topo-order", "--reverse", "--format=%H%x00%P%x00%B", commit, *excluded],
        root,
    )
    fields = output.split("\0")
    if fields and fields[-1] == "":
        fields.pop()
    if len(fields) % 3 != 0:
        raise GitError(f"cannot parse the log of '{rev}'")
    return [
        CommitEntry(fields[index].strip(), tuple(fields[index + 1].split()), fields[index + 2])
        for index in range(0, len(fields), 3)
    ]


def message_paragraphs(message: str) -> list[list[str]]:
    """The paragraphs of a message: runs of non-blank lines, each line without trailing whitespace."""
    paragraphs: list[list[str]] = []
    current: list[str] = []
    for raw_line in message.split("\n"):
        line = raw_line.rstrip()
        if line:
            current.append(line)
        elif current:
            paragraphs.append(current)
            current = []
    if current:
        paragraphs.append(current)
    return paragraphs


def trailer_block(message: str) -> list[tuple[str, str]] | None:
    """The trailers of a message as (key, value) pairs in order, or None when it has no trailer block: the last
    paragraph, which must not be the first, made only of "Key: value" lines (Key of letters, digits and "-") and of
    continuation lines starting with a space or tab, which extend the previous value."""
    paragraphs = message_paragraphs(message)
    if len(paragraphs) < 2:
        return None
    trailers: list[list[str]] = []
    for line in paragraphs[-1]:
        if line[0] in " \t":
            if not trailers:
                return None
            trailers[-1][1] = f"{trailers[-1][1]} {line.strip()}".strip()
            continue
        match = _TRAILER_PATTERN.fullmatch(line)
        if match is None:
            return None
        trailers.append([match["key"], match["value"].strip()])
    return [(key, value) for key, value in trailers]


def parse_trailers(message: str) -> dict[str, list[str]]:
    """The trailers of a message: each key as written, with its values in order; {} without a trailer block."""
    trailers: dict[str, list[str]] = {}
    for key, value in trailer_block(message) or []:
        trailers.setdefault(key, []).append(value)
    return trailers


def commit_trailers(root: str | os.PathLike[str], rev: str) -> dict[str, list[str]]:
    """parse_trailers() of the commit rev names."""
    return parse_trailers(commit_message(root, rev))


def merged_work_packages(root: str | os.PathLike[str], ref: str = "main") -> set[str]:
    """Every 'Work-Package:' trailer value on the history of ref (the empty set when ref names no commit); GitError
    when git fails, as resolve_commit() and commit_log() raise it."""
    if resolve_commit(root, ref) is None:
        return set()
    return {value for entry in commit_log(root, ref) for value in parse_trailers(entry.message).get("Work-Package", [])}


# ----------------------------------------------------------------------------------------------------------------------
# Work-package values (Arch D76) and the worktree's WorkPackage document


def _work_package_match(value: str) -> re.Match[str]:
    match = WORK_PACKAGE_PATTERN.fullmatch(value)
    if match is None:
        raise ValueError(f"'{value}' is not a Work-Package value (N.k, N.amend-<k>, N.gate or env-<YYYY-MM-DD>)")
    if match["year"] is not None:
        try:
            datetime.date(int(match["year"]), int(match["month"]), int(match["day"]))
        except ValueError:
            raise ValueError(f"'{value}' names no calendar date") from None
    return match


def is_work_package(value: str) -> bool:
    """True when value follows the grammar of Arch D76 (an env- value with a real calendar date)."""
    try:
        _work_package_match(value)
    except ValueError:
        return False
    return True


def work_package_kind(value: str) -> str:
    """"wp" (N.k), "amend" (N.amend-<k>), "gate" (N.gate) or "env" (env-<YYYY-MM-DD>); ValueError otherwise."""
    match = _work_package_match(value)
    if match["year"] is not None:
        return "env"
    if match["gate"] is not None:
        return "gate"
    if match["amendment"] is not None:
        return "amend"
    return "wp"


def phase_of(value: str) -> int | None:
    """The phase N of an N.k, N.amend-<k> or N.gate value; None for an env- value, whose 'Phase:' is the current
    phase; ValueError for anything else."""
    match = _work_package_match(value)
    return int(match["phase"]) if match["phase"] is not None else None


def _translate_glob(text: str, allow_braces: bool) -> str:
    parts: list[str] = []
    index = 0
    while index < len(text):
        character = text[index]
        if text.startswith("**", index):
            end = index + 2
            if not allow_braces or (index and text[index - 1] != "/") or (end < len(text) and text[end] != "/"):
                raise ValueError("'**' must be a whole path segment, outside braces")
            if end == len(text):
                parts.append(".+")
                index = end
            else:
                parts.append("(?:[^/]+/)*")
                index = end + 1
        elif character == "*":
            parts.append("[^/]*")
            index += 1
        elif character == "?":
            parts.append("[^/]")
            index += 1
        elif character == "{":
            close = text.find("}", index)
            if not allow_braces or close < 0:
                raise ValueError("braces must be balanced and not nested")
            alternatives = text[index + 1 : close].split(",")
            if len(alternatives) < 2 or any(not alternative or "/" in alternative for alternative in alternatives):
                raise ValueError("'{a,b}' needs two or more non-empty alternatives within one path segment")
            parts.append("(?:" + "|".join(_translate_glob(alternative, False) for alternative in alternatives) + ")")
            index = close + 1
        elif character in "}[]!":
            raise ValueError(f"'{character}' is not allowed here")
        else:
            parts.append(re.escape(character))
            index += 1
    return "".join(parts)


def compile_glob(glob: str) -> re.Pattern[str]:
    """The regular expression (for fullmatch) of a repository-relative owned glob without its '!' prefix: '*' and '?'
    match within one path segment, a '**' segment matches any number of segments and '{a,b}' either alternative
    (Roadmap §0). ValueError for a malformed glob."""
    if not glob or glob.startswith("/") or "\\" in glob or glob.endswith("/"):
        raise ValueError("a glob is a non-empty repository-relative path with '/' separators")
    if any(segment in ("", ".", "..") for segment in glob.split("/")):
        raise ValueError("a glob has no empty, '.' or '..' segment")
    return re.compile(_translate_glob(glob, True))


def is_repository_path(path: str) -> bool:
    """True for a repository-relative file path with '/' separators and without glob characters."""
    return (
        bool(path)
        and not path.startswith("/")
        and "\\" not in path
        and not (GLOB_CHARACTERS & set(path))
        and all(part not in ("", ".", "..") for part in path.split("/"))
    )


@dataclass(frozen=True)
class WorkPackageDocument:
    """OnyxWorkPackage.json (Type WorkPackage), which 'NewWorkPackage.py create' stores in the worktree's own git
    directory: the N.k value, the slug and branch, the owned globs ("!" excludes), the frozen header paths, whether the
    work package owns the target CMakeLists.txt files (WP 2.1 only) and the preset it configured. from_json() checks
    every field as create writes it (the slug, the branch wp/<N.k>-<slug>, the preset name, globs that compile with at
    least one positive glob, frozen paths that are no globs), because the document lives outside the tree, where any
    process could have changed it."""

    work_package: str
    slug: str
    branch: str
    owned_globs: tuple[str, ...]
    frozen_headers: tuple[str, ...]
    owns_target_cmake: bool
    preset: str

    def to_json(self) -> dict[str, Any]:
        return {
            "Branch": self.branch,
            "FormatVersion": WORK_PACKAGE_FORMAT_VERSION,
            "FrozenHeaders": list(self.frozen_headers),
            "OwnedGlobs": list(self.owned_globs),
            "OwnsTargetCMake": self.owns_target_cmake,
            "Preset": self.preset,
            "Slug": self.slug,
            "Type": WORK_PACKAGE_TYPE,
            "WorkPackage": self.work_package,
        }

    @classmethod
    def from_json(cls, value: Any, source: str) -> "WorkPackageDocument":
        reader = OnyxJSON.ObjectReader(value, "WorkPackage", source=source)
        if reader.get("Type", str) != WORK_PACKAGE_TYPE:
            raise reader.error(f"Type must be '{WORK_PACKAGE_TYPE}'", "Type")
        if reader.get("FormatVersion", int) != WORK_PACKAGE_FORMAT_VERSION:
            raise reader.error(f"FormatVersion must be {WORK_PACKAGE_FORMAT_VERSION}", "FormatVersion")
        work_package = reader.get("WorkPackage", str)
        if not is_work_package(work_package) or work_package_kind(work_package) != "wp":
            raise reader.error(f"WorkPackage must be an N.k value, not '{work_package}'", "WorkPackage")
        slug = reader.get("Slug", str)
        if SLUG_PATTERN.fullmatch(slug) is None:
            raise reader.error(f"Slug must be lower-case words joined by '-', not '{slug}'", "Slug")
        branch = reader.get("Branch", str)
        if branch != f"wp/{work_package}-{slug}":
            raise reader.error(f"Branch must be 'wp/{work_package}-{slug}', not '{branch}'", "Branch")
        preset = reader.get("Preset", str)
        if PRESET_PATTERN.fullmatch(preset) is None:
            raise reader.error(f"Preset must be a preset name, not '{preset}'", "Preset")
        lists: dict[str, tuple[str, ...]] = {}
        for key in ("OwnedGlobs", "FrozenHeaders"):
            items = reader.get(key, list)
            for index, item in enumerate(items):
                if not isinstance(item, str) or not item:
                    raise reader.error(f"{key} holds non-empty strings only", key, index)
            lists[key] = tuple(items)
        for index, glob in enumerate(lists["OwnedGlobs"]):
            try:
                compile_glob(glob.removeprefix("!"))
            except ValueError as error:
                raise reader.error(f"OwnedGlobs holds the malformed glob '{glob}': {error}", "OwnedGlobs",
                                   index) from None
        if all(glob.startswith("!") for glob in lists["OwnedGlobs"]):
            raise reader.error("OwnedGlobs needs at least one glob that is not an exclusion", "OwnedGlobs")
        for index, header in enumerate(lists["FrozenHeaders"]):
            if not is_repository_path(header):
                raise reader.error(f"FrozenHeaders holds '{header}', which is no repository-relative path",
                                   "FrozenHeaders", index)
        document = cls(
            work_package=work_package,
            slug=slug,
            branch=branch,
            owned_globs=lists["OwnedGlobs"],
            frozen_headers=lists["FrozenHeaders"],
            owns_target_cmake=reader.get("OwnsTargetCMake", bool),
            preset=preset,
        )
        reader.finish()
        return document


def work_package_document_path(root: str | os.PathLike[str]) -> Path:
    """<git dir of the worktree at root>/OnyxWorkPackage.json (never committed, never shared with other worktrees)."""
    return git_dir(root) / WORK_PACKAGE_FILE_NAME


def read_work_package_document(root: str | os.PathLike[str]) -> WorkPackageDocument | None:
    """The WorkPackage document of the worktree at root, or None outside a worktree made by NewWorkPackage.py; an
    unreadable or invalid document raises OnyxJSON.JSONError."""
    path = work_package_document_path(root)
    if not path.is_file():
        return None
    return WorkPackageDocument.from_json(OnyxJSON.read_file(path), os.fspath(path))


def current_work_package(root: str | os.PathLike[str]) -> str | None:
    """The N.k value of the work package whose worktree root is, or None outside such a worktree."""
    document = read_work_package_document(root)
    return document.work_package if document else None


# ----------------------------------------------------------------------------------------------------------------------
# Self-test support shared by the scripts of the commit gate


def scratch_parent(environment: Mapping[str, str] | None = None) -> Path:
    """Where a --self-test makes its scratch directory: TMPDIR when it names an existing directory inside the
    repository (CTest sets <build>/TestOutput/Tmp, Design/Testing.md §2.3), else build/Tmp/ (created), so a self-test
    never writes outside the repository whatever TMPDIR the caller exported."""
    configured = (os.environ if environment is None else environment).get("TMPDIR", "")
    lexical = Path(os.path.normpath(configured)) if configured else None
    if lexical is not None and lexical.is_absolute() and lexical.is_relative_to(_REPOSITORY_ROOT) and lexical.is_dir():
        resolved = lexical.resolve()
        if resolved.is_relative_to(_REPOSITORY_ROOT.resolve()):
            return resolved
    fallback = _REPOSITORY_ROOT / "build" / "Tmp"
    fallback.mkdir(parents=True, exist_ok=True)
    return fallback


def remove_tree(path: str | os.PathLike[str]) -> None:
    """Removes a directory tree, including git's read-only object files; a missing path is no error."""

    def make_writable(function: Callable[..., Any], failed: str, error: BaseException) -> None:
        if isinstance(error, FileNotFoundError):
            return
        os.chmod(failed, stat.S_IWRITE | stat.S_IREAD | stat.S_IEXEC)
        function(failed)

    if os.path.lexists(path):
        shutil.rmtree(path, onexc=make_writable)


def isolated_git_environment(home: str | os.PathLike[str]) -> dict[str, str | None]:
    """Environment overrides for the temporary repositories of a self-test: every inherited GIT_* variable removed,
    no global or system configuration (GIT_CONFIG_GLOBAL is the null device, GIT_CONFIG_NOSYSTEM=1) and no system
    attributes file (GIT_ATTR_NOSYSTEM=1), HOME and XDG_CONFIG_HOME in home (so no user ignore or attributes file is
    read either), the Onyx Self-Test identity with a fixed date, init.defaultBranch=main, commit.gpgsign=false and
    maintenance.auto=false as GIT_CONFIG_COUNT entries, which every git process inherits (also inside hooks), and
    PYTHONDONTWRITEBYTECODE=1.

    maintenance.auto=false: after a commit, a merge, a fetch and other commands that write to a repository, git starts
    'git maintenance run --auto', which git 2.56 detaches (maintenance.autoDetach defaults to true): it still runs
    after the command returned and holds objects/maintenance.lock for a moment, so a copy or a local clone of the
    repository made meanwhile fails when that file vanishes under it. git drops GIT_CONFIG_COUNT and every '-c' for
    the receive-pack of a push to a local repository, so a self-test that pushes to one sets receive.autogc=false in
    it."""
    overrides: dict[str, str | None] = {key: None for key in os.environ if key.startswith("GIT_")}
    for index, (key, value) in enumerate(_SELF_TEST_CONFIGURATION):
        overrides[f"GIT_CONFIG_KEY_{index}"] = key
        overrides[f"GIT_CONFIG_VALUE_{index}"] = value
    overrides.update(
        {
            "GIT_CONFIG_GLOBAL": os.devnull,
            "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_ATTR_NOSYSTEM": "1",
            "GIT_CONFIG_COUNT": str(len(_SELF_TEST_CONFIGURATION)),
            "GIT_AUTHOR_NAME": "Onyx Self-Test",
            "GIT_COMMITTER_NAME": "Onyx Self-Test",
            "GIT_AUTHOR_EMAIL": "self-test@onyx.invalid",
            "GIT_COMMITTER_EMAIL": "self-test@onyx.invalid",
            "GIT_AUTHOR_DATE": _SELF_TEST_DATE,
            "GIT_COMMITTER_DATE": _SELF_TEST_DATE,
            "HOME": os.fspath(home),
            "XDG_CONFIG_HOME": os.path.join(os.fspath(home), ".config"),
            "PYTHONDONTWRITEBYTECODE": "1",
        }
    )
    return overrides


@contextlib.contextmanager
def applied_environment(overrides: Mapping[str, str | None]) -> Iterator[None]:
    """Applies environment overrides to os.environ (None removes) for the duration of the block, then restores it, so
    every git process a self-test starts, directly or through a hook, sees them."""
    saved = dict(os.environ)
    try:
        for key, value in overrides.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        yield
    finally:
        os.environ.clear()
        os.environ.update(saved)


# ----------------------------------------------------------------------------------------------------------------------
# Self-test


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


def _expect_raises(action: Callable[[], object], kind: type[BaseException], fragment: str) -> BaseException:
    try:
        action()
    except kind as error:
        if fragment not in str(error):
            raise _CaseFailure(f"expected '{fragment}' in the {kind.__name__}, got '{error}'") from None
        return error
    raise _CaseFailure(f"expected a {kind.__name__} containing '{fragment}'")


class _Sandbox:
    """Temporary repositories of the self-test; os.environ carries isolated_git_environment() meanwhile."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.counter = 0

    def git(self, cwd: Path, *args: str, input: str | bytes | None = None, check: bool = True) -> str:
        return run_git([*SELF_TEST_GIT_OPTIONS, *args], cwd, input=input, check=check)

    def repository(self, name: str) -> Path:
        self.counter += 1
        path = self.scratch / f"{self.counter:02d}-{name}"
        path.mkdir()
        self.git(path, "init", "--quiet")
        return path

    def write(self, repository: Path, relative: str, content: str | bytes) -> None:
        path = repository / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            path.write_bytes(content)
        else:
            path.write_bytes(content.encode("utf-8"))

    def commit_staged(self, repository: Path, message: str) -> str:
        self.git(repository, "commit", "--quiet", "--no-verify", "-m", message)
        return self.git(repository, "rev-parse", "HEAD").strip()

    def commit_all(self, repository: Path, message: str) -> str:
        self.git(repository, "add", "--all")
        return self.commit_staged(repository, message)


def _case_run_git(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("RunGit")
    _expect("git version" in run_git(["--version"], repository), "run_git returns the standard output")
    _expect_equal(
        run_git(["hash-object", "--stdin"], repository, input="hello\n").strip(),
        "ce013625030ba8dba906f756967f9e9ca394464a",
        "input reaches git's standard input",
    )
    error = _expect_raises(
        lambda: run_git(["rev-parse", "--verify", "no-such-branch"], repository), GitError, "failed with exit code"
    )
    _expect(isinstance(error, GitError) and error.returncode not in (None, 0), "GitError carries the exit code")
    _expect_equal(run_git(["rev-parse", "--verify", "no-such-branch"], repository, check=False), "", "check=False")
    _expect_raises(lambda: run_git(["status"], repository / "Missing"), GitError, "is not a directory")
    os.environ["ONYX_SELF_TEST_PROBE"] = "kept"
    os.environ[CI_TOKEN_VARIABLE] = "self-test-token"
    try:
        merged = _merged_environment({"ONYX_SELF_TEST_PROBE": None, "ONYX_SELF_TEST_ADDED": "1"})
        _expect("ONYX_SELF_TEST_PROBE" not in merged, "a None override removes the variable")
        _expect_equal(merged.get("ONYX_SELF_TEST_ADDED"), "1", "an override adds the variable")
        _expect_equal(merged.get("LC_ALL"), "C", "git's messages are untranslated")
        _expect_equal(merged.get("GIT_NO_REPLACE_OBJECTS"), "1", "git reads every object as stored")
        _expect(CI_TOKEN_VARIABLE not in merged, "no git process receives ONYX_CI_TOKEN")
        _expect("self-test-token" not in run_git(["var", "-l"], repository), "git's view of its environment")
    finally:
        del os.environ["ONYX_SELF_TEST_PROBE"]
        del os.environ[CI_TOKEN_VARIABLE]
    require_git_version()  # The git on PATH meets Tools.Git.Minimum of Scripts/ToolVersions.json.


def _case_git_minimum(sandbox: _Sandbox) -> None:
    """The git minimum comes from Scripts/ToolVersions.json alone: read strictly, compared component by component."""
    minimum = minimum_git_version()
    _expect(len(minimum) in (2, 3), f"the repository's Tools.Git.Minimum is a version: {minimum!r}")

    def root_with(name: str, document: object | None) -> Path:
        sandbox.counter += 1
        root = sandbox.scratch / f"{sandbox.counter:02d}-{name}"
        (root / "Scripts").mkdir(parents=True)
        if document is not None:
            OnyxJSON.write_file(root / TOOL_VERSIONS_PATH, document)
        return root

    def tool_versions(**git: object) -> dict[str, object]:
        return {"FormatVersion": 1, "Tools": {"CMake": {"Minimum": "3.28"}, "Git": git}, "Type": "ToolVersions"}

    _expect_equal(minimum_git_version(root_with("Pair", tool_versions(Minimum="2.41"))), (2, 41), "Minimum 2.41")
    _expect_equal(minimum_git_version(root_with("Triple", tool_versions(Minimum="3.1.4"))), (3, 1, 4), "Minimum 3.1.4")
    for name, document, fragment in (
        ("Missing", None, "does not exist"),
        ("NoGit", {"FormatVersion": 1, "Tools": {}, "Type": "ToolVersions"}, "Tools needs 'Git'"),
        ("NoMinimum", tool_versions(Version="2.41"), "Tools.Git needs 'Minimum'"),
        ("NotVersion", tool_versions(Minimum="two"), "'two' is not a version"),
        ("Number", tool_versions(Minimum=2.41), "must be a string"),
        ("OtherType", tool_versions(Minimum="2.41") | {"Type": "TestLabels"}, "not 'ToolVersions'"),
        ("NewerFormat", tool_versions(Minimum="2.41") | {"FormatVersion": 2}, "FormatVersion 2 is not supported"),
    ):
        root = root_with(name, document)
        _expect_raises(lambda: minimum_git_version(root), GitError, fragment)
    version = git_version()
    require_git_version(version[:2])
    require_git_version(version)
    newer = (version[0], version[1], version[2] + 1)
    error = _expect_raises(lambda: require_git_version(newer), GitError, f"git {_version_text(newer)} or newer")
    _expect(f"found {_version_text(version)}" in str(error), f"the refusal names the git found: {error}")
    _expect("Tools.Git.Minimum" in str(error), f"the refusal names where the minimum comes from: {error}")
    _expect_raises(lambda: require_git_version((version[0] + 1, 0)), GitError, "or newer is required")


def _case_locations(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("Locations")
    sandbox.write(repository, "Sub/File.txt", "one\n")
    sandbox.commit_all(repository, "Base")
    _expect_equal(repository_root(repository / "Sub"), repository.resolve(), "repository_root from a subdirectory")
    _expect_equal(git_dir(repository), (repository / ".git").resolve(), "git_dir of the main checkout")
    _expect_equal(common_dir(repository), (repository / ".git").resolve(), "common_dir of the main checkout")
    linked = sandbox.scratch / f"{repository.name}-Linked"
    sandbox.git(repository, "worktree", "add", "--quiet", "-b", "side", str(linked))
    _expect_equal(repository_root(linked), linked.resolve(), "repository_root of a linked worktree")
    _expect_equal(common_dir(linked), (repository / ".git").resolve(), "a linked worktree shares the common directory")
    _expect_equal(git_dir(linked).parent, (repository / ".git" / "worktrees").resolve(), "a linked worktree's git dir")
    _expect_equal(main_worktree_root(linked), repository.resolve(), "main_worktree_root from a linked worktree")
    gates = records_dir(linked, GATES)
    _expect_equal(gates, (repository / ".git" / "onyx" / "gates").resolve(), "records_dir under the common dir")
    _expect(gates.is_dir() and records_dir(repository, REVIEWS).is_dir(), "records_dir creates the directory")
    _expect_raises(lambda: records_dir(repository, "notes"), ValueError, "unknown record kind")
    tree = commit_tree(repository, "HEAD")
    _expect_equal(gate_record_path(repository, tree, "wp").name, f"{tree}-wp.json", "the GateRecord file name")
    _expect_raises(lambda: gate_record_path(repository, tree, "nightly"), ValueError, "unknown gate")
    _expect_raises(lambda: review_record_path(repository, "../escape.json"), ValueError, "not a review record id")
    _expect_equal(review_record_path(repository, "2.1-approve-0a.json").parent, gates.parent / REVIEWS, "reviews dir")


def _case_working_tree_hash(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("TreeHash")
    sandbox.write(repository, ".gitignore", "Ignored/\n")
    sandbox.write(repository, "Kept.txt", "kept\n")
    sandbox.write(repository, "Changed.txt", "before\n")
    sandbox.write(repository, "Deleted.txt", "deleted\n")
    sandbox.commit_all(repository, "Base")
    sandbox.write(repository, "Changed.txt", "after\n")
    sandbox.write(repository, "Staged.txt", "staged\n")
    sandbox.git(repository, "add", "Staged.txt")
    sandbox.write(repository, "Untracked.txt", "untracked\n")
    sandbox.write(repository, "Ignored/Output.txt", "ignored\n")
    (repository / "Deleted.txt").unlink()
    index = repository / ".git" / "index"
    index_before = index.read_bytes()
    status_before = sandbox.git(repository, "status", "--porcelain")
    tree = working_tree_hash(repository)
    _expect_equal(index.read_bytes(), index_before, "the real index bytes")
    _expect_equal(sandbox.git(repository, "status", "--porcelain"), status_before, "git status")
    temporary = repository / ".git" / "onyx" / "tmp"
    _expect(not temporary.exists() or not any(temporary.iterdir()), "no temporary index is left behind")
    names = sandbox.git(repository, "ls-tree", "-r", "--name-only", tree).split()
    _expect_equal(sorted(names), [".gitignore", "Changed.txt", "Kept.txt", "Staged.txt", "Untracked.txt"], "tree")
    sandbox.git(repository, "add", "--all")
    _expect_equal(tree, sandbox.git(repository, "write-tree").strip(), "the tree 'git add -A' would stage")


def _case_patch_ids(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("PatchId")
    lines = "".join(f"line {number}\n" for number in range(1, 41))
    sandbox.write(repository, "Lines.txt", lines)
    sandbox.write(repository, "Other.txt", "other\n")
    branch_point = sandbox.commit_all(repository, "Base")
    sandbox.git(repository, "switch", "--quiet", "-c", "wp/2.1-probe")
    sandbox.write(repository, "Lines.txt", lines.replace("line 20\n", "x\n"))
    sandbox.write(repository, "New.txt", "new file\n")
    state = working_tree_state(repository, "main")
    _expect(state.patch_id != "" and state.base_commit == branch_point, "a change has a patch-id against the base")
    _expect_equal(working_tree_patch_id(repository, "main"), state.patch_id, "working_tree_patch_id")
    main_checkout = sandbox.scratch / f"{repository.name}-Main"
    sandbox.git(repository, "worktree", "add", "--quiet", str(main_checkout), "main")
    sandbox.write(main_checkout, "Other.txt", "other, changed on main\n")
    sandbox.commit_all(main_checkout, "Main moves on")
    _expect_equal(working_tree_state(repository, "main").base_commit, branch_point, "the merge base stays the base")
    _expect_equal(working_tree_patch_id(repository, "main"), state.patch_id, "the patch-id against the merge base")
    commit = sandbox.commit_all(repository, "Change")
    _expect_equal(commit_patch_id(repository, commit), state.patch_id, "the commit's patch-id equals the review's")
    _expect_equal(working_tree_patch_id(repository, "HEAD"), "", "a clean tree has no patch-id")
    plain = run_git(["patch-id", "--stable"], repository, input=run_git_bytes(["show", commit], repository)).split()
    _expect_equal(plain[0], state.patch_id, "'git show | git patch-id --stable' for a text change")
    _expect_raises(lambda: working_tree_state(repository, "no-such-base"), GitError, "names no commit")
    root_commit = sandbox.git(repository, "rev-list", "--max-parents=0", "HEAD").strip()
    root_diff = run_git_bytes(["show", root_commit], repository)
    expected_root = run_git(["patch-id", "--stable"], repository, input=root_diff).split()[0]
    _expect_equal(commit_patch_id(repository, root_commit), expected_root, "a root commit against the empty tree")
    temporary = common_dir(repository) / "onyx" / "tmp"
    _expect(not any(temporary.iterdir()), "no temporary index or diff is left under <common>/onyx/tmp/")


def _case_staged(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("Staged")
    sandbox.write(repository, "File.txt", "one\n")
    _expect_equal(staged_files(repository), [], "nothing staged before the first commit")
    sandbox.git(repository, "add", "File.txt")
    _expect_equal(staged_files(repository), ["File.txt"], "every staged file before the first commit")
    empty = staged_patch_id(repository)
    _expect(empty != "", "the first commit's staged patch-id against the empty tree")
    sandbox.commit_all(repository, "Base")
    sandbox.write(repository, "File.txt", "two\n")
    sandbox.write(repository, "Added.txt", "added\n")
    sandbox.git(repository, "add", "--all")
    sandbox.write(repository, "Unstaged.txt", "not staged\n")
    _expect_equal(staged_tree_hash(repository), sandbox.git(repository, "write-tree").strip(), "staged_tree_hash")
    _expect_equal(sorted(staged_files(repository)), ["Added.txt", "File.txt"], "staged_files lists ACMR changes")
    staged = staged_patch_id(repository)
    other_index = repository / ".git" / "other-index"
    sandbox.git(repository, "read-tree", f"--index-output={other_index}", "HEAD")
    with applied_environment({"GIT_INDEX_FILE": str(other_index)}):
        _expect_equal(staged_tree_hash(repository), commit_tree(repository, "HEAD"), "GIT_INDEX_FILE names the index")
        _expect_equal(staged_patch_id(repository), "", "an index equal to HEAD has no patch")
    commit = sandbox.commit_staged(repository, "Second")
    _expect_equal(commit_patch_id(repository, commit), staged, "staged_patch_id equals the commit's patch-id")
    (repository / "File.txt").unlink()
    sandbox.git(repository, "add", "--all")
    _expect_equal(staged_files(repository), ["Unstaged.txt"], "a staged deletion is not listed by ACMR")
    _expect_equal(sorted(staged_files(repository, "D")), ["File.txt"], "a staged deletion with filter D")
    _expect_equal(sorted(staged_files(repository, None)), ["File.txt", "Unstaged.txt"], "every staged change")


def _case_changed_files(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("Changed")
    sandbox.write(repository, ".gitignore", "build/\n")
    sandbox.write(repository, "Kept.txt", "kept\n")
    sandbox.write(repository, "Removed.txt", "removed\n")
    sandbox.commit_all(repository, "Base")
    sandbox.git(repository, "switch", "--quiet", "-c", "wp/2.2-probe")
    sandbox.write(repository, "Kept.txt", "changed\n")
    sandbox.write(repository, "New/Untracked.txt", "untracked\n")
    sandbox.write(repository, "build/Output.txt", "ignored\n")
    (repository / "Removed.txt").unlink()
    _expect_equal(sorted(changed_files(repository)), ["Kept.txt", "New/Untracked.txt"], "changed_files (ACMR)")
    _expect_equal(changed_files(repository, "main", "D"), ["Removed.txt"], "changed_files with filter D")
    _expect_equal(
        sorted(changed_files(repository, "main", None)), ["Kept.txt", "New/Untracked.txt", "Removed.txt"], "no filter"
    )
    real_index = sandbox.git(repository, "diff", "--cached", "--name-only", "--ignore-submodules=none")
    _expect_equal(real_index, "", "the real index stays empty")


def _tree_after_add_all(sandbox: _Sandbox, repository: Path) -> str:
    """'git write-tree' after a plain 'git add --all' into a copy of the real index, made without the helpers."""
    index = Path(sandbox.git(repository, "rev-parse", "--path-format=absolute", "--git-path", "index").strip())
    copy = sandbox.scratch / "AddAllIndex"
    shutil.copy2(index, copy)
    try:
        environment = {"GIT_INDEX_FILE": os.fspath(copy)}
        run_git([*SELF_TEST_GIT_OPTIONS, "add", "--all"], repository, env=environment)
        return run_git([*SELF_TEST_GIT_OPTIONS, "write-tree"], repository, env=environment).strip()
    finally:
        copy.unlink(missing_ok=True)


def _case_gitlink_names(sandbox: _Sandbox) -> None:
    """staged_files and changed_files list a gitlink change that a submodule setting hides from a plain name diff:
    diff.ignoreSubmodules=all in the repository's configuration, or 'ignore = all' in the submodule's .gitmodules
    entry. Once Lib is committed at the merge base and its repository moves to another commit, the staged working tree
    is exactly what 'git add --all' stages, so changed_files lists the move as that does (git 2.56's leaves the gitlink
    at its staged commit under the .gitmodules entry), and both lists hold it once 'git add --force' has staged it."""
    for setting in ("diff.ignoreSubmodules=all", "ignore = all in .gitmodules"):
        repository = sandbox.repository("Gitlinks")
        sandbox.write(repository, "File.txt", "one\n")
        sandbox.commit_all(repository, "Base")
        sandbox.git(repository, "switch", "--quiet", "-c", "wp/2.2-probe")
        expected = ["Lib"]
        if setting.startswith("diff."):
            sandbox.git(repository, "config", "diff.ignoreSubmodules", "all")
        else:
            entry = '[submodule "Lib"]\n\tpath = Lib\n\turl = ../Lib\n\tignore = all\n'
            sandbox.write(repository, ".gitmodules", entry)
            sandbox.git(repository, "add", ".gitmodules")
            expected = [".gitmodules", "Lib"]
        # Lib is an embedded repository with a commit, which 'git add' stages as a gitlink.
        library = repository / "Lib"
        library.mkdir()
        sandbox.git(library, "init", "--quiet")
        sandbox.write(library, "Inner.txt", "inner\n")
        sandbox.commit_all(library, "Inner")
        _expect_equal(sorted(changed_files(repository)), expected, f"changed_files, Lib untracked, under {setting}")
        sandbox.git(repository, "-c", "advice.addEmbeddedRepo=false", "add", "Lib")
        hidden = sandbox.git(repository, "diff", "--cached", "--name-only", "HEAD", "--", "Lib")
        _expect_equal(hidden, "", f"{setting} hides the staged gitlink from 'git diff --cached --name-only'")
        _expect_equal(sorted(staged_files(repository)), expected, f"staged_files under {setting}")
        _expect_equal(sorted(changed_files(repository)), expected, f"changed_files, Lib staged, under {setting}")
        sandbox.commit_staged(repository, "Lib")
        sandbox.git(repository, "branch", "--force", "main", "HEAD")
        sandbox.write(library, "Inner.txt", "moved\n")
        moved = sandbox.commit_all(library, "Moved")
        added_tree = _tree_after_add_all(sandbox, repository)
        _expect_equal(working_tree_hash(repository), added_tree, f"the staged working tree, Lib moved, under {setting}")
        added = sandbox.git(repository, "ls-tree", "--object-only", added_tree, "--", "Lib").strip()
        if setting.startswith("diff."):
            _expect_equal(added, moved, "'git add --all' stages the moved gitlink under diff.ignoreSubmodules=all")
        listed = ["Lib"] if added == moved else []
        _expect_equal(changed_files(repository), listed, f"changed_files, Lib moved, under {setting}")
        sandbox.git(repository, "add", "--force", "--", "Lib")
        _expect_equal(staged_files(repository), ["Lib"], f"staged_files, the moved Lib forced, under {setting}")
        _expect_equal(changed_files(repository), ["Lib"], f"changed_files, the moved Lib forced, under {setting}")


_SETTINGS_THAT_CHANGE_DIFFS: Final[tuple[tuple[str, Mapping[str, str], Mapping[str, str]], ...]] = (
    ("GIT_DIFF_OPTS=-u1", {"GIT_DIFF_OPTS": "-u1"}, {}),
    ("GIT_DIFF_OPTS=--unified=7", {"GIT_DIFF_OPTS": "--unified=7"}, {}),
    ("diff.suppressBlankEmpty=true", {}, {"diff.suppressBlankEmpty": "true"}),
    ("core.bigFileThreshold=1", {}, {"core.bigFileThreshold": "1"}),
    ("diff.default.binary=true (files without a diff attribute)", {}, {"diff.default.binary": "true"}),
    ("diff.foo.binary=true", {}, {"diff.foo.binary": "true"}),
    ("diff.odd=name.binary=true (a driver name that '-c' would split)", {}, {"diff.odd=name.binary": "true"}),
    ("diff.ignoreSubmodules=all", {}, {"diff.ignoreSubmodules": "all"}),
    ("submodule.Lib.ignore=all", {}, {"submodule.Lib.ignore": "all"}),
)
"""(description, environment, configuration) of each setting that changes what 'git show' prints for
_case_configuration_independence's commit (with git 2.56 also its 'git show | git patch-id --stable') and none of the
helpers' patch-ids."""


def _case_configuration_independence(sandbox: _Sandbox) -> None:
    """A commit's patch-id stays the same under each setting that changes what 'git show <commit>' prints, one at a
    time and all together, and under the working tree's attributes; info/attributes is refused. The fixture exercises
    each setting: git's own 'git show' of the commit changes under it, the setting's documented effect, which does not
    depend on how 'git patch-id' parses a diff."""
    repository = sandbox.repository("Configuration")
    # Text.txt has empty context lines in both of its hunks, Notes.foo and Odd.odd use the diff drivers 'foo' and
    # 'odd=name' of the committed attributes, Data.bin is binary by its content and Lib is a gitlink ('git add --all'
    # drops it, since it has no working tree, so update-index stages it).
    lines = "".join(f"line {number}\n\n" for number in range(1, 31))
    sandbox.write(repository, ".gitattributes", "*.foo diff=foo\n*.odd diff=odd=name\n")
    sandbox.write(repository, ".gitmodules", '[submodule "Lib"]\n\tpath = Lib\n\turl = ../Lib\n')
    sandbox.write(repository, "Data.bin", b"abc\0def\n")
    sandbox.write(repository, "Notes.foo", "one\ntwo\nthree\n")
    sandbox.write(repository, "Odd.odd", "four\nfive\nsix\n")
    sandbox.write(repository, "Text.txt", lines)
    sandbox.git(repository, "add", "--all")
    sandbox.git(repository, "update-index", "--add", "--cacheinfo", f"160000,{'1' * 40},Lib")
    sandbox.commit_staged(repository, "Base")
    sandbox.write(repository, "Data.bin", b"abc\0xyz\n")
    sandbox.write(repository, "Notes.foo", "one\nTWO\nthree\n")
    sandbox.write(repository, "Odd.odd", "four\nFIVE\nsix\n")
    sandbox.write(repository, "Text.txt", lines.replace("line 5\n", "X\n").replace("line 25\n", "Y\n"))
    sandbox.git(repository, "add", "--all")
    sandbox.git(repository, "update-index", "--add", "--cacheinfo", f"160000,{'2' * 40},Lib")
    commit = sandbox.commit_staged(repository, "Change")
    expected = commit_patch_id(repository, commit)
    plain_diff = ["diff", "--no-ext-diff", "--no-color", "HEAD~1", "HEAD", "--", "Data.bin"]
    abbreviated = run_git_bytes(["-c", "core.abbrev=7", *plain_diff], repository)
    longer = run_git_bytes(["-c", "core.abbrev=12", *plain_diff], repository)
    _expect(
        run_git(["patch-id", "--stable"], repository, input=abbreviated).split()[:1]
        != run_git(["patch-id", "--stable"], repository, input=longer).split()[:1],
        "without --full-index the patch-id of a binary change depends on the abbreviation length",
    )

    plain_show = ["show", "--no-color", "--format=%H", commit]
    plain = run_git_bytes(plain_show, repository)
    for description, environment, configuration in _SETTINGS_THAT_CHANGE_DIFFS:
        for key, value in configuration.items():
            sandbox.git(repository, "config", key, value)
        with applied_environment(environment):
            _expect(run_git_bytes(plain_show, repository) != plain, f"{description} changes git's own diff")
            _expect_equal(commit_patch_id(repository, commit), expected, f"the patch-id under {description}")
        for key in configuration:
            sandbox.git(repository, "config", "--unset", key)
    attributes = sandbox.scratch / "UserAttributes"
    attributes.write_text("*.txt -diff\n", encoding="utf-8")
    hostile = [
        ("diff.mnemonicPrefix", "true"),
        ("diff.noprefix", "true"),
        ("diff.srcPrefix", "x/"),
        ("diff.context", "5"),
        ("diff.interHunkContext", "9"),
        ("diff.algorithm", "histogram"),
        ("diff.indentHeuristic", "false"),
        ("diff.renames", "false"),
        ("diff.external", "false"),
        ("color.ui", "always"),
        ("core.abbrev", "12"),
        ("core.quotePath", "false"),
        ("core.attributesFile", str(attributes)),
    ]
    hostile += [pair for _, _, configuration in _SETTINGS_THAT_CHANGE_DIFFS for pair in configuration.items()]
    for key, value in hostile:
        sandbox.git(repository, "config", key, value)
    sandbox.write(repository, ".gitattributes", "*.txt binary\n*.bin diff\n")
    with applied_environment({"GIT_DIFF_OPTS": "-u1"}):
        _expect_equal(commit_patch_id(repository, commit), expected, "the patch-id under a hostile configuration")
    _expect_equal(empty_tree(repository), "4b825dc642cb6eb9a060e54bf8d69288fbee4904", "the empty tree (SHA-1)")
    with applied_environment({"GIT_ATTR_SOURCE": "HEAD~1"}):
        _expect_equal(commit_patch_id(repository, commit), expected, "the patch-id with GIT_ATTR_SOURCE exported")
    info = common_dir(repository) / "info" / "attributes"
    info.parent.mkdir(parents=True, exist_ok=True)
    info.write_text("# A comment, then a blank line\n\n", encoding="utf-8")
    _expect_equal(commit_patch_id(repository, commit), expected, "an info/attributes file of comments only")
    info.write_text("# Seeded by the self-test\n*.txt -diff\n", encoding="utf-8")
    error = _expect_raises(lambda: commit_patch_id(repository, commit), GitError, "info/attributes")
    _expect("'*.txt -diff'" in str(error), f"the refusal names the attribute line: {error}")
    _expect_raises(lambda: working_tree_patch_id(repository, "HEAD~1"), GitError, "no patch-id can be computed")
    info.unlink()
    _expect_equal(commit_patch_id(repository, commit), expected, "the patch-id once info/attributes is gone")


def _case_replacement_refs(sandbox: _Sandbox) -> None:
    """A replacement ref, which plain git honours, changes nothing that the helpers read: a replaced blob leaves the
    commit's patch-id, and a replaced commit its tree, patch-id, message and history as stored."""
    repository = sandbox.repository("Replacement")
    lines = "".join(f"line {number}\n" for number in range(1, 21))
    sandbox.write(repository, "Text.txt", lines)
    base = sandbox.commit_all(repository, "Docs: Base\n\nPhase: 2\nWork-Package: 2.0\n")
    sandbox.write(repository, "Text.txt", lines.replace("line 10\n", "X\n"))
    commit = sandbox.commit_all(repository, "Docs: Change\n\nPhase: 2\nWork-Package: 2.1\n")
    tree = commit_tree(repository, commit)
    expected = commit_patch_id(repository, commit)
    honoured: Mapping[str, str | None] = {_NO_REPLACE_VARIABLE: None}

    def plain_patch_id() -> str:
        shown = run_git_bytes(["show", commit], repository, env=honoured)
        return run_git(["patch-id", "--stable"], repository, input=shown).split()[0]

    _expect_equal(plain_patch_id(), expected, "git's own patch-id of the text change")
    blob = sandbox.git(repository, "rev-parse", f"{commit}:Text.txt").strip()
    other_blob = sandbox.git(repository, "hash-object", "-w", "--stdin", input="replaced\n").strip()
    sandbox.git(repository, "replace", blob, other_blob)
    _expect(plain_patch_id() != expected, "a replaced blob changes git's own patch-id of the commit")
    _expect_equal(commit_patch_id(repository, commit), expected, "the patch-id while the blob is replaced")
    sandbox.git(repository, "replace", "-d", blob)
    message = "Docs: Other\n\nPhase: 3\nWork-Package: 3.1\n"
    other_commit = sandbox.git(repository, "commit-tree", commit_tree(repository, base), "-p", base, "-m", message)
    sandbox.git(repository, "replace", commit, other_commit.strip())
    honoured_tree = run_git(["rev-parse", "--verify", f"{commit}^{{tree}}"], repository, env=honoured).strip()
    _expect(honoured_tree != tree, "plain git reads the replacement's tree")
    _expect_equal(commit_tree(repository, commit), tree, "commit_tree reads the stored commit")
    _expect_equal(commit_patch_id(repository, commit), expected, "the patch-id while the commit is replaced")
    _expect_equal(commit_trailers(repository, commit).get("Work-Package"), ["2.1"], "the stored commit's trailers")
    _expect_equal(merged_work_packages(repository, "main"), {"2.0", "2.1"}, "the stored history")


_REFERENCE_PATCH_IDS: Final = {
    "root": "fdc354f8943251149b43a3cae0a109bb171ee6a3",
    "change": "f50959db73db8625ec17bc51ef879083e80cddab",
}
"""The patch-ids of _case_reference_patch_ids' two commits as git 2.56 computes them (docs/KnownIssues/KI-2.3-1.md):
every git that runs the self-test must compute the same values, or reviews and audits would disagree between
machines."""


def _case_reference_patch_ids(sandbox: _Sandbox) -> None:
    """A fixed change of every kind that takes part in a patch-id: a text edit, a binary change (full blob names), a
    mode change, a rename into a new directory and an added file, on top of a root commit."""
    repository = sandbox.repository("Reference")
    sandbox.write(repository, "Text.txt", "".join(f"line {number}\n" for number in range(1, 31)))
    sandbox.write(repository, "Data.bin", b"\x00\x01binary base\n")
    sandbox.write(repository, "Tool.sh", "#!/bin/sh\necho tool\n")
    sandbox.write(repository, "Old.txt", "".join(f"old line {number}\n" for number in range(1, 11)))
    root = sandbox.commit_all(repository, "Base")
    sandbox.write(repository, "Text.txt", "".join(f"line {number}\n" for number in range(1, 31)).replace(
        "line 15\n", "line fifteen\n"))
    sandbox.write(repository, "Data.bin", b"\x00\x01binary changed\n")
    sandbox.write(repository, "Added.txt", "added\n")
    sandbox.git(repository, "add", "--all")
    sandbox.git(repository, "update-index", "--chmod=+x", "Tool.sh")
    (repository / "Moved").mkdir()
    sandbox.git(repository, "mv", "Old.txt", "Moved/New.txt")
    _expect("Tool.sh" in sandbox.git(repository, "diff", "--cached", "--summary"), "the mode change is staged")
    staged = staged_patch_id(repository)
    change = sandbox.commit_staged(repository, "Change")
    _expect_equal(commit_patch_id(repository, root), _REFERENCE_PATCH_IDS["root"], "the root commit's patch-id")
    _expect_equal(commit_patch_id(repository, change), _REFERENCE_PATCH_IDS["change"], "the change's patch-id")
    _expect_equal(staged, _REFERENCE_PATCH_IDS["change"], "the staged patch-id of the change")


def _case_refused_repository(sandbox: _Sandbox) -> None:
    """A repository that git refuses (here through git's test switch for 'detected dubious ownership', the state of a
    container job's checkout without safe.directory) is an error, never an empty history."""
    repository = sandbox.repository("Refused")
    sandbox.write(repository, "File.txt", "one\n")
    sandbox.commit_all(repository, "Docs: First\n\nPhase: 2\nWork-Package: 2.0\n")
    _expect_equal(resolve_commit(repository, "no-such-branch"), None, "a missing branch names no commit")
    _expect_equal(resolve_commit(repository, "HEAD^{tree}"), None, "a tree names no commit")
    _expect_equal(merged_work_packages(repository, "no-such-ref"), set(), "a missing ref has no work packages")
    with applied_environment({"GIT_TEST_ASSUME_DIFFERENT_OWNER": "1"}):
        error = _expect_raises(lambda: resolve_commit(repository, "HEAD"), GitError, "dubious ownership")
        _expect(isinstance(error, GitError) and error.returncode == 128, f"the exit code of the refusal: {error}")
        _expect_raises(lambda: merged_work_packages(repository, "main"), GitError, "dubious ownership")
        _expect_raises(lambda: head_commit(repository), GitError, "dubious ownership")
    _expect_equal(merged_work_packages(repository, "main"), {"2.0"}, "the history once git accepts the repository")
    other = sandbox.repository("Unrelated")
    sandbox.write(other, "Other.txt", "other\n")
    sandbox.commit_all(other, "Base")
    sandbox.git(repository, "fetch", "--quiet", os.fspath(other), "main:unrelated")
    _expect_raises(lambda: merge_base(repository, "unrelated"), GitError, "no common ancestor")


def _case_gate_records(sandbox: _Sandbox) -> None:
    """store_gate_record: a passed run replaces <tree>-<gate>.json and removes the failed record; a failed run writes
    <tree>-<gate>.failed.json beside a passed record and never replaces it."""
    repository = sandbox.repository("GateRecords")
    directory = records_dir(repository, GATES)
    tree = "1" * 40

    def record(result: str, passed: int, gate: str = "wp") -> dict[str, object]:
        steps = [{"Counts": {"Failed": 0 if result == "Passed" else 1, "NotRun": 0, "Passed": passed, "Skipped": 0},
                  "Empty": False, "JUnit": f"build/P/TestOutput/Gate-{gate}-1/JUnit.xml", "Labels": ["unit"],
                  "Preset": "P", "Result": result}]
        return {"BuildID": "x", "FormatVersion": 1, "Gate": gate, "NotVerified": [], "Result": result,
                "Steps": steps, "TreeHash": tree, "Type": "GateRecord"}

    passed_path = gate_record_path(repository, tree, "wp")
    failed_path = failed_gate_record_path(repository, tree, "wp")
    _expect_equal(failed_path.name, f"{tree}-wp.failed.json", "the failed record's file name")
    _expect_equal(store_gate_record(directory, record("Failed", 1)), failed_path, "a first failed run")
    _expect(not passed_path.exists() and failed_path.is_file(), "a failed run writes only the failed record")
    _expect_equal(store_gate_record(directory, record("Passed", 7)), passed_path, "a passed run")
    _expect(passed_path.is_file() and not failed_path.exists(), "a passed run removes the failed record")
    kept = passed_path.read_bytes()
    _expect_equal(store_gate_record(directory, record("Failed", 2)), failed_path, "a later failed run")
    _expect_equal(passed_path.read_bytes(), kept, "a later failed run leaves the passed record untouched")
    _expect_equal(OnyxJSON.read_file(failed_path)["Result"], "Failed", "the failed record holds the failed run")
    store_gate_record(directory, record("Passed", 8))
    _expect(not failed_path.exists() and OnyxJSON.read_file(passed_path)["Steps"][0]["Counts"]["Passed"] == 8,
            "a passed rerun replaces the passed record and removes the failed one")
    store_gate_record(directory, record("Failed", 1, gate="phase"))
    _expect(passed_path.is_file() and failed_gate_record_path(repository, tree, "phase").is_file(),
            "records of other gates are independent")
    for broken, fragment in (({"Result": "Maybe"}, "Result Passed or Failed"), ({"TreeHash": 7}, "TreeHash")):
        _expect_raises(lambda broken=broken: store_gate_record(directory, record("Passed", 1) | broken), ValueError,
                       fragment)
    _expect_raises(lambda: store_gate_record(directory, record("Passed", 1) | {"TreeHash": "abc"}), ValueError,
                   "not a full tree hash")


def _case_trailers(sandbox: _Sandbox) -> None:
    standard = (
        "Build: Add the skeleton\n\nWhy and what.\n\nBootstrap review: approve by reviewer\n\n"
        "Phase: 2\nWork-Package: 2.0\nCo-Authored-By: Claude <noreply@anthropic.com>\n"
    )
    _expect_equal(
        parse_trailers(standard),
        {"Phase": ["2"], "Work-Package": ["2.0"], "Co-Authored-By": ["Claude <noreply@anthropic.com>"]},
        "a standard trailer block",
    )
    folded = "Tests: Subject\n\nBody\n\nPhase: 3\nNote: first part\n  second part\nNote: again\n"
    _expect_equal(parse_trailers(folded), {"Phase": ["3"], "Note": ["first part second part", "again"]}, "folding")
    _expect_equal(parse_trailers("Docs: Only a subject\n"), {}, "a subject alone has no trailers")
    _expect_equal(parse_trailers("Phase: 2\nWork-Package: 2.1\n"), {}, "the subject paragraph is never a trailer block")
    _expect_equal(parse_trailers("Docs: Subject\n\nPhase: 2\nnot a trailer\n"), {}, "a mixed last paragraph")
    _expect_equal(parse_trailers("Docs: Subject\n\nBody text here.\n"), {}, "a body paragraph")
    _expect_equal(trailer_block("Docs: S\n\n  continued\nPhase: 2\n"), None, "a block cannot start with a continuation")
    _expect_equal(len(message_paragraphs("A\n\n\nB \n  \nC\n")), 3, "blank and whitespace lines split paragraphs")
    repository = sandbox.repository("Trailers")
    sandbox.write(repository, "One.txt", "1\n")
    sandbox.commit_all(repository, "Docs: First\n\nPhase: 1\nWork-Package: 1.gate\n")
    sandbox.write(repository, "Two.txt", "2\n")
    sandbox.commit_all(repository, "Build: Second\n\nBody.\n\nPhase: 2\nWork-Package: 2.0\nWork-package: 9.9\n")
    sandbox.write(repository, "Three.txt", "3\n")
    head = sandbox.commit_all(repository, "Docs: Third without trailers\n")
    _expect_equal(commit_trailers(repository, head), {}, "commit_trailers of a commit without trailers")
    _expect_equal(commit_trailers(repository, "HEAD~1")["Work-Package"], ["2.0"], "commit_trailers keeps key case")
    _expect_equal(merged_work_packages(repository, "main"), {"1.gate", "2.0"}, "merged_work_packages of main")
    _expect_equal(merged_work_packages(repository, "no-such-ref"), set(), "a missing ref has no work packages")
    entries = commit_log(repository, "main")
    _expect_equal([entry.parents for entry in entries][0], (), "commit_log starts at the root commit")
    _expect_equal(len(commit_log(repository, "main", exclude=["HEAD~1"])), 1, "commit_log excludes a commit's history")


def _case_work_package_grammar(sandbox: _Sandbox) -> None:
    del sandbox
    accepted = {"2.0": ("wp", 2), "12.6": ("wp", 12), "13.10": ("wp", 13), "2.amend-1": ("amend", 2),
                "3.amend-12": ("amend", 3), "2.gate": ("gate", 2), "env-2026-12-03": ("env", None),
                "env-2028-02-29": ("env", None)}
    for value, (kind, phase) in accepted.items():
        _expect(is_work_package(value), f"'{value}' is accepted")
        _expect_equal(work_package_kind(value), kind, f"the kind of '{value}'")
        _expect_equal(phase_of(value), phase, f"the phase of '{value}'")
    for value in ("02.1", "2.01", "0.1", "2", "2.", ".1", "2.amend-0", "2.amend-01", "2.amend", "2.gates", "2.Gate",
                  "env-2026-02-30", "env-2026-13-01", "env-26-12-03", "env-2026-12-3", "env-", "2.1 ", " 2.1", "2.1\n",
                  "2.k", "N.k", ""):
        _expect(not is_work_package(value), f"{value!r} is rejected")
        _expect_raises(lambda value=value: phase_of(value), ValueError, "")
    _expect(WORK_PACKAGE_PATTERN.match("2.1x") is None, "the pattern is anchored")


def _case_work_package_document(sandbox: _Sandbox) -> None:
    repository = sandbox.repository("WorkPackage")
    sandbox.write(repository, "File.txt", "one\n")
    sandbox.commit_all(repository, "Base")
    _expect_equal(current_work_package(repository), None, "no WorkPackage document in the main checkout")
    linked = sandbox.scratch / f"{repository.name}-wp-2.1"
    sandbox.git(repository, "worktree", "add", "--quiet", "-b", "wp/2.1-probe", str(linked))
    document = WorkPackageDocument("2.1", "probe", "wp/2.1-probe", ("Vendor/**", "!Vendor/Doctest/**"),
                                   ("Onyx/Source/Onyx/Core/Base.h",), True, "linux-clang-debug")
    OnyxJSON.write_file(work_package_document_path(linked), document.to_json())
    _expect_equal(work_package_document_path(linked).parent, git_dir(linked), "the document lives in the git dir")
    _expect_equal(current_work_package(linked), "2.1", "current_work_package in the work package's worktree")
    _expect_equal(read_work_package_document(linked), document, "the document round-trips")
    _expect_equal(current_work_package(repository), None, "other worktrees do not see the document")
    _expect_equal(sandbox.git(linked, "status", "--porcelain"), "", "the document is not in the working tree")
    broken = document.to_json() | {"Extra": 1}
    OnyxJSON.write_file(work_package_document_path(linked), broken)
    _expect_raises(lambda: current_work_package(linked), OnyxJSON.JSONError, "has no field 'Extra'")
    OnyxJSON.write_file(work_package_document_path(linked), document.to_json() | {"WorkPackage": "2.gate"})
    _expect_raises(lambda: current_work_package(linked), OnyxJSON.JSONError, "must be an N.k value")
    for changes, fragment in (
        ({"Slug": "Bad Slug"}, "Slug must be lower-case words"),
        ({"Branch": "wp/2.1-other"}, "Branch must be 'wp/2.1-probe'"),
        ({"Branch": "-D"}, "Branch must be"),
        ({"Preset": "--fresh"}, "Preset must be a preset name"),
        ({"OwnedGlobs": ["Vendor/**", "a**/b"]}, "malformed glob 'a**/b'"),
        ({"OwnedGlobs": ["!Vendor/**"]}, "at least one glob that is not an exclusion"),
        ({"FrozenHeaders": ["Onyx/Source/Onyx/Core/*.h"]}, "no repository-relative path"),
        ({"FrozenHeaders": ["../Outside.h"]}, "no repository-relative path"),
    ):
        OnyxJSON.write_file(work_package_document_path(linked), document.to_json() | changes)
        _expect_raises(lambda: read_work_package_document(linked), OnyxJSON.JSONError, fragment)
    OnyxJSON.write_file(work_package_document_path(linked), document.to_json())
    _expect_equal(read_work_package_document(linked), document, "the valid document reads again")
    _expect(compile_glob("Onyx/{Source,Shaders}/**/*.h").fullmatch("Onyx/Shaders/A/B.h") is not None, "compile_glob")


def _case_isolated_environment(sandbox: _Sandbox) -> None:
    """isolated_git_environment() and SELF_TEST_GIT_OPTIONS each turn automatic maintenance off, so a commit starts no
    'git maintenance run --auto' that would outlive it. The probe reads the commit's trace2 events; that it sees the
    run which maintenance.auto=true starts (in the foreground, so that the run ends with its commit) shows that it
    would notice one."""
    repository = sandbox.repository("Isolated")
    query = ("config", "--get", "maintenance.auto")
    _expect_equal(run_git(query, repository, check=False).strip(), "false",
                  "maintenance.auto under isolated_git_environment()")
    with applied_environment({"GIT_CONFIG_COUNT": None}):
        _expect_equal(run_git(query, repository, check=False), "", "maintenance.auto without the environment's entries")
        _expect_equal(sandbox.git(repository, *query, check=False).strip(), "false",
                      "maintenance.auto under SELF_TEST_GIT_OPTIONS")
    trace = sandbox.scratch / f"{repository.name}-Trace2.json"

    def commit_starts_maintenance(*options: str) -> bool:
        trace.unlink(missing_ok=True)
        with applied_environment({"GIT_TRACE2_EVENT": os.fspath(trace)}):
            sandbox.git(repository, *options, "commit", "--quiet", "--allow-empty", "--no-verify", "-m", "Probe")
        events = [OnyxJSON.loads(line, os.fspath(trace)) for line in trace.read_text(encoding="utf-8").splitlines()]
        return any(
            isinstance(event, dict)
            and event.get("event") == "child_start"
            and isinstance(event.get("argv"), list)
            and event["argv"][1:4] == ["maintenance", "run", "--auto"]
            for event in events
        )

    _expect(not commit_starts_maintenance(), "a commit under the isolated environment starts no automatic maintenance")
    _expect(
        commit_starts_maintenance("-c", "maintenance.auto=true", "-c", "maintenance.autoDetach=false"),
        "the probe sees the automatic maintenance that a commit with maintenance.auto=true starts",
    )


def _case_scratch_parent(sandbox: _Sandbox) -> None:
    fallback = _REPOSITORY_ROOT / "build" / "Tmp"
    _expect_equal(scratch_parent({}), fallback, "the scratch parent without TMPDIR")
    _expect_equal(scratch_parent({"TMPDIR": "build/Tmp"}), fallback, "a relative TMPDIR")
    outside = os.path.normpath(_REPOSITORY_ROOT.parent / "OutsideTheRepository")
    _expect_equal(scratch_parent({"TMPDIR": outside}), fallback, "a TMPDIR outside the repository")
    _expect_equal(scratch_parent({"TMPDIR": str(sandbox.scratch / "Missing")}), fallback, "a missing TMPDIR")
    if sandbox.scratch.resolve().is_relative_to(_REPOSITORY_ROOT.resolve()):
        _expect_equal(scratch_parent({"TMPDIR": str(sandbox.scratch)}), sandbox.scratch.resolve(), "an inside TMPDIR")


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="OnyxGitSelfTest-", dir=scratch_parent()))
    home = scratch / "Home"
    home.mkdir()
    sandbox = _Sandbox(scratch)
    cases: list[tuple[str, Callable[[_Sandbox], None]]] = [
        ("run_git: output, input, failures, environment overrides", _case_run_git),
        ("git minimum: Tools.Git.Minimum of Scripts/ToolVersions.json, read strictly; older git refused",
         _case_git_minimum),
        ("repository_root, git_dir, common_dir, records_dir, record paths", _case_locations),
        ("working_tree_hash: temporary index, real index untouched, untracked counts", _case_working_tree_hash),
        ("patch-ids against the merge base equal the committed patch", _case_patch_ids),
        ("staged_tree_hash, staged_patch_id and staged_files read the hook's index", _case_staged),
        ("changed_files: merge base to the staged working tree", _case_changed_files),
        ("staged_files and changed_files list a gitlink under diff.ignoreSubmodules=all or a .gitmodules ignore; a "
         "moved one as 'git add --all' stages it, and once 'git add --force' staged it", _case_gitlink_names),
        ("patch-ids ignore the diff, colour, abbreviation, attribute, binary-detection and submodule configuration "
         "and GIT_DIFF_OPTS; info/attributes is refused", _case_configuration_independence),
        ("replacement refs change no patch-id, tree, message or history that the helpers read",
         _case_replacement_refs),
        ("patch-ids of a text, binary, mode, rename and addition change equal the values git 2.56 computes",
         _case_reference_patch_ids),
        ("a repository git refuses is an error, not an empty history; merge_base without a common ancestor",
         _case_refused_repository),
        ("store_gate_record: a failed run never replaces a passed record; a passed run removes the failed one",
         _case_gate_records),
        ("trailers: last paragraph of Key: value lines; commit_log, merged_work_packages", _case_trailers),
        ("Work-Package grammar of Arch D76 and phase_of", _case_work_package_grammar),
        ("WorkPackage document in the worktree's git directory", _case_work_package_document),
        ("isolated_git_environment and SELF_TEST_GIT_OPTIONS: maintenance.auto=false, a commit starts no automatic "
         "maintenance", _case_isolated_environment),
        ("scratch_parent: TMPDIR only inside the repository", _case_scratch_parent),
    ]
    failures = 0
    try:
        with applied_environment(isolated_git_environment(home)):
            for name, case in cases:
                try:
                    case(sandbox)
                except _CaseFailure as failure:
                    failures += 1
                    print(f"FAIL {name}: {failure}")
                except Exception as error:  # an unexpected exception fails the case, not the whole self-test
                    failures += 1
                    print(f"FAIL {name}: unexpected {type(error).__name__}: {error}")
                else:
                    print(f"PASS {name}")
    finally:
        remove_tree(scratch)
    print(f"OnyxGit self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return 1 if failures else 0


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="OnyxGit.py",
        usage="%(prog)s --self-test",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + documentation.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        required=True,
        help="run the offline self-test in temporary repositories under $TMPDIR or build/Tmp/",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    arguments = _parser().parse_args(argv)
    if arguments.self_test:
        return _run_self_test()
    return 2


if __name__ == "__main__":
    sys.exit(main())
