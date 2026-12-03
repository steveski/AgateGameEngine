#!/usr/bin/env python3
"""PreCommit: the Onyx commit gate (docs/Architecture.md §17.3, §17.5, D47, D74, D76, D113; docs/Design/Testing.md
§10.3). The hooks in .githooks/ call it in every checkout whose core.hooksPath is .githooks.

check (--staged | --base REF)
    The pre-commit hook's checks of the changed files: Format.py --check, Tidy.py --preset linux-clang-debug (its
    cache makes this fast after a wp gate; Tidy.py reads that build's compile commands and Ninja dependency lists, so
    'cmake --preset linux-clang-debug' runs first when the build is not configured and, when a changed path is a C or
    C++ file or a .clang-tidy, 'cmake --build --preset linux-clang-debug' then brings the build up to date: generated
    headers exist and every dependency list belongs to its unit's current compile command), CheckFiles.py files and
    CheckLayering.py, each with --staged, or with --changed --base REF; CheckAgentDocs.py when an agent document
    changed (AGENTS.md, CLAUDE.md, .claude/skills/, the project template's agent files, Scripts/AgentDocsRules.json, or
    a Scripts/*.py whose cited flags the lint checks); Vendor.py verify when a path under Vendor/ changed; and
    NewWorkPackage.py check (--staged, or --base REF) inside a work-package worktree. --staged checks the staged
    changes, as the hook does; --base REF checks every change between the merge base of REF and HEAD and the working
    tree, untracked files included, without staging anything.

commit-msg FILE
    The commit-msg hook. FILE must hold '<Area>: <summary>' of at most 72 characters (Area: Core, Platform, RHI,
    Asset, Scene, Renderer, Physics, Audio, Script, Runtime, Editor, Automation, Player, Tools, Build, Vendor, Tests or
    Docs), a blank line, and end with a trailer block holding exactly one 'Phase:' and one 'Work-Package:' trailer in
    one of the four forms of Arch D76: N.k, N.amend-<k> and N.gate with 'Phase: N'; env-<YYYY-MM-DD> with the current
    phase (the phase of the newest N.k, N.amend-<k> or N.gate commit on HEAD while it has no phase-<N> tag, otherwise
    the next phase: the lowest one without a tag, or 10 or 11 while both are open). Harness attribution trailers such
    as Co-Authored-By are allowed; hand-written 'Tests:' and 'Reviewed-by:' trailers are refused, and so is a merge
    (MERGE_HEAD exists). The message is judged as git's cleanup leaves it: comment lines and a scissors part removed
    ('git stripspace --strip-comments' up to the scissors line). Then a passed wp GateRecord of the staged tree ('git
    write-tree') must exist and no failed run of that tree after it (<tree>-wp.failed.json), and an approve
    ReviewRecord whose Scope equals the Work-Package value and whose PatchId equals the patch-id of the staged change
    ('git diff --cached HEAD'), with no changes ReviewRecord of the same scope and patch. The hook then writes back
    exactly the message it judged, with
        Tests: wp gate passed, <passed> passed in <steps> steps, tree <tree hash>
        Reviewed-by: <reviewer> (review <record id>, patch <patch-id>, scope <Work-Package value>)
    appended to the author's trailer block, so whatever --cleanup mode git applies afterwards (strip, whitespace,
    verbatim or scissors, as 'git commit -m' and '-F' without an editor use whitespace), git commits that text.
    core.commentChar must not be "auto". An amended commit that keeps its message cannot pass (the message already
    carries generated trailers); one with a fresh message is compared with the commit it replaces, so the post-commit
    hook reports it.

post-commit
    The post-commit hook: checks the commit just made (HEAD) by the audit's rules for a gated commit below and, when
    it breaks them (an amend with a fresh message, a commit made with the forbidden --no-verify), names the problems
    and how to take the commit back ('git reset --soft HEAD@{1}'); exit 1 then, which git reports but cannot undo.

record-review --verdict approve|changes --reviewer NAME --scope VALUE [--base REF]
    Run by the reviewer (skill onyx-review): stages the working tree into a temporary index (the real index stays
    untouched; untracked files that are not ignored count) and writes the ReviewRecord {FormatVersion, PatchId,
    Reviewer, Scope, TreeHash, Type, Verdict} under <git-common-dir>/onyx/reviews/<record id>, where PatchId is the
    patch-id of the change against the merge base of REF (default main) and HEAD. A conflict-free rebase that leaves
    the three context lines of each hunk alone keeps the patch-id; a resolved conflict changes it. NAME identifies the
    reviewing agent (letters, digits, spaces, '.', '_' and '-', at most 64 characters; never a personal name or e-mail
    address); VALUE is the Work-Package value of the commit. The newest verdict on a scope and patch wins: recording
    one removes the records of the other verdict for the same scope and patch, so a changes verdict revokes an
    earlier approve of the same change.

audit [REF]
    Run by RunTests.py --gate phase: the commit that added .githooks/commit-msg and its ancestors must be exactly the
    three bootstrap commits of Arch D74 (Work-Package 1.gate, 2.0 and 2.3, in that order, each with a "Bootstrap
    review: approve by <reviewer>" line in its body), and every later commit of REF (default main) must be a
    single-parent commit with valid trailers: one Phase: and Work-Package: (Arch D76), one Tests: whose tree hash is
    the commit's tree, and one Reviewed-by: whose patch-id is the commit's patch-id (its diff from its parent) and
    whose scope is its Work-Package value. Each record the trailers name is also checked where this checkout has it:
    the GateRecord <tree>-wp.json must be a passed wp record of the commit's tree with the trailer's counts, and the
    named ReviewRecord an approve by the trailer's reviewer with the commit's patch-id and scope. A missing record is
    no error, so any clone audits by the trailers alone. A later failed run of a commit's tree never contradicts it:
    RunTests.py writes it to <tree>-wp.failed.json and leaves the passed record in place.

Patch-ids and trailers follow Scripts/OnyxGit.py (fixed diff options, so every clone computes the same values).
Records live in the git common directory, shared by every worktree; nothing there is committed.

Usage:
    python3 Scripts/PreCommit.py check (--staged | --base REF)
    python3 Scripts/PreCommit.py commit-msg FILE
    python3 Scripts/PreCommit.py post-commit
    python3 Scripts/PreCommit.py record-review --verdict approve|changes --reviewer NAME --scope VALUE [--base REF]
    python3 Scripts/PreCommit.py audit [REF]
    python3 Scripts/PreCommit.py --self-test    offline self-test in temporary repositories under $TMPDIR (when it
                                                names a directory inside the repository) or build/Tmp/

Exit codes:
    0  the checks passed, the commit message is accepted, the commit just made is valid, the review is recorded, the
       audit found every commit valid, or the self-test passed
    1  a check failed, the commit is refused, the commit just made breaks the gate, there is nothing to review, the
       audit found an invalid commit, or a self-test case failed
    2  usage error (also an unknown REF or an invalid --scope or --reviewer)
    4  environment: git missing or older than Tools.Git.Minimum of Scripts/ToolVersions.json (or that document
       unreadable), Python older than 3.12, not inside a git working tree, a check script or CMake missing, or
       core.commentChar set to "auto"
"""

import argparse
import hashlib
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterator, Sequence
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Any, Final

if sys.version_info < (3, 12):
    print(f"Scripts/PreCommit.py needs Python 3.12 or newer, not {sys.version.split()[0]}", file=sys.stderr)
    sys.exit(4)

# Running a script must leave no Scripts/__pycache__/ behind (Arch §16.1), also outside CTest.
sys.dont_write_bytecode = True

_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

_REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent

EXIT_OK: Final = 0
EXIT_FAILED: Final = 1
EXIT_USAGE: Final = 2
EXIT_ENVIRONMENT: Final = 4

AREAS: Final = (
    "Core",
    "Platform",
    "RHI",
    "Asset",
    "Scene",
    "Renderer",
    "Physics",
    "Audio",
    "Script",
    "Runtime",
    "Editor",
    "Automation",
    "Player",
    "Tools",
    "Build",
    "Vendor",
    "Tests",
    "Docs",
)
"""Arch §17.5: the module names of Arch §4, then Editor, Automation, Player, Tools, Build, Vendor, Tests, Docs."""

MAX_SUBJECT_LENGTH: Final = 72
TIDY_PRESET: Final = "linux-clang-debug"
HOOK_PATH: Final = ".githooks/commit-msg"
BOOTSTRAP_WORK_PACKAGES: Final = (("1.gate", "1"), ("2.0", "2"), ("2.3", "2"))
VERDICTS: Final = ("approve", "changes")
GATE_RECORD_TYPE: Final = "GateRecord"
REVIEW_RECORD_TYPE: Final = "ReviewRecord"
RECORD_FORMAT_VERSION: Final = 1
GATE_RESULTS: Final = ("Passed", "Failed")
STEP_RESULTS: Final = ("Passed", "Failed", "NotRun")
COUNT_KEYS: Final = ("Failed", "NotRun", "Passed", "Skipped")
GENERATED_TRAILERS: Final = ("Tests", "Reviewed-by")
SCISSORS: Final = "------------------------ >8 ------------------------"
SWAPPABLE_PHASES: Final = frozenset({10, 11})
"""Roadmap: the user may swap Phases 10 and 11 at the Phase 9 gate, so either may follow a closed Phase 9."""

_SUBJECT_PATTERN: Final = re.compile(r"(?P<area>[A-Za-z]+): (?P<summary>\S(?:.*\S)?)")
_PHASE_PATTERN: Final = re.compile(r"[1-9][0-9]*")
_REVIEWER_PATTERN: Final = re.compile(r"[A-Za-z0-9](?:[A-Za-z0-9 ._-]{0,62}[A-Za-z0-9])?")
_HASH: Final = r"[0-9a-f]{40}(?:[0-9a-f]{24})?"
_TESTS_PATTERN: Final = re.compile(
    rf"wp gate passed, (?P<passed>0|[1-9][0-9]*) passed in (?P<steps>[1-9][0-9]*) steps?, tree (?P<tree>{_HASH})"
)
_REVIEWED_BY_PATTERN: Final = re.compile(
    rf"(?P<reviewer>\S(?:.*\S)?) \(review (?P<record>[^\s,()]+), patch (?P<patch>{_HASH}), scope (?P<scope>[^\s,()]+)\)"
)
_BOOTSTRAP_REVIEW_PATTERN: Final = re.compile(r"Bootstrap review: approve by \S.*")
_PHASE_TAG_PATTERN: Final = re.compile(r"phase-([1-9][0-9]*)")
_AGENT_DOCUMENTS: Final = ("AGENTS.md", "CLAUDE.md", "Scripts/AgentDocsRules.json")
_C_FAMILY_SUFFIXES: Final = frozenset(
    {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".m", ".mm"}
)
"""The C and C++ suffixes of the lints (CheckLayering.C_FAMILY_SUFFIXES): a change to such a file can select a Tidy.py
unit."""
_TEMPLATE_DIRECTORY: Final = "OnyxEditor/Resources/ProjectTemplate/"


class UsageError(Exception):
    """A command-line value that is wrong (exit 2)."""


class EnvironmentFailure(Exception):
    """Something outside the change prevents the command from running (exit 4)."""


# ----------------------------------------------------------------------------------------------------------------------
# Records


@dataclass(frozen=True)
class GateStep:
    preset: str | None
    labels: tuple[str, ...]
    counts: dict[str, int]
    result: str
    empty: bool
    junit: str | None


@dataclass(frozen=True)
class GateRecord:
    """A GateRecord as RunTests.py --gate writes it (Testing.md §10.2)."""

    gate: str
    result: str
    tree_hash: str
    steps: tuple[GateStep, ...]
    not_verified: tuple[tuple[str, str], ...]
    build_id: str

    @property
    def passed_tests(self) -> int:
        return sum(step.counts["Passed"] for step in self.steps)

    def is_passed_wp(self) -> bool:
        return (
            self.gate == "wp"
            and self.result == "Passed"
            and bool(self.steps)
            and all(step.result == "Passed" for step in self.steps)
        )

    def summary(self) -> str:
        """The <counts> of the Tests: trailer."""
        steps = len(self.steps)
        return f"{self.passed_tests} passed in {steps} step{'' if steps == 1 else 's'}"


@dataclass(frozen=True)
class ReviewRecord:
    """A ReviewRecord as record-review writes it (Testing.md §10.3)."""

    verdict: str
    reviewer: str
    scope: str
    patch_id: str
    tree_hash: str

    def to_json(self) -> dict[str, Any]:
        return {
            "FormatVersion": RECORD_FORMAT_VERSION,
            "PatchId": self.patch_id,
            "Reviewer": self.reviewer,
            "Scope": self.scope,
            "TreeHash": self.tree_hash,
            "Type": REVIEW_RECORD_TYPE,
            "Verdict": self.verdict,
        }

    def record_id(self) -> str:
        """<Scope>-<Verdict>-<16 hex digits of the SHA-256 of the canonical record>.json: equal records share a file,
        so recording the same verdict twice changes nothing."""
        digest = hashlib.sha256(OnyxJSON.dumps(self.to_json()).encode("utf-8")).hexdigest()[:16]
        return f"{self.scope}-{self.verdict}-{digest}.json"


def _read_header(reader: OnyxJSON.ObjectReader, expected_type: str) -> None:
    if reader.get("Type", str) != expected_type:
        raise reader.error(f"Type must be '{expected_type}'", "Type")
    if reader.get("FormatVersion", int) != RECORD_FORMAT_VERSION:
        raise reader.error(f"FormatVersion must be {RECORD_FORMAT_VERSION}", "FormatVersion")


def _read_hash(reader: OnyxJSON.ObjectReader, key: str) -> str:
    value: str = reader.get(key, str)
    if re.fullmatch(_HASH, value) is None:
        raise reader.error(f"{key} must be a full lower-case hash, not '{value}'", key)
    return value


def read_gate_record(path: Path) -> GateRecord:
    """Reads a GateRecord strictly ({BuildID, FormatVersion, Gate, NotVerified[{Name, Reason}], Result (Passed or
    Failed), Steps[{Counts {Failed, NotRun, Passed, Skipped}, Empty, JUnit (null for an Empty step), Labels, Preset
    (null for a command step), Result (Passed, Failed or NotRun)}], TreeHash, Type}, as RunTests.py --gate writes it);
    OnyxJSON.JSONError on any deviation."""
    source = os.fspath(path)
    reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "GateRecord", source=source)
    _read_header(reader, GATE_RECORD_TYPE)
    gate = reader.get("Gate", str)
    if gate not in OnyxGit.GATE_NAMES:
        raise reader.error(f"Gate must be one of {', '.join(OnyxGit.GATE_NAMES)}, not '{gate}'", "Gate")
    result = reader.get("Result", str)
    if result not in GATE_RESULTS:
        raise reader.error(f"Result must be Passed or Failed, not '{result}'", "Result")
    steps: list[GateStep] = []
    for index, value in enumerate(reader.get("Steps", list)):
        step = OnyxJSON.ObjectReader(value, "GateRecord step", pointer=reader.child("Steps", index), source=source)
        counts_reader = OnyxJSON.ObjectReader(
            step.get("Counts", dict), "Counts", pointer=step.child("Counts"), source=source
        )
        counts: dict[str, int] = {}
        for key in COUNT_KEYS:
            count = counts_reader.get(key, int)
            if count < 0:
                raise counts_reader.error(f"{key} must not be negative", key)
            counts[key] = count
        counts_reader.finish()
        labels = step.get("Labels", list)
        if not all(isinstance(label, str) and label for label in labels):
            raise step.error("Labels holds label names only", "Labels")
        step_result = step.get("Result", str)
        if step_result not in STEP_RESULTS:
            raise step.error(f"Result must be Passed, Failed or NotRun, not '{step_result}'", "Result")
        steps.append(
            GateStep(
                preset=step.get("Preset", (str, type(None))),
                labels=tuple(labels),
                counts=counts,
                result=step_result,
                empty=step.get("Empty", bool),
                junit=step.get("JUnit", (str, type(None))),
            )
        )
        step.finish()
    not_verified: list[tuple[str, str]] = []
    for index, value in enumerate(reader.get("NotVerified", list)):
        pointer = reader.child("NotVerified", index)
        item = OnyxJSON.ObjectReader(value, "NotVerified item", pointer=pointer, source=source)
        not_verified.append((item.get("Name", str), item.get("Reason", str)))
        item.finish()
    record = GateRecord(
        gate=gate,
        result=result,
        tree_hash=_read_hash(reader, "TreeHash"),
        steps=tuple(steps),
        not_verified=tuple(not_verified),
        build_id=reader.get("BuildID", str),
    )
    reader.finish()
    return record


def read_review_record(path: Path) -> ReviewRecord:
    """Reads a ReviewRecord strictly; OnyxJSON.JSONError on any deviation."""
    reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "ReviewRecord", source=os.fspath(path))
    _read_header(reader, REVIEW_RECORD_TYPE)
    verdict = reader.get("Verdict", str)
    if verdict not in VERDICTS:
        raise reader.error(f"Verdict must be approve or changes, not '{verdict}'", "Verdict")
    scope = reader.get("Scope", str)
    if not OnyxGit.is_work_package(scope):
        raise reader.error(f"Scope must be a Work-Package value, not '{scope}'", "Scope")
    reviewer = reader.get("Reviewer", str)
    if _REVIEWER_PATTERN.fullmatch(reviewer) is None:
        raise reader.error(
            f"Reviewer must be a reviewer name as record-review accepts it (letters, digits, spaces, '.', '_' and '-', "
            f"at most 64 characters), not {reviewer!r}",
            "Reviewer",
        )
    record = ReviewRecord(
        verdict=verdict,
        reviewer=reviewer,
        scope=scope,
        patch_id=_read_hash(reader, "PatchId"),
        tree_hash=_read_hash(reader, "TreeHash"),
    )
    reader.finish()
    return record


def _review_records(root: Path) -> Iterator[tuple[str, ReviewRecord | None, str]]:
    """Every file of the reviews directory in name order as (record id, record or None, error text)."""
    directory = OnyxGit.records_dir(root, OnyxGit.REVIEWS)
    for path in sorted(directory.iterdir()):
        if not path.is_file() or not OnyxGit.is_record_id(path.name):
            continue
        try:
            yield path.name, read_review_record(path), ""
        except (OSError, OnyxJSON.JSONError) as error:
            yield path.name, None, str(error)


# ----------------------------------------------------------------------------------------------------------------------
# Work-package values and phases


def _phase_tags(root: Path) -> set[int]:
    output = OnyxGit.run_git(["tag", "--list", "phase-*"], root)
    return {int(match[1]) for name in output.split() if (match := _PHASE_TAG_PATTERN.fullmatch(name))}


def _newest_work_package_phase(root: Path) -> int | None:
    """The phase of the newest N.k, N.amend-<k> or N.gate commit on HEAD's first-parent history."""
    if OnyxGit.head_commit(root) is None:
        return None
    output = OnyxGit.run_git(["log", "-z", "--first-parent", "--no-show-signature", "--format=%B", "HEAD"], root)
    for message in output.split("\0"):
        for value in OnyxGit.parse_trailers(message).get("Work-Package", []):
            if OnyxGit.is_work_package(value) and OnyxGit.work_package_kind(value) != "env":
                return OnyxGit.phase_of(value)
    return None


def current_phases(root: Path) -> tuple[set[int], str]:
    """The phases an env- commit may name and why: the phase of the newest work-package commit on HEAD while it has no
    phase-<N> tag; otherwise the next phase, the lowest without a tag (10 and 11 while both are open)."""
    tagged = _phase_tags(root)
    newest = _newest_work_package_phase(root)
    if newest is not None and newest not in tagged:
        return {newest}, f"the newest work-package commit on HEAD is in phase {newest}, which has no phase-{newest} tag"
    lowest = 1
    while lowest in tagged:
        lowest += 1
    allowed = {lowest}
    if lowest in SWAPPABLE_PHASES:
        allowed |= SWAPPABLE_PHASES - tagged
    reason = "phase " + (f"{newest} is closed" if newest is not None else "history has no work-package commit")
    return allowed, f"{reason}, so the next phase is open: " + " or ".join(str(phase) for phase in sorted(allowed))


def author_trailer_problems(trailers: Sequence[tuple[str, str]], root: Path | None) -> tuple[list[str], str | None]:
    """Problems of the Phase: and Work-Package: trailers (Arch D76) and the Work-Package value when it is valid. root
    None skips the current-phase rule of env- values (the audit cannot know a past commit's current phase)."""
    problems: list[str] = []
    phases = [value for key, value in trailers if key == "Phase"]
    values = [value for key, value in trailers if key == "Work-Package"]
    for key, _value in trailers:
        if key.lower() in ("phase", "work-package") and key not in ("Phase", "Work-Package"):
            problems.append(f"the trailer key '{key}' must be written '{key.title()}'")
    for key, found in (("Phase", phases), ("Work-Package", values)):
        if not found:
            problems.append(f"the author's '{key}:' trailer is missing")
        elif len(found) > 1:
            problems.append(f"'{key}:' appears {len(found)} times; exactly one is allowed")
    if len(phases) != 1 or len(values) != 1:
        return problems, None
    phase_text, value = phases[0], values[0]
    if not OnyxGit.is_work_package(value):
        problems.append(
            f"'Work-Package: {value}' is none of the four forms N.k, N.amend-<k> (k >= 1), N.gate and "
            "env-<YYYY-MM-DD> (Arch D76)"
        )
        return problems, None
    if _PHASE_PATTERN.fullmatch(phase_text) is None:
        problems.append(f"'Phase: {phase_text}' is not a phase number")
        return problems, None
    phase = int(phase_text)
    expected = OnyxGit.phase_of(value)
    if expected is not None and phase != expected:
        problems.append(f"'Phase: {phase}' must be {expected}, the phase of 'Work-Package: {value}'")
    if expected is None and root is not None:
        allowed, reason = current_phases(root)
        if phase not in allowed:
            problems.append(f"'Phase: {phase}' is not the current phase for 'Work-Package: {value}': {reason}")
    return problems, value if not problems else None


# ----------------------------------------------------------------------------------------------------------------------
# check


def _is_agent_document(path: str) -> bool:
    if path in _AGENT_DOCUMENTS or path.startswith(".claude/skills/"):
        return True
    if path.startswith("Scripts/") and path.endswith(".py") and "/" not in path.removeprefix("Scripts/"):
        return True
    if path.startswith(_TEMPLATE_DIRECTORY):
        relative = path.removeprefix(_TEMPLATE_DIRECTORY)
        return relative in ("AGENTS.md", "CLAUDE.md") or relative.startswith(".claude/")
    return False


def _run_check_script(root: Path, script: str, arguments: Sequence[str]) -> int:
    path = root / "Scripts" / script
    if not path.is_file():
        raise EnvironmentFailure(f"Scripts/{script} does not exist")
    print(f"PreCommit check: {' '.join([script, *arguments])}", flush=True)
    return subprocess.run([sys.executable, os.fspath(path), *arguments], cwd=root, check=False).returncode


def _is_tidy_input(path: str) -> bool:
    """True for a changed path that can select a Tidy.py unit: a C or C++ source or header, or a .clang-tidy."""
    name = PurePosixPath(path).name
    return name == ".clang-tidy" or PurePosixPath(path).suffix.lower() in _C_FAMILY_SUFFIXES


def _run_tidy(root: Path, scope: Sequence[str], changed: Sequence[str]) -> int:
    """Tidy.py on build/linux-clang-debug, whose compile commands and Ninja dependency lists it reads: configured
    first when it has no CMakeCache.txt and, when a changed path is a C or C++ file or a .clang-tidy, built with
    'cmake --build --preset linux-clang-debug' first, so the headers that the build generates exist and every unit's
    dependency list belongs to its current compile command (after a gate in this checkout the build is current and
    Ninja has nothing to do)."""
    cmake = shutil.which("cmake")
    configured = (root / "build" / TIDY_PRESET / "CMakeCache.txt").is_file()
    needs_build = any(_is_tidy_input(path) for path in changed)
    if cmake is None and (not configured or needs_build):
        raise EnvironmentFailure(f"cmake is not on PATH, so build/{TIDY_PRESET} cannot be prepared for Tidy.py")
    assert cmake is not None or (configured and not needs_build)
    if not configured:
        print(f"PreCommit check: cmake --preset {TIDY_PRESET} (Tidy.py reads its compile commands)", flush=True)
        status = subprocess.run([cmake, "--preset", TIDY_PRESET], cwd=root, check=False).returncode
        if status != 0:
            print(f"PreCommit check: Tidy.py not run: build/{TIDY_PRESET} could not be configured (cmake exit "
                  f"{status})", file=sys.stderr)
            return EXIT_FAILED
    if needs_build:
        print(f"PreCommit check: cmake --build --preset {TIDY_PRESET} (generated headers and current dependency "
              "lists for Tidy.py)", flush=True)
        status = subprocess.run([cmake, "--build", "--preset", TIDY_PRESET], cwd=root, check=False).returncode
        if status != 0:
            print(f"PreCommit check: Tidy.py not run: build/{TIDY_PRESET} could not be built (cmake exit {status})",
                  file=sys.stderr)
            return EXIT_FAILED
    return _run_check_script(root, "Tidy.py", ["--preset", TIDY_PRESET, *scope])


def command_check(root: Path, staged: bool, base: str | None) -> int:
    if staged:
        changed = OnyxGit.staged_files(root, diff_filter=None)
        scope = ["--staged"]
    else:
        assert base is not None
        if OnyxGit.resolve_commit(root, base) is None:
            raise UsageError(f"--base {base} names no commit")
        changed = OnyxGit.changed_files(root, base, diff_filter=None)
        scope = ["--changed", "--base", base]
    if not changed:
        print("PreCommit check: no changed files, nothing to check")
        return EXIT_OK
    runs: list[tuple[str, Callable[[], int]]] = [
        ("Format.py", lambda: _run_check_script(root, "Format.py", ["--check", *scope])),
        ("Tidy.py", lambda: _run_tidy(root, scope, changed)),
        ("CheckFiles.py", lambda: _run_check_script(root, "CheckFiles.py", ["files", *scope])),
        ("CheckLayering.py", lambda: _run_check_script(root, "CheckLayering.py", scope)),
    ]
    if any(_is_agent_document(path) for path in changed):
        runs.append(("CheckAgentDocs.py", lambda: _run_check_script(root, "CheckAgentDocs.py", [])))
    if any(path == "Vendor" or path.startswith("Vendor/") for path in changed):
        runs.append(("Vendor.py", lambda: _run_check_script(root, "Vendor.py", ["verify"])))
    if OnyxGit.work_package_document_path(root).is_file():
        base_options = ["--staged"] if staged else ["--base", base or "main"]
        runs.append(
            ("NewWorkPackage.py", lambda: _run_check_script(root, "NewWorkPackage.py", ["check", *base_options]))
        )
    failures: list[str] = []
    environment_failures: list[str] = []
    for name, run in runs:
        try:
            status = run()
        except EnvironmentFailure as failure:
            print(f"PreCommit check: {failure}", file=sys.stderr)
            environment_failures.append(name)
            continue
        if status == EXIT_ENVIRONMENT:
            environment_failures.append(name)
        elif status != EXIT_OK:
            failures.append(name if status == EXIT_FAILED else f"{name} (exit {status})")
    if failures or environment_failures:
        listed = failures + [f"{name} (environment)" for name in environment_failures]
        print(f"PreCommit check: FAILED: {', '.join(listed)}", file=sys.stderr)
        return EXIT_FAILED if failures else EXIT_ENVIRONMENT
    print(f"PreCommit check: passed ({len(runs)} checks of {len(changed)} changed files)")
    return EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# commit-msg


def _comment_string(root: Path) -> str:
    """The comment prefix git's message cleanup removes (core.commentString or core.commentChar, the last one set)."""
    output = OnyxGit.run_git(
        ["config", "--get-regexp", r"^core\.comment(char|string)$"], root, check=False
    ).splitlines()
    value = output[-1].partition(" ")[2] if output else "#"
    if value == "auto":
        raise EnvironmentFailure(
            "core.commentChar is 'auto', so the commit-msg hook cannot tell comment lines from the message; set a "
            "fixed character with 'git config core.commentChar \"#\"'"
        )
    return value or "#"


def _message_end(lines: Sequence[str], comment: str) -> int:
    """The index of the scissors line (git drops it and everything below), or len(lines)."""
    scissors = f"{comment} {SCISSORS}"
    for index, line in enumerate(lines):
        if line == scissors:
            return index
    return len(lines)


def message_problems(cleaned: str, root: Path | None) -> tuple[list[str], str | None]:
    """Problems of a cleaned commit message (comments removed) and its Work-Package value when the message is valid."""
    problems: list[str] = []
    lines = cleaned.split("\n")
    subject = lines[0]
    match = _SUBJECT_PATTERN.fullmatch(subject)
    if match is None:
        problems.append(f"the subject '{subject}' is not '<Area>: <summary>'")
    elif match["area"] not in AREAS:
        problems.append(f"the Area '{match['area']}' is not a module name or one of {', '.join(AREAS[10:])}")
    if len(subject) > MAX_SUBJECT_LENGTH:
        problems.append(f"the subject has {len(subject)} characters; at most {MAX_SUBJECT_LENGTH} are allowed")
    if len(lines) > 1 and lines[1] != "":
        problems.append("the subject must be followed by a blank line")
    trailers = OnyxGit.trailer_block(cleaned)
    if trailers is None:
        problems.append(
            "the message must end with a trailer block, a paragraph of 'Key: value' lines holding the author's "
            "'Phase:' and 'Work-Package:' trailers"
        )
        return problems, None
    for key, _value in trailers:
        if key.lower() in ("tests", "reviewed-by"):
            problems.append(f"the '{key}:' trailer is written by the hook, never by hand")
    trailer_problems, value = author_trailer_problems(trailers, root)
    problems.extend(trailer_problems)
    return problems, value if not problems else None


def _find_gate_record(root: Path, tree: str) -> tuple[GateRecord | None, str]:
    """The passed wp GateRecord of the staged tree, or None and why there is none: no record, an unreadable or
    contradicting one, or a newer failed run of the tree (<tree>-wp.failed.json, which a later passed run removes)."""
    path = OnyxGit.gate_record_path(root, tree, "wp")
    failed = OnyxGit.failed_gate_record_path(root, tree, "wp")
    if failed.is_file():
        try:
            failed_record = read_gate_record(failed)
        except (OSError, OnyxJSON.JSONError) as error:
            return None, (
                f"the newest wp gate run of the staged tree {tree} failed, and its record cannot be read: {error}"
            )
        failed_steps = [str(number) for number, step in enumerate(failed_record.steps, 1) if step.result == "Failed"]
        where = f" (failed steps: {', '.join(failed_steps)})" if failed_steps else ""
        return None, (
            f"the newest wp gate run of the staged tree {tree} failed{where}, {failed.name}: run 'python3 "
            "Scripts/RunTests.py --gate wp' on this tree until it passes"
        )
    if not path.is_file():
        return None, (
            f"no wp GateRecord exists for the staged tree {tree}: run 'python3 Scripts/RunTests.py --gate wp' on "
            "exactly this tree, then stage it unchanged"
        )
    try:
        record = read_gate_record(path)
    except (OSError, OnyxJSON.JSONError) as error:
        return None, f"the GateRecord of the staged tree cannot be read: {error}"
    if record.tree_hash != tree:
        return None, f"{path.name} names tree {record.tree_hash}, not the staged tree {tree}"
    if not record.is_passed_wp():
        return None, f"the wp gate of the staged tree {tree} did not pass (Result: {record.result})"
    return record, ""


def _find_review_record(root: Path, scope: str, patch_id: str) -> tuple[tuple[str, ReviewRecord] | None, list[str]]:
    """The approve ReviewRecord of scope and patch_id, or None with the records of the scope that do not approve it.
    A changes record of the same scope and patch refuses the commit even beside an approve record: record-review keeps
    only the newest verdict of a scope and patch, so both exist only when the store was changed by hand."""
    others: list[str] = []
    approved: tuple[str, ReviewRecord] | None = None
    changes: list[str] = []
    for record_id, record, error in _review_records(root):
        if record is None:
            print(f"PreCommit commit-msg: warning: skipping the unreadable ReviewRecord {record_id}: {error}",
                  file=sys.stderr)
            continue
        if record.scope == scope and record.patch_id == patch_id:
            if record.verdict == "approve":
                approved = approved or (record_id, record)
            else:
                changes.append(f"{record_id} (changes by {record.reviewer})")
        elif record.scope == scope:
            others.append(f"{record_id} ({record.verdict} by {record.reviewer}, patch {record.patch_id})")
    if changes:
        return None, [f"a changes verdict of this very patch stands: {'; '.join(changes)}", *others]
    return approved, others


def append_trailers(cleaned: str, trailers: Sequence[str]) -> str:
    """The cleaned message (comments and a scissors part removed, as git stripspace leaves it: no trailing blank line)
    with trailers appended to its last paragraph, the author's trailer block."""
    body = cleaned.rstrip("\n")
    if not body:
        raise ValueError("the commit message has no content")
    return "\n".join([body, *trailers]) + "\n"


def _is_merging(root: Path) -> bool:
    """True while a merge is being concluded (MERGE_HEAD exists): its commit would have two parents."""
    return OnyxGit.resolve_commit(root, "MERGE_HEAD") is not None


def command_commit_msg(root: Path, message_file: Path) -> int:
    try:
        raw = message_file.read_bytes().decode("utf-8")
    except FileNotFoundError:
        raise UsageError(f"the commit message file {message_file} does not exist") from None
    except UnicodeDecodeError:
        print("PreCommit commit-msg: the commit is refused: the message is not valid UTF-8", file=sys.stderr)
        return EXIT_FAILED
    comment = _comment_string(root)
    lines = raw.split("\n")
    cleaned = OnyxGit.run_git(
        ["stripspace", "--strip-comments"], root, input="\n".join(lines[: _message_end(lines, comment)])
    )
    problems, work_package = message_problems(cleaned, root)
    if _is_merging(root):
        problems.append("a merge commit (MERGE_HEAD exists): main holds a linear history of squashed commits (Arch "
                        "§17.4), so rebase instead and commit one parent")
    record: GateRecord | None = None
    review: tuple[str, ReviewRecord] | None = None
    tree = patch_id = ""
    if not problems:
        assert work_package is not None
        tree = OnyxGit.staged_tree_hash(root)
        record, gate_problem = _find_gate_record(root, tree)
        if gate_problem:
            problems.append(gate_problem)
        patch_id = OnyxGit.staged_patch_id(root)
        if not patch_id:
            problems.append("the commit changes nothing, so no review can approve it")
        else:
            review, others = _find_review_record(root, work_package, patch_id)
            if review is None:
                detail = f"; records of scope {work_package}: {'; '.join(others)}" if others else ""
                problems.append(
                    f"no approve ReviewRecord has scope {work_package} and the staged patch-id {patch_id}: a reviewer "
                    f"runs 'python3 Scripts/PreCommit.py record-review --verdict approve --reviewer <name> --scope "
                    f"{work_package}' on exactly this change{detail}"
                )
    if problems:
        print("PreCommit commit-msg: the commit is refused:", file=sys.stderr)
        for problem in problems:
            print(f"  - {problem}", file=sys.stderr)
        return EXIT_FAILED
    assert record is not None and review is not None and work_package is not None
    record_id, review_record = review
    generated = [
        f"Tests: wp gate passed, {record.summary()}, tree {tree}",
        f"Reviewed-by: {review_record.reviewer} (review {record_id}, patch {patch_id}, scope {work_package})",
    ]
    # The file gets exactly the validated text: whatever cleanup mode git applies after this hook (strip,
    # whitespace, verbatim or scissors), it commits that text with the generated trailers.
    OnyxJSON.write_text_atomic(message_file, append_trailers(cleaned, generated))
    print(
        f"PreCommit commit-msg: accepted: wp gate passed for tree {tree}; review {record_id} by "
        f"{review_record.reviewer}",
        file=sys.stderr,
    )
    return EXIT_OK


def command_post_commit(root: Path) -> int:
    """The post-commit hook: checks the commit just made against the audit's rules for a gated commit. A commit that
    passed commit-msg can still break them, for example 'git commit --amend' with a fresh message, whose staged patch
    the hook compared with the amended commit instead of its parent. git keeps the commit whatever this returns, so
    the message says how to take it back before anything builds on it."""
    head = OnyxGit.head_commit(root)
    if head is None:
        return EXIT_OK
    fields = OnyxGit.run_git(["rev-list", "--parents", "-n", "1", "--end-of-options", head], root).split()
    entry = OnyxGit.CommitEntry(head, tuple(fields[1:]), OnyxGit.commit_message(root, head))
    problems = _audit_commit(root, entry)
    if not problems:
        return EXIT_OK
    print(f"PreCommit post-commit: the commit {_short(head)} '{_subject(entry.message)}' breaks the commit gate "
          "(Arch §17.3), so 'PreCommit.py audit' and every --gate phase will fail on it:", file=sys.stderr)
    for problem in problems:
        print(f"  - {problem}", file=sys.stderr)
    print("PreCommit post-commit: take it back with 'git reset --soft HEAD@{1}' (an amended commit returns to the "
          "commit it replaced), then commit through the gate again", file=sys.stderr)
    return EXIT_FAILED


# ----------------------------------------------------------------------------------------------------------------------
# record-review


def command_record_review(root: Path, verdict: str, reviewer: str, scope: str, base: str) -> int:
    if not OnyxGit.is_work_package(scope):
        raise UsageError(f"--scope {scope} is not a Work-Package value (N.k, N.amend-<k>, N.gate or env-<YYYY-MM-DD>)")
    if _REVIEWER_PATTERN.fullmatch(reviewer) is None:
        raise UsageError(
            f"--reviewer '{reviewer}' must name the reviewing agent with letters, digits, spaces, '.', '_' and '-' "
            "(at most 64 characters, never a personal name or e-mail address)"
        )
    if OnyxGit.resolve_commit(root, base) is None:
        raise UsageError(f"--base {base} names no commit")
    state = OnyxGit.working_tree_state(root, base)
    if not state.patch_id:
        print(f"PreCommit record-review: nothing to review: the working tree equals the merge base with {base}")
        return EXIT_FAILED
    record = ReviewRecord(verdict, reviewer, scope, state.patch_id, state.tree_hash)
    record_id = record.record_id()
    OnyxJSON.write_file(OnyxGit.review_record_path(root, record_id), record.to_json())
    print(
        f"PreCommit record-review: recorded {record_id}: {verdict} by {reviewer}, scope {scope}, patch "
        f"{state.patch_id}, tree {state.tree_hash}, base {state.base_commit or 'the empty tree'}"
    )
    # The newest verdict on a scope and patch wins: a changes verdict revokes every approve of the same change, and a
    # later approve (after the reviewer withdrew the objection) replaces the changes verdicts.
    for other_id, other, _error in _review_records(root):
        if (
            other is not None
            and other_id != record_id
            and other.scope == scope
            and other.patch_id == state.patch_id
            and other.verdict != verdict
        ):
            OnyxGit.review_record_path(root, other_id).unlink(missing_ok=True)
            print(f"PreCommit record-review: removed {other_id} ({other.verdict} by {other.reviewer}): the newest "
                  "verdict on this scope and patch replaces it")
    gate_path = OnyxGit.gate_record_path(root, state.tree_hash, "wp")
    if verdict == "approve" and not gate_path.is_file():
        print(
            f"PreCommit record-review: note: no wp GateRecord exists yet for tree {state.tree_hash}; the commit needs "
            "one for its staged tree (python3 Scripts/RunTests.py --gate wp)"
        )
    return EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# audit


def _short(commit: str) -> str:
    return commit[:12]


def _subject(message: str) -> str:
    return message.split("\n", 1)[0].strip()


def _audit_bootstrap(root: Path, hooks_commit: str) -> list[str]:
    entries = OnyxGit.commit_log(root, hooks_commit)
    problems: list[str] = []
    if len(entries) != len(BOOTSTRAP_WORK_PACKAGES):
        problems.append(
            f"the commit {_short(hooks_commit)} that added {HOOK_PATH} and its ancestors are {len(entries)} commits, "
            f"not exactly the {len(BOOTSTRAP_WORK_PACKAGES)} bootstrap commits 1.gate, 2.0 and 2.3 (Arch D74)"
        )
    for index, entry in enumerate(entries):
        expected_parents = (entries[index - 1].commit,) if index else ()
        if entry.parents != expected_parents:
            problems.append(f"bootstrap commit {_short(entry.commit)} is not part of a linear history")
        trailers = OnyxGit.parse_trailers(entry.message)
        found = (trailers.get("Work-Package", []), trailers.get("Phase", []))
        if index < len(BOOTSTRAP_WORK_PACKAGES):
            value, phase = BOOTSTRAP_WORK_PACKAGES[index]
            if found != ([value], [phase]):
                problems.append(
                    f"bootstrap commit {_short(entry.commit)} must carry 'Phase: {phase}' and 'Work-Package: {value}'"
                )
        body_lines = [line.strip() for line in entry.message.split("\n")[1:]]
        if not any(_BOOTSTRAP_REVIEW_PATTERN.fullmatch(line) for line in body_lines):
            problems.append(
                f"bootstrap commit {_short(entry.commit)} has no 'Bootstrap review: approve by <reviewer>' line"
            )
    return problems


def _audit_records(root: Path, tree: str, tests: re.Match[str], reviewed: re.Match[str], patch_id: str,
                   value: str) -> list[str]:
    problems: list[str] = []
    gate_path = OnyxGit.records_dir(root, OnyxGit.GATES) / f"{tests['tree']}-wp.json"
    if gate_path.is_file():
        try:
            record = read_gate_record(gate_path)
        except (OSError, OnyxJSON.JSONError) as error:
            problems.append(f"the GateRecord the Tests: trailer names cannot be read: {error}")
        else:
            if not record.is_passed_wp() or record.tree_hash != tree:
                problems.append(
                    f"the GateRecord {gate_path.name} contradicts the commit: it is a {record.gate} gate with Result "
                    f"{record.result} for tree {record.tree_hash}"
                )
            elif record.passed_tests != int(tests["passed"]) or len(record.steps) != int(tests["steps"]):
                problems.append(
                    f"the GateRecord {gate_path.name} contradicts the Tests: trailer: {record.summary()}"
                )
    record_id = reviewed["record"]
    if not OnyxGit.is_record_id(record_id):
        problems.append(f"the Reviewed-by: trailer names '{record_id}', which is not a review record id")
        return problems
    review_path = OnyxGit.review_record_path(root, record_id)
    if review_path.is_file():
        try:
            review = read_review_record(review_path)
        except (OSError, OnyxJSON.JSONError) as error:
            problems.append(f"the ReviewRecord the Reviewed-by: trailer names cannot be read: {error}")
        else:
            if (
                review.verdict != "approve"
                or review.patch_id != patch_id
                or review.scope != value
                or review.reviewer != reviewed["reviewer"]
            ):
                problems.append(
                    f"the ReviewRecord {record_id} contradicts the commit: {review.verdict} by {review.reviewer}, "
                    f"scope {review.scope}, patch {review.patch_id}"
                )
    return problems


def _audit_commit(root: Path, entry: OnyxGit.CommitEntry) -> list[str]:
    problems: list[str] = []
    if len(entry.parents) > 1:
        problems.append("a merge commit: main holds a linear history (Arch §17.4)")
    trailers = OnyxGit.trailer_block(entry.message)
    if trailers is None:
        return [*problems, "no trailer block, so no generated Tests: and Reviewed-by: trailers"]
    author_problems, value = author_trailer_problems(trailers, None)
    problems.extend(author_problems)
    generated: dict[str, list[str]] = {}
    for key, text in trailers:
        if key in GENERATED_TRAILERS:
            generated.setdefault(key, []).append(text)
    matches: dict[str, re.Match[str]] = {}
    for key, pattern in (("Tests", _TESTS_PATTERN), ("Reviewed-by", _REVIEWED_BY_PATTERN)):
        found = generated.get(key, [])
        if len(found) != 1:
            problems.append(f"{len(found)} '{key}:' trailers; exactly one, written by the commit-msg hook, is required")
            continue
        match = pattern.fullmatch(found[0])
        if match is None:
            problems.append(f"the '{key}: {found[0]}' trailer is not in the form the commit-msg hook writes")
            continue
        matches[key] = match
    tree = OnyxGit.commit_tree(root, entry.commit)
    patch_id = OnyxGit.commit_patch_id(root, entry.commit)
    tests, reviewed = matches.get("Tests"), matches.get("Reviewed-by")
    if tests is not None and tests["tree"] != tree:
        problems.append(f"the Tests: tree {tests['tree']} is not the commit's tree {tree}")
    if reviewed is not None:
        if reviewed["patch"] != patch_id:
            problems.append(f"the Reviewed-by: patch {reviewed['patch']} is not the commit's patch-id {patch_id}")
        if value is not None and reviewed["scope"] != value:
            problems.append(f"the Reviewed-by: scope {reviewed['scope']} is not the Work-Package value {value}")
    if tests is not None and reviewed is not None and value is not None:
        problems.extend(_audit_records(root, tree, tests, reviewed, patch_id, value))
    return problems


def command_audit(root: Path, ref: str) -> int:
    commit = OnyxGit.resolve_commit(root, ref)
    if commit is None:
        raise UsageError(f"'{ref}' names no commit")
    adding = OnyxGit.run_git(
        ["log", "--format=%H", "--diff-filter=A", "--full-history", "--topo-order", "--reverse", commit, "--",
         HOOK_PATH],
        root,
    ).split()
    if not adding:
        print(f"PreCommit audit of {ref}: no commit adds {HOOK_PATH}, so the bootstrap commits are missing (Arch D74)")
        return EXIT_FAILED
    hooks_commit = adding[0]
    bootstrap_problems = _audit_bootstrap(root, hooks_commit)
    problems = [f"bootstrap: {problem}" for problem in bootstrap_problems]
    gated = OnyxGit.commit_log(root, commit, exclude=[hooks_commit])
    invalid = 0
    for entry in gated:
        commit_problems = _audit_commit(root, entry)
        if commit_problems:
            invalid += 1
        problems.extend(f"{_short(entry.commit)} {_subject(entry.message)}: {problem}" for problem in commit_problems)
    for problem in problems:
        print(f"PreCommit audit of {ref}: {problem}")
    if problems:
        verdict = f"{len(bootstrap_problems)} bootstrap problems, {invalid} invalid gated commits"
    else:
        verdict = "every commit is valid"
    print(f"PreCommit audit of {ref}: bootstrap ending at {_short(hooks_commit)}, {len(gated)} gated commits; "
          f"{verdict}")
    return EXIT_FAILED if problems else EXIT_OK


# ----------------------------------------------------------------------------------------------------------------------
# Self-test

_HOOK_NAMES: Final = ("pre-commit", "commit-msg", "post-commit", "pre-push")
_COPIED_SCRIPTS: Final = ("PreCommit.py", "OnyxGit.py", "OnyxJSON.py", "NewWorkPackage.py")
_COPIED_DATA: Final = ("ToolVersions.json",)
"""Data that the copied scripts read beside them: OnyxGit.py takes the git minimum from Tools.Git.Minimum."""
_STUBBED_SCRIPTS: Final = (
    "Format.py",
    "Tidy.py",
    "CheckFiles.py",
    "CheckLayering.py",
    "CheckAgentDocs.py",
    "Vendor.py",
    "RunTests.py",
)
_LOG_VARIABLE: Final = "ONYX_PRECOMMIT_SELF_TEST_LOG"
_REVIEWER: Final = "reviewer-a"
_LINT_CALLS: Final = (
    "Format.py --check {scope}",
    "Tidy.py --preset linux-clang-debug {scope}",
    "CheckFiles.py files {scope}",
    "CheckLayering.py {scope}",
)

_STUB_SOURCE: Final = '''#!/usr/bin/env python3
"""Stand-in for a check script in the temporary repositories of 'PreCommit.py --self-test'. It appends its name and
arguments to $ONYX_PRECOMMIT_SELF_TEST_LOG, exits with $ONYX_PRECOMMIT_SELF_TEST_EXIT_<NAME> when that is set, and
otherwise fails when a file of its scope (--staged, --changed [--base REF], else the tracked files of its domain:
Vendor/ for Vendor.py, the agent documents for CheckAgentDocs.py) contains its marker, e.g. FORMAT-VIOLATION for
Format.py."""
import os
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import OnyxGit

NAME = Path(__file__).name
MARKERS = {
    "Format.py": "FORMAT-VIOLATION",
    "Tidy.py": "TIDY-VIOLATION",
    "CheckFiles.py": "FILES-VIOLATION",
    "CheckLayering.py": "LAYERING-VIOLATION",
    "CheckAgentDocs.py": "AGENTDOCS-VIOLATION",
    "Vendor.py": "VENDOR-VIOLATION",
}


def main() -> int:
    arguments = sys.argv[1:]
    log = os.environ.get("ONYX_PRECOMMIT_SELF_TEST_LOG")
    if log:
        with open(log, "a", encoding="utf-8") as stream:
            stream.write(" ".join([NAME, *arguments]) + "\\n")
    forced = os.environ.get("ONYX_PRECOMMIT_SELF_TEST_EXIT_" + NAME.removesuffix(".py").upper())
    if forced:
        return int(forced)
    marker = MARKERS.get(NAME)
    if marker is None:
        return 0
    root = OnyxGit.repository_root(Path.cwd())
    if "--staged" in arguments:
        files = OnyxGit.staged_files(root)
    elif "--changed" in arguments:
        base = arguments[arguments.index("--base") + 1] if "--base" in arguments else "main"
        files = OnyxGit.changed_files(root, base)
    else:
        domain = ("Vendor/",) if NAME == "Vendor.py" else ("AGENTS.md", "CLAUDE.md", ".claude/skills/")
        files = [name for name in OnyxGit.run_git(["ls-files"], root).splitlines() if name.startswith(domain)]
    for name in files:
        path = root / name
        if path.is_file() and marker in path.read_text(encoding="utf-8", errors="replace"):
            print(f"{name}: {marker} (self-test stand-in {NAME})")
            return 1
    return 0


sys.exit(main())
'''

_FAKE_CMAKE_SOURCE: Final = '''"""Stand-in for cmake in 'PreCommit.py --self-test': logs its arguments; '--preset P'
creates build/P/CMakeCache.txt in the working directory unless $ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE names a failing
exit code; '--build' exits with $ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE_BUILD when that is set."""
import os
import sys
from pathlib import Path

arguments = sys.argv[1:]
log = os.environ.get("ONYX_PRECOMMIT_SELF_TEST_LOG")
if log:
    with open(log, "a", encoding="utf-8") as stream:
        stream.write(" ".join(["cmake", *arguments]) + "\\n")
status = int(os.environ.get("ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE", "0"))
if "--build" in arguments:
    status = int(os.environ.get("ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE_BUILD", str(status)))
if status == 0 and "--preset" in arguments:
    build = Path.cwd() / "build" / arguments[arguments.index("--preset") + 1]
    build.mkdir(parents=True, exist_ok=True)
    (build / "CMakeCache.txt").write_text("# self-test stand-in\\n", encoding="utf-8")
sys.exit(status)
'''


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


def _output(result: subprocess.CompletedProcess[str]) -> str:
    return f"{result.stdout}{result.stderr}"


def _expect_refused(result: subprocess.CompletedProcess[str], fragment: str, what: str) -> None:
    _expect(result.returncode != 0, f"{what}: expected a refusal, but the command succeeded:\n{_output(result)}")
    _expect(fragment in _output(result), f"{what}: expected '{fragment}' in the output:\n{_output(result)}")


def _expect_success(result: subprocess.CompletedProcess[str], what: str) -> None:
    _expect(result.returncode == 0, f"{what}: exit code {result.returncode}:\n{_output(result)}")


def _message(subject: str, value: str | None, phase: str | None, extra: Sequence[str] = ()) -> str:
    trailers = [f"Phase: {phase}"] if phase is not None else []
    trailers += [f"Work-Package: {value}"] if value is not None else []
    trailers += [*extra, "Co-Authored-By: Onyx Self-Test <self-test@onyx.invalid>"]
    return f"{subject}\n\nWhy and what.\n\n" + "\n".join(trailers) + "\n"


def _bootstrap_message(subject: str, value: str, phase: str, review: bool = True) -> str:
    review_line = "\nBootstrap review: approve by reviewer-0\n" if review else ""
    return f"{subject}\n\nA bootstrap commit (Arch D74).\n{review_line}\nPhase: {phase}\nWork-Package: {value}\n"


_DESIGN: Final = "".join(f"Line {number}\n" for number in range(1, 21))


class _Harness:
    """Temporary repositories built from the real hooks and scripts; os.environ is isolated meanwhile."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.counter = 0
        self.log = scratch / "Calls.log"
        self.messages = scratch / "Messages"
        self.messages.mkdir()
        self.no_hooks = scratch / "NoHooks"
        self.no_hooks.mkdir()
        self.fake_bin = scratch / "FakeBin"
        self.fake_bin.mkdir()
        (self.fake_bin / "cmake.py").write_text(_FAKE_CMAKE_SOURCE, encoding="utf-8")
        cmake = self.fake_bin / "cmake"
        cmake.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{self.fake_bin / "cmake.py"}" "$@"\n', encoding="utf-8")
        cmake.chmod(cmake.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        self._template: Path | None = None
        self._audit: dict[str, Path | str] | None = None

    # Processes

    def path(self, name: str) -> Path:
        self.counter += 1
        return self.scratch / f"{self.counter:02d}-{name}"

    def git(self, repository: Path, *args: str, check: bool = True) -> str:
        return OnyxGit.run_git([*OnyxGit.SELF_TEST_GIT_OPTIONS, *args], repository, check=check)

    def process(
        self, repository: Path, command: Sequence[str], extra: dict[str, str] | None = None
    ) -> subprocess.CompletedProcess[str]:
        environment = dict(os.environ)
        environment.update(extra or {})
        return subprocess.run(
            list(command),
            cwd=repository,
            env=environment,
            capture_output=True,
            text=True,
            stdin=subprocess.DEVNULL,
            check=False,
        )

    def git_process(
        self, repository: Path, *args: str, extra: dict[str, str] | None = None
    ) -> subprocess.CompletedProcess[str]:
        return self.process(repository, ["git", *OnyxGit.SELF_TEST_GIT_OPTIONS, *args], extra)

    def script(
        self, repository: Path, name: str, *args: str, extra: dict[str, str] | None = None
    ) -> subprocess.CompletedProcess[str]:
        """Runs the copy of Scripts/<name> inside a temporary repository."""
        return self.process(repository, [sys.executable, os.fspath(repository / "Scripts" / name), *args], extra)

    def audit(self, repository: Path, *args: str) -> subprocess.CompletedProcess[str]:
        """Runs the PreCommit.py under test (not a copy) in a temporary repository."""
        script = os.fspath(_SCRIPTS_DIRECTORY / "PreCommit.py")
        return self.process(repository, [sys.executable, script, "audit", *args])

    # Files and logs

    def write(self, repository: Path, relative: str, content: str) -> None:
        path = repository / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content.encode("utf-8"))

    def message_file(self, text: str) -> Path:
        self.counter += 1
        path = self.messages / f"Message{self.counter:03d}.txt"
        path.write_bytes(text.encode("utf-8"))
        return path

    def calls(self) -> list[str]:
        return self.log.read_text(encoding="utf-8").splitlines() if self.log.is_file() else []

    def clear_calls(self) -> None:
        self.log.unlink(missing_ok=True)

    def head(self, repository: Path) -> str:
        return self.git(repository, "rev-parse", "HEAD").strip()

    # Repositories

    def prepare(self, checkout: Path) -> None:
        """Enables the hooks and marks build/linux-clang-debug as configured, as after a wp gate."""
        self.git(checkout, "config", "core.hooksPath", ".githooks")
        cache = checkout / "build" / TIDY_PRESET / "CMakeCache.txt"
        cache.parent.mkdir(parents=True, exist_ok=True)
        cache.write_text("# self-test\n", encoding="utf-8")

    def commit_without_hooks(self, repository: Path, message: str) -> None:
        self.git(repository, "-c", f"core.hooksPath={self.no_hooks}", "commit", "--quiet", "-F",
                 os.fspath(self.message_file(message)))

    def template(self) -> Path:
        """Three bootstrap commits (1.gate, 2.0, and 2.3 with the real hooks, the real gate scripts and stand-ins for
        the check scripts), tag phase-1, hooks enabled."""
        if self._template is not None:
            return self._template
        repository = self.path("Template")
        repository.mkdir()
        self.git(repository, "init", "--quiet")
        shutil.copyfile(_REPOSITORY_ROOT / ".gitignore", repository / ".gitignore")
        self.write(repository, "docs/Design.md", _DESIGN)
        self.git(repository, "add", "--all")
        self.commit_without_hooks(repository, _bootstrap_message("Docs: Add the design", "1.gate", "1"))
        self.git(repository, "tag", "-a", "phase-1", "-m", "Phase 1")
        for relative, content in (
            ("AGENTS.md", "# Agents\n"),
            ("CLAUDE.md", "@AGENTS.md\n"),
            ("Onyx/CMakeLists.txt", "# A target CMakeLists.txt\n"),
            ("Onyx/Source/Onyx/Core/Base.h", "#pragma once\n"),
            ("Vendor/Vendor.json", "{}\n"),
        ):
            self.write(repository, relative, content)
        self.git(repository, "add", "--all")
        self.commit_without_hooks(repository, _bootstrap_message("Build: Add the skeleton", "2.0", "2"))
        for name in _HOOK_NAMES:
            target = repository / ".githooks" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(_REPOSITORY_ROOT / ".githooks" / name, target)
        (repository / "Scripts").mkdir(exist_ok=True)
        for name in (*_COPIED_SCRIPTS, *_COPIED_DATA):
            shutil.copy2(_SCRIPTS_DIRECTORY / name, repository / "Scripts" / name)
        for name in _STUBBED_SCRIPTS:
            self.write(repository, f"Scripts/{name}", _STUB_SOURCE)
        self.git(repository, "add", "--all")
        self.commit_without_hooks(repository, _bootstrap_message("Tools: Add the commit gate", "2.3", "2"))
        self.prepare(repository)
        self._template = repository
        return repository

    def clone(self, name: str, source: Path | None = None, prepare: bool = True) -> Path:
        destination = self.path(name)
        self.git(self.scratch, "clone", "--quiet", os.fspath(source or self.template()), os.fspath(destination))
        if prepare:
            self.prepare(destination)
        return destination

    def gate(self, repository: Path, tree: str | None = None, *, result: str = "Passed", gate: str = "wp",
             passed: int = 7, raw: bool = False) -> str:
        """Writes the GateRecord that RunTests.py --gate would write for the working tree (or tree), through
        OnyxGit.store_gate_record as RunTests.py does: a failed run beside a passed record, never over it. raw writes
        the document straight to <tree>-<gate>.json instead, as a record changed by hand would be."""
        tree = tree or OnyxGit.working_tree_hash(repository)
        steps = [
            {"Counts": {"Failed": 0, "NotRun": 0, "Passed": passed, "Skipped": 0}, "Empty": False,
             "JUnit": f"build/linux-clang-debug/TestOutput/Gate-{gate}-1/JUnit.xml", "Labels": ["lint", "unit"],
             "Preset": "linux-clang-debug", "Result": result},
            {"Counts": {"Failed": 0, "NotRun": 0, "Passed": 0, "Skipped": 0}, "Empty": True, "JUnit": None,
             "Labels": ["unit"], "Preset": "linux-gcc-debug", "Result": "Passed" if result == "Passed" else "NotRun"},
        ]
        record = {"BuildID": "selftest", "FormatVersion": 1, "Gate": gate, "NotVerified": [], "Result": result,
                  "Steps": steps, "TreeHash": tree, "Type": "GateRecord"}
        if raw:
            OnyxJSON.write_file(OnyxGit.gate_record_path(repository, tree, gate), record)
        else:
            OnyxGit.store_gate_record(OnyxGit.records_dir(repository, OnyxGit.GATES), record)
        return tree

    def review(self, repository: Path, scope: str, *, verdict: str = "approve",
               reviewer: str = _REVIEWER) -> subprocess.CompletedProcess[str]:
        result = self.script(repository, "PreCommit.py", "record-review", "--verdict", verdict, "--reviewer", reviewer,
                             "--scope", scope)
        _expect_success(result, f"record-review --scope {scope}")
        return result

    def commit(self, repository: Path, message: str, *options: str) -> subprocess.CompletedProcess[str]:
        return self.git_process(repository, "commit", "--quiet", "-F", os.fspath(self.message_file(message)), *options)

    def gated_commit(
        self,
        repository: Path,
        files: dict[str, str],
        value: str | None,
        phase: str | None,
        subject: str = "Docs: Describe the probe",
        *,
        gate: bool = True,
        review: bool = True,
        scope: str | None = None,
        extra: Sequence[str] = (),
    ) -> subprocess.CompletedProcess[str]:
        """Writes files, records the wp gate and an approve review of the change, stages everything and commits
        through the hooks."""
        for relative, content in files.items():
            self.write(repository, relative, content)
        if gate:
            self.gate(repository)
        if review:
            self.review(repository, scope or value or "2.1")
        self.git(repository, "add", "--all")
        return self.commit(repository, _message(subject, value, phase, extra))

    def refused(self, repository: Path, result: subprocess.CompletedProcess[str], head: str, fragment: str,
                what: str) -> None:
        _expect_refused(result, fragment, what)
        _expect_equal(self.head(repository), head, f"{what}: HEAD after the refusal")


# Hooks


def _case_hook_files(harness: _Harness) -> None:
    del harness
    shell = shutil.which("sh")
    _expect(shell is not None, "sh is on PATH")
    assert shell is not None
    for name in _HOOK_NAMES:
        path = _REPOSITORY_ROOT / ".githooks" / name
        data = path.read_bytes()
        _expect(data.startswith(b"#!/bin/sh\n") and data.endswith(b"\n"), f"{name} starts with #!/bin/sh")
        _expect(b"\r" not in data, f"{name} has LF line endings")
        _expect(os.name != "posix" or os.access(path, os.X_OK), f"{name} is executable")
        result = subprocess.run([shell, "-n", os.fspath(path)], capture_output=True, text=True, check=False)
        _expect(result.returncode == 0, f"sh -n {name}: {result.stderr}")


def _case_hooks_without_python(harness: _Harness) -> None:
    repository = harness.clone("NoPython")
    shell, git = shutil.which("sh"), shutil.which("git")
    _expect(shell is not None and git is not None, "sh and git are on PATH")
    assert shell is not None and git is not None
    only_git = harness.path("OnlyGit")
    only_git.mkdir()
    os.symlink(git, only_git / "git")
    message = harness.message_file(_message("Docs: Describe the probe", "2.1", "2"))
    for name, arguments in (("pre-commit", []), ("commit-msg", [os.fspath(message)]), ("pre-push", ["origin", "x"])):
        result = harness.process(repository, [shell, os.fspath(repository / ".githooks" / name), *arguments],
                                 {"PATH": os.fspath(only_git)})
        _expect_refused(result, "python3 was not found on PATH", f"{name} without python3")


def _case_pre_push(harness: _Harness) -> None:
    repository = harness.clone("PrePush")
    remote = harness.path("Remote.git")
    harness.git(harness.scratch, "init", "--quiet", "--bare", os.fspath(remote))
    # git drops GIT_CONFIG_COUNT and every '-c' for the receive-pack of a push to a local repository, so the remote
    # itself turns off the automatic maintenance that would outlive the push (OnyxGit.isolated_git_environment).
    harness.git(remote, "config", "receive.autogc", "false")
    harness.git(repository, "remote", "add", "public", os.fspath(remote))
    harness.clear_calls()
    _expect_success(harness.git_process(repository, "push", "--quiet", "public", "main"), "a push the check allows")
    _expect_equal(harness.calls(), [f"RunTests.py --check-origin public {remote}"], "the pre-push hook's command")
    refused = harness.git_process(repository, "push", "--quiet", "public", "main:refs/heads/refused",
                                  extra={"ONYX_PRECOMMIT_SELF_TEST_EXIT_RUNTESTS": "4"})
    _expect(refused.returncode != 0, "a refusal of RunTests.py --check-origin stops the push")
    _expect_equal(harness.git(remote, "for-each-ref", "refs/heads/refused"), "", "the refused ref on the remote")


# pre-commit and check


def _lint_violation_case(marker: str, call: str) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository = harness.clone(marker.title().replace("-", ""))
        head = harness.head(repository)
        harness.clear_calls()
        result = harness.gated_commit(repository, {"Onyx/Source/Onyx/Core/Probe.cpp": f"// {marker}\n"}, "2.1", "2")
        harness.refused(repository, result, head, marker, f"a staged {marker}")
        _expect(call in harness.calls(), f"the pre-commit hook ran '{call}': {harness.calls()}")

    return case


def _lint_calls(scope: str, build: bool) -> list[str]:
    """The four lints of check in order; build adds the 'cmake --build' that precedes Tidy.py for a C or C++ change."""
    calls = [call.format(scope=scope) for call in _LINT_CALLS]
    if build:
        calls.insert(1, f"cmake --build --preset {TIDY_PRESET}")
    return calls


def _case_check_staged(harness: _Harness) -> None:
    repository = harness.clone("CheckStaged")
    lints = _lint_calls("--staged", build=True)
    for relative, content, extra_calls in (
        ("Onyx/Source/Onyx/Core/Probe.cpp", "// probe\n", []),
        ("AGENTS.md", "# Agents, changed\n", ["CheckAgentDocs.py"]),
        ("Vendor/Vendor.json", "{ }\n", ["CheckAgentDocs.py", "Vendor.py verify"]),
    ):
        harness.write(repository, relative, content)
        harness.git(repository, "add", relative)
        harness.clear_calls()
        _expect_success(harness.script(repository, "PreCommit.py", "check", "--staged"), f"check --staged ({relative})")
        _expect_equal(harness.calls(), [*lints, *extra_calls], f"the checks for a staged {relative}")
    harness.git(repository, "reset", "--quiet")
    harness.write(repository, "docs/Notes.md", "notes\n")
    harness.git(repository, "add", "docs/Notes.md")
    harness.clear_calls()
    _expect_success(harness.script(repository, "PreCommit.py", "check", "--staged"), "check --staged (docs only)")
    _expect_equal(harness.calls(), _lint_calls("--staged", build=False), "a staged docs change builds nothing")
    harness.git(repository, "reset", "--quiet")
    harness.clear_calls()
    result = harness.script(repository, "PreCommit.py", "check", "--staged")
    _expect(result.returncode == 0 and "nothing to check" in result.stdout, "check --staged without staged files")
    _expect_equal(harness.calls(), [], "no check runs without staged files")


def _case_check_base(harness: _Harness) -> None:
    repository = harness.clone("CheckBase")
    harness.git(repository, "switch", "--quiet", "-c", "wp/2.1-probe")
    harness.write(repository, "AGENTS.md", "# Agents, changed but not staged\n")
    harness.write(repository, "Onyx/Source/Onyx/Core/New.cpp", "// untracked\n")
    harness.clear_calls()
    _expect_success(harness.script(repository, "PreCommit.py", "check", "--base", "main"), "check --base main")
    lints = _lint_calls("--changed --base main", build=True)
    _expect_equal(harness.calls(), [*lints, "CheckAgentDocs.py"], "the checks of check --base main")
    harness.write(repository, "Onyx/Source/Onyx/Core/Bad.cpp", "// FORMAT-VIOLATION\n")
    result = harness.script(repository, "PreCommit.py", "check", "--base", "main")
    _expect_refused(result, "Bad.cpp: FORMAT-VIOLATION", "an untracked file with a format violation")
    _expect_equal(harness.git(repository, "diff", "--cached", "--name-only"), "", "the index after check --base")
    _expect_equal(harness.script(repository, "PreCommit.py", "check", "--base", "no-such-ref").returncode, EXIT_USAGE,
                  "check --base with an unknown REF")


def _case_check_configures_tidy(harness: _Harness) -> None:
    repository = harness.clone("Configure")
    OnyxGit.remove_tree(repository / "build")
    harness.write(repository, "Onyx/Source/Onyx/Core/Probe.cpp", "// probe\n")
    harness.git(repository, "add", "--all")
    harness.clear_calls()
    _expect_success(harness.script(repository, "PreCommit.py", "check", "--staged"), "check with an unconfigured build")
    _expect_equal(harness.calls()[1:4],
                  ["cmake --preset linux-clang-debug", "cmake --build --preset linux-clang-debug",
                   "Tidy.py --preset linux-clang-debug --staged"],
                  "configure, build, then tidy")
    _expect((repository / "build" / TIDY_PRESET / "CMakeCache.txt").is_file(), "build/linux-clang-debug configured")
    OnyxGit.remove_tree(repository / "build")
    harness.clear_calls()
    result = harness.script(repository, "PreCommit.py", "check", "--staged",
                            extra={"ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE": "1"})
    _expect_refused(result, "build/linux-clang-debug could not be configured", "a failing configure")
    _expect(not any(call.startswith("Tidy.py") for call in harness.calls()), "Tidy.py does not run unconfigured")
    harness.clear_calls()
    result = harness.script(repository, "PreCommit.py", "check", "--staged",
                            extra={"ONYX_PRECOMMIT_SELF_TEST_EXIT_CMAKE_BUILD": "1"})
    _expect_refused(result, "build/linux-clang-debug could not be built", "a failing build")
    _expect(not any(call.startswith("Tidy.py") for call in harness.calls()), "Tidy.py does not run on a failed build")


def _case_check_work_package(harness: _Harness) -> None:
    repository = harness.clone("CheckWorkPackage")
    created = harness.script(repository, "NewWorkPackage.py", "create", "2.2", "core", "--owned",
                             "Onyx/Source/Onyx/Core/**/*.cpp")
    _expect_success(created, "NewWorkPackage.py create 2.2")
    worktree = repository / ".claude" / "worktrees" / "wp-2.2"
    harness.write(worktree, "Onyx/Source/Onyx/Core/Owned.cpp", "// owned\n")
    harness.git(worktree, "add", "--all")
    result = harness.script(worktree, "PreCommit.py", "check", "--staged")
    _expect_success(result, "check --staged of an owned change in the WP worktree")
    _expect("NewWorkPackage.py check" in result.stdout, "check runs NewWorkPackage.py check in a WP worktree")
    harness.write(worktree, "docs/Unowned.md", "not owned\n")
    harness.git(worktree, "add", "--all")
    _expect_refused(harness.script(worktree, "PreCommit.py", "check", "--staged"), "docs/Unowned.md",
                    "an unowned path in the WP worktree")
    harness.clear_calls()
    _expect_success(harness.script(repository, "PreCommit.py", "check", "--base", "main"), "check in the main checkout")


def _case_check_missing_script(harness: _Harness) -> None:
    repository = harness.clone("MissingScript")
    (repository / "Scripts" / "CheckLayering.py").unlink()
    harness.write(repository, "Onyx/Source/Onyx/Core/Probe.cpp", "// probe\n")
    harness.git(repository, "add", "Onyx/Source/Onyx/Core/Probe.cpp")
    result = harness.script(repository, "PreCommit.py", "check", "--staged")
    _expect_equal(result.returncode, EXIT_ENVIRONMENT, "the exit code without Scripts/CheckLayering.py")
    _expect("Scripts/CheckLayering.py does not exist" in _output(result), "the message names the missing script")


# commit-msg


def _case_bad_subject(harness: _Harness) -> None:
    repository = harness.clone("Subjects")
    for subject, fragment in (
        ("Add the probe without an area", "is not '<Area>: <summary>'"),
        ("Gameplay: Add the probe", "the Area 'Gameplay'"),
        ("Docs:Add the probe", "is not '<Area>: <summary>'"),
        ("Docs: " + "A" + "b" * 66, "the subject has 73 characters"),
    ):
        head = harness.head(repository)
        result = harness.gated_commit(repository, {"docs/Probe.md": f"{subject}\n"}, "2.1", "2", subject=subject)
        harness.refused(repository, result, head, fragment, f"the subject '{subject}'")
    head = harness.head(repository)
    harness.write(repository, "docs/Probe.md", "no blank line\n")
    harness.gate(repository)
    harness.review(repository, "2.1")
    harness.git(repository, "add", "--all")
    message = _message("Docs: Describe the probe", "2.1", "2").replace("\n\n", "\n", 1)
    harness.refused(repository, harness.commit(repository, message), head, "followed by a blank line", "no blank line")
    longest = "Docs: " + "A" + "b" * 65
    _expect_success(harness.gated_commit(repository, {"docs/Probe.md": "72\n"}, "2.1", "2", subject=longest),
                    "a subject of exactly 72 characters")


def _case_missing_author_trailers(harness: _Harness) -> None:
    repository = harness.clone("AuthorTrailers")
    for value, phase, extra, fragment in (
        ("2.1", None, (), "the author's 'Phase:' trailer is missing"),
        (None, "2", (), "the author's 'Work-Package:' trailer is missing"),
        ("2.1", "2", ("Work-Package: 2.1",), "'Work-Package:' appears 2 times"),
        ("2.1", "2", ("work-package: 2.1",), "must be written 'Work-Package'"),
    ):
        head = harness.head(repository)
        result = harness.gated_commit(repository, {"docs/Probe.md": f"{fragment}\n"}, value, phase, scope="2.1",
                                      extra=extra)
        harness.refused(repository, result, head, fragment, fragment)
    head = harness.head(repository)
    harness.write(repository, "docs/Probe.md", "subject only\n")
    harness.git(repository, "add", "--all")
    harness.refused(repository, harness.commit(repository, "Docs: Describe the probe\n"), head, "trailer block",
                    "a message without trailers")


def _case_generated_trailers_by_hand(harness: _Harness) -> None:
    repository = harness.clone("HandWritten")
    for extra in (("Tests: wp gate passed, 7 passed in 2 steps, tree " + "0" * 40,), ("Reviewed-by: reviewer-a",)):
        head = harness.head(repository)
        result = harness.gated_commit(repository, {"docs/Probe.md": f"{extra[0]}\n"}, "2.1", "2", extra=extra)
        key = extra[0].partition(":")[0]
        harness.refused(repository, result, head, f"the '{key}:' trailer is written by the hook",
                        f"a hand-written {key}")
    result = harness.gated_commit(repository, {"docs/Probe.md": "attribution\n"}, "2.1", "2",
                                  extra=("Signed-off-by: Onyx Self-Test <self-test@onyx.invalid>",))
    _expect_success(result, "harness attribution trailers (Co-Authored-By, Signed-off-by)")


def _form_case(accepted: tuple[str, str], refused: tuple[str, str, str]) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository = harness.clone(f"Form{accepted[0]}")
        value, phase = accepted
        _expect_success(harness.gated_commit(repository, {"docs/Accepted.md": f"{value}\n"}, value, phase),
                        f"Work-Package: {value} with Phase: {phase}")
        _expect_equal(OnyxGit.commit_trailers(repository, "HEAD")["Work-Package"], [value], "the committed value")
        bad_value, bad_phase, fragment = refused
        head = harness.head(repository)
        result = harness.gated_commit(repository, {"docs/Refused.md": f"{bad_value}\n"}, bad_value, bad_phase,
                                      scope=value)
        harness.refused(repository, result, head, fragment, f"Work-Package: {bad_value} with Phase: {bad_phase}")

    return case


def _case_env_current_phase(harness: _Harness) -> None:
    repository = harness.clone("EnvPhase")
    head = harness.head(repository)
    result = harness.gated_commit(repository, {"docs/Env.md": "phase 1\n"}, "env-2026-12-03", "1")
    harness.refused(repository, result, head, "is not the current phase", "env- naming the closed phase 1")
    harness.git(repository, "tag", "phase-2")
    head = harness.head(repository)
    result = harness.gated_commit(repository, {"docs/Env.md": "phase 2, closed\n"}, "env-2026-12-04", "2")
    harness.refused(repository, result, head, "so the next phase is open: 3", "env- after the phase-2 tag")
    _expect_success(harness.gated_commit(repository, {"docs/Env.md": "phase 3\n"}, "env-2026-12-04", "3"),
                    "env- naming the next phase after the phase-2 tag")
    for number in range(3, 10):
        harness.git(repository, "tag", f"phase-{number}")
    _expect_success(harness.gated_commit(repository, {"docs/Env.md": "phase 11\n"}, "env-2026-12-05", "11"),
                    "env- naming phase 11 after the phase-9 tag (10 and 11 may swap)")


def _case_no_gate_record(harness: _Harness) -> None:
    repository = harness.clone("NoGate")
    head = harness.head(repository)
    result = harness.gated_commit(repository, {"docs/Probe.md": "probe\n"}, "2.1", "2", gate=False)
    harness.refused(repository, result, head, "no wp GateRecord exists for the staged tree", "no GateRecord")
    harness.gate(repository, tree=OnyxGit.commit_tree(repository, "HEAD"))
    message = _message("Docs: Describe the probe", "2.1", "2")
    harness.refused(repository, harness.commit(repository, message), head, "no wp GateRecord exists",
                    "a GateRecord of another tree")
    harness.gate(repository, gate="phase")
    harness.refused(repository, harness.commit(repository, message), head, "no wp GateRecord exists",
                    "only a phase record of the staged tree")
    harness.gate(repository, result="Failed")
    harness.refused(repository, harness.commit(repository, message), head, "the newest wp gate run of the staged tree",
                    "a failed wp gate")
    tree = harness.gate(repository)
    _expect(not OnyxGit.failed_gate_record_path(repository, tree, "wp").exists(), "a passed run removes the failed one")
    harness.gate(repository, result="Failed")
    _expect(OnyxGit.gate_record_path(repository, tree, "wp").is_file(), "a failed rerun keeps the passed record")
    harness.refused(repository, harness.commit(repository, message), head, "the newest wp gate run of the staged tree",
                    "a failed rerun after a passed run")
    harness.gate(repository)
    harness.gate(repository, result="Failed", raw=True)
    harness.refused(repository, harness.commit(repository, message), head, "did not pass",
                    "a record changed by hand to Result Failed")
    harness.gate(repository)
    _expect_success(harness.commit(repository, message), "the commit once the newest run passed")


def _case_no_review_record(harness: _Harness) -> None:
    repository = harness.clone("NoReview")
    head = harness.head(repository)
    message = _message("Docs: Describe the probe", "2.1", "2")
    result = harness.gated_commit(repository, {"docs/Probe.md": "probe\n"}, "2.1", "2", review=False)
    harness.refused(repository, result, head, "no approve ReviewRecord has scope 2.1", "no ReviewRecord")
    harness.review(repository, "2.1", verdict="changes")
    harness.refused(repository, harness.commit(repository, message), head, "2.1-changes-", "a changes verdict")
    harness.review(repository, "2.2")
    harness.refused(repository, harness.commit(repository, message), head, "no approve ReviewRecord has scope 2.1",
                    "an approve of another scope")
    harness.review(repository, "2.1")
    harness.write(repository, "docs/Probe.md", "changed after the review\n")
    harness.gate(repository)
    harness.git(repository, "add", "--all")
    harness.refused(repository, harness.commit(repository, message), head, "no approve ReviewRecord has scope 2.1",
                    "a change made after the review")


def _case_newest_verdict(harness: _Harness) -> None:
    """The newest verdict on a scope and patch wins: a later changes verdict revokes an approve of the same patch."""
    repository = harness.clone("NewestVerdict")
    head = harness.head(repository)
    harness.write(repository, "docs/Probe.md", "probe\n")
    harness.gate(repository)
    harness.review(repository, "2.1", reviewer="reviewer-a")
    later = harness.review(repository, "2.1", verdict="changes", reviewer="reviewer-b")
    _expect("removed 2.1-approve-" in later.stdout, f"the changes verdict revokes the approve:\n{later.stdout}")
    names = sorted(path.name for path in OnyxGit.records_dir(repository, OnyxGit.REVIEWS).iterdir())
    _expect(len(names) == 1 and names[0].startswith("2.1-changes-"), f"only the changes verdict stays: {names}")
    harness.git(repository, "add", "--all")
    message = _message("Docs: Describe the probe", "2.1", "2")
    harness.refused(repository, harness.commit(repository, message), head, "2.1-changes-",
                    "an approve revoked by a later changes verdict")
    state = OnyxGit.working_tree_state(repository, "main")
    approve = ReviewRecord("approve", "reviewer-a", "2.1", state.patch_id, state.tree_hash)
    OnyxJSON.write_file(OnyxGit.review_record_path(repository, approve.record_id()), approve.to_json())
    harness.refused(repository, harness.commit(repository, message), head,
                    "a changes verdict of this very patch stands",
                    "an approve beside a changes verdict of the same patch")
    again = harness.review(repository, "2.1", reviewer="reviewer-b")
    _expect("removed 2.1-changes-" in again.stdout, f"a later approve replaces the changes verdict:\n{again.stdout}")
    _expect_success(harness.commit(repository, message), "the commit once the newest verdict approves")


def _case_merge_refused(harness: _Harness) -> None:
    """A merge commit is refused by commit-msg, concluded with 'git commit' or made by 'git merge' itself."""
    repository = harness.clone("MergeRefused")
    harness.git(repository, "switch", "--quiet", "-c", "side")
    harness.write(repository, "docs/Side.md", "side\n")
    harness.git(repository, "add", "--all")
    harness.commit_without_hooks(repository, _message("Docs: Add the side note", "2.1", "2"))
    harness.git(repository, "switch", "--quiet", "main")
    harness.write(repository, "docs/Main.md", "main\n")
    harness.git(repository, "add", "--all")
    harness.commit_without_hooks(repository, _message("Docs: Add the main note", "2.2", "2"))
    head = harness.head(repository)
    _expect_success(harness.git_process(repository, "merge", "--quiet", "--no-ff", "--no-commit", "side"),
                    "merge --no-commit")
    tree = harness.git(repository, "write-tree").strip()
    harness.gate(repository, tree=tree)
    patch_id = OnyxGit.staged_patch_id(repository)
    record = ReviewRecord("approve", _REVIEWER, "2.3", patch_id, tree)
    OnyxJSON.write_file(OnyxGit.review_record_path(repository, record.record_id()), record.to_json())
    message = _message("Docs: Merge the side note", "2.3", "2")
    harness.refused(repository, harness.commit(repository, message), head, "a merge commit (MERGE_HEAD exists)",
                    "a merge concluded with git commit")
    harness.git(repository, "merge", "--abort")
    direct = harness.git_process(repository, "merge", "--quiet", "--no-ff", "-m", message, "side")
    harness.refused(repository, direct, head, "a merge commit (MERGE_HEAD exists)", "git merge --no-ff")
    harness.git(repository, "merge", "--abort")


def _case_post_commit(harness: _Harness) -> None:
    """post-commit is silent after a valid commit and names an amend with a fresh message, which commit-msg could not
    tell from a new commit."""
    repository = harness.clone("PostCommit")
    harness.git(repository, "switch", "--quiet", "-c", "wp/2.1-probe")
    first = harness.gated_commit(repository, {"docs/B.md": "b\n"}, "2.1", "2")
    _expect_success(first, "the first commit")
    _expect("post-commit" not in _output(first), f"post-commit is silent after a valid commit:\n{_output(first)}")
    harness.write(repository, "docs/B.md", "b, amended\n")
    harness.gate(repository)
    _expect_success(harness.script(repository, "PreCommit.py", "record-review", "--verdict", "approve", "--reviewer",
                                   _REVIEWER, "--scope", "2.1", "--base", "HEAD"), "a review of the amend's delta")
    harness.git(repository, "add", "--all")
    amended = harness.commit(repository, _message("Docs: Describe the probe", "2.1", "2"), "--amend")
    _expect_success(amended, "git keeps the amended commit")
    output = _output(amended)
    for fragment in ("PreCommit post-commit: the commit", "is not the commit's patch-id", "git reset --soft HEAD@{1}"):
        _expect(fragment in output, f"'{fragment}' in the post-commit report:\n{output}")
    direct = harness.script(repository, "PreCommit.py", "post-commit")
    _expect_equal(direct.returncode, EXIT_FAILED, f"post-commit on the amended HEAD:\n{_output(direct)}")
    harness.git(repository, "reset", "--quiet", "--soft", "HEAD@{1}")
    _expect_success(harness.script(repository, "PreCommit.py", "post-commit"), "post-commit after taking it back")


def _case_untracked_review(harness: _Harness) -> None:
    repository = harness.clone("Untracked")
    harness.git(repository, "switch", "--quiet", "-c", "wp/2.1-probe")
    harness.write(repository, "Tests/Lint/Probe/Probe.txt", "a new, untracked file\n")
    _expect_equal(harness.git(repository, "status", "--porcelain"), "?? Tests/\n", "the change is untracked")
    reviewed = OnyxGit.working_tree_patch_id(repository, "main")
    harness.review(repository, "2.1")
    harness.gate(repository)
    harness.git(repository, "add", "--all")
    _expect_success(harness.commit(repository, _message("Tests: Add the probe", "2.1", "2")), "the commit of the file")
    _expect_equal(OnyxGit.commit_patch_id(repository, "HEAD"), reviewed, "the commit's patch-id")


def _rebase_case(conflict: bool) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository = harness.clone("Conflict" if conflict else "Rebase")
        harness.git(repository, "switch", "--quiet", "-c", "wp/2.1-probe")
        harness.write(repository, "docs/Design.md", _DESIGN.replace("Line 10\n", "Line 10 (WP)\n"))
        harness.write(repository, "Onyx/Source/Onyx/Core/Probe.cpp", "// untracked\n")
        harness.review(repository, "2.1")
        main_checkout = harness.path("MainCheckout")
        harness.git(repository, "worktree", "add", "--quiet", os.fspath(main_checkout), "main")
        harness.prepare(main_checkout)
        files = (
            {"docs/Design.md": _DESIGN.replace("Line 10\n", "Line 10 (main)\n")}
            if conflict
            else {"Onyx/Source/Onyx/Core/Base.h": "#pragma once\n// main moved on\n"}
        )
        _expect_success(harness.gated_commit(main_checkout, files, "2.2", "2", subject="Core: Move main on"),
                        "the commit that moves main on")
        harness.git(repository, "stash", "push", "--quiet", "--include-untracked")
        harness.git(repository, "merge", "--quiet", "--ff-only", "main")
        popped = harness.git_process(repository, "stash", "pop", "--quiet")
        message = _message("Docs: Describe the probe", "2.1", "2")
        if not conflict:
            _expect_success(popped, "the conflict-free stash pop")
            harness.gate(repository)
            harness.git(repository, "add", "--all")
            _expect_success(harness.commit(repository, message), "the commit after a conflict-free rebase")
            return
        _expect(popped.returncode != 0, "the rebase conflicts")
        harness.write(repository, "docs/Design.md", _DESIGN.replace("Line 10\n", "Line 10 (WP and main)\n"))
        harness.git(repository, "add", "--all")
        harness.git(repository, "stash", "drop", "--quiet")
        harness.gate(repository)
        head = harness.head(repository)
        harness.refused(repository, harness.commit(repository, message), head, "no approve ReviewRecord",
                        "the commit after a resolved conflict")

    return case


def _case_generated_trailers(harness: _Harness) -> None:
    repository = harness.clone("Generated")
    _expect_success(harness.gated_commit(repository, {"docs/Probe.md": "probe\n"}, "2.1", "2"), "the commit")
    block = OnyxGit.trailer_block(OnyxGit.commit_message(repository, "HEAD")) or []
    _expect_equal([key for key, _value in block], ["Phase", "Work-Package", "Co-Authored-By", "Tests", "Reviewed-by"],
                  "one trailer block, the generated trailers last")
    tree = OnyxGit.commit_tree(repository, "HEAD")
    patch_id = OnyxGit.commit_patch_id(repository, "HEAD")
    records = [path.name for path in OnyxGit.records_dir(repository, OnyxGit.REVIEWS).iterdir()]
    _expect_equal(len(records), 1, "one ReviewRecord")
    trailers = dict(block)
    _expect_equal(trailers["Tests"], f"wp gate passed, 7 passed in 2 steps, tree {tree}", "the Tests: trailer")
    _expect_equal(trailers["Reviewed-by"], f"{_REVIEWER} (review {records[0]}, patch {patch_id}, scope 2.1)",
                  "the Reviewed-by: trailer")
    _expect_success(harness.audit(repository), "the audit of the accepted commit")


def _case_comments_and_scissors(harness: _Harness) -> None:
    """The hook commits exactly the message it judged, comments and a scissors part removed, whatever cleanup mode git
    uses: an edited message (strip), -F and -m without an editor (whitespace, which keeps '#' lines) and verbatim."""
    repository = harness.clone("Comments")
    editor = {"GIT_EDITOR": "true"}
    body = _message("Docs: Describe the probe", "2.1", "2")
    keys = ["Phase", "Work-Package", "Co-Authored-By", "Tests", "Reviewed-by"]
    cases: tuple[tuple[str, str, list[str], dict[str, str]], ...] = (
        ("an edited message with comments", "# A comment line of the author\n" + body, ["-e"], editor),
        ("an edited message with a scissors part", "# A comment line of the author\n" + body, ["-e", "-v"], editor),
        ("-F without an editor and a leading comment line", "# Release notes\n" + body, [], {}),
        ("-F without an editor and a comment line after the trailers", body + "#123 is the issue\n", [], {}),
        ("-F with --cleanup=verbatim", "# Release notes\n" + body + "# A note after the trailers\n",
         ["--cleanup=verbatim"], {}),
        ("-m without an editor and a comment line after the trailers", body + "#123 is the issue\n", ["-m"], {}),
    )
    for number, (name, message, options, extra) in enumerate(cases, 1):
        harness.write(repository, "docs/Probe.md", f"{number}: {name}\nPhase: 9\n")
        harness.gate(repository)
        harness.review(repository, "2.1")
        harness.git(repository, "add", "--all")
        if options == ["-m"]:
            arguments = ["-m", message]
        else:
            arguments = ["-F", os.fspath(harness.message_file(message)), *options]
        result = harness.git_process(repository, "commit", "--quiet", *arguments, extra=extra)
        _expect_success(result, name)
        committed = OnyxGit.commit_message(repository, "HEAD")
        _expect(committed.startswith("Docs: Describe the probe\n\nWhy and what.\n\n"),
                f"{name}: the committed message starts with the judged subject:\n{committed}")
        _expect("#" not in committed and "Phase: 9" not in committed,
                f"{name}: comment lines and the scissors part are not committed:\n{committed}")
        _expect_equal([key for key, _value in OnyxGit.trailer_block(committed) or []], keys, f"trailers ({name})")
    _expect_success(harness.audit(repository), "the audit of the commits made in every cleanup mode")
    harness.git(repository, "config", "core.commentChar", "auto")
    harness.write(repository, "docs/Probe.md", "auto\n")
    harness.gate(repository)
    harness.review(repository, "2.1")
    harness.git(repository, "add", "--all")
    result = harness.commit(repository, _message("Docs: Describe the probe", "2.1", "2"))
    _expect_refused(result, "core.commentChar is 'auto'", "core.commentChar=auto")


# record-review


def _case_record_review(harness: _Harness) -> None:
    repository = harness.clone("RecordReview")
    for arguments, status in (
        (["--verdict", "approve", "--reviewer", _REVIEWER, "--scope", "2.x"], EXIT_USAGE),
        (["--verdict", "approve", "--reviewer", "someone@example.com", "--scope", "2.1"], EXIT_USAGE),
        (["--verdict", "maybe", "--reviewer", _REVIEWER, "--scope", "2.1"], EXIT_USAGE),
        (["--verdict", "approve", "--reviewer", _REVIEWER, "--scope", "2.1"], EXIT_FAILED),
        (["--verdict", "approve", "--reviewer", _REVIEWER, "--scope", "2.1", "--base", "missing"], EXIT_USAGE),
    ):
        result = harness.script(repository, "PreCommit.py", "record-review", *arguments)
        _expect_equal(result.returncode, status, f"record-review {' '.join(arguments)}")
    linked = harness.path("Linked")
    harness.git(repository, "worktree", "add", "--quiet", "-b", "wp/2.1-probe", os.fspath(linked))
    harness.write(linked, "docs/Design.md", _DESIGN + "Line 21\n")
    harness.write(linked, "docs/New.md", "untracked\n")
    index_before = (OnyxGit.git_dir(linked) / "index").read_bytes()
    result = harness.script(linked, "PreCommit.py", "record-review", "--verdict", "changes", "--reviewer",
                            "fresh-context reviewer", "--scope", "2.1")
    _expect_success(result, "record-review in a linked worktree")
    _expect_equal((OnyxGit.git_dir(linked) / "index").read_bytes(), index_before, "the real index")
    paths = list(OnyxGit.records_dir(repository, OnyxGit.REVIEWS).iterdir())
    _expect_equal(len(paths), 1, "one ReviewRecord in the common directory")
    record = read_review_record(paths[0])
    state = OnyxGit.working_tree_state(linked, "main")
    _expect_equal(record, ReviewRecord("changes", "fresh-context reviewer", "2.1", state.patch_id, state.tree_hash),
                  "the ReviewRecord")
    _expect_equal(paths[0].name, record.record_id(), "the record id is the file name")
    _expect(paths[0].name in result.stdout, "record-review prints the record id")


# audit


def _audit_fixture(harness: _Harness) -> dict[str, Path | str]:
    """The original repository: the bootstrap, gated commits 2.1 and 2.2, and the branches bad/trailerless (a fourth
    commit with author trailers only), bad/copied (2.2's message on another change) and bad/tree (2.2 cherry-picked
    onto the bootstrap, so its patch-id still matches but its tree does not)."""
    if harness._audit is not None:
        return harness._audit
    origin = harness.clone("AuditOrigin")
    files = {"Vendor/Asio/asio.hpp": "// asio\n", "Onyx/CMakeLists.txt": "# edge\n"}
    _expect_success(harness.gated_commit(origin, files, "2.1", "2", subject="Vendor: Add asio"), "the 2.1 commit")
    _expect_success(harness.gated_commit(origin, {"Onyx/Source/Onyx/Core/Log.cpp": "// log\n"}, "2.2", "2",
                                         subject="Core: Add the log"), "the 2.2 commit")
    commit_22 = harness.head(origin)
    harness.git(origin, "switch", "--quiet", "-c", "bad/trailerless", "main")
    harness.write(origin, "docs/Unreviewed.md", "unreviewed\n")
    harness.git(origin, "add", "--all")
    harness.commit_without_hooks(origin, _message("Docs: Add an unreviewed note", "2.4", "2"))
    harness.git(origin, "switch", "--quiet", "-c", "bad/copied", "main")
    harness.write(origin, "docs/Copied.md", "copied trailers\n")
    harness.git(origin, "add", "--all")
    harness.commit_without_hooks(origin, OnyxGit.commit_message(origin, commit_22))
    harness.git(origin, "switch", "--quiet", "-c", "bad/tree", "main~2")
    harness.git(origin, "-c", f"core.hooksPath={harness.no_hooks}", "cherry-pick", commit_22)
    harness.git(origin, "switch", "--quiet", "main")
    first = OnyxGit.commit_trailers(origin, "main~1")["Reviewed-by"][0]
    harness._audit = {"origin": origin, "record": first.split("(review ", 1)[1].split(",", 1)[0],
                      "tree": OnyxGit.commit_tree(origin, "main")}
    return harness._audit


def _audit_repository(harness: _Harness, kind: str) -> tuple[Path, str]:
    """A repository of the given kind and the prefix of the bad branches in it."""
    fixture = _audit_fixture(harness)
    origin = fixture["origin"]
    assert isinstance(origin, Path)
    if kind == "original":
        return origin, ""
    cache = harness.scratch / f"Audit-{kind}"
    if cache.exists():
        return Path(cache.read_text(encoding="utf-8")), "origin/"
    repository = harness.clone(f"Audit{kind.title()}", origin, prepare=kind == "own")
    if kind == "gates":
        tree = OnyxGit.commit_tree(repository, "main")
        harness.gate(repository, tree, gate="phase")
        harness.gate(repository, tree, gate="release")
    if kind == "own":
        _expect_success(harness.gated_commit(repository, {"Onyx/Source/Onyx/Platform/Probe.cpp": "// own\n"}, "2.4",
                                             "2", subject="Platform: Add the probe"), "the clone's own commit")
    cache.write_text(os.fspath(repository), encoding="utf-8")
    return repository, "origin/"


_AUDIT_KINDS: Final = (
    ("original", "the original repository (records present)"),
    ("fresh", "a fresh clone without records"),
    ("gates", "a clone with phase and release GateRecords"),
    ("own", "a clone that committed its own work package"),
)


def _audit_valid_case(kind: str) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository, _prefix = _audit_repository(harness, kind)
        result = harness.audit(repository)
        _expect_success(result, "the audit of main")
        _expect("every commit is valid" in result.stdout, f"the audit's verdict:\n{result.stdout}")

    return case


def _audit_invalid_case(
    kind: str, branch: str, fragments: Sequence[str], absent: str = ""
) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository, prefix = _audit_repository(harness, kind)
        result = harness.audit(repository, f"{prefix}bad/{branch}")
        _expect_equal(result.returncode, EXIT_FAILED, f"the audit of bad/{branch}:\n{_output(result)}")
        for fragment in fragments:
            _expect(fragment in result.stdout, f"'{fragment}' in the audit of bad/{branch}:\n{result.stdout}")
        _expect(not absent or absent not in result.stdout, f"no '{absent}' in the audit of bad/{branch}")

    return case


def _audit_contradiction_case(kind: str) -> Callable[[_Harness], None]:
    def case(harness: _Harness) -> None:
        repository, _prefix = _audit_repository(harness, kind)
        fixture = _audit_fixture(harness)
        tree = OnyxGit.commit_tree(repository, "main")
        if kind == "gates":
            path = OnyxGit.gate_record_path(repository, tree, "wp")
        elif kind == "own":
            path = next(iter(sorted(OnyxGit.records_dir(repository, OnyxGit.REVIEWS).iterdir())))
        else:
            path = OnyxGit.review_record_path(repository, str(fixture["record"]))
        original = path.read_bytes() if path.is_file() else None
        if kind == "gates":
            harness.gate(repository, tree, result="Failed", raw=True)
        else:
            record = (read_review_record(path) if original is not None
                      else ReviewRecord("approve", _REVIEWER, "2.1", "0" * 40, "0" * 40))
            OnyxJSON.write_file(path, ReviewRecord("changes", record.reviewer, record.scope, record.patch_id,
                                                   record.tree_hash).to_json())
        result = harness.audit(repository)
        _expect_equal(result.returncode, EXIT_FAILED, f"the audit with a contradicting record:\n{result.stdout}")
        _expect("contradicts the commit" in result.stdout, f"the contradiction is reported:\n{result.stdout}")
        if original is None:
            path.unlink()
        else:
            path.write_bytes(original)
        _expect_success(harness.audit(repository), "the audit after the record was restored")
        # A later failed run of the commit's tree (a first-test WP's fresh worktree, a rerun after a toolchain update)
        # lands beside the passed record and contradicts nothing.
        harness.gate(repository, tree, result="Failed")
        failed = OnyxGit.failed_gate_record_path(repository, tree, "wp")
        _expect(failed.is_file(), "the failed run is stored as <tree>-wp.failed.json")
        _expect_success(harness.audit(repository), "the audit after a later failed run of the commit's tree")
        failed.unlink()

    return case


def _bootstrap_repository(harness: _Harness, name: str, *, review: Sequence[bool] = (True, True, True),
                          extra: bool = False) -> Path:
    repository = harness.path(name)
    repository.mkdir()
    harness.git(repository, "init", "--quiet")
    plan = [
        ("docs/Design.md", "Docs: Add the design", "1.gate", "1"),
        ("CMakeLists.txt", "Build: Add CMake", "2.0", "2"),
    ]
    if extra:
        plan.append(("Vendor/Extra.txt", "Vendor: Add an extra commit", "2.1", "2"))
    plan.append((HOOK_PATH, "Tools: Add the commit gate", "2.3", "2"))
    for index, (relative, subject, value, phase) in enumerate(plan):
        harness.write(repository, relative, f"{subject}\n")
        harness.git(repository, "add", "--all")
        harness.commit_without_hooks(repository, _bootstrap_message(subject, value, phase, review[min(index, 2)]))
    return repository


def _case_audit_bootstrap(harness: _Harness) -> None:
    _expect_success(harness.audit(_bootstrap_repository(harness, "Bootstrap")), "exactly the three bootstrap commits")
    _expect_success(harness.audit(harness.template()), "the template's bootstrap with the real hooks")
    missing_review = harness.audit(_bootstrap_repository(harness, "NoReviewLine", review=(True, False, True)))
    _expect_refused(missing_review, "has no 'Bootstrap review: approve by <reviewer>' line", "a missing review line")
    extra = harness.audit(_bootstrap_repository(harness, "ExtraBootstrap", extra=True))
    _expect_refused(extra, "not exactly the 3 bootstrap commits", "a fourth commit before the hooks commit")
    no_hooks = harness.path("NoHooksCommit")
    no_hooks.mkdir()
    harness.git(no_hooks, "init", "--quiet")
    harness.write(no_hooks, "README.md", "readme\n")
    harness.git(no_hooks, "add", "--all")
    harness.commit_without_hooks(no_hooks, _bootstrap_message("Docs: Add the readme", "1.gate", "1"))
    _expect_refused(harness.audit(no_hooks), "no commit adds .githooks/commit-msg", "a history without the hooks")
    _expect_equal(harness.audit(no_hooks, "no-such-ref").returncode, EXIT_USAGE, "audit of an unknown REF")


def _case_audit_merge(harness: _Harness) -> None:
    repository = harness.clone("Merge")
    harness.git(repository, "switch", "--quiet", "-c", "side")
    harness.write(repository, "docs/Side.md", "side\n")
    harness.git(repository, "add", "--all")
    harness.commit_without_hooks(repository, _message("Docs: Add the side note", "2.1", "2"))
    harness.git(repository, "switch", "--quiet", "main")
    harness.write(repository, "docs/Main.md", "main\n")
    harness.git(repository, "add", "--all")
    harness.commit_without_hooks(repository, _message("Docs: Add the main note", "2.2", "2"))
    harness.git(repository, "-c", f"core.hooksPath={harness.no_hooks}", "merge", "--quiet", "--no-ff", "-m",
                _message("Docs: Merge the side note", "2.3", "2"), "side")
    _expect_refused(harness.audit(repository), "a merge commit", "a merge commit after the bootstrap")


# NewWorkPackage


def _case_target_cmake(harness: _Harness) -> None:
    repository = harness.clone("TargetCMake")
    created = harness.script(repository, "NewWorkPackage.py", "create", "2.1", "vendoring", "--owned", "Vendor/**",
                             "--target-cmake")
    _expect_success(created, "create 2.1 --target-cmake")
    worktree = repository / ".claude" / "worktrees" / "wp-2.1"
    document = OnyxGit.read_work_package_document(worktree)
    _expect(document is not None and document.owns_target_cmake, "OwnsTargetCMake in OnyxWorkPackage.json")
    refused = harness.script(repository, "NewWorkPackage.py", "create", "2.2", "core", "--owned",
                             "Onyx/Source/Onyx/Core/**/*.cpp", "--target-cmake")
    _expect_equal(refused.returncode, EXIT_USAGE, f"create 2.2 --target-cmake:\n{_output(refused)}")
    _expect("--target-cmake" in refused.stderr, "the refusal names --target-cmake")
    _expect(not (repository / ".claude" / "worktrees" / "wp-2.2").exists(), "no worktree for the refused 2.2")
    _expect_equal(harness.git(repository, "branch", "--list", "wp/2.2-*"), "", "no branch for the refused 2.2")


def _case_git_minimum(harness: _Harness) -> None:
    """A git older than Tools.Git.Minimum of the checkout's Scripts/ToolVersions.json: both scripts exit 4."""
    repository = harness.clone("GitMinimum")
    path = repository / "Scripts" / "ToolVersions.json"
    document = OnyxJSON.read_file(path)
    assert isinstance(document, dict)
    version = OnyxGit.git_version()
    newer = f"{version[0]}.{version[1]}.{version[2] + 1}"
    document["Tools"]["Git"]["Minimum"] = newer
    OnyxJSON.write_file(path, document)
    for name, arguments in (("PreCommit.py", ("check", "--staged")), ("NewWorkPackage.py", ("list",))):
        result = harness.script(repository, name, *arguments)
        what = f"{name} {' '.join(arguments)} with a git below the minimum"
        _expect_equal(result.returncode, EXIT_ENVIRONMENT, f"{what}:\n{_output(result)}")
        _expect(f"git {newer} or newer is required" in result.stderr, f"{what} names the minimum:\n{_output(result)}")


def _self_test_cases() -> list[tuple[str, Callable[[_Harness], None]]]:
    cases: list[tuple[str, Callable[[_Harness], None]]] = [
        ("git older than Tools.Git.Minimum of Scripts/ToolVersions.json: PreCommit.py and NewWorkPackage.py exit 4",
         _case_git_minimum),
        ("hooks: POSIX sh syntax (sh -n), LF line endings, executable", _case_hook_files),
        ("hooks: each refuses clearly when python3 is not on PATH", _case_hooks_without_python),
        ("pre-push: runs RunTests.py --check-origin REMOTE URL; a refusal stops the push", _case_pre_push),
        ("pre-commit: a format violation in a staged file refuses the commit",
         _lint_violation_case("FORMAT-VIOLATION", "Format.py --check --staged")),
        ("pre-commit: a tidy violation in a staged file refuses the commit",
         _lint_violation_case("TIDY-VIOLATION", "Tidy.py --preset linux-clang-debug --staged")),
        ("pre-commit: a layering violation in a staged file refuses the commit",
         _lint_violation_case("LAYERING-VIOLATION", "CheckLayering.py --staged")),
        ("check --staged: the four lints get --staged; CheckAgentDocs and Vendor.py verify only when needed",
         _case_check_staged),
        ("check --base REF: the lints get --changed --base REF; untracked files count", _case_check_base),
        ("check: configures build/linux-clang-debug for Tidy.py when it is unconfigured", _case_check_configures_tidy),
        ("check: runs NewWorkPackage.py check inside a work-package worktree only", _case_check_work_package),
        ("check: a missing check script is an environment failure (exit 4)", _case_check_missing_script),
        ("commit-msg: bad subjects are refused (Area, length, form, blank line)", _case_bad_subject),
        ("commit-msg: a missing, repeated or mis-cased Phase: or Work-Package: trailer is refused",
         _case_missing_author_trailers),
        ("commit-msg: hand-written Tests: and Reviewed-by: are refused; attribution trailers pass",
         _case_generated_trailers_by_hand),
        ("Work-Package N.k: 2.1 with Phase 2 accepted, with Phase 3 refused",
         _form_case(("2.1", "2"), ("2.1", "3", "'Phase: 3' must be 2"))),
        ("Work-Package N.amend-<k>: 2.amend-1 accepted, 2.amend-0 refused",
         _form_case(("2.amend-1", "2"), ("2.amend-0", "2", "none of the four forms"))),
        ("Work-Package N.gate: 2.gate with Phase 2 accepted, with Phase 1 refused",
         _form_case(("2.gate", "2"), ("2.gate", "1", "'Phase: 1' must be 2"))),
        ("Work-Package env-<date>: env-2026-12-03 in the current phase accepted, env-2026-02-30 refused",
         _form_case(("env-2026-12-03", "2"), ("env-2026-02-30", "2", "none of the four forms"))),
        ("Work-Package env-<date>: Phase is the current phase (open phase, next phase, 10/11 swap)",
         _case_env_current_phase),
        ("commit-msg: no passed wp GateRecord for the staged tree, or a newer failed run of it, is refused",
         _case_no_gate_record),
        ("commit-msg: no approve ReviewRecord for the staged patch is refused", _case_no_review_record),
        ("record-review: the newest verdict on a scope and patch wins; commit-msg refuses a standing changes verdict",
         _case_newest_verdict),
        ("commit-msg: a merge commit is refused (git commit after merge --no-commit, and git merge)",
         _case_merge_refused),
        ("post-commit: silent after a valid commit; names an amend with a fresh message and how to take it back",
         _case_post_commit),
        ("a review recorded while the change was an untracked file matches the commit", _case_untracked_review),
        ("a conflict-free rebase keeps the review", _rebase_case(conflict=False)),
        ("a rebase with a resolved conflict voids the review", _rebase_case(conflict=True)),
        ("an accepted commit gets the Tests: (tree hash) and Reviewed-by: (patch-id) trailers",
         _case_generated_trailers),
        ("commit-msg: commits exactly the judged message in every cleanup mode; core.commentChar=auto is refused",
         _case_comments_and_scissors),
        ("record-review: refuses bad values and an empty change; records the temporary-index patch-id",
         _case_record_review),
        ("audit: exactly the three bootstrap commits with review lines; no hooks commit fails", _case_audit_bootstrap),
        ("audit: a merge commit after the bootstrap fails", _case_audit_merge),
    ]
    for kind, description in _AUDIT_KINDS:
        cases += [
            (f"audit in {description}: valid trailers pass", _audit_valid_case(kind)),
            (f"audit in {description}: a fourth commit without generated trailers fails",
             _audit_invalid_case(kind, "trailerless", ["0 'Tests:' trailers", "0 'Reviewed-by:' trailers"])),
            (f"audit in {description}: trailers copied from another commit fail",
             _audit_invalid_case(kind, "copied", ["is not the commit's tree", "is not the commit's patch-id"])),
            (f"audit in {description}: a commit whose tree differs from its Tests: tree fails",
             _audit_invalid_case(kind, "tree", ["is not the commit's tree"], absent="is not the commit's patch-id")),
            (f"audit in {description}: a present record that contradicts its commit fails; a later failed run "
             "of its tree does not", _audit_contradiction_case(kind)),
        ]
    cases.append(("NewWorkPackage.py create --target-cmake: accepted for 2.1, refused for 2.2", _case_target_cmake))
    return cases


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="PreCommitSelfTest-", dir=OnyxGit.scratch_parent()))
    home = scratch / "Home"
    home.mkdir()
    harness = _Harness(scratch)
    overrides = OnyxGit.isolated_git_environment(home)
    overrides[_LOG_VARIABLE] = os.fspath(harness.log)
    overrides["PATH"] = os.pathsep.join([os.fspath(harness.fake_bin), os.environ.get("PATH", "")])
    for key in list(os.environ):
        if key.startswith("ONYX_PRECOMMIT_SELF_TEST_EXIT_"):
            overrides[key] = None
    cases = _self_test_cases()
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
    print(f"PreCommit self-test: {len(cases) - failures} of {len(cases)} cases passed")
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
        prog="PreCommit.py",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Usage:" + documentation.partition("\nUsage:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    commands = parser.add_subparsers(dest="command", metavar="COMMAND", parser_class=_Parser)
    check = commands.add_parser("check", help="the pre-commit checks of the changed files")
    scope = check.add_mutually_exclusive_group(required=True)
    scope.add_argument("--staged", action="store_true", help="check the staged changes (the pre-commit hook)")
    scope.add_argument("--base", metavar="REF", help="check every change against the merge base of REF and HEAD")
    commit_msg = commands.add_parser("commit-msg", help="the commit-msg hook")
    commit_msg.add_argument("file", metavar="FILE", help="the commit message file git passes to the hook")
    commands.add_parser("post-commit", help="the post-commit hook: check the commit just made")
    review = commands.add_parser("record-review", help="record a review verdict for the working tree's change")
    review.add_argument("--verdict", required=True, choices=VERDICTS, help="approve or changes")
    review.add_argument("--reviewer", required=True, metavar="NAME", help="the reviewing agent")
    review.add_argument("--scope", required=True, metavar="VALUE", help="the Work-Package value of the commit")
    review.add_argument("--base", default="main", metavar="REF", help="the patch base is the merge base with REF")
    audit = commands.add_parser("audit", help="check the trailers of every commit of REF")
    audit.add_argument("ref", nargs="?", default="main", metavar="REF", help="the history to audit (default main)")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.command is not None:
            parser.error("--self-test takes no command")
        return _run_self_test()
    if arguments.command is None:
        parser.error("a command is required: check, commit-msg, post-commit, record-review or audit (or --self-test)")
    try:
        OnyxGit.require_git_version()
        root = OnyxGit.repository_root(Path.cwd())
        if arguments.command == "check":
            return command_check(root, arguments.staged, arguments.base)
        if arguments.command == "commit-msg":
            return command_commit_msg(root, Path(arguments.file))
        if arguments.command == "post-commit":
            return command_post_commit(root)
        if arguments.command == "record-review":
            return command_record_review(root, arguments.verdict, arguments.reviewer, arguments.scope, arguments.base)
        return command_audit(root, arguments.ref)
    except UsageError as error:
        print(f"PreCommit.py: error: {error}", file=sys.stderr)
        return EXIT_USAGE
    except EnvironmentFailure as error:
        print(f"PreCommit.py: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT
    except OnyxGit.GitError as error:
        print(f"PreCommit.py: git: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT


if __name__ == "__main__":
    sys.exit(main())
