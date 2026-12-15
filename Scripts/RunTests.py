#!/usr/bin/env python3
"""RunTests.py: the Onyx test runner and the only gate entry (docs/Design/Testing.md §10.1, Arch §16.6, T13).

Every run first checks the tools: CMake, Ninja, git and Python against the minimums of Scripts/ToolVersions.json
(git's Tools.Git.Minimum is the one that Scripts/OnyxGit.py enforces for the commit gate), and, when the lint label is
selected, clang-format (and, for a Clang preset, clang-tidy) at the pinned major, looked up as clang-format-<major>,
then clang-format (Testing.md §10.4); on Linux it also probes, with each preset's C compiler, the X11 build headers
that GLFW's configure and imgui_impl_glfw need (docs/Dependencies.md §8). Then each step runs
'cmake --preset P' (also on a configured build/P, since CMakePresets.json is no regeneration dependency of the build,
so a changed preset reaches the build that the step tests), 'cmake --build --preset P', the pre-checks below over
'ctest --preset P --show-only=json-v1', creates TestOutput/Tmp/ (the $TMP of manual commands, Roadmap §0) and runs
'ctest --preset P --output-junit <step directory>/JUnit.xml --output-on-failure --no-tests=error -L ^(<labels>)$',
adding -FA ^Coverage$ when coverage is not selected, -R REGEX for --tests, -j N, --repeat until-fail:N and, under
--ci, --schedule-random. Summary.json (Type TestSummary, Testing.md §10.2) is written beside the JUnit file.

Pre-checks (a failed pre-check fails its step before CTest runs):
  - every test name is unique case-insensitively, free of '*' and '?' and printable ASCII (0x20-0x7E; Testing.md
    §2.4), and every test carries exactly one label of Scripts/TestLabels.json;
  - every test's ENVIRONMENT_MODIFICATION equals, as values (sanitizer option strings as option sets, paths
    normalized), the list that its generated <build>/Tests/<Target>-<Label>-Properties.cmake assigns, and every test
    of a label carries that label's one list, which cmake/OnyxTesting.cmake also gives the helper, script and
    ox_apply_test_label registrations (Arch D82, T19);
  - every test sets TMPDIR, XDG_CACHE_HOME, ONYX_SETTINGS_DIR, ONYX_TEST_WRITE_ROOTS (the test write guard's root)
    and, on a device-creating label, MESA_SHADER_CACHE_DIR at or below its preset's TestOutput/, and
    PYTHONDONTWRITEBYTECODE (Testing.md §2.3, Arch D110);
    a sanitizer build sets its sanitizer's options, and ASAN_OPTIONS says detect_leaks=1 on the labels that create no
    Vulkan device and detect_leaks=0 on the others (Arch D61);
  - the empty-selection rule (Arch D106, T27): a selected label without a registered test passes only until its
    first-test work package (Scripts/TestLabels.json) appears in a Work-Package: trailer on main or is the work package
    under test (the worktree's OnyxWorkPackage.json); after that the step fails, and a step whose labels all have no
    test before that is Empty (Result Passed, no CTest run, "JUnit": null).
OX_TEST_PENDING markers come from 'Scripts/CheckFiles.py pending --json', the source scan of rule F13 over the C and
C++ sources under Tests/ (a marker's work package exists only in the source: it compiles to doctest's skip decorator),
and are listed under Pending; --gate wp fails on a marker that names a merged work package, --gate phase and --gate
release on any marker (T17), and --gate wp also on a marker that names the work package under test (the worktree's
OnyxWorkPackage.json: its own markers go before it merges); a run whose markers cannot be listed fails.

The step directory is build/P/TestOutput/ in the run form and build/P/TestOutput/Gate-<gate>-<n>/ under a gate (n is
the step's position), so two steps of one preset never overwrite each other (Arch D106). Summary.json lists per step
the counts, Failures (Name, Label, Reason, OutputTail of at most 40 lines, Artifacts under TestOutput/), LabelSeconds
and the Checks that the step made, and at the top the Pending markers, the NotVerified items, the Warnings, the tools
and the run's own Checks; under a gate every step directory holds the gate's summary (all steps so far). Warnings
come from the test processes (Testing.md §3): before each step RunTests.py removes the preset's TestOutput/Warnings/,
and after it reads every file there, each one TestWarning {FormatVersion, Kind (GoldenDriverMismatch,
GoldenNotCompared or ExpectationNotCompared), Message, Type}, strictly into Warnings and removes it; an invalid
document, a dot-file (an unfinished atomic write) or anything that is no regular file fails the step and stays.

Gates (--gate takes no --preset, --labels or --tests, implies --ci and stops at the first failed step unless
--keep-going; the steps are exactly Arch §16.6's):
  wp       linux-clang-debug: the default labels; linux-gcc-debug: unit
  phase    the wp steps; linux-gcc-release: the default labels; linux-clang-asan: unit editor (LeakSanitizer on);
           linux-clang-asan: gpu scenario feature (detect_leaks=0); linux-clang-tsan: unit editor
  release  the phase steps; linux-gcc-dist: build, 'OnyxPlayer --version --json' and 'Tests/Lint/PlayerSymbols.py'
           on the Dist player; 'Scripts/Package.py --platform linux --container podman --no-install' after
           build/Runtimes/Linux/ was removed; linux-gcc-release: packaging perf; linux-clang-fuzz: fuzz
Every gate first requires 'git config core.hooksPath' to print .githooks (else exit 4), removes its earlier step
directories and bin/Runtimes/ from the build directory of each preset it runs; --gate phase and --gate release also
run 'Scripts/PreCommit.py audit' and empty build/linux-clang-asan and build/linux-clang-tsan before the sanitizer
steps, so they configure and build from clean (Arch D98), keeping only the other gates' step directories
TestOutput/Gate-<other gate>-<n>/, whose JUnit files those gates' GateRecords list. When the Package.py step exits 3
(the container path cannot run), each packaging container case that then skips is recorded as NotVerified with
Package.py's reason and the gate passes when every other case passes; any other Package.py failure, or a container
case that skips after Package.py succeeded, fails the gate (Arch D46). After the steps a gate fails when an entry of
Tests/FeatureTest/FeatureMatrix.json did not pass in it (T24; skipped while that file does not exist), and --gate
phase and --gate release fail while a scenario's Environment directive differs from the Environment that
'build/linux-clang-debug/bin/OnyxEditor --version --json' prints (Arch D94; skipped while Tests/Scenarios/ holds no
scenario). Every gate writes its GateRecord (Type GateRecord, Testing.md §10.2) to
$(git rev-parse --git-common-dir)/onyx/gates/: a passed gate to <TreeHash>-<gate>.json (removing
<TreeHash>-<gate>.failed.json), a failed one to <TreeHash>-<gate>.failed.json beside the passed record of the tree,
which it never replaces (the record a commit's Tests: trailer names, Arch D113); TreeHash is the working tree staged
into a temporary index (Scripts/OnyxGit.py), so the real index stays untouched and untracked files that .gitignore
does not exclude count; a working tree that changes during the gate fails it and writes no record.

--check-requirements (Arch §16.6, D93, D107; run at the phase gate after --fetch-ci, before the N.gate commit, D116)
parses every row of docs/Requirements.md (ID | Text | Design | Closes | Proofs: comma-separated items, 'or' between
alternatives, '(N)' after a proof). A proof is due when its own (N), else its row's Closes, is a phase with a
phase-<k> tag or the phase being closed (--phase, default the Phase: trailer of HEAD). It reads the phase GateRecord
of HEAD's tree and, while Phase 10 is due, its release one (a missing record, one whose Result is not Passed, or a
newer failed run of the tree, <TreeHash>-<gate>.failed.json, fails), and holds a proof when:
  - CTest name or fnmatch glob: 'ctest --preset P --show-only=json-v1' of the records' step presets lists it (a glob
    at least once) and every test it lists has a Passed result in at least one JUnit file that the records list and
    no other result in any (Empty steps list none);
  - Golden <Suite>/<Name>: Tests/Golden/Images/<Suite>/<Name>.png exists and the GoldenResult
    TestOutput/Golden/Results/<Suite>/<Name>.json of a preset of those steps says Compared and Passed and names a
    TestCase that passed in that preset's steps;
  - AgentRun <Run>: the last Tests/AgentRuns/<Run>/Attempts/Attempt<n>/Report.json says Result Passed;
  - CI <job>: build/linux-clang-debug/TestOutput/CI/<job>.json (--fetch-ci) says success for HEAD's commit;
  - Decision <text>: a heading of docs/Decisions.md contains the text;
  - or a NotVerified entry of Scripts/ToolVersions.json accepts it (an item, a proof or an fnmatch pattern, matches
    the proof or each of its tests that did not pass). Acceptances are read from the working tree: an entry counts
    only while docs/Decisions.md has its Decision heading (an entry whose heading is missing fails the check); a CI
    job only when it failed for HEAD and every known-issue file KI-<N>-<n> its Reason names exists in
    docs/KnownIssues/; a packaging container case only while HEAD's docs/Decisions.md lacks the heading (an earlier
    gate's acceptance never counts, Arch D46).
Every NotVerified item of the records needs an accepting entry too. It prints the table of the due proofs (Row,
Proof, Due, Result Passed, Accepted or Failed, Evidence) and the acceptances, which the phase report quotes.

--ci-job JOB (CI only, T28, Arch D108) runs the steps of JOB in Scripts/Ci/Jobs.json (Type CiJobs: Jobs{<job>:
Steps[{From, Preset, Labels | Tests | Command, Exclude}]}) whose From work package appears in a Work-Package: trailer of
the checked-out history (HEAD). A Labels step is CTest over those labels, a Tests step CTest over 'ctest -R <Tests>'
without a label filter, both with Exclude as 'ctest -E', each in its own TestOutput/CI-<job>-<n>/; a Command step runs
from the repository root with the preset's TestOutput/Tmp/ as TMPDIR and caches (python3 is this interpreter). It
implies --ci, applies the empty-selection rule as gates do (against HEAD's trailers) and stops at the first failed
step; a job none of whose steps has merged passes without running anything, while a checkout whose HEAD names no
commit, or that git refuses ("detected dubious ownership"), exits 4, since it would read as one where nothing merged.
Each configure, build and Command step streams its output to the console as before and also writes all of it to
Configure.log, Build.log or Command.log in its step directory, keeping only its last 200 lines in memory (output is
decoded as UTF-8, invalid bytes replaced); once the step's process has exited, its output is read for at most 30 more
seconds, since a process that it started can hold the pipe long after the build (one line in the log then says so).
A failed one's check messages name that log and quote what explains the failure: Ninja's first 'FAILED:' block, else
the first 'CMake Error' message (with the lines at column 0 that continue a 'CMake Error: ' one), else the last lines,
at most 60 lines and 8 KiB. When GITHUB_ACTIONS is "true", the job then prints one workflow command
'::error title=<job>: <check>::<message>' per failed check (a failed CTest run: one per failed test, with its result,
label and output tail), at most 8 and then one that counts the rest, so GitHub shows them as annotations of the run
(at most 10 per step); each message is cut at a line to 4000 UTF-16 code units, below the 4096 at which GitHub's
runner cuts it without a mark, and '[...]' marks the cut (a test's keeps its first line and the end of its output).
An error that ends the job before its checks (an unknown job, a missing tool, an invalid document) is annotated the
same way.

--fetch-ci (Arch D108, D116, D117) reads the .github/workflows/ci.yml run of HEAD's commit from GitHub's REST API for
the GitHub repository of 'git remote get-url origin' (the URL forms of --check-origin), unauthenticated unless
ONYX_CI_TOKEN is set (sent as a bearer token, never printed or written). It reads the runs at most once every 5
minutes (one request each) and the run's jobs once it has completed (one request per 100 jobs), so a gate stays far
below the 60 unauthenticated requests an hour; it gives up with exit 4 and the repository's Actions URL when no run of
HEAD exists 15 minutes after it started, and with the run's URL when the run has not completed 6 hours after it
started. It replaces build/linux-clang-debug/TestOutput/CI/ with one <job>.json per job (Type CiJobResult: Commit,
Conclusion, Job, Url) and prints the jobs with their conclusions. For each job that did not succeed it then reads the
annotations of the job's check run (GET /repos/<owner>/<repo>/check-runs/<job id>/annotations, one request of up to
100), prints each one's level, title and message under the job and writes them to <job>.Annotations.json beside
<job>.json (Type CiJobAnnotations: Annotations[{EndLine, Level, Message, Path, RawDetails, StartLine, Title}],
CheckRun, Job); a refused request, a network failure or an unreadable answer there is printed and the fetch goes on.

--check-origin REMOTE URL (the pre-push hook, Arch D117) accepts only https://github.com/<owner>/<repo>,
git@github.com:<owner>/<repo> and ssh://git@github.com/<owner>/<repo>, each with or without .git, reads
GET https://api.github.com/repos/<owner>/<repo> with the same token rule and passes only when the answer says
"private": false. Requests follow redirects only within https://api.github.com/ and time out after 30 seconds.

Options:
  --preset P               Configure, build and test preset P (default: linux-clang-debug).
  --labels L[,L...]        Labels to run (default: the default labels of Scripts/TestLabels.json; the opt-in
                           labels packaging, perf and fuzz run only when named).
  --tests REGEX            Run only the tests whose names match the CTest regular expression REGEX (ctest -R).
  --jobs N                 Parallel build jobs and CTest processes (default: CTest runs one process per processor
                           and the build uses Ninja's default).
  --no-build               Skip 'cmake --build' (the preset is still configured with 'cmake --preset P').
  --repeat-until-fail N    Run each selected test up to N times until it fails (ctest --repeat until-fail:N).
  --ci                     Skipped and not-run tests fail, CTest schedules the tests randomly, and a set
                           ONYX_UPDATE_GOLDENS is refused (exit 2).
  --gate wp|phase|release  Run a gate (above); takes only --keep-going and --jobs (and the implied --ci).
  --keep-going             With --gate: run every step after a failed one too.
  --check-requirements     With [--phase N]: Arch §16.6's requirements check over docs/Requirements.md (above).
  --phase N                With --check-requirements: the phase being closed (default: the Phase: trailer of HEAD).
  --ci-job JOB             CI only: run the merged steps of JOB in Scripts/Ci/Jobs.json (above); takes --jobs.
  --fetch-ci               Wait for the ci.yml run of HEAD on origin and write its job results (above).
  --check-origin REMOTE URL
                           pre-push hook: refuse unless URL is a public GitHub repository (above).
  --self-test              Run the offline self-test with fake cmake, ctest and tools, a stubbed GitHub (urllib
                           opener) and clock, and temporary git repositories, under $TMPDIR when that names a
                           directory inside this repository (CTest sets TestOutput/Tmp), else under build/Tmp/; the
                           scratch directory is removed afterwards.

Environment:
  ONYX_CI_TOKEN            A GitHub token for --fetch-ci and --check-origin, sent only when set and never printed or
                           written; without it the requests are unauthenticated (the repository is public).
  ONYX_UPDATE_GOLDENS      Refused (exit 2) under --ci, --ci-job and every gate.
  GITHUB_ACTIONS           "true" (set by GitHub Actions) makes --ci-job print its failures as error annotations.

Output: stdout and stderr keep their encoding, and a character that it cannot encode (a Windows console code page)
is written as a backslash escape instead of ending the run.

Usage:
    python3 Scripts/RunTests.py [--preset P] [--labels L[,L...]] [--tests REGEX] [--jobs N] [--no-build]
                                [--repeat-until-fail N] [--ci]
    python3 Scripts/RunTests.py --gate wp|phase|release [--keep-going] [--jobs N]
    python3 Scripts/RunTests.py --check-requirements [--phase N]
    python3 Scripts/RunTests.py --ci-job JOB [--jobs N]
    python3 Scripts/RunTests.py --fetch-ci
    python3 Scripts/RunTests.py --check-origin REMOTE URL
    python3 Scripts/RunTests.py --self-test

Exit codes:
    0  passed (--check-origin: the repository is public; --fetch-ci: every job of the run succeeded)
    1  a test failed (skipped and not-run tests under --ci, --ci-job and every gate included, except the container
       cases that --gate release records as NotVerified), a pre-check, the pending-marker rule, the commit audit or a
       post-run check failed, a due requirement proof does not hold or a NotVerified item or entry is not accepted,
       a fetched CI job did not succeed, a repository document (Scripts/TestLabels.json, Scripts/ToolVersions.json,
       Scripts/Ci/Jobs.json, CMakePresets.json, docs/Requirements.md, FeatureMatrix.json and the records it reads) is
       invalid, or a self-test case failed
    2  usage error, an unknown CI job, --check-requirements without --phase while HEAD has no Phase: trailer, or a set
       ONYX_UPDATE_GOLDENS under --ci, --ci-job or a gate
    3  configure or build failed (a failed Package.py step included)
    4  environment: a tool missing, older than its minimum or of the wrong major, Python older than 3.12, a missing
       build header, git unusable or refusing the repository, core.hooksPath not .githooks under --gate; --ci-job
       without a HEAD commit; --fetch-ci without the remote origin, for
       a non-GitHub origin, refused by GitHub's REST API (401, 403, 404, a reached rate limit), after a network
       failure or without a completed run of HEAD in time; --check-origin for a non-GitHub URL, a repository that is
       not public, a 401, 403 or 404 response, a reached rate limit or a network failure (the push is refused)
"""

from __future__ import annotations

import sys

if sys.version_info < (3, 12):
    sys.stderr.write(f"RunTests.py: error: Python 3.12 or newer is required, not {sys.version.split()[0]}\n")
    sys.exit(4)

import argparse
import collections
import contextlib
import copy
import datetime
import email.message
import fnmatch
import http.client
import io
import itertools
import os
import platform
import re
import shutil
import subprocess
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ElementTree
from collections.abc import Callable, Iterable, Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from typing import Any, Final, Protocol, TextIO
from xml.sax.saxutils import escape as xml_escape
from xml.sax.saxutils import quoteattr

# No bytecode beside the scripts (Arch §16.1): the sibling modules imported below are never cached in __pycache__.
sys.dont_write_bytecode = True
_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent
"""The top level of the work tree that holds this script; every run tests this tree."""

# Exit codes (Testing.md §10.1).
EXIT_PASSED: Final = 0
EXIT_FAILED: Final = 1
EXIT_USAGE: Final = 2
EXIT_BUILD: Final = 3
EXIT_ENVIRONMENT: Final = 4

DEFAULT_PRESET: Final = "linux-clang-debug"
REFERENCE_PRESET: Final = "linux-clang-debug"
"""The preset whose OnyxEditor --version --json defines the reference environment of scenarios (Arch D94, §14)."""

GATES: Final = ("wp", "phase", "release")
TEST_LABELS_PATH: Final = "Scripts/TestLabels.json"
TOOL_VERSIONS_PATH: Final = "Scripts/ToolVersions.json"
PRESETS_PATH: Final = "CMakePresets.json"
FEATURE_MATRIX_PATH: Final = "Tests/FeatureTest/FeatureMatrix.json"
SCENARIOS_DIRECTORY: Final = "Tests/Scenarios"
PRECOMMIT_SCRIPT: Final = "Scripts/PreCommit.py"
CHECK_FILES_SCRIPT: Final = "Scripts/CheckFiles.py"
PACKAGE_SCRIPT: Final = "Scripts/Package.py"
PLAYER_SYMBOLS_SCRIPT: Final = "Tests/Lint/PlayerSymbols.py"
RUNTIMES_DIRECTORY: Final = "build/Runtimes/Linux"
HOOKS_PATH: Final = ".githooks"

SUMMARY_TYPE: Final = "TestSummary"
GATE_RECORD_TYPE: Final = "GateRecord"
TEST_LABELS_TYPE: Final = "TestLabels"
TOOL_VERSIONS_TYPE: Final = "ToolVersions"
FEATURE_MATRIX_TYPE: Final = "FeatureMatrix"
GOLDEN_RESULT_TYPE: Final = "GoldenResult"
TEST_CASE_RECORD_TYPE: Final = "TestCaseRecord"
COVERAGE_REPORT_TYPE: Final = "CoverageReport"
PENDING_MARKERS_TYPE: Final = "PendingMarkers"
TEST_WARNING_TYPE: Final = "TestWarning"
FORMAT_VERSION: Final = 1
"""The FormatVersion this script writes and the newest it reads of every document type above."""

COVERAGE_LABEL: Final = "coverage"
LINT_LABEL: Final = "lint"
PACKAGING_LABEL: Final = "packaging"
FEATURE_LABEL: Final = "feature"
COVERAGE_FIXTURE_EXCLUSION: Final = "^Coverage$"
OUTPUT_TAIL_LINES: Final = 40
MAX_CHECK_MESSAGES: Final = 50
CAPTURE_TAIL_LINES: Final = 200
"""The lines of a --ci-job child's output kept in memory; the whole output goes to the step's log (Testing.md §10.1)."""
OUTPUT_DRAIN_SECONDS: Final = 30.0
"""How long a streamed child's output is still read after the child has exited. A process that the child started and
that inherited the pipe keeps it open until that process exits (on Windows Ninja lets every command inherit its
output, and a server that a compiler starts, such as MSVC's PDB server, can outlive the build); reading on until then
would hold the step, up to the job's time limit."""
CONFIGURE_LOG_NAME: Final = "Configure.log"
BUILD_LOG_NAME: Final = "Build.log"
COMMAND_LOG_NAME: Final = "Command.log"
EXCERPT_LINES: Final = 60
EXCERPT_BYTES: Final = 8 * 1024
EXCERPT_LINE_CHARACTERS: Final = 1000
"""The bounds of an output excerpt in a check message and a GitHub annotation."""
ANNOTATION_MESSAGE_UNITS: Final = 4000
"""The longest message of a GitHub annotation that --ci-job prints, in UTF-16 code units as GitHub's runner counts
them: the runner cuts a longer message to 4096 without a mark (actions/runner, ExecutionContext.AddIssue), so --ci-job
cuts it first, at a line, and marks the cut with '[...]'; check messages and Summary.json keep the whole excerpt."""
MAX_ANNOTATIONS: Final = 9
"""GitHub shows at most 10 error annotations of a step and 50 of a job: --ci-job prints at most 8 and one that counts
the rest."""
PACKAGE_UNAVAILABLE_EXIT_CODE: Final = 3
"""Package.py's exit code when the Linux container path cannot run (Design/Export.md §10, Arch D46)."""

CONTAINER_CASE_PATTERNS: Final = (
    "Packaging.Storage: *",
    "Packaging.Runtime: *",
    "Packaging.Export: *",
    "Packaging.ContainerParity: *",
)
"""The packaging container cases (Design/Export.md §17), the only cases that --gate release may record as
NotVerified after its Package.py step exited 3 (Arch D46)."""

WARNINGS_DIRECTORY: Final = "Warnings"
"""<TestOutput>/Warnings/: the TestWarning documents of a step's test processes, one per warning (Testing.md §3)."""
WARNING_KINDS: Final = ("GoldenDriverMismatch", "GoldenNotCompared", "ExpectationNotCompared")
"""The Kind of a TestWarning (Testing.md §10.2): CheckGolden's two (WP 5.4) and the ScenarioRunner's (WPs 4.6, 8.4)."""

KNOWN_COVERAGE_KINDS: Final = ("Commands", "LuaBindings", "ComponentFields", "Components", "AssertedBindings")
"""The coverage kinds of Testing.md §6.1, read from TestOutput/Coverage/Report.json into a step's Coverage."""

GLFW_X11_HEADERS: Final = (
    ("X11/X.h", "libx11-dev"),
    ("X11/Xlib.h", "libx11-dev"),
    ("X11/Xatom.h", "libx11-dev"),
    ("X11/Xresource.h", "libx11-dev"),
    ("X11/XKBlib.h", "libx11-dev"),
    ("X11/keysym.h", "libx11-dev"),
    ("X11/cursorfont.h", "libx11-dev"),
    ("X11/Xmd.h", "libx11-dev"),
    ("X11/Xcursor/Xcursor.h", "libxcursor-dev"),
    ("X11/extensions/Xrandr.h", "libxrandr-dev"),
    ("X11/extensions/Xinerama.h", "libxinerama-dev"),
    ("X11/extensions/XInput.h", "libxi-dev"),
    ("X11/extensions/XInput2.h", "libxi-dev"),
    ("X11/extensions/shape.h", "libxext-dev"),
)
"""The X11 headers that the pinned GLFW includes (src/x11_platform.h, src/x11_window.c) and its configure requires
(src/CMakeLists.txt: RandR, Xinerama, Xkb, Xcursor, XInput and X Shape through FindX11), plus <X11/Xatom.h> of
imgui_impl_glfw, each with the Debian and Ubuntu package that provides it (docs/Dependencies.md §8)."""

ENVIRONMENT_OPERATIONS: Final = frozenset(
    {
        "reset",
        "set",
        "unset",
        "string_append",
        "string_prepend",
        "path_list_append",
        "path_list_prepend",
        "cmake_list_append",
        "cmake_list_prepend",
    }
)
"""The operations of CTest's ENVIRONMENT_MODIFICATION entries ("NAME=op:value")."""

TEST_OUTPUT_VARIABLES: Final = ("TMPDIR", "XDG_CACHE_HOME", "ONYX_SETTINGS_DIR", "ONYX_TEST_WRITE_ROOTS")
"""Variables that every test sets to a path at or below its preset's TestOutput/ (Testing.md §2.3, Arch D110); the
test write guard's root is TestOutput/ itself, so a list that lost it fails here even when every test agrees with its
property file."""
DEVICE_TEST_OUTPUT_VARIABLES: Final = ("MESA_SHADER_CACHE_DIR",)
"""Variables that every test of a device-creating label sets to a path at or below TestOutput/ as well."""
PATH_VARIABLES: Final = frozenset(TEST_OUTPUT_VARIABLES + DEVICE_TEST_OUTPUT_VARIABLES)
SANITIZER_OPTION_VARIABLES: Final = frozenset({"ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS", "TSAN_OPTIONS"})
ADDRESS_SANITIZER: Final = "Address;Undefined"
THREAD_SANITIZER: Final = "Thread"
SANITIZER_VARIABLES: Final = {
    "": frozenset(),
    ADDRESS_SANITIZER: frozenset({"ASAN_OPTIONS", "UBSAN_OPTIONS"}),
    THREAD_SANITIZER: frozenset({"TSAN_OPTIONS"}),
}
"""The sanitizer option variables that every test of a build with that OX_SANITIZE value sets (Testing.md §8.4)."""

_LABEL_NAME: Final = re.compile(r"[a-z]+")
_TOOL_NAME: Final = re.compile(r"[A-Z][A-Za-z0-9]*")
_WORK_PACKAGE_VALUE: Final = re.compile(r"[0-9]+\.[0-9]+")
_PHASE_TAG: Final = re.compile(r"phase-([1-9][0-9]*)")
_VERSION: Final = re.compile(r"(\d+)\.(\d+)(?:\.(\d+))?")
_NOT_BUILT_TEST: Final = re.compile(r"(?P<target>[A-Za-z_][A-Za-z0-9_]*)_NOT_BUILT(?:-[0-9a-f]+)?")
_BUILD_ID_DEFINE: Final = re.compile(r'^#define OX_BUILD_INFO_BUILD_ID "(?P<value>[^"\n]*)"$', re.MULTILINE)
_MISSING_HEADER_MARKER: Final = "RunTests-missing-header: "
_ARTIFACT_PATH: Final = re.compile(
    r"((?:[A-Za-z]:)?[\\/][^\s'\"<>|;,()\[\]]*?[\\/]TestOutput[\\/][^\s'\"<>|;,()\[\]]+)"
)


class UsageError(Exception):
    """Bad arguments or a refused option combination (exit code 2)."""


class EnvironmentProblem(Exception):
    """A missing or wrong tool, header or setting of the machine or checkout (exit code 4)."""


class DataError(Exception):
    """An invalid repository document or record (exit code 1)."""


# ----------------------------------------------------------------------------------------------------------------------
# Processes, git and the run context


@dataclass(frozen=True)
class ProcessResult:
    """The outcome of one child process; with echo the stderr text is part of stdout."""

    returncode: int
    stdout: str
    stderr: str

    def tail(self, lines: int = 10) -> str:
        """The last lines of the combined output, for messages."""
        text = (self.stdout + ("\n" if self.stdout and self.stderr else "") + self.stderr).rstrip("\n")
        return "\n".join(text.splitlines()[-lines:])


class ProcessRunner(Protocol):
    """Runs child processes; the self-test injects a fake that plays cmake, ctest, the compilers and the tools."""

    def run(
        self,
        command: Sequence[str],
        *,
        cwd: Path,
        env: Mapping[str, str],
        capture: bool = True,
        echo: TextIO | None = None,
        input_text: str | None = None,
        log: Path | None = None,
        tail_lines: int | None = None,
    ) -> ProcessResult:
        """Runs command and waits for it. capture=False lets the child write to this process's stdout and stderr
        (long builds and CTest runs). With capture and any of echo, log and tail_lines, the child's stdout and stderr
        are merged and read line by line: each line is copied to echo, written to the file log (UTF-8, LF, created or
        replaced; its directory exists) and returned as stdout, of which only the last tail_lines lines are kept when
        tail_lines is set. Output bytes are decoded as UTF-8 with invalid bytes replaced (MSVC prints in the console
        code page). Once the child has exited, its output is read for at most OUTPUT_DRAIN_SECONDS more; when a
        process that it started still holds the pipe then, one line says so in the output and the rest is not read.
        input_text is the child's stdin (else the null device). A program that cannot be started gives exit code 127
        and a message on stderr."""
        ...

    def which(self, program: str, env: Mapping[str, str]) -> str | None:
        """The absolute path of program on env's PATH, or None."""
        ...


class SubprocessRunner:
    """The real ProcessRunner. drain_seconds is how long a streamed child's output is read after the child has exited
    (OUTPUT_DRAIN_SECONDS; the self-test shortens it)."""

    def __init__(self, drain_seconds: float = OUTPUT_DRAIN_SECONDS) -> None:
        self.drain_seconds = drain_seconds

    def run(
        self,
        command: Sequence[str],
        *,
        cwd: Path,
        env: Mapping[str, str],
        capture: bool = True,
        echo: TextIO | None = None,
        input_text: str | None = None,
        log: Path | None = None,
        tail_lines: int | None = None,
    ) -> ProcessResult:
        arguments = [str(argument) for argument in command]
        stdin = subprocess.PIPE if input_text is not None else subprocess.DEVNULL
        if capture and (echo is not None or log is not None or tail_lines is not None):
            return self._stream(arguments, cwd, env, stdin, echo, input_text, log, tail_lines)
        try:
            if not capture:
                completed = subprocess.run(arguments, cwd=cwd, env=dict(env), stdin=subprocess.DEVNULL, check=False)
                return ProcessResult(completed.returncode, "", "")
            completed = subprocess.run(
                arguments,
                cwd=cwd,
                env=dict(env),
                input=input_text,
                stdin=None if input_text is not None else subprocess.DEVNULL,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            return ProcessResult(completed.returncode, completed.stdout, completed.stderr)
        except FileNotFoundError:
            return ProcessResult(127, "", f"{arguments[0]}: not found")
        except PermissionError as error:
            return ProcessResult(126, "", f"{arguments[0]}: {error}")

    def _stream(
        self,
        arguments: list[str],
        cwd: Path,
        env: Mapping[str, str],
        stdin: int,
        echo: TextIO | None,
        input_text: str | None,
        log: Path | None,
        tail_lines: int | None,
    ) -> ProcessResult:
        """run() with the merged output read line by line (see ProcessRunner.run). The log is opened before the child
        starts, so a log that cannot be written raises OSError instead of passing for a missing program. A helper
        thread reads the pipe while this thread writes input_text and waits for the child; after the child's exit it
        gets drain_seconds to reach the end of the output. A process that the child left running with the pipe keeps
        that thread (a daemon) reading until it exits, but recording nothing more; the thread closes the pipe."""
        kept: collections.deque[str] = collections.deque(maxlen=tail_lines)
        lock = threading.Lock()
        stopped = threading.Event()
        errors: list[Exception] = []
        with contextlib.ExitStack() as stack:
            sink = stack.enter_context(open(log, "w", encoding="utf-8", newline="\n")) if log is not None else None
            try:
                process = subprocess.Popen(
                    arguments,
                    cwd=cwd,
                    env=dict(env),
                    stdin=stdin,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                )
            except (FileNotFoundError, PermissionError) as error:
                code, message = (127, "not found") if isinstance(error, FileNotFoundError) else (126, str(error))
                if sink is not None:
                    sink.write(f"{arguments[0]}: {message}\n")
                return ProcessResult(code, "", f"{arguments[0]}: {message}")
            output = process.stdout
            assert output is not None

            def record(line: str) -> None:
                # Under the lock, so nothing is written once the calling thread has stopped the recording, before it
                # closes the log.
                with lock:
                    if stopped.is_set():
                        return
                    if echo is not None:
                        echo.write(line)
                        echo.flush()
                    if sink is not None:
                        sink.write(line)
                    kept.append(line)

            def pump() -> None:
                with output:
                    for line in output:
                        if errors:
                            continue  # keep draining, so the child never blocks on a full pipe
                        try:
                            record(line)
                        except Exception as error:  # noqa: BLE001 (raised again on the calling thread)
                            errors.append(error)

            reader = threading.Thread(target=pump, name="RunTests output", daemon=True)
            reader.start()
            try:
                if input_text is not None and process.stdin is not None:
                    process.stdin.write(input_text)
                    process.stdin.close()
                returncode = process.wait()
            except BaseException:
                process.kill()
                process.wait()
                with lock:
                    stopped.set()
                raise
            reader.join(self.drain_seconds)
            held = reader.is_alive()
            if held and not errors:
                record(
                    f"RunTests.py: {arguments[0]} exited with code {returncode}, but a process that it started still "
                    f"holds its output pipe, so reading stopped {self.drain_seconds:g} seconds after that exit\n"
                )
            with lock:
                stopped.set()
            if errors:
                raise errors[0]
        return ProcessResult(returncode, "".join(kept), "")

    def which(self, program: str, env: Mapping[str, str]) -> str | None:
        return shutil.which(program, path=env.get("PATH", os.defpath))


class GitFacts(Protocol):
    """What RunTests.py asks git (through Scripts/OnyxGit.py); the self-test injects fakes and temporary
    repositories."""

    def hooks_path(self) -> str | None:
        """The value of 'git config core.hooksPath', or None when it is not set."""
        ...

    def merged_work_packages(self, ref: str = "main") -> frozenset[str]:
        """Every Work-Package: trailer value on the history of ref: main for the gates and the run form, HEAD (the
        checked-out history) for --ci-job; empty when ref names no commit."""
        ...

    def current_work_package(self) -> str | None:
        """The work package of this worktree (its OnyxWorkPackage.json), or None."""
        ...

    def working_tree_hash(self) -> str:
        """'git write-tree' of the working tree staged into a temporary index (the real index stays untouched)."""
        ...

    def store_gate_record(self, document: Mapping[str, Any]) -> Path:
        """Writes a gate run's GateRecord through OnyxGit.store_gate_record into <git-common-dir>/onyx/gates/ and
        returns its path: <TreeHash>-<gate>.json for a passed run (its failed record removed), else
        <TreeHash>-<gate>.failed.json beside a passed record, never over it."""
        ...

    def list_files(self, directory: str) -> list[str]:
        """The tracked files and the untracked ones that .gitignore does not exclude below directory, as
        repository-relative POSIX paths."""
        ...

    def find_gate_record(self, tree_hash: str, gate: str, failed: bool = False) -> Path | None:
        """<git-common-dir>/onyx/gates/<TreeHash>-<gate>.json (with failed, <TreeHash>-<gate>.failed.json: the newest
        run of the tree failed) when that file exists, else None; creates nothing."""
        ...

    def head_commit(self) -> str | None:
        """The full hash of the commit HEAD names, or None before the first commit."""
        ...

    def head_tree(self) -> str:
        """The tree hash of HEAD ('git rev-parse HEAD^{tree}')."""
        ...

    def head_trailers(self) -> dict[str, list[str]]:
        """The trailers of HEAD's message ({} without a trailer block), read by Scripts/OnyxGit.py's one parser."""
        ...

    def head_file(self, path: str) -> str | None:
        """The text of the repository-relative path in HEAD's tree, or None when HEAD has no such file."""
        ...

    def phase_tags(self) -> frozenset[int]:
        """Every k for which a tag named phase-<k> exists (the gated phases, Roadmap §0)."""
        ...

    def remote_url(self, remote: str) -> str | None:
        """'git remote get-url <remote>', or None when the repository has no such remote."""
        ...


class OnyxGitFacts:
    """The real GitFacts, through the shared helpers of Scripts/OnyxGit.py."""

    def __init__(self, root: Path) -> None:
        self._root = root
        self._merged: dict[str, frozenset[str]] = {}

    def hooks_path(self) -> str | None:
        value = OnyxGit.run_git(["config", "--get", "core.hooksPath"], self._root, check=False).strip()
        return value or None

    def merged_work_packages(self, ref: str = "main") -> frozenset[str]:
        if ref not in self._merged:
            self._merged[ref] = frozenset(OnyxGit.merged_work_packages(self._root, ref))
        return self._merged[ref]

    def current_work_package(self) -> str | None:
        return OnyxGit.current_work_package(self._root)

    def working_tree_hash(self) -> str:
        return OnyxGit.working_tree_hash(self._root)

    def store_gate_record(self, document: Mapping[str, Any]) -> Path:
        return OnyxGit.store_gate_record(OnyxGit.records_dir(self._root, OnyxGit.GATES), document)

    def list_files(self, directory: str) -> list[str]:
        output = OnyxGit.run_git(
            ["ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", directory], self._root
        )
        return sorted({entry for entry in output.split("\0") if entry})

    def find_gate_record(self, tree_hash: str, gate: str, failed: bool = False) -> Path | None:
        if gate not in GATES or not re.fullmatch(r"[0-9a-f]{40}(?:[0-9a-f]{24})?", tree_hash):
            raise ValueError(f"no GateRecord is named by tree '{tree_hash}' and gate '{gate}'")
        suffix = OnyxGit.FAILED_RECORD_SUFFIX if failed else ".json"
        path = OnyxGit.common_dir(self._root) / "onyx" / OnyxGit.GATES / f"{tree_hash}-{gate}{suffix}"
        return path if path.is_file() else None

    def head_commit(self) -> str | None:
        return OnyxGit.head_commit(self._root)

    def head_tree(self) -> str:
        return OnyxGit.commit_tree(self._root, "HEAD")

    def head_trailers(self) -> dict[str, list[str]]:
        return OnyxGit.commit_trailers(self._root, "HEAD")

    def head_file(self, path: str) -> str | None:
        blob = OnyxGit.run_git(["rev-parse", "--verify", "--quiet", f"HEAD:{path}"], self._root, check=False).strip()
        if not blob:
            return None
        return OnyxGit.run_git_bytes(["cat-file", "blob", blob], self._root).decode("utf-8", errors="replace")

    def phase_tags(self) -> frozenset[int]:
        output = OnyxGit.run_git(["tag", "--list", "phase-*"], self._root)
        phases: set[int] = set()
        for line in output.splitlines():
            match = _PHASE_TAG.fullmatch(line.strip())
            if match is not None:
                phases.add(int(match.group(1)))
        return frozenset(phases)

    def remote_url(self, remote: str) -> str | None:
        value = OnyxGit.run_git(["remote", "get-url", "--", remote], self._root, check=False).strip()
        return value or None


class URLOpener(Protocol):
    """Opens a urllib request (urllib.request.OpenerDirector.open); the self-test injects a stub that plays GitHub's
    REST API, so no case ever reaches the network."""

    def open(self, fullurl: Any, data: Any = None, timeout: float = ...) -> Any:
        """Returns the response (status, headers, read()) or raises urllib.error.HTTPError or another URLError."""
        ...


@dataclass
class Context:
    """Everything a run touches outside its own data: the tree, the streams, the processes, git, the network (the
    urllib opener of --fetch-ci and --check-origin; None builds the real one) and the clock with its sleep."""

    root: Path
    out: TextIO
    err: TextIO
    processes: ProcessRunner
    git: GitFacts
    environ: Mapping[str, str]
    python: str
    host_system: str
    cpu_count: int
    clock: Callable[[], float] = time.monotonic
    sleep: Callable[[float], None] = time.sleep
    opener: URLOpener | None = None

    def say(self, message: str = "") -> None:
        print(message, file=self.out, flush=True)

    def path_text(self, path: Path) -> str:
        """path as the documents and messages write it: relative to the repository root when inside it, else
        absolute; always with '/'."""
        try:
            return Path(os.path.abspath(path)).relative_to(self.root).as_posix()
        except ValueError:
            return Path(os.path.abspath(path)).as_posix()

    def temporary_directory(self) -> Path:
        """The TMPDIR for this script's own children: $TMPDIR when it names a directory inside the repository, else
        <repository>/build/Tmp/ (created), so no child writes temporary files outside the repository (Arch D110)."""
        configured = self.environ.get("TMPDIR", "")
        if configured:
            candidate = Path(os.path.normpath(configured))
            if candidate.is_absolute() and candidate.is_relative_to(self.root) and candidate.is_dir():
                return candidate
        fallback = self.root / "build" / "Tmp"
        fallback.mkdir(parents=True, exist_ok=True)
        return fallback

    def child_environment(self, extra: Mapping[str, str] | None = None) -> dict[str, str]:
        """The environment of this script's children: this process's without ONYX_CI_TOKEN (only this process's own
        GitHub requests send it, so no build, test or script can print or write it), with TMPDIR inside the repository,
        no Python bytecode beside the scripts and the extra variables."""
        environment = dict(self.environ)
        environment.pop(OnyxGit.CI_TOKEN_VARIABLE, None)
        environment["TMPDIR"] = str(self.temporary_directory())
        environment["PYTHONDONTWRITEBYTECODE"] = "1"
        if extra:
            environment.update(extra)
        return environment


@dataclass
class Check:
    """One check of a run or step, as Summary.json's Checks list it."""

    name: str
    result: str = "Passed"
    messages: list[str] = field(default_factory=list)

    def fail(self, messages: Iterable[str]) -> None:
        self.result = "Failed"
        self.messages.extend(messages)

    @property
    def failed(self) -> bool:
        return self.result == "Failed"

    def document(self) -> dict[str, Any]:
        messages = self.messages[:MAX_CHECK_MESSAGES]
        if len(self.messages) > MAX_CHECK_MESSAGES:
            messages.append(f"... and {len(self.messages) - MAX_CHECK_MESSAGES} more")
        return {"Messages": messages, "Name": self.name, "Result": self.result}


def _capped(messages: Sequence[str]) -> list[str]:
    shown = list(messages[:MAX_CHECK_MESSAGES])
    if len(messages) > MAX_CHECK_MESSAGES:
        shown.append(f"... and {len(messages) - MAX_CHECK_MESSAGES} more")
    return shown


# ----------------------------------------------------------------------------------------------------------------------
# Repository documents: Scripts/TestLabels.json, Scripts/ToolVersions.json, CMakePresets.json


def _load_document(path: Path, display: str) -> Any:
    """The strictly parsed JSON document at path; errors name it as display."""
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        raise DataError(f"{display} does not exist") from None
    except OSError as error:
        raise DataError(f"{display}: {error.strerror or error}") from None
    try:
        return OnyxJSON.loads(data, source=display)
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def _document_reader(value: Any, document_type: str, display: str) -> OnyxJSON.ObjectReader:
    """An ObjectReader over a document root whose Type and FormatVersion it has checked."""
    reader = OnyxJSON.ObjectReader(value, document_type, source=display)
    actual_type = reader.get("Type", str)
    if actual_type != document_type:
        raise reader.error(f"Type is '{actual_type}', not '{document_type}'", "Type")
    version = reader.get("FormatVersion", int)
    if version > FORMAT_VERSION:
        raise reader.error(f"FormatVersion {version} is newer than {FORMAT_VERSION} (VersionTooNew)", "FormatVersion")
    if version < 1:
        raise reader.error(f"FormatVersion {version} is not a version", "FormatVersion")
    return reader


@dataclass(frozen=True)
class LabelInfo:
    """One label of Scripts/TestLabels.json (Testing.md §2.1)."""

    name: str
    default: bool
    creates_device: bool
    first_test_work_package: str


@dataclass(frozen=True)
class TestLabels:
    """Scripts/TestLabels.json: the labels in Testing.md §2.1's order."""

    labels: tuple[LabelInfo, ...]

    def get(self, name: str) -> LabelInfo | None:
        for label in self.labels:
            if label.name == name:
                return label
        return None

    @property
    def names(self) -> tuple[str, ...]:
        return tuple(label.name for label in self.labels)

    @property
    def default_names(self) -> tuple[str, ...]:
        return tuple(label.name for label in self.labels if label.default)


def parse_test_labels(value: Any, display: str) -> TestLabels:
    """Reads a TestLabels document strictly: {FormatVersion, Labels[{CreatesDevice, Default, FirstTestWorkPackage,
    Name}], Type: "TestLabels"}."""
    try:
        reader = _document_reader(value, TEST_LABELS_TYPE, display)
        entries = reader.get("Labels", list)
        reader.finish()
        labels: list[LabelInfo] = []
        for index, entry in enumerate(entries):
            label_reader = OnyxJSON.ObjectReader(
                entry, f"{TEST_LABELS_TYPE}.Labels[{index}]", pointer=reader.child("Labels", index), source=display
            )
            name = label_reader.get("Name", str)
            if not _LABEL_NAME.fullmatch(name):
                raise label_reader.error(f"label name '{name}' is not lower-case letters", "Name")
            work_package = label_reader.get("FirstTestWorkPackage", str)
            if not _WORK_PACKAGE_VALUE.fullmatch(work_package):
                raise label_reader.error(
                    f"FirstTestWorkPackage '{work_package}' is not a work package N.k", "FirstTestWorkPackage"
                )
            label = LabelInfo(
                name=name,
                default=label_reader.get("Default", bool),
                creates_device=label_reader.get("CreatesDevice", bool),
                first_test_work_package=work_package,
            )
            label_reader.finish()
            if any(existing.name == name for existing in labels):
                raise label_reader.error(f"label '{name}' appears twice", "Name")
            labels.append(label)
        if not labels:
            raise reader.error("Labels is empty", "Labels")
        return TestLabels(tuple(labels))
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_test_labels(root: Path) -> TestLabels:
    path = root / TEST_LABELS_PATH
    return parse_test_labels(_load_document(path, TEST_LABELS_PATH), TEST_LABELS_PATH)


@dataclass(frozen=True)
class ToolRequirement:
    """One Tools entry of Scripts/ToolVersions.json: exactly one of Major, Minimum and Version."""

    name: str
    major: int | None = None
    minimum: str | None = None
    version: str | None = None


@dataclass(frozen=True)
class NotVerifiedEntry:
    """One user acceptance of Scripts/ToolVersions.json's NotVerified list (Testing.md §10.4, Arch D46)."""

    decision: str
    items: tuple[str, ...]
    reason: str


@dataclass(frozen=True)
class AgentRunGrant:
    """Scripts/ToolVersions.json's AgentRunGrant: the heading of a U5 grant and each run's cost cap (§10.4)."""

    decision: str
    max_budget_usd: dict[str, float]


@dataclass(frozen=True)
class ToolVersions:
    """Scripts/ToolVersions.json (Type ToolVersions, Testing.md §10.4)."""

    tools: dict[str, ToolRequirement]
    not_verified: tuple[NotVerifiedEntry, ...]
    containers: dict[str, str]
    agent_run_grant: AgentRunGrant | None

    def requirement(self, name: str, kind: str) -> ToolRequirement:
        """The Tools entry name, which must carry kind ("Major", "Minimum" or "Version")."""
        requirement = self.tools.get(name)
        value = None
        if requirement is not None:
            value = {"Major": requirement.major, "Minimum": requirement.minimum, "Version": requirement.version}[kind]
        if value is None:
            raise DataError(f"{TOOL_VERSIONS_PATH}: /Tools/{name} needs '{kind}'")
        assert requirement is not None
        return requirement


def parse_tool_versions(value: Any, display: str) -> ToolVersions:
    """Reads a ToolVersions document strictly (Testing.md §10.4): Containers (strings), FormatVersion,
    NotVerified[{Decision, Items[], Reason}], Tools{<Name>: {Major | Minimum | Version}}, Type and the optional
    AgentRunGrant {Decision, MaxBudgetUSD{<Run>: <USD>}}."""
    try:
        reader = _document_reader(value, TOOL_VERSIONS_TYPE, display)
        containers_value = reader.get("Containers", dict)
        not_verified_value = reader.get("NotVerified", list)
        tools_value = reader.get("Tools", dict)
        grant_value = reader.get("AgentRunGrant", dict, None)
        reader.finish()

        containers: dict[str, str] = {}
        for key, entry in containers_value.items():
            if not isinstance(entry, str):
                raise reader.error(f"Containers.{key} must be a string", "Containers", key)
            containers[key] = entry

        tools: dict[str, ToolRequirement] = {}
        for name, entry in tools_value.items():
            if not _TOOL_NAME.fullmatch(name):
                raise reader.error(f"tool name '{name}' is not PascalCase", "Tools", name)
            tool_reader = OnyxJSON.ObjectReader(
                entry, f"Tools.{name}", pointer=reader.child("Tools", name), source=display
            )
            major = tool_reader.get("Major", int, None)
            minimum = tool_reader.get("Minimum", str, None)
            version = tool_reader.get("Version", str, None)
            tool_reader.finish()
            if sum(item is not None for item in (major, minimum, version)) != 1:
                raise tool_reader.error(f"Tools.{name} needs exactly one of Major, Minimum and Version")
            if major is not None and major < 1:
                raise tool_reader.error(f"Tools.{name}.Major must be positive", "Major")
            if minimum is not None and _parse_version(minimum) is None:
                raise tool_reader.error(f"Tools.{name}.Minimum '{minimum}' is not a version", "Minimum")
            tools[name] = ToolRequirement(name=name, major=major, minimum=minimum, version=version)

        entries: list[NotVerifiedEntry] = []
        for index, entry in enumerate(not_verified_value):
            entry_reader = OnyxJSON.ObjectReader(
                entry, f"NotVerified[{index}]", pointer=reader.child("NotVerified", index), source=display
            )
            decision = entry_reader.get("Decision", str)
            items = entry_reader.get("Items", list)
            reason = entry_reader.get("Reason", str)
            entry_reader.finish()
            if not items or not all(isinstance(item, str) and item for item in items):
                raise entry_reader.error("Items must be a non-empty list of non-empty strings", "Items")
            if not decision or not reason:
                raise entry_reader.error("Decision and Reason must not be empty")
            entries.append(NotVerifiedEntry(decision=decision, items=tuple(items), reason=reason))

        grant: AgentRunGrant | None = None
        if grant_value is not None:
            grant_reader = OnyxJSON.ObjectReader(
                grant_value, "AgentRunGrant", pointer=reader.child("AgentRunGrant"), source=display
            )
            decision = grant_reader.get("Decision", str)
            budgets = grant_reader.get("MaxBudgetUSD", dict)
            grant_reader.finish()
            caps: dict[str, float] = {}
            for run, cap in budgets.items():
                if isinstance(cap, bool) or not isinstance(cap, (int, float)) or cap <= 0:
                    raise grant_reader.error(f"MaxBudgetUSD.{run} must be a positive number", "MaxBudgetUSD", run)
                caps[run] = float(cap)
            grant = AgentRunGrant(decision=decision, max_budget_usd=caps)
        return ToolVersions(tools=tools, not_verified=tuple(entries), containers=containers, agent_run_grant=grant)
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_tool_versions(root: Path) -> ToolVersions:
    path = root / TOOL_VERSIONS_PATH
    return parse_tool_versions(_load_document(path, TOOL_VERSIONS_PATH), TOOL_VERSIONS_PATH)


@dataclass(frozen=True)
class Preset:
    """A configure preset of CMakePresets.json with its build and test presets of the same name (Arch §3.4)."""

    name: str
    binary_directory: Path
    cache_variables: dict[str, str]
    available: bool

    @property
    def test_output(self) -> Path:
        return self.binary_directory / "TestOutput"

    @property
    def c_compiler(self) -> str:
        return self.cache_variables.get("CMAKE_C_COMPILER", "cc")

    @property
    def is_clang(self) -> bool:
        compiler = self.cache_variables.get("CMAKE_CXX_COMPILER", self.cache_variables.get("CMAKE_C_COMPILER", ""))
        return PurePosixPath(compiler.replace("\\", "/")).name.startswith("clang")


_PRESET_MACRO: Final = re.compile(
    r"\$(?:\{(?P<name>[A-Za-z]+)\}|env\{(?P<env>[^}]*)\}|penv\{(?P<penv>[^}]*)\}|vendor\{[^}]*\})"
)


class _PresetResolver:
    """Resolves configure presets of one CMakePresets.json: inherits (the earlier parent wins, the preset's own fields
    win over both; maps merge per key), macros and conditions, as CMake's preset documentation specifies."""

    def __init__(self, root: Path, document: Mapping[str, Any], host_system: str, environ: Mapping[str, str]) -> None:
        self._root = root
        self._host_system = host_system
        self._environ = environ
        self._raw: dict[str, dict[str, Any]] = {}
        for index, entry in enumerate(document.get("configurePresets", [])):
            if not isinstance(entry, dict) or not isinstance(entry.get("name"), str):
                raise DataError(f"{PRESETS_PATH}: /configurePresets/{index} needs a name")
            self._raw[entry["name"]] = entry

    def names(self) -> list[str]:
        return [name for name, entry in self._raw.items() if not entry.get("hidden", False)]

    def _fields(self, name: str, chain: tuple[str, ...] = ()) -> dict[str, Any]:
        if name in chain:
            raise DataError(f"{PRESETS_PATH}: configure preset '{name}' inherits itself")
        entry = self._raw.get(name)
        if entry is None:
            raise DataError(f"{PRESETS_PATH}: configure preset '{chain[-1] if chain else name}' inherits the unknown "
                            f"preset '{name}'")
        inherits = entry.get("inherits", [])
        parents = [inherits] if isinstance(inherits, str) else list(inherits)
        merged: dict[str, Any] = {"cacheVariables": {}, "environment": {}}
        for parent in reversed(parents):
            parent_fields = self._fields(parent, chain + (name,))
            for key, value in parent_fields.items():
                if key in ("cacheVariables", "environment"):
                    merged[key].update(value)
                else:
                    merged[key] = value
        for key, value in entry.items():
            if key in ("name", "hidden", "inherits", "description", "displayName"):
                continue
            if key in ("cacheVariables", "environment"):
                merged[key].update(value)
            else:
                merged[key] = value
        return merged

    def _expand(self, text: str, name: str, fields: Mapping[str, Any]) -> str:
        def replace(match: re.Match[str]) -> str:
            macro = match.group("name")
            if macro is not None:
                values = {
                    "sourceDir": str(self._root),
                    "sourceParentDir": str(self._root.parent),
                    "sourceDirName": self._root.name,
                    "presetName": name,
                    "generator": str(fields.get("generator", "")),
                    "hostSystemName": self._host_system,
                    "fileDir": str(self._root),
                    "dollar": "$",
                    "pathListSep": os.pathsep,
                }
                if macro not in values:
                    raise DataError(f"{PRESETS_PATH}: preset '{name}' uses the unknown macro ${{{macro}}}")
                return values[macro]
            variable = match.group("env")
            if variable is not None:
                environment = fields.get("environment", {})
                if variable in environment and environment[variable] is not None:
                    return str(environment[variable])
                return self._environ.get(variable, "")
            variable = match.group("penv")
            if variable is not None:
                return self._environ.get(variable, "")
            raise DataError(
                f"{PRESETS_PATH}: preset '{name}' uses a $vendor{{}} macro, which this script cannot expand"
            )

        return _PRESET_MACRO.sub(replace, text)

    def _condition(self, condition: Any, name: str, fields: Mapping[str, Any]) -> bool:
        if condition is None:
            return True
        if isinstance(condition, bool):
            return condition
        if not isinstance(condition, dict):
            raise DataError(f"{PRESETS_PATH}: preset '{name}' has a condition that is not an object")
        kind = condition.get("type")

        def text(key: str) -> str:
            return self._expand(str(condition.get(key, "")), name, fields)

        if kind == "const":
            return bool(condition.get("value"))
        if kind in ("equals", "notEquals"):
            return (text("lhs") == text("rhs")) == (kind == "equals")
        if kind in ("inList", "notInList"):
            items = [self._expand(str(item), name, fields) for item in condition.get("list", [])]
            return (text("string") in items) == (kind == "inList")
        if kind in ("matches", "notMatches"):
            return (re.search(text("regex"), text("string")) is not None) == (kind == "matches")
        if kind in ("anyOf", "allOf"):
            results = [self._condition(item, name, fields) for item in condition.get("conditions", [])]
            return any(results) if kind == "anyOf" else all(results)
        if kind == "not":
            return not self._condition(condition.get("condition"), name, fields)
        raise DataError(f"{PRESETS_PATH}: preset '{name}' has a condition of the unknown type '{kind}'")

    def resolve(self, name: str) -> Preset:
        fields = self._fields(name)
        binary_text = fields.get("binaryDir")
        if not isinstance(binary_text, str) or not binary_text:
            raise DataError(f"{PRESETS_PATH}: configure preset '{name}' has no binaryDir")
        binary = Path(self._expand(binary_text, name, fields))
        if not binary.is_absolute():
            binary = self._root / binary
        cache: dict[str, str] = {}
        for variable, entry in fields.get("cacheVariables", {}).items():
            if entry is None:
                continue
            if isinstance(entry, dict):
                entry = entry.get("value", "")
            if isinstance(entry, bool):
                entry = "TRUE" if entry else "FALSE"
            cache[variable] = self._expand(str(entry), name, fields)
        available = self._condition(fields.get("condition"), name, fields)
        return Preset(
            name=name, binary_directory=Path(os.path.normpath(binary)), cache_variables=cache, available=available
        )


@dataclass(frozen=True)
class Presets:
    """The presets that RunTests.py can use: a non-hidden configure preset with build and test presets of its name."""

    presets: dict[str, Preset]

    def get(self, name: str) -> Preset:
        preset = self.presets.get(name)
        if preset is None:
            raise UsageError(
                f"unknown preset '{name}'; {PRESETS_PATH} has these configure, build and test presets: "
                + ", ".join(sorted(self.presets))
            )
        return preset


def read_presets(root: Path, host_system: str, environ: Mapping[str, str]) -> Presets:
    document = _load_document(root / PRESETS_PATH, PRESETS_PATH)
    if not isinstance(document, dict):
        raise DataError(f"{PRESETS_PATH} must hold an object")
    resolver = _PresetResolver(root, document, host_system, environ)

    def visible(kind: str) -> set[str]:
        names: set[str] = set()
        for entry in document.get(kind, []):
            if isinstance(entry, dict) and isinstance(entry.get("name"), str) and not entry.get("hidden", False):
                names.add(entry["name"])
        return names

    usable = set(resolver.names()) & visible("buildPresets") & visible("testPresets")
    return Presets({name: resolver.resolve(name) for name in sorted(usable)})


# ----------------------------------------------------------------------------------------------------------------------
# Plans: the run form and the gates of Arch §16.6


@dataclass(frozen=True)
class GateStep:
    """One step of a gate's composition. labels None means the default labels of Scripts/TestLabels.json;
    leak_sanitizer is the LeakSanitizer setting that every selected test's ASAN_OPTIONS must carry (Arch D61)."""

    kind: str
    preset: str | None
    labels: tuple[str, ...] | None = None
    leak_sanitizer: bool | None = None


_WP_STEPS: Final = (
    GateStep("ctest", "linux-clang-debug"),
    GateStep("ctest", "linux-gcc-debug", ("unit",)),
)
_PHASE_STEPS: Final = _WP_STEPS + (
    GateStep("ctest", "linux-gcc-release"),
    GateStep("ctest", "linux-clang-asan", ("unit", "editor"), leak_sanitizer=True),
    GateStep("ctest", "linux-clang-asan", ("gpu", "scenario", "feature"), leak_sanitizer=False),
    GateStep("ctest", "linux-clang-tsan", ("unit", "editor")),
)
_RELEASE_STEPS: Final = _PHASE_STEPS + (
    GateStep("dist", "linux-gcc-dist", ()),
    GateStep("package", None, ()),
    GateStep("ctest", "linux-gcc-release", ("packaging", "perf")),
    GateStep("ctest", "linux-clang-fuzz", ("fuzz",)),
)
GATE_COMPOSITION: Final[dict[str, tuple[GateStep, ...]]] = {
    "wp": _WP_STEPS,
    "phase": _PHASE_STEPS,
    "release": _RELEASE_STEPS,
}
"""The gates of Arch §16.6 and Testing.md §10.1, step by step."""

FRESH_BUILD_PRESETS: Final[dict[str, tuple[str, ...]]] = {
    "phase": ("linux-clang-asan", "linux-clang-tsan"),
    "release": ("linux-clang-asan", "linux-clang-tsan"),
}
"""The presets whose build directories a gate removes before their first step (Arch D98, §16.6)."""
AUDIT_GATES: Final = frozenset({"phase", "release"})
SCENARIO_ENVIRONMENT_GATES: Final = frozenset({"phase", "release"})
ANY_PENDING_MARKER_FAILS: Final = frozenset({"phase", "release"})


@dataclass(frozen=True)
class StepPlan:
    """One step to execute. kind is "ctest" (configure, build, pre-checks, CTest), "dist" (configure, build and the
    Dist player checks), "package" (Package.py) or "command" (a command run from the repository root);
    directory_name is the step directory below TestOutput/ (None: TestOutput/ itself)."""

    number: int
    kind: str
    preset: Preset | None
    labels: tuple[str, ...]
    leak_sanitizer: bool | None = None
    tests_regex: str | None = None
    exclude_regex: str | None = None
    directory_name: str | None = None
    command: tuple[str, ...] = ()

    @property
    def directory(self) -> Path | None:
        if self.preset is None:
            return None
        if self.directory_name is None:
            return self.preset.test_output
        return self.preset.test_output / self.directory_name

    def describe(self) -> str:
        if self.kind == "package":
            return f"{PACKAGE_SCRIPT} --platform linux --container podman --no-install"
        if self.kind == "command":
            return " ".join(self.command)
        assert self.preset is not None
        if self.kind == "dist":
            return f"{self.preset.name}: build, OnyxPlayer --version --json, PlayerSymbols"
        selection = " ".join(self.labels) if self.labels else f"-R {self.tests_regex}"
        excluded = f" -E {self.exclude_regex}" if self.exclude_regex is not None else ""
        return f"{self.preset.name}: {selection}{excluded}"


@dataclass(frozen=True)
class RunPlan:
    """A run (mode "run"), a gate (mode "gate") or a CI job (mode "ci-job", whose name job is). history_ref is the ref
    whose Work-Package: trailers the empty-selection rule and the pending-marker rule read: main, or HEAD for a CI
    job (the checked-out history)."""

    mode: str
    gate: str | None
    steps: tuple[StepPlan, ...]
    ci: bool
    keep_going: bool
    build: bool
    test_jobs: int
    build_jobs: int | None
    repeat_until_fail: int | None
    history_ref: str = "main"
    job: str | None = None

    @property
    def stops_on_failure(self) -> bool:
        """A gate and a CI job stop at their first failed step unless keep_going."""
        return self.mode in ("gate", "ci-job") and not self.keep_going


def gate_directory_name(gate: str, number: int) -> str:
    return f"Gate-{gate}-{number}"


_GATE_DIRECTORY: Final = re.compile(r"Gate-(?P<gate>" + "|".join(GATES) + r")-[1-9][0-9]*")
"""A gate step directory below TestOutput/ (gate_directory_name)."""


def plan_gate(gate: str, labels: TestLabels, presets: Presets, jobs: int | None, cpu_count: int) -> RunPlan:
    """The steps of gate (Arch §16.6), each with its own directory TestOutput/Gate-<gate>-<n>/ (Arch D106)."""
    steps: list[StepPlan] = []
    for number, spec in enumerate(GATE_COMPOSITION[gate], start=1):
        preset = presets.get(spec.preset) if spec.preset is not None else None
        step_labels = labels.default_names if spec.labels is None else spec.labels
        steps.append(
            StepPlan(
                number=number,
                kind=spec.kind,
                preset=preset,
                labels=tuple(step_labels),
                leak_sanitizer=spec.leak_sanitizer,
                directory_name=gate_directory_name(gate, number) if preset is not None else None,
            )
        )
    return RunPlan(
        mode="gate",
        gate=gate,
        steps=tuple(steps),
        ci=True,
        keep_going=False,
        build=True,
        test_jobs=jobs or cpu_count,
        build_jobs=jobs,
        repeat_until_fail=None,
    )


def parse_labels(text: str, labels: TestLabels) -> tuple[str, ...]:
    """--labels: comma-separated label names of Scripts/TestLabels.json, duplicates dropped, order kept."""
    selected: list[str] = []
    for item in text.split(","):
        name = item.strip()
        if not name:
            raise UsageError(f"--labels '{text}' has an empty label")
        if labels.get(name) is None:
            suggestion = OnyxJSON.closest_name(name, labels.names)
            hint = f"; did you mean '{suggestion}'?" if suggestion else ""
            raise UsageError(f"unknown label '{name}'{hint} (labels: {', '.join(labels.names)})")
        if name not in selected:
            selected.append(name)
    return tuple(selected)


def plan_run(
    preset: Preset,
    step_labels: tuple[str, ...],
    tests_regex: str | None,
    ci: bool,
    build: bool,
    jobs: int | None,
    repeat_until_fail: int | None,
    cpu_count: int,
) -> RunPlan:
    """The run form: one CTest step whose directory is the preset's TestOutput/."""
    step = StepPlan(number=1, kind="ctest", preset=preset, labels=step_labels, tests_regex=tests_regex)
    return RunPlan(
        mode="run",
        gate=None,
        steps=(step,),
        ci=ci,
        keep_going=False,
        build=build,
        test_jobs=jobs or cpu_count,
        build_jobs=jobs,
        repeat_until_fail=repeat_until_fail,
    )


# ----------------------------------------------------------------------------------------------------------------------
# Tool checks (Testing.md §10.4, docs/Dependencies.md §8)


def _parse_version(text: str) -> tuple[int, ...] | None:
    match = _VERSION.search(text)
    if match is None:
        return None
    return tuple(int(part) for part in match.groups() if part is not None)


def _version_text(version: tuple[int, ...]) -> str:
    return ".".join(str(part) for part in version)


def _at_least(found: tuple[int, ...], minimum: tuple[int, ...]) -> bool:
    width = max(len(found), len(minimum))
    return found + (0,) * (width - len(found)) >= minimum + (0,) * (width - len(minimum))


@dataclass
class ToolReport:
    """The tools a run found: absolute program paths and the versions that Summary.json lists under Tools."""

    programs: dict[str, str] = field(default_factory=dict)
    versions: dict[str, str] = field(default_factory=dict)


def _tool_version(
    context: Context, program: str, pattern: re.Pattern[str]
) -> tuple[str | None, tuple[int, ...] | None, str]:
    """(path, version, output) of 'program --version'; path None when program is not on PATH."""
    path = context.processes.which(program, context.environ)
    if path is None:
        return None, None, ""
    result = context.processes.run([path, "--version"], cwd=context.root, env=context.child_environment())
    output = result.stdout + result.stderr
    match = pattern.search(output)
    version = tuple(int(part) for part in match.groups() if part is not None) if match else None
    return path, version, output


def _check_minimum(
    context: Context,
    report: ToolReport,
    problems: list[str],
    requirement: ToolRequirement,
    program: str,
    pattern: re.Pattern[str],
    record_version: bool = True,
) -> None:
    """Looks up program and refuses a version older than requirement's Minimum; with record_version the version found
    goes to Summary.json's Tools under the requirement's name."""
    assert requirement.minimum is not None
    minimum = _parse_version(requirement.minimum)
    assert minimum is not None
    path, version, output = _tool_version(context, program, pattern)
    if path is None:
        problems.append(f"{program} {requirement.minimum} or newer is required, but {program} is not on PATH "
                        f"({TOOL_VERSIONS_PATH} Tools.{requirement.name}.Minimum)")
        return
    if version is None:
        problems.append(f"'{program} --version' printed no version: {output.strip()[:200]}")
        return
    if not _at_least(version, minimum):
        problems.append(f"{program} {requirement.minimum} or newer is required, found {_version_text(version)} "
                        f"({TOOL_VERSIONS_PATH} Tools.{requirement.name}.Minimum)")
        return
    report.programs[program] = path
    if record_version:
        report.versions[requirement.name] = _version_text(version)


def _check_major(
    context: Context,
    report: ToolReport,
    problems: list[str],
    requirement: ToolRequirement,
    program: str,
    pattern: re.Pattern[str],
) -> None:
    """Looks up <program>-<major>, then <program>, and refuses another major (Testing.md §10.4)."""
    assert requirement.major is not None
    candidates = (f"{program}-{requirement.major}", program)
    found: list[tuple[str, tuple[int, ...] | None, str]] = []
    for candidate in candidates:
        path, version, output = _tool_version(context, candidate, pattern)
        if path is None:
            continue
        if version is not None and version[0] == requirement.major:
            report.programs[program] = path
            report.versions[requirement.name] = _version_text(version)
            return
        found.append((candidate, version, output))
    if not found:
        problems.append(f"{program} {requirement.major} required, not found (looked for {candidates[0]} and "
                        f"{candidates[1]} on PATH); install it from apt.llvm.org")
        return
    candidate, version, output = found[0]
    if version is None:
        problems.append(f"'{candidate} --version' printed no version: {output.strip()[:200]}")
        return
    problems.append(f"{program} {requirement.major} required, found {version[0]}; install it from apt.llvm.org")


def _probe_headers(context: Context, compiler: str) -> list[str]:
    """Problems for the GLFW X11 headers that compiler's preprocessor cannot find (one run, __has_include)."""
    path = context.processes.which(compiler, context.environ)
    if path is None:
        return [f"the C compiler '{compiler}' of the selected presets is not on PATH, so the X11 build headers "
                "cannot be checked (docs/Dependencies.md §8)"]
    lines = []
    for header, _ in GLFW_X11_HEADERS:
        lines.append(f"#if !__has_include(<{header}>)")
        lines.append(f'#error "{_MISSING_HEADER_MARKER}{header}"')
        lines.append("#endif")
    source = "\n".join(lines) + "\n"
    result = context.processes.run(
        [path, "-E", "-x", "c", "-"], cwd=context.root, env=context.child_environment(), input_text=source
    )
    missing = []
    for header, package in GLFW_X11_HEADERS:
        if f"{_MISSING_HEADER_MARKER}{header}" in result.stderr + result.stdout:
            missing.append(
                f"the X11 build header <{header}> that GLFW needs is missing ({compiler} cannot find it): install "
                f"{package} or your distribution's equivalent development package (docs/Dependencies.md §8)"
            )
    if result.returncode != 0 and not missing:
        missing.append(f"the X11 header probe with {compiler} failed (exit {result.returncode}): {result.tail(5)}")
    return missing


def check_tools(context: Context, tool_versions: ToolVersions, plan: RunPlan) -> ToolReport:
    """The tool checks of Testing.md §10.1: raises EnvironmentProblem naming every problem found."""
    report = ToolReport()
    problems: list[str] = []
    version_number = re.compile(r"version\s+(\d+)\.(\d+)(?:\.(\d+))?")
    cmake_requirement = tool_versions.requirement("CMake", "Minimum")
    _check_minimum(context, report, problems, cmake_requirement, "cmake", version_number)
    _check_minimum(context, report, problems, cmake_requirement, "ctest", version_number, record_version=False)
    _check_minimum(context, report, problems, tool_versions.requirement("Ninja", "Minimum"), "ninja", _VERSION)
    # The commit gate's git minimum (patch-ids need 'git --attr-source'), the one that Scripts/OnyxGit.py enforces for
    # PreCommit.py and NewWorkPackage.py, read from the same Tools.Git.Minimum.
    _check_minimum(
        context, report, problems, tool_versions.requirement("Git", "Minimum"), "git", _VERSION, record_version=False
    )

    python_requirement = tool_versions.requirement("Python", "Minimum")
    assert python_requirement.minimum is not None
    python_minimum = _parse_version(python_requirement.minimum)
    assert python_minimum is not None
    python_version = tuple(sys.version_info[:3])
    if not _at_least(python_version, python_minimum):
        problems.append(f"Python {python_requirement.minimum} or newer is required, found "
                        f"{_version_text(python_version)}")
    report.versions["Python"] = _version_text(python_version)

    lint_steps = [step for step in plan.steps if LINT_LABEL in step.labels and step.kind == "ctest"]
    if lint_steps:
        _check_major(
            context,
            report,
            problems,
            tool_versions.requirement("ClangFormat", "Major"),
            "clang-format",
            re.compile(r"clang-format version (\d+)\.(\d+)(?:\.(\d+))?"),
        )
        if any(step.preset is not None and step.preset.is_clang for step in lint_steps):
            _check_major(
                context,
                report,
                problems,
                tool_versions.requirement("ClangTidy", "Major"),
                "clang-tidy",
                re.compile(r"LLVM version (\d+)\.(\d+)(?:\.(\d+))?"),
            )

    if context.host_system == "Linux":
        compilers: list[str] = []
        for step in plan.steps:
            if step.preset is not None and step.preset.c_compiler not in compilers:
                compilers.append(step.preset.c_compiler)
        for compiler in compilers:
            problems.extend(_probe_headers(context, compiler))

    if problems:
        raise EnvironmentProblem("\n".join(problems))
    return report


# ----------------------------------------------------------------------------------------------------------------------
# Build directories


def read_cmake_cache(path: Path) -> dict[str, str]:
    """The entries of a CMakeCache.txt ("NAME:TYPE=VALUE" lines)."""
    entries: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line or line.startswith(("#", "//")):
            continue
        key, separator, value = line.partition("=")
        if not separator:
            continue
        entries[key.partition(":")[0]] = value
    return entries


def is_configured(preset: Preset) -> bool:
    """A build directory is configured once configure has generated it: CMakeCache.txt and build.ninja exist."""
    binary = preset.binary_directory
    return (binary / "CMakeCache.txt").is_file() and (binary / "build.ninja").is_file()


def read_build_id(preset: Preset) -> str:
    """The build ID that the last build compiled in (<build>/Generated/BuildInfo.inc, Arch D40), else "unknown"."""
    try:
        text = (preset.binary_directory / "Generated" / "BuildInfo.inc").read_text(encoding="utf-8")
    except OSError:
        return "unknown"
    match = _BUILD_ID_DEFINE.search(text)
    return match.group("value") if match else "unknown"


def remove_tree(context: Context, path: Path) -> bool:
    """Removes a directory below the repository's build/; refuses any other path (a misconfigured binaryDir must
    never delete outside the build trees). Returns whether something was removed."""
    resolved = Path(os.path.abspath(path))
    build_root = Path(os.path.abspath(context.root / "build"))
    if resolved == build_root or not resolved.is_relative_to(build_root):
        raise EnvironmentProblem(f"refusing to remove {resolved}: it does not lie below {build_root}")
    if not resolved.exists() and not resolved.is_symlink():
        return False
    if resolved.is_symlink() or resolved.is_file():
        resolved.unlink()
    else:
        OnyxGit.remove_tree(resolved)
    return True


# ----------------------------------------------------------------------------------------------------------------------
# The registered tests ('ctest --show-only=json-v1') and the pre-checks


@dataclass(frozen=True)
class RegisteredTest:
    """One test of 'ctest --show-only=json-v1'."""

    name: str
    labels: tuple[str, ...]
    command: tuple[str, ...] | None
    environment: tuple[str, ...] | None

    @property
    def label(self) -> str | None:
        return self.labels[0] if len(self.labels) == 1 else None

    @property
    def executable_name(self) -> str | None:
        if not self.command:
            return None
        name = PurePosixPath(self.command[0].replace("\\", "/")).name
        return name[: -len(".exe")] if name.lower().endswith(".exe") else name


def parse_test_listing(text: str, source: str) -> list[RegisteredTest]:
    """The tests of a 'ctest --show-only=json-v1' document (kind ctestInfo, version 1)."""
    try:
        document = OnyxJSON.loads(text, source=source)
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None
    if not isinstance(document, dict) or document.get("kind") != "ctestInfo":
        raise DataError(f"{source}: not a 'ctest --show-only=json-v1' document")
    version = document.get("version")
    if not isinstance(version, dict) or version.get("major") != 1:
        raise DataError(f"{source}: unsupported ctestInfo version {version!r}")
    tests: list[RegisteredTest] = []
    for index, entry in enumerate(document.get("tests", [])):
        if not isinstance(entry, dict) or not isinstance(entry.get("name"), str):
            raise DataError(f"{source}: /tests/{index} has no name")
        properties: dict[str, Any] = {}
        for item in entry.get("properties", []):
            if isinstance(item, dict) and isinstance(item.get("name"), str):
                properties[item["name"]] = item.get("value")
        labels = properties.get("LABELS", [])
        labels = [labels] if isinstance(labels, str) else labels
        environment = properties.get("ENVIRONMENT_MODIFICATION")
        if isinstance(environment, str):
            environment = [environment]
        command = entry.get("command")
        tests.append(
            RegisteredTest(
                name=entry["name"],
                labels=tuple(str(label) for label in labels),
                command=tuple(str(part) for part in command) if isinstance(command, list) else None,
                environment=tuple(str(item) for item in environment) if isinstance(environment, list) else None,
            )
        )
    return tests


def check_test_names(tests: Sequence[RegisteredTest]) -> list[str]:
    """Names unique case-insensitively, free of '*' and '?' and printable ASCII only (Testing.md §2.4)."""
    problems: list[str] = []
    seen: dict[str, str] = {}
    for test in tests:
        if "*" in test.name or "?" in test.name:
            problems.append(f"'{test.name}': a test name must not contain '*' or '?' (they are --test-case filters)")
        outside = next((character for character in test.name if not " " <= character <= "~"), None)
        if outside is not None:
            problems.append(
                f"{ascii(test.name)}: a test name holds only printable ASCII (0x20-0x7E), not U+{ord(outside):04X}: "
                "doctestAddTests.cmake reads the names of --list-test-cases through execute_process and sets no "
                "policy, so on Windows CMake decodes them in the console or ANSI code page (ENCODING AUTO: CMake "
                "before 3.31, or CMP0176 unset) and can register the name garbled, whose --test-case filter then "
                "selects no case"
            )
        key = test.name.casefold()
        if key in seen:
            problems.append(f"'{test.name}' duplicates '{seen[key]}' (names are unique case-insensitively)")
        else:
            seen[key] = test.name
    return problems


def check_test_labels(tests: Sequence[RegisteredTest], labels: TestLabels) -> list[str]:
    """Every test carries exactly one label of Scripts/TestLabels.json (T1); an unbuilt test executable is named."""
    problems: list[str] = []
    for test in tests:
        not_built = _NOT_BUILT_TEST.fullmatch(test.name)
        if not_built and not test.labels:
            problems.append(f"the test executable {not_built.group('target')} is not built (CTest lists "
                            f"'{test.name}'); build the preset, without --no-build")
        elif not test.labels:
            problems.append(f"'{test.name}' has no label; register it with cmake/OnyxTesting.cmake's helpers or "
                            "ox_apply_test_label (Testing.md §2.2)")
        elif len(test.labels) > 1:
            problems.append(f"'{test.name}' has several labels ({', '.join(test.labels)}); every test has one (T1)")
        elif labels.get(test.labels[0]) is None:
            problems.append(
                f"'{test.name}' has the unknown label '{test.labels[0]}' (labels: {', '.join(labels.names)})"
            )
    return problems


@dataclass(frozen=True)
class EnvironmentEntry:
    """One ENVIRONMENT_MODIFICATION entry, "NAME=operation:value"."""

    variable: str
    operation: str
    value: str

    @property
    def text(self) -> str:
        return f"{self.variable}={self.operation}:{self.value}"


def parse_environment_entry(text: str) -> EnvironmentEntry | None:
    variable, separator, rest = text.partition("=")
    operation, colon, value = rest.partition(":")
    if not separator or not colon or not variable or operation not in ENVIRONMENT_OPERATIONS:
        return None
    return EnvironmentEntry(variable=variable, operation=operation, value=value)


def parse_sanitizer_options(text: str) -> dict[str, str]:
    """A sanitizer option string ("a=1:b=2") as a mapping; separators are ':' and whitespace and a later
    repetition wins, as sanitizer_common's flag parser reads it."""
    options: dict[str, str] = {}
    for part in re.split(r"[:\s]+", text):
        if part:
            key, _, value = part.partition("=")
            options[key] = value
    return options


EnvironmentValues = dict[str, tuple[tuple[str, Any], ...]]


def environment_values(entries: Sequence[EnvironmentEntry]) -> EnvironmentValues:
    """The value form of an ENVIRONMENT_MODIFICATION list: per variable its operations in order, sanitizer option
    strings as sorted option sets and path values normalized, so equal values compare equal however they are
    written (Testing.md §8.4, §10.1)."""
    values: dict[str, list[tuple[str, Any]]] = {}
    for entry in entries:
        value: Any
        if entry.variable in SANITIZER_OPTION_VARIABLES and entry.operation == "set":
            value = ("options", tuple(sorted(parse_sanitizer_options(entry.value).items())))
        elif entry.variable in PATH_VARIABLES and entry.operation == "set" and entry.value:
            value = ("path", os.path.normpath(entry.value))
        else:
            value = ("text", entry.value)
        values.setdefault(entry.variable, []).append((entry.operation, value))
    return {variable: tuple(operations) for variable, operations in values.items()}


def describe_environment_difference(
    actual: Sequence[EnvironmentEntry], expected: Sequence[EnvironmentEntry]
) -> list[str]:
    """The variables in which two lists differ as values, for messages."""
    actual_values = environment_values(actual)
    expected_values = environment_values(expected)

    def render(entries: Sequence[EnvironmentEntry], variable: str) -> str:
        return ", ".join(entry.text for entry in entries if entry.variable == variable)

    differences: list[str] = []
    for variable in sorted(set(actual_values) | set(expected_values)):
        if variable not in actual_values:
            differences.append(f"{variable} is missing (expected {render(expected, variable)})")
        elif variable not in expected_values:
            differences.append(f"{variable} is not expected ({render(actual, variable)})")
        elif actual_values[variable] != expected_values[variable]:
            differences.append(f"{variable} is {render(actual, variable)}, expected {render(expected, variable)}")
    return differences


@dataclass(frozen=True)
class BuildFacts:
    """What the pre-checks need to know about one configured build directory."""

    preset: Preset
    sanitize: str
    build_id: str

    @property
    def test_output(self) -> Path:
        return self.preset.test_output


def read_build_facts(preset: Preset) -> BuildFacts:
    cache = read_cmake_cache(preset.binary_directory / "CMakeCache.txt")
    return BuildFacts(preset=preset, sanitize=cache.get("OX_SANITIZE", ""), build_id=read_build_id(preset))


_PROPERTIES_HEADER: Final = "# Generated by cmake/OnyxTesting.cmake"
_PROPERTIES_SET: Final = "set(OX_TEST_ENVIRONMENT_MODIFICATION"


def parse_properties_file(text: str, source: str) -> tuple[str, ...]:
    """The ENVIRONMENT_MODIFICATION list that a generated <Target>-<Label>-Properties.cmake assigns: the bracket
    arguments of its set(OX_TEST_ENVIRONMENT_MODIFICATION ...) command (cmake/OnyxTesting.cmake writes one per
    element)."""
    if not text.startswith(_PROPERTIES_HEADER):
        raise DataError(f"{source}: not a property file generated by cmake/OnyxTesting.cmake")
    start = text.find(_PROPERTIES_SET)
    if start < 0:
        raise DataError(f"{source}: no {_PROPERTIES_SET} ...) command")
    position = start + len(_PROPERTIES_SET)
    entries: list[str] = []
    opening = re.compile(r"\[(=*)\[")
    while True:
        while position < len(text) and text[position] in " \t\r\n":
            position += 1
        if position >= len(text):
            raise DataError(f"{source}: the {_PROPERTIES_SET} command is not closed")
        if text[position] == ")":
            return tuple(entries)
        match = opening.match(text, position)
        if match is None:
            raise DataError(f"{source}: unexpected text in the {_PROPERTIES_SET} command at offset {position}")
        closing = "]" + match.group(1) + "]"
        end = text.find(closing, match.end())
        if end < 0:
            raise DataError(f"{source}: an unterminated bracket argument at offset {position}")
        entries.append(text[match.end() : end])
        position = end + len(closing)


def read_properties_files(context: Context, facts: BuildFacts) -> dict[tuple[str, str], tuple[str, ...]]:
    """(target, label) -> the list of each <build>/Tests/**/<Target>-<Label>-Properties.cmake."""
    files: dict[tuple[str, str], tuple[str, ...]] = {}
    directory = facts.preset.binary_directory / "Tests"
    if not directory.is_dir():
        return files
    for path in sorted(directory.rglob("*-Properties.cmake")):
        parts = path.name[: -len("-Properties.cmake")].split("-")
        if len(parts) != 2:
            continue
        files[(parts[0], parts[1])] = parse_properties_file(
            path.read_text(encoding="utf-8"), context.path_text(path)
        )
    return files


def _parse_entries(test: RegisteredTest, problems: list[str]) -> list[EnvironmentEntry]:
    entries: list[EnvironmentEntry] = []
    for text in test.environment or ():
        entry = parse_environment_entry(text)
        if entry is None:
            problems.append(f"'{test.name}': the ENVIRONMENT_MODIFICATION entry '{text}' is not NAME=operation:value")
        else:
            entries.append(entry)
    return entries


def _inside(path_text: str, directory: Path) -> bool:
    if not path_text:
        return False
    path = Path(os.path.normpath(path_text))
    return path.is_absolute() and path.is_relative_to(Path(os.path.normpath(directory)))


def required_environment_problems(
    test: RegisteredTest,
    entries: Sequence[EnvironmentEntry],
    facts: BuildFacts,
    label: LabelInfo,
    leak_sanitizer: bool | None,
) -> list[str]:
    """Testing.md §2.3's demands on one test: the TestOutput/ variables, PYTHONDONTWRITEBYTECODE, the sanitizer
    option variables of the build and LeakSanitizer by label (Arch D61) and, when the step names one, by step."""
    problems: list[str] = []
    by_variable: dict[str, list[EnvironmentEntry]] = {}
    for entry in entries:
        by_variable.setdefault(entry.variable, []).append(entry)

    def single_set(variable: str) -> EnvironmentEntry | None:
        found = by_variable.get(variable, [])
        if len(found) == 1 and found[0].operation == "set":
            return found[0]
        return None

    required = TEST_OUTPUT_VARIABLES + (DEVICE_TEST_OUTPUT_VARIABLES if label.creates_device else ())
    for variable in required:
        entry = single_set(variable)
        if entry is None:
            problems.append(f"'{test.name}' does not set {variable} (it must be set at or below "
                            f"{facts.test_output.as_posix()}/, Testing.md §2.3)")
        elif not _inside(entry.value, facts.test_output):
            problems.append(f"'{test.name}' sets {variable} to {entry.value}, outside its preset's "
                            f"{facts.test_output.as_posix()}/ (Testing.md §2.3)")
    entry = single_set("PYTHONDONTWRITEBYTECODE")
    if entry is None or not entry.value:
        problems.append(f"'{test.name}' does not set PYTHONDONTWRITEBYTECODE (Testing.md §2.3)")

    expected_sanitizers = SANITIZER_VARIABLES.get(facts.sanitize)
    if expected_sanitizers is None:
        problems.append(f"the build's OX_SANITIZE '{facts.sanitize}' is not one of '', '{ADDRESS_SANITIZER}' and "
                        f"'{THREAD_SANITIZER}'")
        return problems
    for variable in sorted(SANITIZER_OPTION_VARIABLES):
        present = variable in by_variable
        if variable in expected_sanitizers and single_set(variable) is None:
            problems.append(f"'{test.name}' does not set {variable}, which a {facts.sanitize} build needs "
                            "(Testing.md §8.4)")
        elif variable not in expected_sanitizers and present:
            problems.append(f"'{test.name}' sets {variable}, which a build with OX_SANITIZE '{facts.sanitize}' does "
                            "not use (Testing.md §8.4)")
    asan = single_set("ASAN_OPTIONS")
    if facts.sanitize == ADDRESS_SANITIZER and asan is not None:
        detect = parse_sanitizer_options(asan.value).get("detect_leaks")
        expected_by_label = "0" if label.creates_device else "1"
        if detect != expected_by_label:
            setting = "off for device-creating label" if label.creates_device else "on for that label"
            problems.append(
                f"'{test.name}' (label {label.name}) runs with ASAN_OPTIONS detect_leaks={detect}; LeakSanitizer is "
                f"{setting} (detect_leaks={expected_by_label}, Arch D61)"
            )
        if leak_sanitizer is not None and detect != ("1" if leak_sanitizer else "0"):
            problems.append(
                f"'{test.name}' runs with ASAN_OPTIONS detect_leaks={detect}, but this gate step runs "
                f"{'with' if leak_sanitizer else 'without'} LeakSanitizer (Arch D61, §16.6)"
            )
    return problems


def check_environments(
    context: Context,
    tests: Sequence[RegisteredTest],
    facts: BuildFacts,
    labels: TestLabels,
    selected_labels: Sequence[str],
    leak_sanitizer: bool | None,
) -> list[str]:
    """The environment pre-check (Arch D82, T19, Testing.md §2.3, §8.4) over every registered test."""
    properties = read_properties_files(context, facts)
    problems: list[str] = []
    parsed: dict[str, list[EnvironmentEntry]] = {}
    for test in tests:
        if test.label is None or labels.get(test.label) is None:
            continue
        parsed[test.name] = _parse_entries(test, problems)

    # Every property file, and per label the list its files assign (they all come from ox_get_test_environment).
    files: dict[tuple[str, str], list[EnvironmentEntry]] = {}
    references: dict[str, tuple[list[EnvironmentEntry], str]] = {}
    for (target, label_name), entries in sorted(properties.items()):
        file_name = f"{target}-{label_name}-Properties.cmake"
        parsed_entries = []
        for text in entries:
            entry = parse_environment_entry(text)
            if entry is None:
                problems.append(f"{file_name}: the entry '{text}' is not NAME=operation:value")
            else:
                parsed_entries.append(entry)
        files[(target, label_name)] = parsed_entries
        existing = references.get(label_name)
        if existing is not None and environment_values(existing[0]) != environment_values(parsed_entries):
            problems.append(f"{file_name} and {existing[1]} assign different lists to label {label_name}")
        elif existing is None:
            references[label_name] = (parsed_entries, file_name)

    for test in tests:
        if test.name not in parsed:
            continue
        assert test.label is not None
        entries = parsed[test.name]
        label = labels.get(test.label)
        assert label is not None
        if test.environment is None:
            problems.append(f"'{test.name}' has no ENVIRONMENT_MODIFICATION; register it with "
                            "cmake/OnyxTesting.cmake's helpers or ox_apply_test_label (Testing.md §2.2)")
        # A doctest-discovered test (or a helper test of that target and label) against its own property file, any
        # other test of the label against the label's list.
        file_key = (test.executable_name or "", test.label)
        if file_key in files:
            reference_entries = files[file_key]
            reference_name = f"{file_key[0]}-{test.label}-Properties.cmake"
        elif test.label in references:
            reference_entries, reference_name = references[test.label]
        else:
            reference_entries, reference_name = [], ""
        if reference_name and test.environment is not None:
            differences = describe_environment_difference(entries, reference_entries)
            if differences:
                problems.append(f"'{test.name}': its ENVIRONMENT_MODIFICATION differs from {reference_name}: "
                                + "; ".join(differences))
        problems.extend(
            required_environment_problems(
                test, entries, facts, label, leak_sanitizer if test.label in selected_labels else None
            )
        )

    # Labels without a property file: every test of the label carries the label's one list (the most common one).
    by_label: dict[str, list[RegisteredTest]] = {}
    for test in tests:
        if test.name in parsed and test.label not in references and test.environment is not None:
            assert test.label is not None
            by_label.setdefault(test.label, []).append(test)
    for label_name, label_tests in sorted(by_label.items()):
        groups: dict[str, list[RegisteredTest]] = {}
        for test in label_tests:
            key = repr(sorted(environment_values(parsed[test.name]).items()))
            groups.setdefault(key, []).append(test)
        if len(groups) <= 1:
            continue
        majority = max(groups.values(), key=len)
        reference = majority[0]
        for test in label_tests:
            if test in majority:
                continue
            differences = describe_environment_difference(parsed[test.name], parsed[reference.name])
            problems.append(f"'{test.name}': its ENVIRONMENT_MODIFICATION differs from the other {label_name} tests "
                            f"('{reference.name}'): " + "; ".join(differences))
    return problems


# ----------------------------------------------------------------------------------------------------------------------
# OX_TEST_PENDING markers (Testing.md §2.4, T17), as CheckFiles.py's rule F13 lists them


@dataclass(frozen=True)
class PendingMarker:
    """One OX_TEST_PENDING marker: the case it marks (None when CheckFiles found none) and its work package (None
    when the argument is not a string literal "N.k")."""

    name: str | None
    work_package: str | None
    path: str
    line: int

    @property
    def location(self) -> str:
        return f"{self.path}:{self.line}"

    def document(self) -> dict[str, Any]:
        return {"File": self.path, "Line": self.line, "Name": self.name, "WorkPackage": self.work_package}


def parse_pending_markers(text: str, source: str) -> list[PendingMarker]:
    """The markers of a PendingMarkers document ('CheckFiles.py pending --json': {FormatVersion, Markers[{Case, File,
    Line, WorkPackage}], Type})."""
    try:
        reader = _document_reader(OnyxJSON.loads(text, source=source), PENDING_MARKERS_TYPE, source)
        entries = reader.get("Markers", list)
        reader.finish()
        markers: list[PendingMarker] = []
        for index, entry in enumerate(entries):
            marker_reader = OnyxJSON.ObjectReader(
                entry, f"Markers[{index}]", pointer=reader.child("Markers", index), source=source
            )
            markers.append(
                PendingMarker(
                    name=marker_reader.get("Case", (str, type(None))),
                    work_package=marker_reader.get("WorkPackage", (str, type(None))),
                    path=marker_reader.get("File", str),
                    line=marker_reader.get("Line", int),
                )
            )
            marker_reader.finish()
        return markers
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def list_pending_markers(context: Context) -> list[PendingMarker]:
    """Every OX_TEST_PENDING marker of the C and C++ sources under Tests/, from 'Scripts/CheckFiles.py pending
    --json' (rule F13 lists them for this script, so the lint and the gates read the markers with one scanner; the
    work package a marker names exists only in the source, because the marker compiles to doctest's skip decorator,
    which no --no-skip listing can map back to a work package)."""
    script = context.root / CHECK_FILES_SCRIPT
    if not script.is_file():
        raise DataError(f"{CHECK_FILES_SCRIPT} does not exist, so the OX_TEST_PENDING markers cannot be listed (F13)")
    result = context.processes.run(
        [context.python, str(script), "pending", "--json"], cwd=context.root, env=context.child_environment()
    )
    if result.returncode != 0:
        raise DataError(f"{CHECK_FILES_SCRIPT} pending --json exited {result.returncode}: {result.tail(5)}")
    return parse_pending_markers(result.stdout, f"{CHECK_FILES_SCRIPT} pending --json")


def pending_marker_problems(
    markers: Sequence[PendingMarker], gate: str | None, merged: frozenset[str], current: str | None = None
) -> list[str]:
    """The pending-marker rule (T17, Roadmap §0): --gate wp fails on a marker naming a merged work package or current,
    the work package under test (its worktree's OnyxWorkPackage.json: a WP removes its own markers before it merges,
    or they would fail every later WP's gate), --gate phase and --gate release on any marker; a marker whose argument
    is no work package literal fails every gate."""
    if gate is None:
        return []
    problems: list[str] = []
    for marker in markers:
        subject = f"'{marker.name}'" if marker.name else "a marker outside a doctest case"
        if marker.work_package is None or not _WORK_PACKAGE_VALUE.fullmatch(marker.work_package):
            problems.append(f"{marker.location}: {subject} carries an OX_TEST_PENDING whose argument is not a work "
                            "package literal \"N.k\"")
        elif gate in ANY_PENDING_MARKER_FAILS:
            problems.append(f"{marker.location}: {subject} is OX_TEST_PENDING(\"{marker.work_package}\"); "
                            f"--gate {gate} allows no pending marker (T17)")
        elif marker.work_package in merged:
            problems.append(f"{marker.location}: {subject} is OX_TEST_PENDING(\"{marker.work_package}\"), but "
                            f"{marker.work_package} has merged (a Work-Package: trailer on main): remove the marker "
                            "and make the test pass (T17)")
        elif current is not None and marker.work_package == current:
            problems.append(f"{marker.location}: {subject} is OX_TEST_PENDING(\"{marker.work_package}\"), and "
                            f"{marker.work_package} is the work package under test (OnyxWorkPackage.json): remove the "
                            "marker and make the test pass before it merges (T17)")
    return problems


# ----------------------------------------------------------------------------------------------------------------------
# The empty-selection rule (Arch D106, T27)


@dataclass(frozen=True)
class LabelSelection:
    """The selected labels of a step, split by whether they have registered tests and may lack them."""

    populated: tuple[str, ...]
    allowed_empty: tuple[str, ...]
    failing_empty: tuple[str, ...]
    messages: tuple[str, ...]

    @property
    def empty(self) -> bool:
        return not self.populated and not self.failing_empty


def evaluate_label_selection(
    selected: Sequence[str],
    tests: Sequence[RegisteredTest],
    labels: TestLabels,
    merged: frozenset[str],
    current_work_package: str | None,
) -> LabelSelection:
    counts = {name: 0 for name in selected}
    for test in tests:
        if test.label in counts:
            counts[test.label] += 1
    populated: list[str] = []
    allowed: list[str] = []
    failing: list[str] = []
    messages: list[str] = []
    for name in selected:
        if counts[name]:
            populated.append(name)
            continue
        label = labels.get(name)
        assert label is not None
        work_package = label.first_test_work_package
        if work_package in merged:
            failing.append(name)
            messages.append(f"label {name} has no registered test, but its first-test work package {work_package} has "
                            "merged (a Work-Package: trailer on main; Arch D106)")
        elif work_package == current_work_package:
            failing.append(name)
            messages.append(f"label {name} has no registered test, but its first-test work package {work_package} is "
                            "the work package under test (OnyxWorkPackage.json; Arch D106)")
        else:
            allowed.append(name)
            messages.append(f"label {name} has no registered test yet; allowed until work package {work_package} "
                            "merges (Arch D106)")
    return LabelSelection(tuple(populated), tuple(allowed), tuple(failing), tuple(messages))


# ----------------------------------------------------------------------------------------------------------------------
# CTest runs, JUnit files and step outcomes


def ctest_command(ctest: str, plan: RunPlan, step: StepPlan, junit: Path) -> list[str]:
    """The CTest invocation of Testing.md §10.1; a CI job's Tests step selects no label, only its -R expression."""
    assert step.preset is not None
    command = [
        ctest,
        "--preset",
        step.preset.name,
        "--output-junit",
        str(junit),
        "--output-on-failure",
        "--no-tests=error",
    ]
    if step.labels:
        command += ["-L", f"^({'|'.join(step.labels)})$"]
    if COVERAGE_LABEL not in step.labels:
        command += ["-FA", COVERAGE_FIXTURE_EXCLUSION]
    if step.tests_regex is not None:
        command += ["-R", step.tests_regex]
    if step.exclude_regex is not None:
        command += ["-E", step.exclude_regex]
    command += ["-j", str(plan.test_jobs)]
    if plan.repeat_until_fail is not None:
        command += ["--repeat", f"until-fail:{plan.repeat_until_fail}"]
    if plan.ci:
        command.append("--schedule-random")
    return command


@dataclass(frozen=True)
class TestResult:
    """One <testcase> of a CTest JUnit file. status is Passed, Failed, Timeout, Skipped, NotRun (CTest counts it as
    failed: a missing executable, a failed fixture setup) or Disabled (CTest counts it as not run, like a skip)."""

    name: str
    status: str
    seconds: float
    message: str
    output: str


def parse_junit(text: str, source: str) -> list[TestResult]:
    """The test results of a CTest --output-junit file: status "run" passed, "fail" failed (a Timeout failure
    message is a timeout), "notrun" skipped (SKIP_RETURN_CODE or SKIP_REGULAR_EXPRESSION) or not run, "disabled"
    disabled (CTest 4.4's JUnit writer, measured)."""
    try:
        root = ElementTree.fromstring(text)
    except ElementTree.ParseError as error:
        raise DataError(f"{source}: {error}") from None
    suites = [root] if root.tag == "testsuite" else list(root.iter("testsuite"))
    if root.tag not in ("testsuite", "testsuites"):
        raise DataError(f"{source}: the root element is <{root.tag}>, not <testsuite>")
    results: list[TestResult] = []
    for suite in suites:
        for case in suite.findall("testcase"):
            name = case.get("name")
            if name is None:
                raise DataError(f"{source}: a <testcase> without a name")
            try:
                seconds = float(case.get("time", "0") or 0)
            except ValueError:
                raise DataError(f"{source}: '{name}' has the time '{case.get('time')}'") from None
            status_text = case.get("status", "")
            failure = case.find("failure")
            skipped = case.find("skipped")
            output_element = case.find("system-out")
            output = output_element.text or "" if output_element is not None else ""
            if status_text == "run" and failure is None:
                status, message = "Passed", ""
            elif status_text in ("run", "fail"):
                message = failure.get("message", "") if failure is not None else ""
                status = "Timeout" if message == "Timeout" else "Failed"
            elif status_text == "notrun":
                message = skipped.get("message", "") if skipped is not None else ""
                status = "Skipped" if message.startswith(("SKIP_RETURN_CODE", "SKIP_REGULAR_EXPRESSION")) else "NotRun"
            elif status_text == "disabled":
                status, message = "Disabled", "Disabled"
            else:
                raise DataError(f"{source}: '{name}' has the unknown status '{status_text}'")
            results.append(TestResult(name=name, status=status, seconds=seconds, message=message, output=output))
    return results


def output_tail(output: str, lines: int = OUTPUT_TAIL_LINES) -> str:
    return "\n".join(output.rstrip("\n").splitlines()[-lines:])


def find_artifacts(context: Context, output: str, test_output: Path) -> list[str]:
    """Files under the preset's TestOutput/ that a test's output names and that exist, repository-relative."""
    artifacts: set[str] = set()
    for match in _ARTIFACT_PATH.finditer(output):
        candidate = Path(match.group(1).rstrip(".:"))
        try:
            inside = Path(os.path.abspath(candidate)).is_relative_to(Path(os.path.abspath(test_output)))
            if inside and candidate.is_file():
                artifacts.add(context.path_text(candidate))
        except OSError:
            continue
    return sorted(artifacts)


def matches_any(name: str, patterns: Iterable[str]) -> bool:
    return any(fnmatch.fnmatchcase(name, pattern) for pattern in patterns)


def read_coverage_summary(path: Path, display: str) -> dict[str, Any]:
    """A step's Coverage (Summary.json, Testing.md §10.2) from CheckCoverage.py's Report.json (Type CoverageReport,
    §6.3): {Covered, Missing, Total} of each coverage kind the report holds."""
    try:
        document = OnyxJSON.read_file(path)
    except (OSError, OnyxJSON.JSONError) as error:
        raise DataError(f"{display}: {error}") from None
    if not isinstance(document, dict) or document.get("Type") != COVERAGE_REPORT_TYPE:
        raise DataError(f"{display}: Type is not '{COVERAGE_REPORT_TYPE}'")
    coverage: dict[str, Any] = {}
    for kind in KNOWN_COVERAGE_KINDS:
        entry = document.get(kind)
        if entry is None:
            continue
        if (
            not isinstance(entry, dict)
            or isinstance(entry.get("Total"), bool)
            or not isinstance(entry.get("Total"), int)
            or isinstance(entry.get("Covered"), bool)
            or not isinstance(entry.get("Covered"), int)
            or not isinstance(entry.get("Missing"), list)
        ):
            raise DataError(f"{display}: /{kind} needs the integers Total and Covered and the list Missing")
        coverage[kind] = {"Covered": entry["Covered"], "Missing": list(entry["Missing"]), "Total": entry["Total"]}
    return coverage


@dataclass
class StepOutcome:
    """What one step produced; Summary.json and the GateRecord are written from these."""

    plan: StepPlan
    result: str = "NotRun"
    exit_code: int = EXIT_PASSED
    empty: bool = False
    junit: Path | None = None
    counts: dict[str, int] = field(default_factory=lambda: {"Failed": 0, "NotRun": 0, "Passed": 0, "Skipped": 0})
    failures: list[dict[str, Any]] = field(default_factory=list)
    label_seconds: dict[str, float] = field(default_factory=dict)
    duration: float = 0.0
    checks: list[Check] = field(default_factory=list)
    not_verified: list[dict[str, str]] = field(default_factory=list)
    warnings: list[dict[str, str]] = field(default_factory=list)
    coverage: dict[str, Any] | None = None
    results: list[TestResult] = field(default_factory=list)
    build_id: str | None = None

    def fail(self, check: Check, messages: Iterable[str], exit_code: int) -> None:
        check.fail(messages)
        self.result = "Failed"
        self.exit_code = max(self.exit_code, exit_code)

    @property
    def failed(self) -> bool:
        return self.result == "Failed"

    def step_document(self, context: Context) -> dict[str, Any]:
        document: dict[str, Any] = {
            "Checks": [check.document() for check in self.checks],
            "Counts": dict(self.counts),
            "DurationSeconds": round(self.duration, 1),
            "Empty": self.empty,
            "Failures": self.failures,
            "JUnit": context.path_text(self.junit) if self.junit is not None else None,
            "LabelSeconds": {label: round(seconds, 1) for label, seconds in sorted(self.label_seconds.items())},
            "Labels": list(self.plan.labels),
            "Preset": self.plan.preset.name if self.plan.preset is not None else None,
            "Result": self.result,
        }
        if self.coverage is not None:
            document["Coverage"] = self.coverage
        return document

    def record_document(self, context: Context) -> dict[str, Any]:
        return {
            "Counts": dict(self.counts),
            "Empty": self.empty,
            "JUnit": context.path_text(self.junit) if self.junit is not None else None,
            "Labels": list(self.plan.labels),
            "Preset": self.plan.preset.name if self.plan.preset is not None else None,
            "Result": self.result,
        }


# ----------------------------------------------------------------------------------------------------------------------
# Post-run checks: the feature matrix (T24, Arch D93) and the scenario environments (Arch D94)


@dataclass(frozen=True)
class GoldenResult:
    """TestOutput/Golden/Results/<Suite>/<Name>.json (Type GoldenResult {Compared, Passed, TestCase}, Testing.md §3)."""

    compared: bool
    passed: bool
    test_case: str


def read_test_warning(path: Path, display: str) -> dict[str, str]:
    """A TestWarning document {FormatVersion, Kind, Message, Type} (Testing.md §3), read strictly, as the Summary.json
    Warnings entry {Kind, Message}; DataError on any deviation."""
    try:
        reader = _document_reader(_load_document(path, display), TEST_WARNING_TYPE, display)
        kind = reader.get("Kind", str)
        message = reader.get("Message", str)
        reader.finish()
        if kind not in WARNING_KINDS:
            raise reader.error(f"Kind '{kind}' is none of {', '.join(WARNING_KINDS)}", "Kind")
        if not message.strip():
            raise reader.error("Message is empty", "Message")
        return {"Kind": kind, "Message": message}
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_golden_result(path: Path, display: str) -> GoldenResult:
    try:
        reader = _document_reader(_load_document(path, display), GOLDEN_RESULT_TYPE, display)
        result = GoldenResult(
            compared=reader.get("Compared", bool),
            passed=reader.get("Passed", bool),
            test_case=reader.get("TestCase", str),
        )
        reader.finish()
        return result
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


@dataclass(frozen=True)
class TestCaseRecord:
    """TestOutput/Coverage/TestCases.<Producer>.<pid>.json (Type TestCaseRecord, Testing.md §3): whether it is a
    main run and each Lua Test.Case's status (the TestReport of Scripting.md §11.1)."""

    main_run: bool
    producer: str
    test_case: str
    case_statuses: dict[str, str]


def read_test_case_record(path: Path, display: str) -> TestCaseRecord:
    try:
        reader = _document_reader(_load_document(path, display), TEST_CASE_RECORD_TYPE, display)
        main_run = reader.get("MainRun", bool)
        reader.get("Pid", int)
        producer = reader.get("Producer", str)
        test_case = reader.get("TestCase", str)
        tests = reader.get("Tests", dict)
        reader.finish()
        tests_reader = OnyxJSON.ObjectReader(tests, "Tests", pointer="/Tests", source=display)
        for key in ("Total", "Passed", "Failed", "Pending"):
            tests_reader.get(key, int)
        cases = tests_reader.get("Cases", list)
        tests_reader.finish()
        statuses: dict[str, str] = {}
        for index, case in enumerate(cases):
            case_reader = OnyxJSON.ObjectReader(case, f"Tests.Cases[{index}]", pointer=f"/Tests/Cases/{index}",
                                                source=display)
            name = case_reader.get("Name", str)
            status = case_reader.get("Status", str)
            case_reader.get("Script", str)
            case_reader.get("Message", str)
            for key in ("Line", "StartFrame", "EndFrame", "Checks"):
                case_reader.get(key, int)
            case_reader.finish()
            if status not in ("Pending", "Running", "Passed", "Failed"):
                raise case_reader.error(f"Status '{status}' is not Pending, Running, Passed or Failed", "Status")
            statuses[name] = status
        return TestCaseRecord(main_run=main_run, producer=producer, test_case=test_case, case_statuses=statuses)
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_feature_matrix(path: Path, display: str) -> list[tuple[str, list[str]]]:
    """Tests/FeatureTest/FeatureMatrix.json (Type FeatureMatrix, Rows[{Feature, Tests[]}], Arch §16.4)."""
    try:
        reader = _document_reader(_load_document(path, display), FEATURE_MATRIX_TYPE, display)
        rows_value = reader.get("Rows", list)
        reader.finish()
        rows: list[tuple[str, list[str]]] = []
        for index, row in enumerate(rows_value):
            row_reader = OnyxJSON.ObjectReader(
                row, f"Rows[{index}]", pointer=reader.child("Rows", index), source=display
            )
            feature = row_reader.get("Feature", str)
            tests = row_reader.get("Tests", list)
            row_reader.finish()
            if not all(isinstance(entry, str) and entry for entry in tests):
                raise row_reader.error("Tests must hold non-empty strings", "Tests")
            rows.append((feature, list(tests)))
        return rows
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def _statuses_by_name(outcomes: Iterable[StepOutcome]) -> dict[str, list[str]]:
    statuses: dict[str, list[str]] = {}
    for outcome in outcomes:
        if outcome.junit is None:
            continue
        for result in outcome.results:
            statuses.setdefault(result.name, []).append(result.status)
    return statuses


def _passed_only(statuses: Sequence[str]) -> bool:
    """A Passed result in at least one JUnit file and no other result in any (Arch D107)."""
    return "Passed" in statuses and all(status == "Passed" for status in statuses)


def check_feature_matrix(context: Context, outcomes: Sequence[StepOutcome]) -> Check:
    """Every FeatureMatrix entry passed in this gate (Testing.md §10.1, §6.3, T24); skipped while the file is absent."""
    check = Check("FeatureMatrix")
    path = context.root / FEATURE_MATRIX_PATH
    if not path.is_file():
        check.result = "Skipped"
        check.messages.append(f"{FEATURE_MATRIX_PATH} does not exist yet (WP 10.4 adds it), so no entry is checked")
        return check
    rows = read_feature_matrix(path, FEATURE_MATRIX_PATH)
    statuses = _statuses_by_name(outcomes)
    ran = [outcome for outcome in outcomes if outcome.junit is not None and outcome.plan.preset is not None]
    presets: list[Preset] = []
    for outcome in ran:
        assert outcome.plan.preset is not None
        if outcome.plan.preset not in presets:
            presets.append(outcome.plan.preset)
    problems: list[str] = []
    records: list[tuple[str, TestCaseRecord]] | None = None
    for feature, entries in rows:
        for entry in entries:
            if entry.startswith("Golden "):
                problem = _golden_entry_problem(context, entry[len("Golden ") :], presets, ran)
            elif entry.startswith("FeatureTest "):
                if records is None:
                    records = _main_run_records(context, ran)
                problem = _feature_test_entry_problem(entry[len("FeatureTest ") :], records)
            else:
                problem = _ctest_entry_problem(entry, statuses)
            if problem is not None:
                problems.append(f"{feature}: '{entry}' {problem}")
    if problems:
        check.fail(problems)
    else:
        check.messages.append(f"{sum(len(entries) for _, entries in rows)} entries of {len(rows)} rows passed")
    return check


def _ctest_entry_problem(entry: str, statuses: Mapping[str, Sequence[str]]) -> str | None:
    matched = sorted(name for name in statuses if fnmatch.fnmatchcase(name, entry))
    if not matched:
        return "matches no test of this gate's JUnit files"
    bad = [f"{name} ({', '.join(statuses[name])})" for name in matched if not _passed_only(statuses[name])]
    if bad:
        return "did not pass in this gate: " + "; ".join(bad)
    return None


def _golden_entry_problem(
    context: Context, golden: str, presets: Sequence[Preset], outcomes: Sequence[StepOutcome]
) -> str | None:
    suite, separator, name = golden.rpartition("/")
    if not separator or not suite or not name:
        return "is not 'Golden <Suite>/<Name>'"
    reasons: list[str] = []
    for preset in presets:
        path = preset.test_output / "Golden" / "Results" / suite / f"{name}.json"
        if not path.is_file():
            reasons.append(f"{preset.name}: no {context.path_text(path)}")
            continue
        result = read_golden_result(path, context.path_text(path))
        preset_statuses = _statuses_by_name(outcome for outcome in outcomes if outcome.plan.preset == preset)
        if not result.compared or not result.passed:
            reasons.append(
                f"{preset.name}: Compared {str(result.compared).lower()}, Passed {str(result.passed).lower()}"
            )
        elif not _passed_only(preset_statuses.get(result.test_case, [])):
            reasons.append(f"{preset.name}: written by '{result.test_case}', which did not pass in this gate")
        else:
            return None
    return "has no compared and passed result from a case that passed in this gate (" + "; ".join(reasons) + ")"


def _main_run_records(context: Context, outcomes: Sequence[StepOutcome]) -> list[tuple[str, TestCaseRecord]]:
    """The TestCaseRecords with MainRun true of the presets whose steps ran the feature label in this gate."""
    records: list[tuple[str, TestCaseRecord]] = []
    seen: set[Path] = set()
    for outcome in outcomes:
        preset = outcome.plan.preset
        if preset is None or FEATURE_LABEL not in outcome.plan.labels or preset.test_output in seen:
            continue
        seen.add(preset.test_output)
        directory = preset.test_output / "Coverage"
        if not directory.is_dir():
            continue
        for path in sorted(directory.glob("TestCases.*.json")):
            record = read_test_case_record(path, context.path_text(path))
            if record.main_run:
                records.append((context.path_text(path), record))
    return records


def _feature_test_entry_problem(case: str, records: Sequence[tuple[str, TestCaseRecord]]) -> str | None:
    if not records:
        return "has no main-run record (a TestCaseRecord with MainRun true) in this gate"
    bad = [
        f"{path} says {record.case_statuses.get(case, 'nothing')}"
        for path, record in records
        if record.case_statuses.get(case) != "Passed"
    ]
    if bad:
        return "is not Passed in every main-run record: " + "; ".join(bad)
    return None


def _scenario_environment(text: str, display: str) -> dict[str, Any] | None:
    """The Environment directive of a scenario, read from the directive lines before its first request."""
    for number, line in enumerate(text.splitlines(), start=1):
        if not line.strip():
            continue
        try:
            value = OnyxJSON.loads(line, source=f"{display}:{number}")
        except OnyxJSON.JSONError as error:
            raise DataError(str(error)) from None
        if not isinstance(value, dict):
            raise DataError(f"{display}:{number}: a scenario line must be a JSON object")
        if "jsonrpc" in value or "method" in value:
            return None
        if "Environment" in value:
            environment = value["Environment"]
            if not isinstance(environment, dict):
                raise DataError(f"{display}:{number}: the Environment directive must hold an object")
            return environment
    return None


def _executable_name(name: str, context: Context) -> str:
    return f"{name}.exe" if context.host_system == "Windows" else name


def demo_environment(context: Context, preset: Preset) -> dict[str, str]:
    """The environment of verification commands (Roadmap §0, Arch D110): caches and settings under the preset's
    TestOutput/Tmp/ and no implicit Vulkan layer."""
    temporary = preset.test_output / "Tmp"
    temporary.mkdir(parents=True, exist_ok=True)
    return context.child_environment(
        {
            "TMPDIR": str(temporary),
            "XDG_CACHE_HOME": str(temporary / "Cache"),
            "MESA_SHADER_CACHE_DIR": str(temporary / "Cache" / "Mesa"),
            "VK_LOADER_LAYERS_DISABLE": "~implicit~",
            "ONYX_SETTINGS_DIR": str(temporary / "Settings"),
        }
    )


def check_scenario_environments(context: Context, presets: Presets) -> Check:
    """Every scenario's Environment directive equals the reference preset's environment on this machine (Arch D94);
    skipped while Tests/Scenarios/ holds no scenario."""
    check = Check("Scenario environments")
    scenarios = [path for path in context.git.list_files(SCENARIOS_DIRECTORY) if path.endswith(".jsonl")]
    if not scenarios:
        check.result = "Skipped"
        check.messages.append(f"{SCENARIOS_DIRECTORY}/ holds no scenario yet, so no Environment directive is checked")
        return check
    directives: list[tuple[str, dict[str, Any]]] = []
    for scenario in scenarios:
        path = context.root / scenario
        if not path.is_file():
            continue
        environment = _scenario_environment(path.read_text(encoding="utf-8"), scenario)
        if environment is not None:
            directives.append((scenario, environment))
    if not directives:
        check.messages.append(f"{len(scenarios)} scenarios, none with an Environment directive")
        return check
    reference = presets.get(REFERENCE_PRESET)
    editor = reference.binary_directory / "bin" / _executable_name("OnyxEditor", context)
    result = context.processes.run(
        [str(editor), "--version", "--json"], cwd=context.root, env=demo_environment(context, reference)
    )
    if result.returncode != 0:
        check.fail([f"'{context.path_text(editor)} --version --json' exited {result.returncode}: {result.tail(5)}"])
        return check
    try:
        version = OnyxJSON.loads(result.stdout, source=f"{context.path_text(editor)} --version --json")
    except OnyxJSON.JSONError as error:
        check.fail([str(error)])
        return check
    expected = version.get("Environment") if isinstance(version, dict) else None
    if not isinstance(expected, dict):
        check.fail([f"'{context.path_text(editor)} --version --json' printed no Environment object"])
        return check
    problems = [
        f"{scenario}: Environment {OnyxJSON.dumps_compact(environment)} differs from this machine's reference "
        f"environment {OnyxJSON.dumps_compact(expected)}; refresh the expectations in an env-<date> commit (T25, D94)"
        for scenario, environment in directives
        if environment != expected
    ]
    if problems:
        check.fail(problems)
    else:
        check.messages.append(f"{len(directives)} Environment directives equal {OnyxJSON.dumps_compact(expected)}")
    return check


def run_audit(context: Context) -> Check:
    """'PreCommit.py audit' (Testing.md §10.3) under --gate phase and --gate release."""
    check = Check("PreCommit audit")
    script = context.root / PRECOMMIT_SCRIPT
    if not script.is_file():
        check.fail([f"{PRECOMMIT_SCRIPT} does not exist"])
        return check
    context.say(f"== {PRECOMMIT_SCRIPT} audit")
    result = context.processes.run(
        [context.python, str(script), "audit"], cwd=context.root, env=context.child_environment(), echo=context.out
    )
    if result.returncode != 0:
        check.fail([f"{PRECOMMIT_SCRIPT} audit exited {result.returncode}: {result.tail(10)}"])
    return check


def _guarded(name: str, check: Callable[[], Check]) -> Check:
    """Runs a check; an invalid document it reads fails the check instead of the whole run."""
    try:
        return check()
    except (DataError, OSError) as error:
        return Check(name, "Failed", [str(error)])


# ----------------------------------------------------------------------------------------------------------------------
# Failure excerpts and GitHub annotations (--ci-job, Testing.md §10.1)

_NINJA_STATUS: Final = re.compile(r"\[[0-9]+/[0-9]+\] ")
"""Ninja's status line, NINJA_STATUS's default '[%f/%t] '."""

ExcerptFinder = Callable[[Iterable[str]], list[str] | None]
"""Locates the block of a child's output that explains its failure."""


def bounded_line(line: str) -> str:
    """line cut to EXCERPT_LINE_CHARACTERS characters, ' [...]' marking the cut."""
    return line[:EXCERPT_LINE_CHARACTERS] + " [...]" if len(line) > EXCERPT_LINE_CHARACTERS else line


def bounded_excerpt(lines: Sequence[str]) -> str:
    """lines joined for a check message or an annotation: at most EXCERPT_LINES lines of at most
    EXCERPT_LINE_CHARACTERS characters and EXCERPT_BYTES bytes of UTF-8 in all; '[...]' marks a cut."""
    kept: list[str] = []
    size = 0
    for line in lines[:EXCERPT_LINES]:
        line = bounded_line(line)
        cost = len(line.encode("utf-8")) + 1
        if size + cost > EXCERPT_BYTES:
            kept.append("[...]")
            return "\n".join(kept)
        kept.append(line)
        size += cost
    if len(lines) > EXCERPT_LINES:
        kept.append("[...]")
    return "\n".join(kept)


def ninja_failure_block(lines: Iterable[str]) -> list[str] | None:
    """The first block that Ninja prints for a failed edge: its 'FAILED: <outputs>' line, the command and what the
    command printed, up to the next status line '[n/m] ', the next 'FAILED:' line or 'ninja: build stopped'; at most
    EXCERPT_LINES + 1 lines (bounded_excerpt marks the cut). None when the output holds no FAILED: line."""
    block: list[str] | None = None
    for raw in lines:
        line = raw.rstrip("\r\n")
        if block is None:
            if line.startswith("FAILED: "):
                block = [line]
            continue
        if line.startswith(("FAILED: ", "ninja: build stopped")) or _NINJA_STATUS.match(line):
            break
        block.append(line)
        if len(block) > EXCERPT_LINES:
            break
    return block


def cmake_error_block(lines: Iterable[str]) -> list[str] | None:
    """The first 'CMake Error' message: its first line and the indented, blank and 'Call Stack' lines after it, up to
    the next line that starts at column 0 (such as '-- Configuring incomplete, errors occurred!'). A message that
    starts 'CMake Error: ' (cmSystemTools::Error, such as 'Could not read presets from <dir>:' or a generator that
    does not match the cache) may go on at column 0, so its non-blank lines up to a blank line, a '-- ' line or the
    next 'CMake ' line belong to it too. At most EXCERPT_LINES + 1 lines. None when the output holds no CMake Error."""
    block: list[str] | None = None
    continued = False
    for raw in lines:
        line = raw.rstrip("\r\n")
        if block is None:
            if line.startswith("CMake Error"):
                block = [line]
                continued = line.startswith("CMake Error: ")
            continue
        if continued and line.strip() and not line.startswith(("-- ", "CMake ")):
            block.append(line)
        elif line and not line[0].isspace() and not line.startswith("Call Stack"):
            break
        else:
            continued = False
            block.append(line)
        if len(block) > EXCERPT_LINES:
            break
    while block and not block[-1].strip():
        block.pop()
    return block


def failure_excerpt(log: Path | None, tail: str, finders: Sequence[ExcerptFinder]) -> str:
    """What explains a failed child: the first block that one of finders locates in the log (read line by line, so
    memory stays bounded) or, without a log, in tail; else the last EXCERPT_LINES lines of tail."""
    for finder in finders:
        if log is not None:
            try:
                with open(log, encoding="utf-8", errors="replace") as stream:
                    block = finder(stream)
            except OSError:
                block = finder(tail.splitlines())
        else:
            block = finder(tail.splitlines())
        if block:
            return bounded_excerpt(block)
    return bounded_excerpt(tail.rstrip("\n").splitlines()[-EXCERPT_LINES:])


def escape_workflow_data(text: str) -> str:
    """text as the message of a GitHub workflow command (the toolkit's escapeData: %, CR and LF)."""
    return text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def escape_workflow_property(text: str) -> str:
    """text as a property value of a GitHub workflow command (the toolkit's escapeProperty: also ':' and ',')."""
    return escape_workflow_data(text).replace(":", "%3A").replace(",", "%2C")


def error_annotation(title: str, message: str) -> str:
    """The workflow command '::error title=<title>::<message>' that makes GitHub Actions show an error annotation."""
    return f"::error title={escape_workflow_property(title)}::{escape_workflow_data(message)}"


def _utf16_units(text: str) -> int:
    """The length of text in UTF-16 code units, as .NET strings count it."""
    return len(text.encode("utf-16-le")) // 2


def _cut_to_units(text: str, budget: int) -> str:
    """The longest start of text of at most budget UTF-16 code units."""
    total = 0
    for index, character in enumerate(text):
        total += 2 if ord(character) > 0xFFFF else 1
        if total > budget:
            return text[:index]
    return text


def annotation_message(message: str, keep_end: bool = False) -> str:
    """message within ANNOTATION_MESSAGE_UNITS UTF-16 code units, cut at whole lines with a '[...]' line at the cut:
    its first lines, or with keep_end its first line (a failed test's result) and its last lines (the end of the test's
    output, which shows what failed)."""
    if _utf16_units(message) <= ANNOTATION_MESSAGE_UNITS:
        return message
    marker = "[...]"
    lines = message.split("\n")
    if keep_end and len(lines) > 1:
        budget = ANNOTATION_MESSAGE_UNITS - _utf16_units(lines[0]) - _utf16_units(marker) - 2
        ending: list[str] = []
        for line in reversed(lines[1:]):
            cost = _utf16_units(line) + 1
            if cost > budget:
                break
            ending.append(line)
            budget -= cost
        if ending:
            return "\n".join([lines[0], marker, *reversed(ending)])
    budget = ANNOTATION_MESSAGE_UNITS - _utf16_units(marker) - 1
    kept: list[str] = []
    for line in lines:
        cost = _utf16_units(line) + 1
        if cost > budget:
            if not kept:
                kept.append(_cut_to_units(line, budget - 1))
            break
        kept.append(line)
        budget -= cost
    return "\n".join([*kept, marker])


def capped_annotations(job: str, items: Sequence[tuple[str, str]]) -> list[tuple[str, str]]:
    """At most MAX_ANNOTATIONS (title, message) pairs: the first MAX_ANNOTATIONS - 1 and one that names the rest."""
    if len(items) <= MAX_ANNOTATIONS:
        return list(items)
    shown = list(items[: MAX_ANNOTATIONS - 1])
    rest = items[MAX_ANNOTATIONS - 1 :]
    names = [title.removeprefix(f"{job}: ") for title, _ in rest]
    message = bounded_excerpt([f"{len(rest)} more failures, listed in the job log and Summary.json:", *names])
    shown.append((f"{job}: and {len(rest)} more", annotation_message(message)))
    return shown


def annotate_fatal_error(context: Context, job: str | None, message: str) -> None:
    """In a GitHub Actions run of --ci-job, the error that ends RunTests.py before its checks report (an unknown job,
    a missing tool, an invalid document) as an error annotation; elsewhere nothing."""
    if job is not None and context.environ.get("GITHUB_ACTIONS") == "true":
        text = annotation_message(bounded_excerpt(message.splitlines()))
        print(error_annotation(f"{job}: RunTests.py", text), file=context.out, flush=True)


# ----------------------------------------------------------------------------------------------------------------------
# Running a plan


class PlanExecution:
    """One run of a RunPlan: its steps, the gate's extra checks, Summary.json and the GateRecord."""

    def __init__(
        self,
        context: Context,
        plan: RunPlan,
        labels: TestLabels,
        presets: Presets,
        tools: ToolReport,
    ) -> None:
        self.context = context
        self.plan = plan
        self.labels = labels
        self.presets = presets
        self.tools = tools
        self.outcomes: list[StepOutcome] = []
        self.checks: list[Check] = []
        self.pending: list[PendingMarker] = []
        self.package_unavailable_reason: str | None = None
        self.started = context.clock()
        self._merged: frozenset[str] | None = None
        self._current: tuple[str | None] | None = None
        self.summary_paths: list[Path] = []
        self.record_path: Path | None = None
        self.tree_hash: str | None = None

    # Git facts, read once.
    def merged(self) -> frozenset[str]:
        if self._merged is None:
            self._merged = self.context.git.merged_work_packages(self.plan.history_ref)
        return self._merged

    def current_work_package(self) -> str | None:
        if self._current is None:
            self._current = (self.context.git.current_work_package(),)
        return self._current[0]

    @property
    def not_verified(self) -> list[dict[str, str]]:
        return [item for outcome in self.outcomes for item in outcome.not_verified]

    @property
    def warnings(self) -> list[dict[str, str]]:
        return [warning for outcome in self.outcomes for warning in outcome.warnings]

    # The run.
    def execute(self) -> int:
        context = self.context
        plan = self.plan
        gate = plan.gate
        if gate is not None:
            self.tree_hash = context.git.working_tree_hash()
            context.say(f"== Gate {gate}: {len(plan.steps)} steps; tree {self.tree_hash}")
            self._prepare_gate_directories()
        elif plan.job is not None:
            context.say(f"== CI job {plan.job}: {len(plan.steps)} merged steps")
            self._prepare_job_directories()

        pending_check = Check("Pending markers")
        self.checks.append(pending_check)
        try:
            self.pending = list_pending_markers(context)
        except DataError as error:
            pending_check.fail([str(error)])
        else:
            problems = pending_marker_problems(
                self.pending,
                gate,
                self.merged() if gate is not None else frozenset(),
                self.current_work_package() if gate is not None else None,
            )
            if problems:
                pending_check.fail(problems)
            else:
                listed = "".join(f"; {marker.location} {marker.work_package}" for marker in self.pending[:10])
                pending_check.messages.append(f"{len(self.pending)} pending markers{listed}")
        if gate in AUDIT_GATES:
            self.checks.append(run_audit(context))

        stopped_at: int | None = None
        if any(check.failed for check in self.checks) and not plan.keep_going:
            stopped_at = 0
        fresh_presets = list(FRESH_BUILD_PRESETS.get(gate or "", ()))
        for step in plan.steps:
            if stopped_at is not None:
                self.outcomes.append(StepOutcome(plan=step))
                continue
            if step.preset is not None and step.preset.name in fresh_presets:
                for name in fresh_presets:
                    self._clean_for_fresh_build(self.presets.get(name))
                fresh_presets.clear()
            context.say(f"== Step {step.number}/{len(plan.steps)}: {step.describe()}")
            outcome = self._execute_step(step)
            self.outcomes.append(outcome)
            self._write_summaries()
            if outcome.failed and plan.stops_on_failure:
                stopped_at = step.number

        if gate is not None:
            if stopped_at is None:
                self.checks.append(_guarded("FeatureMatrix", lambda: check_feature_matrix(context, self.outcomes)))
                if gate in SCENARIO_ENVIRONMENT_GATES:
                    self.checks.append(
                        _guarded("Scenario environments", lambda: check_scenario_environments(context, self.presets))
                    )
            else:
                where = "its pre-checks" if stopped_at == 0 else f"step {stopped_at}"
                skipped = ["FeatureMatrix"] + (["Scenario environments"] if gate in SCENARIO_ENVIRONMENT_GATES else [])
                for name in skipped:
                    self.checks.append(Check(name, "Skipped", [f"the gate stopped at {where} (no --keep-going)"]))
            self._finish_gate()
        exit_code = self.exit_code()
        self._write_summaries(exit_code)
        self._report(exit_code)
        if plan.job is not None and context.environ.get("GITHUB_ACTIONS") == "true":
            for title, message in self.annotations():
                context.say(error_annotation(title, message))
        return exit_code

    def annotations(self) -> list[tuple[str, str]]:
        """The (title, message) of each GitHub annotation of a --ci-job run, at most MAX_ANNOTATIONS: every failed
        check of the run, then of each step in order, with "<job>: <check>" titles and the check's messages (a failed
        configure, build or Command step's include the excerpt of its output); a failed CTest run gives one per
        failed test instead, with its result, label and output tail. Each message fits annotation_message's bound,
        a test's keeping the end of its output."""
        job = self.plan.job or "run"
        items: list[tuple[str, str]] = []
        for check in self.checks:
            if check.failed:
                excerpt = bounded_excerpt("\n".join(check.messages).splitlines())
                items.append((f"{job}: {check.name}", annotation_message(excerpt)))
        for outcome in self.outcomes:
            for check in outcome.checks:
                if not check.failed:
                    continue
                if check.name == "CTest" and outcome.failures:
                    for failure in outcome.failures:
                        label = failure["Label"] or "none"
                        header = (f"{failure['Reason']} (label {label}; step {outcome.plan.number}: "
                                  f"{outcome.plan.describe()})")
                        tail = str(failure["OutputTail"]).splitlines()[-(EXCERPT_LINES - 1) :]
                        text = "\n".join([bounded_line(header), *(bounded_line(line) for line in tail)])
                        items.append((f"{job}: {failure['Name']}", annotation_message(text, keep_end=True)))
                    continue
                lines = [f"Step {outcome.plan.number}: {outcome.plan.describe()}"]
                lines.extend("\n".join(check.messages).splitlines())
                items.append((f"{job}: {check.name}", annotation_message(bounded_excerpt(lines))))
        return capped_annotations(job, items)

    def exit_code(self) -> int:
        code = EXIT_PASSED
        if any(check.failed for check in self.checks):
            code = EXIT_FAILED
        for outcome in self.outcomes:
            code = max(code, outcome.exit_code)
            if outcome.failed and code == EXIT_PASSED:
                code = EXIT_FAILED
        return code

    def result(self) -> str:
        return "Passed" if self.exit_code() == EXIT_PASSED else "Failed"

    def _prepare_gate_directories(self) -> None:
        """Removes the gate's earlier step directories and bin/Runtimes/ of every preset it runs (Arch D46, §16.6)."""
        context = self.context
        assert self.plan.gate is not None
        seen: list[Preset] = []
        for step in self.plan.steps:
            if step.preset is not None and step.preset not in seen:
                seen.append(step.preset)
        for preset in seen:
            if preset.test_output.is_dir():
                for directory in sorted(preset.test_output.glob(f"Gate-{self.plan.gate}-*")):
                    remove_tree(context, directory)
            runtimes = preset.binary_directory / "bin" / "Runtimes"
            if remove_tree(context, runtimes):
                context.say(f"Removed {context.path_text(runtimes)}/ (Arch D46: the export cases use the tested "
                            "build's own player)")

    def _clean_for_fresh_build(self, preset: Preset) -> None:
        """Empties the build directory of a preset that the gate configures and builds from clean (Arch D98), keeping
        only the other gates' step directories TestOutput/Gate-<other gate>-<n>/: their GateRecords list the JUnit
        files in them, and --check-requirements reads the phase and the release record of one tree together (Arch
        D107, D116), so a release gate must not delete the phase gate's sanitizer results, nor a phase gate rerun the
        release gate's."""
        context = self.context
        assert self.plan.gate is not None
        binary = preset.binary_directory
        if not binary.exists() and not binary.is_symlink():
            return
        if binary.is_symlink() or not binary.is_dir():
            remove_tree(context, binary)
            context.say(f"Removed {context.path_text(binary)} to build it from clean (Arch D98)")
            return
        kept: list[str] = []
        for entry in sorted(binary.iterdir()):
            if entry.name == preset.test_output.name and entry.is_dir() and not entry.is_symlink():
                for child in sorted(entry.iterdir()):
                    match = _GATE_DIRECTORY.fullmatch(child.name)
                    if (
                        match is not None
                        and match.group("gate") != self.plan.gate
                        and child.is_dir()
                        and not child.is_symlink()
                    ):
                        kept.append(child.name)
                        continue
                    remove_tree(context, child)
                continue
            remove_tree(context, entry)
        detail = f", keeping {', '.join(kept)} of the other gates" if kept else ""
        context.say(f"Emptied {context.path_text(binary)}/ to build it from clean (Arch D98){detail}")

    def _prepare_job_directories(self) -> None:
        """Removes the CI job's earlier step directories TestOutput/CI-<job>-*/ of every preset it runs, so no step
        directory of an earlier run with more steps outlives it."""
        assert self.plan.job is not None
        seen: list[Preset] = []
        for step in self.plan.steps:
            if step.preset is not None and step.preset not in seen:
                seen.append(step.preset)
        for preset in seen:
            if preset.test_output.is_dir():
                for directory in sorted(preset.test_output.glob(f"{ci_directory_prefix(self.plan.job)}*")):
                    remove_tree(self.context, directory)

    def _execute_step(self, step: StepPlan) -> StepOutcome:
        started = self.context.clock()
        warnings = step.preset.test_output / WARNINGS_DIRECTORY if step.preset is not None else None
        if warnings is not None:
            # Only this step's test processes write the warnings it reads (Testing.md §10.2).
            remove_tree(self.context, warnings)
        if step.kind == "ctest":
            outcome = self._execute_ctest_step(step)
        elif step.kind == "dist":
            outcome = self._execute_dist_step(step)
        elif step.kind == "package":
            outcome = self._execute_package_step(step)
        elif step.kind == "command":
            outcome = self._execute_command_step(step)
        else:
            raise ValueError(f"unknown step kind {step.kind}")
        if warnings is not None:
            self._collect_warnings(warnings, outcome)
        outcome.duration = self.context.clock() - started
        if outcome.result == "NotRun":
            outcome.result = "Passed"
        return outcome

    def _collect_warnings(self, directory: Path, outcome: StepOutcome) -> None:
        """Reads the TestWarning documents that the step's test processes wrote into <TestOutput>/Warnings/
        (Testing.md §3) into the step's warnings, which Summary.json lists (§10.2), and removes them. Every entry must
        be such a document: an invalid one, a dot-file (an atomic write whose writer did not finish) or anything that
        is no regular file fails the step with its path and stays for inspection."""
        context = self.context
        if not directory.is_dir():
            return
        check = Check("Test warnings")
        outcome.checks.append(check)
        problems: list[str] = []
        warnings: list[dict[str, str]] = []
        for path in sorted(directory.iterdir()):
            display = context.path_text(path)
            if path.name.startswith("."):
                problems.append(f"{display}: an unfinished atomic write (its writer did not complete), not a "
                                "TestWarning document")
                continue
            if path.is_symlink() or not path.is_file():
                problems.append(f"{display}: not a regular file, so not a TestWarning document")
                continue
            try:
                warnings.append(read_test_warning(path, display))
            except DataError as error:
                problems.append(str(error))
                continue
            path.unlink()
        outcome.warnings = sorted(warnings, key=lambda warning: (warning["Kind"], warning["Message"]))
        if problems:
            outcome.fail(check, problems, EXIT_FAILED)
            return
        check.messages.append(f"{len(warnings)} TestWarning documents read into Warnings")
        with contextlib.suppress(OSError):
            directory.rmdir()

    def _configure_and_build(self, step: StepPlan, outcome: StepOutcome) -> bool:
        context = self.context
        preset = step.preset
        assert preset is not None
        cmake = self.tools.programs.get("cmake", "cmake")
        configure = Check("Configure")
        outcome.checks.append(configure)
        # Every step configures, also an existing build directory: CMakePresets.json is no regeneration dependency of
        # the build, so only 'cmake --preset' applies a changed cacheVariables entry before the build that the step
        # records (Arch D47: the record names exactly the tested content).
        existing = is_configured(preset)
        context.say(f"-- cmake --preset {preset.name}")
        result, log = self._run_step_command(step, [cmake, "--preset", preset.name], CONFIGURE_LOG_NAME)
        if result.returncode != 0:
            messages = self._failure_messages(
                f"cmake --preset {preset.name} exited {result.returncode}", result, log, (cmake_error_block,)
            )
            outcome.fail(configure, messages, EXIT_BUILD)
            return False
        configure.messages.append(f"cmake --preset {preset.name} {'reconfigured' if existing else 'configured'} "
                                  f"{context.path_text(preset.binary_directory)}")
        build = Check("Build")
        outcome.checks.append(build)
        if not self.plan.build:
            build.result = "Skipped"
            build.messages.append("--no-build")
        else:
            command = [cmake, "--build", "--preset", preset.name]
            if self.plan.build_jobs is not None:
                command += ["-j", str(self.plan.build_jobs)]
            context.say(f"-- {' '.join(['cmake'] + command[1:])}")
            result, log = self._run_step_command(step, command, BUILD_LOG_NAME)
            if result.returncode != 0:
                messages = self._failure_messages(
                    f"cmake --build --preset {preset.name} exited {result.returncode}",
                    result,
                    log,
                    (ninja_failure_block, cmake_error_block),
                )
                outcome.fail(build, messages, EXIT_BUILD)
                return False
        outcome.build_id = read_build_id(preset)
        return True

    def _run_step_command(
        self, step: StepPlan, command: Sequence[str], log_name: str, environment: Mapping[str, str] | None = None
    ) -> tuple[ProcessResult, Path | None]:
        """Runs a configure, build or Command step command from the repository root. Under --ci-job it is captured
        while it streams to the console: its whole output goes to <step directory>/<log_name> and only
        CAPTURE_TAIL_LINES lines stay in memory, so a failure can quote it (Testing.md §10.1); otherwise configure and
        build write straight to the console, as before. Returns the result and the log, if any."""
        context = self.context
        env = environment if environment is not None else context.child_environment()
        if self.plan.job is None or step.directory is None:
            if step.kind == "command":
                return context.processes.run(command, cwd=context.root, env=env, echo=context.out), None
            return context.processes.run(command, cwd=context.root, env=env, capture=False), None
        step.directory.mkdir(parents=True, exist_ok=True)
        log = step.directory / log_name
        result = context.processes.run(
            command, cwd=context.root, env=env, echo=context.out, log=log, tail_lines=CAPTURE_TAIL_LINES
        )
        return result, log

    def _failure_messages(
        self, summary: str, result: ProcessResult, log: Path | None, finders: Sequence[ExcerptFinder]
    ) -> list[str]:
        """The messages of a failed configure, build or Command step: the summary and, under --ci-job, where the
        whole output is and the excerpt that explains the failure (Ninja's FAILED: block, the first CMake Error, or
        the last lines)."""
        if log is None:
            return [summary]
        return [f"{summary}; the whole output is in {self.context.path_text(log)}",
                failure_excerpt(log, result.tail(CAPTURE_TAIL_LINES), finders)]

    def _execute_ctest_step(self, step: StepPlan) -> StepOutcome:
        context = self.context
        outcome = StepOutcome(plan=step)
        if not self._configure_and_build(step, outcome):
            return outcome
        preset = step.preset
        assert preset is not None and step.directory is not None
        (preset.test_output / "Tmp").mkdir(parents=True, exist_ok=True)
        step.directory.mkdir(parents=True, exist_ok=True)
        junit = step.directory / "JUnit.xml"
        junit.unlink(missing_ok=True)
        ctest = self.tools.programs.get("ctest", "ctest")

        listing = Check("Test list")
        outcome.checks.append(listing)
        result = context.processes.run(
            [ctest, "--preset", preset.name, "--show-only=json-v1"], cwd=context.root, env=context.child_environment()
        )
        if result.returncode != 0:
            # Under --ci-job the check's message is the job's annotation, so it quotes more of CTest's error.
            tail = result.tail(EXCERPT_LINES) if self.plan.job is not None else result.tail(5)
            outcome.fail(listing, [f"ctest --preset {preset.name} --show-only=json-v1 exited {result.returncode}: "
                                   f"{bounded_excerpt(tail.splitlines())}"], EXIT_BUILD)
            return outcome
        try:
            tests = parse_test_listing(result.stdout, f"ctest --preset {preset.name} --show-only=json-v1")
            facts = read_build_facts(preset)
        except (DataError, OSError) as error:
            outcome.fail(listing, [str(error)], EXIT_BUILD)
            return outcome
        listing.messages.append(f"{len(tests)} registered tests")

        names = Check("Test names")
        outcome.checks.append(names)
        problems = check_test_names(tests)
        if problems:
            outcome.fail(names, problems, EXIT_FAILED)
        labels_check = Check("Test labels")
        outcome.checks.append(labels_check)
        problems = check_test_labels(tests, self.labels)
        if problems:
            outcome.fail(labels_check, problems, EXIT_FAILED)
        environment = Check("Environment")
        outcome.checks.append(environment)
        try:
            problems = check_environments(context, tests, facts, self.labels, step.labels, step.leak_sanitizer)
        except (DataError, OSError) as error:
            problems = [str(error)]
        if problems:
            outcome.fail(environment, problems, EXIT_FAILED)

        selection_check = Check("Label selection")
        outcome.checks.append(selection_check)
        selection: LabelSelection | None = None
        if step.labels:
            selection = evaluate_label_selection(
                step.labels, tests, self.labels, self.merged(), self.current_work_package()
            )
            selection_check.messages.extend(selection.messages)
            if selection.failing_empty:
                outcome.fail(selection_check, [], EXIT_FAILED)
        else:
            selection_check.result = "Skipped"
            selection_check.messages.append(f"the step selects its tests by name (-R {step.tests_regex}), not by "
                                            "label; --no-tests=error fails it when no test matches")
        if outcome.failed:
            context.say("-- the pre-checks failed; CTest does not run:")
            for check in outcome.checks:
                for message in check.messages if check.failed else []:
                    context.say(f"   {check.name}: {message}")
            return outcome
        if selection is not None and selection.empty:
            outcome.empty = True
            outcome.result = "Passed"
            context.say(f"-- Empty: no selected label has a registered test yet ({', '.join(step.labels)})")
            return outcome

        command = ctest_command(ctest, self.plan, step, junit)
        context.say(f"-- {' '.join(['ctest'] + command[1:])}")
        run = Check("CTest")
        outcome.checks.append(run)
        result = context.processes.run(command, cwd=context.root, env=context.child_environment(), capture=False)
        if not junit.is_file():
            message = f"ctest exited {result.returncode} and wrote no {context.path_text(junit)}"
            outcome.fail(run, [message], EXIT_FAILED)
            return outcome
        outcome.junit = junit
        try:
            outcome.results = parse_junit(junit.read_text(encoding="utf-8", errors="replace"), context.path_text(junit))
        except (DataError, OSError) as error:
            outcome.fail(run, [str(error)], EXIT_FAILED)
            return outcome
        self._evaluate_results(step, outcome, tests)
        if result.returncode != 0 and not outcome.failures:
            outcome.fail(run, [f"ctest exited {result.returncode}"], EXIT_FAILED)
        elif result.returncode != 0 or outcome.failures:
            outcome.fail(run, [f"{len(outcome.failures)} tests failed (ctest exited {result.returncode})"], EXIT_FAILED)
        else:
            run.messages.append(f"{outcome.counts['Passed']} tests passed")
        if COVERAGE_LABEL in step.labels:
            report = preset.test_output / "Coverage" / "Report.json"
            if report.is_file():
                coverage = Check("Coverage report")
                outcome.checks.append(coverage)
                try:
                    outcome.coverage = read_coverage_summary(report, context.path_text(report))
                except DataError as error:
                    outcome.fail(coverage, [str(error)], EXIT_FAILED)
        return outcome

    def _evaluate_results(self, step: StepPlan, outcome: StepOutcome, tests: Sequence[RegisteredTest]) -> None:
        """Counts, Failures, LabelSeconds and NotVerified items from the step's JUnit results."""
        context = self.context
        assert step.preset is not None
        label_of = {test.name: test.label or "" for test in tests}
        for result in outcome.results:
            label = label_of.get(result.name, "")
            outcome.label_seconds[label] = outcome.label_seconds.get(label, 0.0) + result.seconds
            outcome.counts[{"Timeout": "Failed", "Disabled": "NotRun"}.get(result.status, result.status)] += 1
            # CTest fails a failed, timed-out or not-run test itself; --ci also fails a skipped or disabled one.
            failing = result.status in ("Failed", "Timeout", "NotRun") or (
                result.status in ("Skipped", "Disabled") and self.plan.ci
            )
            if (
                result.status == "Skipped"
                and self.package_unavailable_reason is not None
                and label == PACKAGING_LABEL
                and matches_any(result.name, CONTAINER_CASE_PATTERNS)
            ):
                outcome.not_verified.append({"Name": result.name, "Reason": self.package_unavailable_reason})
                continue
            if failing:
                outcome.failures.append(
                    {
                        "Artifacts": find_artifacts(context, result.output, step.preset.test_output),
                        "Label": label,
                        "Name": result.name,
                        "OutputTail": output_tail(result.output),
                        "Reason": "NotRun" if result.status == "Disabled" else result.status,
                    }
                )

    def _execute_dist_step(self, step: StepPlan) -> StepOutcome:
        """linux-gcc-dist: build, 'OnyxPlayer --version --json' and Tests/Lint/PlayerSymbols.py on the Dist player."""
        context = self.context
        outcome = StepOutcome(plan=step)
        if not self._configure_and_build(step, outcome):
            return outcome
        preset = step.preset
        assert preset is not None and step.directory is not None
        step.directory.mkdir(parents=True, exist_ok=True)
        player = preset.binary_directory / "bin" / _executable_name("OnyxPlayer", context)
        version = Check("OnyxPlayer --version --json")
        outcome.checks.append(version)
        context.say(f"-- {context.path_text(player)} --version --json")
        result = context.processes.run(
            [str(player), "--version", "--json"], cwd=context.root, env=demo_environment(context, preset),
            echo=context.out
        )
        if result.returncode != 0:
            outcome.fail(version, [f"exited {result.returncode}: {result.tail(5)}"], EXIT_FAILED)
        else:
            try:
                OnyxJSON.loads(result.stdout, source="OnyxPlayer --version --json")
            except OnyxJSON.JSONError as error:
                outcome.fail(version, [str(error)], EXIT_FAILED)
        symbols = Check("PlayerSymbols")
        outcome.checks.append(symbols)
        script = context.root / PLAYER_SYMBOLS_SCRIPT
        if not script.is_file():
            outcome.fail(symbols, [f"{PLAYER_SYMBOLS_SCRIPT} does not exist"], EXIT_FAILED)
            return outcome
        context.say(f"-- python3 {PLAYER_SYMBOLS_SCRIPT} {context.path_text(player)}")
        result = context.processes.run(
            [context.python, str(script), str(player)], cwd=context.root, env=context.child_environment(),
            echo=context.out
        )
        if result.returncode != 0:
            outcome.fail(symbols, [f"exited {result.returncode}: {result.tail(10)}"], EXIT_FAILED)
        return outcome

    def _execute_package_step(self, step: StepPlan) -> StepOutcome:
        """Package.py with build/Runtimes/Linux/ removed first; exit 3 records the reason for the NotVerified rule
        (Arch D46), any other failure fails the gate with exit 3."""
        context = self.context
        outcome = StepOutcome(plan=step)
        package = Check("Package.py")
        outcome.checks.append(package)
        runtimes = context.root / RUNTIMES_DIRECTORY
        if remove_tree(context, runtimes):
            context.say(f"Removed {RUNTIMES_DIRECTORY}/ (Arch D45: the container runtime is rebuilt from the tested "
                        "tree)")
        script = context.root / PACKAGE_SCRIPT
        if not script.is_file():
            outcome.fail(package, [f"{PACKAGE_SCRIPT} does not exist"], EXIT_BUILD)
            return outcome
        context.say(f"-- python3 {PACKAGE_SCRIPT} --platform linux --container podman --no-install")
        result = context.processes.run(
            [context.python, str(script), "--platform", "linux", "--container", "podman", "--no-install"],
            cwd=context.root,
            env=context.child_environment(),
            echo=context.out,
        )
        if result.returncode == 0:
            package.messages.append(f"{RUNTIMES_DIRECTORY}/ was rebuilt from the tested tree")
        elif result.returncode == PACKAGE_UNAVAILABLE_EXIT_CODE:
            lines = [line.strip() for line in (result.stdout + "\n" + result.stderr).splitlines() if line.strip()]
            cause = lines[-1] if lines else "no message"
            self.package_unavailable_reason = f"Package.py exited 3: {cause}"
            package.messages.append(f"{self.package_unavailable_reason}; the container cases that skip are recorded as "
                                    "NotVerified (Arch D46)")
        else:
            outcome.fail(package, [f"{PACKAGE_SCRIPT} exited {result.returncode}: {result.tail(10)}"], EXIT_BUILD)
        return outcome

    def _execute_command_step(self, step: StepPlan) -> StepOutcome:
        """A CI job's Command step, run from the repository root (resolve_command) with the verification-command
        environment of its preset (Roadmap §0: TMPDIR, caches and settings under its TestOutput/Tmp/)."""
        context = self.context
        outcome = StepOutcome(plan=step)
        command_check = Check(" ".join(step.command))
        outcome.checks.append(command_check)
        if step.directory is not None:
            step.directory.mkdir(parents=True, exist_ok=True)
        environment = demo_environment(context, step.preset) if step.preset is not None else None
        command = resolve_command(context, step.command, self.tools)
        context.say(f"-- {' '.join(step.command)}")
        result, log = self._run_step_command(step, command, COMMAND_LOG_NAME, environment)
        if result.returncode != 0:
            if log is None:
                messages = [f"exited {result.returncode}: {result.tail(10)}"]
            else:
                messages = self._failure_messages(
                    f"exited {result.returncode}", result, log, (ninja_failure_block, cmake_error_block)
                )
            outcome.fail(command_check, messages, EXIT_FAILED)
        return outcome

    def _finish_gate(self) -> None:
        """Checks that the tested tree did not change and writes the GateRecord (Testing.md §10.2, Arch D47)."""
        context = self.context
        assert self.plan.gate is not None and self.tree_hash is not None
        final_hash = context.git.working_tree_hash()
        tree_check = Check("Working tree")
        self.checks.append(tree_check)
        if final_hash != self.tree_hash:
            tree_check.fail([f"the working tree changed during the gate (tree {self.tree_hash} at the start, "
                             f"{final_hash} at the end), so no GateRecord names it; see 'git status' (Arch §16.1: "
                             "tests write only under build/<preset>/TestOutput/)"])
            return
        tree_check.messages.append(f"tree {self.tree_hash}")
        result = self.result()
        build_id = next((outcome.build_id for outcome in self.outcomes if outcome.build_id), "unknown")
        record = {
            "BuildID": build_id,
            "FormatVersion": FORMAT_VERSION,
            "Gate": self.plan.gate,
            "NotVerified": self.not_verified,
            "Result": result,
            "Steps": [outcome.record_document(context) for outcome in self.outcomes],
            "TreeHash": self.tree_hash,
            "Type": GATE_RECORD_TYPE,
        }
        self.record_path = context.git.store_gate_record(record)

    def summary_document(self, exit_code: int) -> dict[str, Any]:
        context = self.context
        build_id = next((outcome.build_id for outcome in self.outcomes if outcome.build_id), "unknown")
        return {
            "BuildID": build_id,
            "Checks": [check.document() for check in self.checks],
            "DurationSeconds": round(sum(outcome.duration for outcome in self.outcomes), 1),
            "ExitCode": exit_code,
            "FormatVersion": FORMAT_VERSION,
            "Gate": self.plan.gate,
            "NotVerified": self.not_verified,
            "Pending": [marker.document() for marker in self.pending],
            "Result": "Passed" if exit_code == EXIT_PASSED else "Failed",
            "Steps": [outcome.step_document(context) for outcome in self.outcomes],
            "Tools": dict(sorted(self.tools.versions.items())),
            "Type": SUMMARY_TYPE,
            "Warnings": self.warnings,
        }

    def _write_summaries(self, exit_code: int | None = None) -> None:
        """Writes Summary.json into the directory of every step that ran (the run form: TestOutput/); when no step ran
        (a gate that stopped at its pre-checks), into the first step's directory, so every run leaves a summary."""
        if exit_code is None:
            exit_code = self.exit_code()
        document = self.summary_document(exit_code)
        directories: list[Path] = []
        for outcome in self.outcomes:
            directory = outcome.plan.directory
            if directory is not None and outcome.result != "NotRun" and directory not in directories:
                directories.append(directory)
        if not directories:
            directories = [step.directory for step in self.plan.steps if step.directory is not None][:1]
        paths: list[Path] = []
        for directory in directories:
            directory.mkdir(parents=True, exist_ok=True)
            path = directory / "Summary.json"
            OnyxJSON.write_file(path, document)
            paths.append(path)
        self.summary_paths = paths

    def _report(self, exit_code: int) -> None:
        context = self.context
        context.say()
        context.say("Step  Result   Passed Failed Skipped NotRun  Preset: labels")
        for outcome in self.outcomes:
            counts = outcome.counts
            result = "Empty" if outcome.empty else outcome.result
            context.say(
                f"{outcome.plan.number:<5} {result:<8} {counts['Passed']:>6} {counts['Failed']:>6} "
                f"{counts['Skipped']:>7} {counts['NotRun']:>6}  {outcome.plan.describe()}"
            )
            for failure in outcome.failures[:20]:
                context.say(f"      {failure['Reason']}: {failure['Name']}")
            for check in outcome.checks:
                if check.failed:
                    for message in _capped(check.messages)[:20]:
                        context.say(f"      {check.name}: {message}")
        for check in self.checks:
            if check.failed or check.result == "Skipped":
                for message in _capped(check.messages)[:20]:
                    context.say(f"{check.name} ({check.result}): {message}")
        for item in self.not_verified:
            context.say(f"NotVerified: {item['Name']} ({item['Reason']})")
        for warning in self.warnings:
            context.say(f"Warning: {warning['Kind']}: {warning['Message']}")
        for marker in self.pending:
            context.say(f"Pending: {marker.location} '{marker.name or ''}' ({marker.work_package})")
        for path in self.summary_paths:
            context.say(f"Summary: {context.path_text(path)}")
        if self.record_path is not None:
            context.say(f"GateRecord: {self.record_path}")
        if self.plan.gate:
            subject = f"Gate {self.plan.gate}"
        elif self.plan.job:
            subject = f"CI job {self.plan.job}"
        else:
            subject = "Run"
        context.say(f"{subject}: {'Passed' if exit_code == EXIT_PASSED else 'Failed'} (exit {exit_code})")


def run_tests(context: Context, plan_factory: Callable[[TestLabels, Presets], RunPlan]) -> int:
    """Reads the repository documents, checks the tools and the hooks path and executes the plan."""
    labels = read_test_labels(context.root)
    presets = read_presets(context.root, context.host_system, context.environ)
    plan = plan_factory(labels, presets)
    if plan.ci and context.environ.get("ONYX_UPDATE_GOLDENS"):
        raise UsageError("ONYX_UPDATE_GOLDENS is set: --ci and every gate refuse it, because an update run is never "
                         "green (Testing.md T7, §10.1)")
    for step in plan.steps:
        if step.preset is not None and not step.preset.available:
            raise UsageError(f"preset '{step.preset.name}' is not available on {context.host_system} (its "
                             f"{PRESETS_PATH} condition)")
    tool_versions = read_tool_versions(context.root)
    tools = check_tools(context, tool_versions, plan)
    if plan.gate is not None:
        hooks = context.git.hooks_path()
        if hooks != HOOKS_PATH:
            shown = f"'{hooks}'" if hooks is not None else "not set"
            raise EnvironmentProblem(
                f"core.hooksPath is {shown}, not {HOOKS_PATH}: every gate refuses to run without the commit hooks "
                f"(Testing.md §10.3); run 'git config core.hooksPath {HOOKS_PATH}' in the main checkout"
            )
    return PlanExecution(context, plan, labels, presets, tools).execute()


# ----------------------------------------------------------------------------------------------------------------------
# --ci-job: the merged steps of one job of Scripts/Ci/Jobs.json (Testing.md §10.1, §12, T28, Arch D108)

CI_JOBS_PATH: Final = "Scripts/Ci/Jobs.json"
CI_JOBS_TYPE: Final = "CiJobs"
CI_HISTORY_REF: Final = "HEAD"
"""--ci-job runs the steps whose From work package a Work-Package: trailer of the checked-out history names."""
_CI_JOB_NAME: Final = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")


@dataclass(frozen=True)
class CiStep:
    """One step of a CI job: exactly one of labels (CTest over those labels), tests (CTest over the tests whose names
    match that regular expression, 'ctest -R') and command (run from the repository root); exclude is the regular
    expression passed to CTest as -E."""

    from_work_package: str
    preset: str
    labels: tuple[str, ...] = ()
    tests: str | None = None
    command: tuple[str, ...] = ()
    exclude: str | None = None

    def describe(self) -> str:
        if self.command:
            return " ".join(self.command)
        selection = " ".join(self.labels) if self.labels else f"-R {self.tests}"
        excluded = f" -E {self.exclude}" if self.exclude is not None else ""
        return f"{self.preset}: {selection}{excluded}"


def _parse_ci_step(value: Any, owner: str, pointer: str, display: str, labels: TestLabels) -> CiStep:
    step = OnyxJSON.ObjectReader(value, owner, pointer=pointer, source=display)
    work_package = step.get("From", str)
    preset = step.get("Preset", str)
    step_labels = step.get("Labels", list, None)
    tests = step.get("Tests", str, None)
    command = step.get("Command", list, None)
    exclude = step.get("Exclude", str, None)
    step.finish()
    if not _WORK_PACKAGE_VALUE.fullmatch(work_package):
        raise step.error(f"{owner}.From '{work_package}' is not a work package N.k", "From")
    if not preset:
        raise step.error(f"{owner}.Preset is empty", "Preset")
    if sum(item is not None for item in (step_labels, tests, command)) != 1:
        raise step.error(f"{owner} needs exactly one of Labels, Tests and Command")
    if step_labels is not None:
        if not step_labels or not all(isinstance(label, str) for label in step_labels):
            raise step.error(f"{owner}.Labels must be a non-empty list of label names", "Labels")
        for label in step_labels:
            if labels.get(label) is None:
                raise step.error(f"{owner}.Labels names the unknown label '{label}' (labels: "
                                 f"{', '.join(labels.names)})", "Labels")
        if len(set(step_labels)) != len(step_labels):
            raise step.error(f"{owner}.Labels names a label twice", "Labels")
    if tests is not None and not tests:
        raise step.error(f"{owner}.Tests is empty", "Tests")
    if command is not None and (not command or not all(isinstance(part, str) and part for part in command)):
        raise step.error(f"{owner}.Command must be a non-empty list of non-empty strings", "Command")
    if exclude is not None and (command is not None or not exclude):
        raise step.error(f"{owner}.Exclude must be a non-empty regular expression beside Labels or Tests", "Exclude")
    return CiStep(
        from_work_package=work_package,
        preset=preset,
        labels=tuple(step_labels or ()),
        tests=tests,
        command=tuple(command or ()),
        exclude=exclude,
    )


def parse_ci_jobs(value: Any, display: str, labels: TestLabels) -> dict[str, tuple[CiStep, ...]]:
    """Reads a CiJobs document strictly (Testing.md §10.1, §12): {FormatVersion, Jobs{<job>: {Steps[{From, Preset,
    Labels | Tests | Command, Exclude}]}}, Type: "CiJobs"}, Exclude only beside Labels or Tests."""
    try:
        reader = _document_reader(value, CI_JOBS_TYPE, display)
        jobs_value = reader.get("Jobs", dict)
        reader.finish()
        if not jobs_value:
            raise reader.error("Jobs is empty", "Jobs")
        jobs: dict[str, tuple[CiStep, ...]] = {}
        for name, job_value in jobs_value.items():
            if not _CI_JOB_NAME.fullmatch(name):
                raise reader.error(f"the job name '{name}' is not lower-case letters and digits joined by '-'",
                                   "Jobs", name)
            job_reader = OnyxJSON.ObjectReader(
                job_value, f"Jobs.{name}", pointer=reader.child("Jobs", name), source=display
            )
            steps_value = job_reader.get("Steps", list)
            job_reader.finish()
            if not steps_value:
                raise job_reader.error(f"Jobs.{name}.Steps is empty", "Steps")
            jobs[name] = tuple(
                _parse_ci_step(step, f"Jobs.{name}.Steps[{index}]", job_reader.child("Steps", index), display, labels)
                for index, step in enumerate(steps_value)
            )
        return jobs
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_ci_jobs(root: Path, labels: TestLabels) -> dict[str, tuple[CiStep, ...]]:
    return parse_ci_jobs(_load_document(root / CI_JOBS_PATH, CI_JOBS_PATH), CI_JOBS_PATH, labels)


def ci_directory_prefix(job: str) -> str:
    return f"CI-{job}-"


def ci_directory_name(job: str, number: int) -> str:
    """The step directory of a CI job's n-th merged step below TestOutput/ (like a gate's Gate-<gate>-<n>/, so two
    steps of one preset keep separate JUnit and Summary files)."""
    return f"{ci_directory_prefix(job)}{number}"


def plan_ci_job(job: str, steps: Sequence[CiStep], presets: Presets, jobs: int | None, cpu_count: int) -> RunPlan:
    """The merged steps of a CI job in their Jobs.json order, numbered 1..n; implies --ci, reads the checked-out
    history's trailers and stops at the first failed step."""
    planned: list[StepPlan] = []
    for number, step in enumerate(steps, start=1):
        preset = presets.get(step.preset)
        if step.command:
            planned.append(StepPlan(number=number, kind="command", preset=preset, labels=(),
                                    directory_name=ci_directory_name(job, number), command=step.command))
        else:
            planned.append(StepPlan(number=number, kind="ctest", preset=preset, labels=step.labels,
                                    tests_regex=step.tests, exclude_regex=step.exclude,
                                    directory_name=ci_directory_name(job, number)))
    return RunPlan(
        mode="ci-job",
        gate=None,
        steps=tuple(planned),
        ci=True,
        keep_going=False,
        build=True,
        test_jobs=jobs or cpu_count,
        build_jobs=jobs,
        repeat_until_fail=None,
        history_ref=CI_HISTORY_REF,
        job=job,
    )


def resolve_command(context: Context, command: Sequence[str], tools: ToolReport) -> list[str]:
    """A Command step as RunTests.py starts it from the repository root: python3 is this interpreter (the Windows
    runners name theirs python), cmake and ctest are the tools the checks found, and a program path with '/' is
    relative to the repository root, with .exe appended on Windows when it names no suffix."""
    program = command[0]
    arguments = list(command[1:])
    if program == "python3":
        return [context.python, *arguments]
    if program in tools.programs:
        return [tools.programs[program], *arguments]
    if "/" in program:
        path = context.root.joinpath(*PurePosixPath(program).parts)
        if context.host_system == "Windows" and not path.suffix:
            path = path.with_name(path.name + ".exe")
        return [str(path), *arguments]
    return [program, *arguments]


def run_ci_job(context: Context, job: str, jobs: int | None) -> int:
    """--ci-job JOB (Testing.md §10.1, §12, T28): the steps of JOB whose From work package appears in a Work-Package:
    trailer of the checked-out history; a job none of whose steps has merged passes without running anything."""
    labels = read_test_labels(context.root)
    ci_jobs = read_ci_jobs(context.root, labels)
    steps = ci_jobs.get(job)
    if steps is None:
        suggestion = OnyxJSON.closest_name(job, ci_jobs)
        hint = f"; did you mean '{suggestion}'?" if suggestion else ""
        raise UsageError(f"unknown CI job '{job}'{hint} ({CI_JOBS_PATH} has {', '.join(sorted(ci_jobs))})")
    # A CI checkout always has a commit: an unborn or unreadable HEAD would make every step look unmerged and pass the
    # job without running anything, so it is an environment failure (git errors raise OnyxGit.GitError, exit 4 too).
    if context.git.head_commit() is None:
        raise EnvironmentProblem(f"--ci-job {job}: HEAD names no commit in {context.root}, so the job cannot tell "
                                 f"which of its steps have merged; run it in a checkout of the pushed commit")
    merged = context.git.merged_work_packages(CI_HISTORY_REF)
    selected: list[CiStep] = []
    for index, step in enumerate(steps, start=1):
        if step.from_work_package in merged:
            selected.append(step)
        else:
            context.say(f"-- {job} step {index} ({step.describe()}) waits for work package {step.from_work_package}: "
                        "no Work-Package: trailer of the checked-out history names it (Arch D108)")
    if not selected:
        context.say(f"CI job {job}: none of its {len(steps)} steps has merged yet, so nothing runs (Arch D108)")
        return EXIT_PASSED
    return run_tests(context, lambda _labels, presets: plan_ci_job(job, selected, presets, jobs, context.cpu_count))


# ----------------------------------------------------------------------------------------------------------------------
# GitHub's REST API: --check-origin (the pre-push hook) and --fetch-ci (Arch D108, D116, D117)

GITHUB_API_ROOT: Final = "https://api.github.com"
GITHUB_API_HOST: Final = "api.github.com"
GITHUB_API_VERSION: Final = "2026-03-10"
"""The REST API version every request names (X-GitHub-Api-Version), the newest that docs.github.com lists, with no end
of support scheduled; its breaking changes leave the fields read here unchanged."""
GITHUB_USER_AGENT: Final = "Onyx-RunTests"
CI_TOKEN_VARIABLE: Final = OnyxGit.CI_TOKEN_VARIABLE
CI_REMOTE: Final = "origin"
CI_WORKFLOW_PATH: Final = ".github/workflows/ci.yml"
CI_RESULT_TYPE: Final = "CiJobResult"
CI_RESULTS_PRESET: Final = "linux-clang-debug"
"""--fetch-ci writes, and --check-requirements reads, <this preset's TestOutput>/CI/<job>.json (Arch §16.7)."""
CI_SUCCESS: Final = "success"
HTTP_TIMEOUT_SECONDS: Final = 30.0
FETCH_POLL_SECONDS: Final = 300.0
FETCH_NO_RUN_SECONDS: Final = 900.0
FETCH_COMPLETION_SECONDS: Final = 6 * 3600.0
JOBS_PER_PAGE: Final = 100
_GITHUB_OWNER: Final = r"[A-Za-z0-9][A-Za-z0-9-]{0,38}"
_GITHUB_NAME: Final = r"[A-Za-z0-9._-]{1,100}?"
_GITHUB_URL_FORMS: Final = tuple(
    re.compile(rf"{prefix}(?P<owner>{_GITHUB_OWNER})/(?P<name>{_GITHUB_NAME})(?:\.git)?")
    for prefix in (r"https://(?i:github\.com)/", r"git@(?i:github\.com):", r"ssh://git@(?i:github\.com)/")
)
_CI_RESULT_FILE: Final = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")
_URL_USER_INFORMATION: Final = re.compile(r"^([A-Za-z][A-Za-z0-9+.-]*://)[^/@]*@")


class GitHubError(Exception):
    """GitHub's REST API refused a request, answered something unexpected or could not be reached (exit code 4)."""


@dataclass(frozen=True)
class GitHubRepository:
    owner: str
    name: str

    @property
    def slug(self) -> str:
        return f"{self.owner}/{self.name}"

    @property
    def api_url(self) -> str:
        return f"{GITHUB_API_ROOT}/repos/{self.owner}/{self.name}"

    @property
    def web_url(self) -> str:
        return f"https://github.com/{self.owner}/{self.name}"


def parse_github_url(url: str) -> GitHubRepository | None:
    """The repository of a remote URL of one of the forms of Testing.md §10.1 (https://github.com/<owner>/<repo>,
    git@github.com:<owner>/<repo> or ssh://git@github.com/<owner>/<repo>, each with or without .git), else None."""
    for form in _GITHUB_URL_FORMS:
        match = form.fullmatch(url)
        if match is not None and match.group("name").strip("."):
            return GitHubRepository(match.group("owner"), match.group("name"))
    return None


def redact_url(url: str) -> str:
    """url for messages, the user information of a scheme://user[:password]@host URL replaced, so a credential that a
    remote URL embeds never reaches the output."""
    return _URL_USER_INFORMATION.sub(r"\1***@", url)


class GitHubRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Follows a redirect only to another https://api.github.com/ URL (a renamed repository answers 301); any other
    target stays an HTTP error. The token is an unredirected header, so no redirected request carries it."""

    def redirect_request(
        self,
        req: urllib.request.Request,
        fp: Any,
        code: int,
        msg: str,
        headers: Any,
        newurl: str,
    ) -> urllib.request.Request | None:
        target = urllib.parse.urlsplit(newurl)
        if target.scheme != "https" or target.hostname != GITHUB_API_HOST:
            return None
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def github_opener() -> urllib.request.OpenerDirector:
    """The real opener: urllib's handlers (proxies from the environment included) with GitHubRedirectHandler."""
    return urllib.request.build_opener(GitHubRedirectHandler())


def github_request(url: str, token: str | None) -> urllib.request.Request:
    """A GET request of GitHub's REST API; a token goes into an unredirected Authorization header only when given."""
    request = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": GITHUB_USER_AGENT,
            "X-GitHub-Api-Version": GITHUB_API_VERSION,
        },
        method="GET",
    )
    if token:
        request.add_unredirected_header("Authorization", f"Bearer {token}")
    return request


@dataclass(frozen=True)
class HttpResponse:
    """One answer of GitHub's REST API; header names in lower case."""

    status: int
    headers: dict[str, str]
    body: bytes


def _lower_headers(headers: Any) -> dict[str, str]:
    if headers is None:
        return {}
    return {str(key).lower(): str(value) for key, value in headers.items()}


def github_get(context: Context, url: str) -> HttpResponse:
    """GET url with ONYX_CI_TOKEN only when it is set; an HTTP error status is returned, a network failure raises
    GitHubError. The token never appears in a message."""
    request = github_request(url, context.environ.get(CI_TOKEN_VARIABLE) or None)
    opener = context.opener if context.opener is not None else github_opener()
    try:
        with opener.open(request, timeout=HTTP_TIMEOUT_SECONDS) as response:
            return HttpResponse(int(response.status), _lower_headers(response.headers), response.read())
    except urllib.error.HTTPError as error:
        try:
            body = error.read()
        except (OSError, ValueError, AttributeError, http.client.HTTPException):
            body = b""
        return HttpResponse(int(error.code), _lower_headers(error.headers), body)
    except (urllib.error.URLError, http.client.HTTPException, OSError, ValueError) as error:
        reason = error.reason if isinstance(error, urllib.error.URLError) else error
        raise GitHubError(f"GitHub's REST API could not be reached for {url} ({reason}); check the network connection "
                          "and try again") from None


def _github_message(body: bytes) -> str:
    """The "message" of a GitHub error body, at most 200 characters, or ""."""
    try:
        document = OnyxJSON.loads(body, source="response")
    except OnyxJSON.JSONError:
        return ""
    message = document.get("message") if isinstance(document, dict) else None
    return message[:200] if isinstance(message, str) else ""


def _reset_time(text: str | None) -> str | None:
    """x-ratelimit-reset (UTC epoch seconds) as a UTC time, or None."""
    if text is None or not text.strip().isdigit():
        return None
    return datetime.datetime.fromtimestamp(int(text.strip()), tz=datetime.UTC).strftime("%Y-%m-%d %H:%M:%S UTC")


def github_refusal(response: HttpResponse, url: str, subject: str, token_set: bool) -> str:
    """The message for a non-200 answer: a reached rate limit (429, or 403 with x-ratelimit-remaining 0 or a
    retry-after header, docs.github.com "Rate limits for the REST API"), a 401, 403 or 404 response, which name
    ONYX_CI_TOKEN (Arch D117), or any other status."""
    message = _github_message(response.body)
    detail = f" ({message})" if message else ""
    status = response.status
    phrase = http.client.responses.get(status, "")
    remaining = response.headers.get("x-ratelimit-remaining")
    retry_after = response.headers.get("retry-after")
    if status == 429 or (status == 403 and (remaining == "0" or retry_after is not None)):
        reset = _reset_time(response.headers.get("x-ratelimit-reset"))
        if retry_after is not None:
            when = f"; retry after {retry_after} seconds"
        elif reset is not None:
            when = f"; it resets at {reset}"
        else:
            when = ""
        who = f"the token in {CI_TOKEN_VARIABLE}" if token_set else "unauthenticated requests (60 an hour)"
        return (f"GitHub's REST API rate limit is reached for {who}: {url} answered {status} {phrase}{detail}{when}. "
                f"Wait, or set {CI_TOKEN_VARIABLE} to a GitHub token, which is sent only when set and never printed or "
                "written")
    if status in (401, 403, 404):
        reason = {
            401: "the credentials were refused",
            403: "the request was refused",
            404: f"{subject} does not exist or is not visible (GitHub answers 404 for a private repository without a "
            "token)",
        }[status]
        token = (f"{CI_TOKEN_VARIABLE} is set, but GitHub did not accept it for this request" if token_set
                 else f"{CI_TOKEN_VARIABLE} is not set, so the request was unauthenticated")
        return (f"GitHub's REST API answered {status} {phrase} for {url}{detail}: {reason}; {token}. Set "
                f"{CI_TOKEN_VARIABLE} to a token that can read {subject}, or ask the user")
    return f"GitHub's REST API answered {status} {phrase} for {url}{detail}; try again later"


def github_json(context: Context, url: str, subject: str) -> Any:
    """The JSON body of a 200 answer to GET url; any other answer raises GitHubError with github_refusal's message."""
    response = github_get(context, url)
    if response.status != 200:
        raise GitHubError(github_refusal(response, url, subject, bool(context.environ.get(CI_TOKEN_VARIABLE))))
    try:
        return OnyxJSON.loads(response.body, source=url)
    except OnyxJSON.JSONError as error:
        raise GitHubError(f"GitHub's REST API answered {url} with a body that is not JSON: {error}") from None


def _refuse_push(context: Context, remote: str, url: str, reason: str) -> int:
    print(f"RunTests.py: error: the push to {redact_url(remote)} ({redact_url(url)}) is refused: {reason} (Arch D117)",
          file=context.err)
    return EXIT_ENVIRONMENT


def check_origin(context: Context, remote: str, url: str) -> int:
    """--check-origin REMOTE URL (Testing.md §10.1, §10.3, Arch D117): exit 0 only when GitHub's REST API says that the
    repository of URL is public ("private": false); every other case exits 4, which refuses the push."""
    repository = parse_github_url(url)
    if repository is None:
        return _refuse_push(context, remote, url, "only a GitHub repository URL is accepted (https://github.com/"
                            "<owner>/<repo>, git@github.com:<owner>/<repo> or ssh://git@github.com/<owner>/<repo>, "
                            "each with or without .git), whose visibility GitHub's REST API can show")
    try:
        document = github_json(context, repository.api_url, f"the repository {repository.slug}")
    except GitHubError as error:
        return _refuse_push(context, remote, url, str(error))
    private = document.get("private") if isinstance(document, dict) else None
    if private is False:
        context.say(f"RunTests.py --check-origin: {repository.web_url} is public (GitHub's REST API says \"private\": "
                    f"false); the push to {redact_url(remote)} may proceed")
        return EXIT_PASSED
    if private is True:
        return _refuse_push(context, remote, url, f"{repository.web_url} is private, and Onyx pushes only to the "
                            "user's public repository, whose standard GitHub-hosted runners cost nothing; make it "
                            "public or ask the user")
    return _refuse_push(context, remote, url, f"GitHub's answer for {repository.api_url} holds no boolean 'private'")


@dataclass(frozen=True)
class WorkflowRun:
    """A ci.yml run of HEAD ('List workflow runs for a repository')."""

    identifier: int
    status: str
    conclusion: str | None
    url: str


@dataclass(frozen=True)
class CiJobResult:
    """build/linux-clang-debug/TestOutput/CI/<job>.json (Type CiJobResult, Testing.md §10.1, Arch D108). check_run is
    the job's id in GitHub's answer, which is also its check run's (--fetch-ci reads the annotations with it); the
    document does not hold it."""

    commit: str
    conclusion: str
    job: str
    url: str
    check_run: int | None = field(default=None, compare=False)

    @property
    def passed(self) -> bool:
        return self.conclusion == CI_SUCCESS

    def document(self) -> dict[str, Any]:
        return {"Commit": self.commit, "Conclusion": self.conclusion, "FormatVersion": FORMAT_VERSION,
                "Job": self.job, "Type": CI_RESULT_TYPE, "Url": self.url}


def read_ci_job_result(path: Path, display: str) -> CiJobResult:
    """Reads a CiJobResult strictly: {Commit, Conclusion, FormatVersion, Job, Type, Url}."""
    try:
        reader = _document_reader(_load_document(path, display), CI_RESULT_TYPE, display)
        result = CiJobResult(
            commit=reader.get("Commit", str),
            conclusion=reader.get("Conclusion", str),
            job=reader.get("Job", str),
            url=reader.get("Url", str),
        )
        reader.finish()
        return result
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def _is_ci_workflow(path: Any) -> bool:
    return isinstance(path, str) and (path == CI_WORKFLOW_PATH or path.startswith(CI_WORKFLOW_PATH + "@"))


def _workflow_runs(document: Any, head: str, url: str) -> list[WorkflowRun]:
    """The ci.yml runs of head in an answer of 'List workflow runs for a repository'."""
    entries = document.get("workflow_runs") if isinstance(document, dict) else None
    if not isinstance(entries, list):
        raise GitHubError(f"GitHub's answer for {url} holds no workflow_runs list")
    runs: list[WorkflowRun] = []
    for entry in entries:
        if not isinstance(entry, dict) or entry.get("head_sha") != head or not _is_ci_workflow(entry.get("path")):
            continue
        identifier = entry.get("id")
        status = entry.get("status")
        conclusion = entry.get("conclusion")
        url_value = entry.get("html_url")
        if (
            isinstance(identifier, bool)
            or not isinstance(identifier, int)
            or not isinstance(status, str)
            or not isinstance(url_value, str)
            or not isinstance(conclusion, (str, type(None)))
        ):
            raise GitHubError(f"GitHub's answer for {url} holds a ci.yml run without an id, a status or an html_url")
        runs.append(WorkflowRun(identifier=identifier, status=status, conclusion=conclusion, url=url_value))
    return runs


def _minutes(seconds: float) -> str:
    return f"{seconds / 60:.0f} minutes"


def wait_for_ci_run(context: Context, repository: GitHubRepository, head: str) -> WorkflowRun:
    """Reads the ci.yml runs of head at most once every 5 minutes until the newest has completed; GitHubError with the
    Actions URL when none exists 15 minutes after the start, with the run's URL when it has not completed 6 hours
    after the start (Testing.md §10.1)."""
    query = urllib.parse.urlencode({"event": "push", "head_sha": head, "per_page": 100})
    url = f"{repository.api_url}/actions/runs?{query}"
    subject = f"the repository {repository.slug}"
    started = context.clock()
    last_request: float | None = None
    while True:
        if last_request is not None:
            delay = last_request + FETCH_POLL_SECONDS - context.clock()
            if delay > 0:
                context.sleep(delay)
        last_request = context.clock()
        runs = _workflow_runs(github_json(context, url, subject), head, url)
        elapsed = context.clock() - started
        if not runs:
            if elapsed >= FETCH_NO_RUN_SECONDS:
                raise GitHubError(f"no {CI_WORKFLOW_PATH} run of HEAD {head} exists {_minutes(elapsed)} after "
                                  "--fetch-ci started (GitHub Actions disabled, or the push did not trigger ci.yml); "
                                  f"see {repository.web_url}/actions")
            context.say(f"-- no {CI_WORKFLOW_PATH} run of {head[:12]} yet; next look in 5 minutes")
            continue
        run = max(runs, key=lambda candidate: candidate.identifier)
        if run.status == "completed":
            context.say(f"-- {run.url} completed ({run.conclusion})")
            return run
        if elapsed >= FETCH_COMPLETION_SECONDS:
            raise GitHubError(f"the {CI_WORKFLOW_PATH} run of HEAD {head} has not completed {_minutes(elapsed)} "
                              f"after --fetch-ci started (status {run.status}; a GitHub-hosted job may run 6 hours): "
                              f"{run.url}")
        context.say(f"-- {run.url} is {run.status}; next look in 5 minutes")


def read_run_jobs(context: Context, repository: GitHubRepository, run: WorkflowRun, head: str) -> list[CiJobResult]:
    """The jobs of a completed run's latest attempt, one request per 100 jobs."""
    results: list[CiJobResult] = []
    page = 1
    while True:
        query = urllib.parse.urlencode({"filter": "latest", "page": page, "per_page": JOBS_PER_PAGE})
        url = f"{repository.api_url}/actions/runs/{run.identifier}/jobs?{query}"
        document = github_json(context, url, f"the repository {repository.slug}")
        total = document.get("total_count") if isinstance(document, dict) else None
        jobs = document.get("jobs") if isinstance(document, dict) else None
        if isinstance(total, bool) or not isinstance(total, int) or not isinstance(jobs, list):
            raise GitHubError(f"GitHub's answer for {url} holds no total_count and jobs list")
        for job in jobs:
            if not isinstance(job, dict) or not isinstance(job.get("name"), str) or not job["name"]:
                raise GitHubError(f"GitHub's answer for {url} holds a job without a name")
            name = job["name"]
            conclusion = job.get("conclusion")
            status = job.get("status")
            url_value = job.get("html_url")
            identifier = job.get("id")
            results.append(
                CiJobResult(
                    commit=head,
                    conclusion=conclusion if isinstance(conclusion, str) else (status if isinstance(status, str)
                                                                               else "unknown"),
                    job=name,
                    url=url_value if isinstance(url_value, str) else run.url,
                    check_run=identifier if isinstance(identifier, int) and not isinstance(identifier, bool)
                    and identifier > 0 else None,
                )
            )
        if len(results) >= total or not jobs:
            return results
        page += 1


CI_ANNOTATIONS_TYPE: Final = "CiJobAnnotations"
CI_ANNOTATIONS_SUFFIX: Final = ".Annotations"
ANNOTATIONS_PER_PAGE: Final = 100
"""One request reads every annotation of a job: GitHub keeps at most 50 of a job (10 errors and 10 warnings a step)."""
_ANNOTATION_LEVELS: Final = frozenset({"notice", "warning", "failure"})


def parse_annotations(document: Any, url: str) -> list[dict[str, Any]]:
    """The annotations of a check run, GET /repos/<o>/<r>/check-runs/<id>/annotations, as CiJobAnnotations entries:
    {EndLine, Level, Message, Path, RawDetails, StartLine, Title} (absent text "", absent lines null). Raises
    GitHubError when the answer is not a list of annotations with a level and a message."""
    if not isinstance(document, list):
        raise GitHubError(f"GitHub's answer for {url} is not a list of annotations")
    annotations: list[dict[str, Any]] = []
    for item in document:
        level = item.get("annotation_level") if isinstance(item, dict) else None
        message = item.get("message") if isinstance(item, dict) else None
        if level not in _ANNOTATION_LEVELS or not isinstance(message, str):
            raise GitHubError(f"GitHub's answer for {url} holds an annotation without an annotation_level (notice, "
                              "warning or failure) and a message")
        assert isinstance(item, dict)

        def text(key: str, annotation: dict[str, Any] = item) -> str:
            value = annotation.get(key)
            return value if isinstance(value, str) else ""

        def line(key: str, annotation: dict[str, Any] = item) -> int | None:
            value = annotation.get(key)
            return value if isinstance(value, int) and not isinstance(value, bool) else None

        annotations.append({"EndLine": line("end_line"), "Level": level, "Message": message, "Path": text("path"),
                            "RawDetails": text("raw_details"), "StartLine": line("start_line"),
                            "Title": text("title")})
    return annotations


def fetch_job_annotations(context: Context, repository: GitHubRepository, directory: Path, result: CiJobResult) -> None:
    """Prints the annotations of a job that did not succeed, the errors that --ci-job and the runner reported
    (Testing.md §10.1), and writes them to <directory>/<job>.Annotations.json (Type CiJobAnnotations: Annotations,
    CheckRun, Job). One request; a refusal, a network failure or an unreadable answer is printed and the fetch goes
    on, since the job results are written already."""
    context.say(f"Annotations of {result.job} ({result.conclusion}, {result.url}):")
    if result.check_run is None:
        context.say("  GitHub's answer gave the job no id, so its annotations cannot be read")
        return
    query = urllib.parse.urlencode({"per_page": ANNOTATIONS_PER_PAGE})
    url = f"{repository.api_url}/check-runs/{result.check_run}/annotations?{query}"
    try:
        annotations = parse_annotations(github_json(context, url, f"the check run of the job {result.job}"), url)
    except GitHubError as error:
        context.say(f"  {error}")
        return
    path = directory / f"{result.job}{CI_ANNOTATIONS_SUFFIX}.json"
    OnyxJSON.write_file(path, {"Annotations": annotations, "CheckRun": result.check_run,
                               "FormatVersion": FORMAT_VERSION, "Job": result.job, "Type": CI_ANNOTATIONS_TYPE})
    if not annotations:
        context.say(f"  none (written to {context.path_text(path)})")
        return
    for annotation in annotations:
        where = annotation["Path"]
        if annotation["StartLine"] is not None:
            where += f":{annotation['StartLine']}"
        title = annotation["Title"] or "(no title)"
        context.say(f"  {annotation['Level']}: {title} [{where}]")
        for line in bounded_excerpt(annotation["Message"].splitlines()).splitlines():
            context.say(f"    {line}")
    context.say(f"  ({len(annotations)} annotations, written to {context.path_text(path)})")


def fetch_ci(context: Context) -> int:
    """--fetch-ci (Testing.md §10.1, Arch D108, D116, D117): waits for the ci.yml run of HEAD on origin, replaces
    build/linux-clang-debug/TestOutput/CI/ with one CiJobResult per job and prints and writes the annotations of each
    job that did not succeed; exit 0 when every job succeeded."""
    url = context.git.remote_url(CI_REMOTE)
    if url is None:
        raise EnvironmentProblem(f"the repository has no remote '{CI_REMOTE}', so --fetch-ci has no CI run to read "
                                 "(Arch D117: origin is the user's public GitHub repository)")
    repository = parse_github_url(url)
    if repository is None:
        raise EnvironmentProblem(f"the remote {CI_REMOTE} is {redact_url(url)}, not a GitHub repository URL "
                                 "(https://github.com/<owner>/<repo>, git@github.com:<owner>/<repo> or "
                                 "ssh://git@github.com/<owner>/<repo>), so GitHub's REST API has no run of it")
    head = context.git.head_commit()
    if head is None:
        raise EnvironmentProblem("HEAD names no commit, so no CI run belongs to it")
    presets = read_presets(context.root, context.host_system, context.environ)
    directory = presets.get(CI_RESULTS_PRESET).test_output / "CI"
    authenticated = "with" if context.environ.get(CI_TOKEN_VARIABLE) else "without"
    context.say(f"== --fetch-ci: the {CI_WORKFLOW_PATH} run of {head} on {repository.web_url} ({authenticated} "
                f"{CI_TOKEN_VARIABLE})")
    try:
        run = wait_for_ci_run(context, repository, head)
        results = read_run_jobs(context, repository, run, head)
    except GitHubError as error:
        raise EnvironmentProblem(str(error)) from None
    if not results:
        raise DataError(f"{run.url} has no jobs")
    names: set[str] = set()
    for result in results:
        if not _CI_RESULT_FILE.fullmatch(result.job):
            raise DataError(f"the job '{result.job}' of {run.url} cannot name a file {result.job}.json; ci.yml job "
                            "names are letters, digits, '.', '_' and '-'")
        if result.job in names:
            raise DataError(f"two jobs of {run.url} are named '{result.job}'")
        names.add(result.job)
    # <job>.Annotations.json must never be another job's <job>.json, also where letter case is ignored.
    folded = {name.casefold(): name for name in names}
    for name in sorted(names):
        other = folded.get(f"{name}{CI_ANNOTATIONS_SUFFIX}".casefold())
        if other is not None:
            raise DataError(f"the job '{other}' of {run.url} would share its file {other}.json with the annotations of "
                            f"the job '{name}'")
    remove_tree(context, directory)
    directory.mkdir(parents=True)
    for result in results:
        OnyxJSON.write_file(directory / f"{result.job}.json", result.document())
    width = max(len(result.job) for result in results)
    context.say(f"CI results of {head} ({run.url}), written to {context.path_text(directory)}/:")
    for result in sorted(results, key=lambda item: item.job):
        context.say(f"  {result.job:<{width}}  {result.conclusion:<15}  {result.url}")
    for result in sorted(results, key=lambda item: item.job):
        if not result.passed:
            fetch_job_annotations(context, repository, directory, result)
    failed = sorted(result.job for result in results if not result.passed)
    if failed:
        context.say(f"--fetch-ci: {len(failed)} of {len(results)} jobs did not succeed ({', '.join(failed)}); fix each "
                    "at this gate, or record it in a KI-N-<n> file that the user accepts as NotVerified (Arch D108)")
        return EXIT_FAILED
    context.say(f"--fetch-ci: all {len(results)} jobs succeeded")
    return EXIT_PASSED


# ----------------------------------------------------------------------------------------------------------------------
# --check-requirements: docs/Requirements.md against the gate records and the acceptances (Arch §16.6, D93, D107)

REQUIREMENTS_PATH: Final = "docs/Requirements.md"
DECISIONS_PATH: Final = "docs/Decisions.md"
KNOWN_ISSUES_DIRECTORY: Final = "docs/KnownIssues"
GOLDEN_IMAGES_DIRECTORY: Final = "Tests/Golden/Images"
AGENT_RUNS_DIRECTORY: Final = "Tests/AgentRuns"
AGENT_RUN_REPORT_TYPE: Final = "AgentRunReport"
RELEASE_PHASE: Final = 10
"""While this phase is due, the release GateRecord is read too: every such gate runs --gate release (Arch D116)."""
PROOF_KINDS: Final = ("Golden", "AgentRun", "CI", "Decision")
"""The proof kinds that a prefix names (docs/Requirements.md §1); every other proof is a CTest name or fnmatch glob."""
_REQUIREMENTS_HEADER: Final = ("ID", "Text", "Design", "Closes", "Proofs")
_REQUIREMENT_ID: Final = re.compile(r"[A-Z]+[0-9]+")
_POSITIVE_INTEGER: Final = re.compile(r"[1-9][0-9]*")
_TABLE_SEPARATOR_CELL: Final = re.compile(r":?-{3,}:?")
_PROOF_PHASE: Final = re.compile(r"[ \t]*\(([1-9][0-9]*)\)")
_ALTERNATIVE: Final = re.compile(r"or(?=[\s`])")
_AGENT_RUN_NAME: Final = re.compile(r"[A-Za-z0-9]+")
_KNOWN_ISSUE_REFERENCE: Final = re.compile(
    r"(?<![A-Za-z0-9.-])KI-(?P<owner>[1-9][0-9]*(?:\.[0-9]+)?)-(?P<number>[1-9][0-9]*)(?![0-9])"
)
_ATTEMPT_DIRECTORY: Final = re.compile(r"Attempt([1-9][0-9]*)")
_HEADING: Final = re.compile(r" {0,3}#{1,6}[ \t]+(?P<text>.*?)(?:[ \t]+#+)?[ \t]*")
_FENCE: Final = re.compile(r" {0,3}(?P<fence>`{3,}|~{3,})")


@dataclass(frozen=True)
class Proof:
    """One proof as docs/Requirements.md writes it between backticks, with its own '(N)' phase."""

    text: str
    phase: int | None

    @property
    def kind(self) -> str:
        for kind in PROOF_KINDS:
            if self.text.startswith(kind + " "):
                return kind
        return "CTest"

    @property
    def argument(self) -> str:
        """The name or glob of a CTest proof, else the text after the kind: <Suite>/<Name>, <Run>, <job>, heading."""
        kind = self.kind
        return self.text if kind == "CTest" else self.text[len(kind) + 1 :]

    @property
    def is_glob(self) -> bool:
        """A CTest proof with '*' or '?' is an fnmatch glob (test names hold neither, Testing.md §2.4)."""
        return "*" in self.text or "?" in self.text

    def written(self) -> str:
        return f"`{self.text}`" + (f" ({self.phase})" if self.phase is not None else "")


@dataclass(frozen=True)
class ProofItem:
    """One comma-separated item of a Proofs cell: its alternatives, joined by 'or', any one of which suffices."""

    alternatives: tuple[Proof, ...]

    def written(self) -> str:
        return " or ".join(proof.written() for proof in self.alternatives)


@dataclass(frozen=True)
class Requirement:
    """One row of a requirements table: ID, the phase that Closes it, its proof items and its line."""

    identifier: str
    closes: int
    items: tuple[ProofItem, ...]
    line: int

    def phase_of(self, proof: Proof) -> int:
        """The phase from which a proof is due: its own (N), else the row's Closes (docs/Requirements.md §1)."""
        return proof.phase if proof.phase is not None else self.closes


def _table_cells(line: str) -> list[str] | None:
    """The cells of a Markdown table row, split at the '|' that no backslash escapes (GitHub's tables), stripped and
    with '\\|' unescaped; None for a line that is no table row."""
    stripped = line.strip()
    if len(stripped) < 2 or not stripped.startswith("|") or not stripped.endswith("|") or stripped.endswith("\\|"):
        return None
    return [cell.strip().replace("\\|", "|") for cell in re.split(r"(?<!\\)\|", stripped[1:-1])]


def _proof_problem(proof: Proof) -> str | None:
    """Why a proof is malformed for its kind, or None."""
    kind = proof.kind
    argument = proof.argument
    if kind == "Golden":
        suite, separator, name = argument.rpartition("/")
        if not separator or not suite or not name or proof.is_glob:
            return "a Golden proof names one image, 'Golden <Suite>/<Name>'"
    elif kind == "AgentRun" and not _AGENT_RUN_NAME.fullmatch(argument):
        return "an AgentRun proof names one run, 'AgentRun <Run>'"
    elif kind == "CI" and not _CI_JOB_NAME.fullmatch(argument):
        return "a CI proof names one job, 'CI <job>'"
    elif kind == "Decision" and not argument.strip():
        return "a Decision proof names the text of a heading"
    return None


def parse_proofs(cell: str, where: str) -> tuple[ProofItem, ...]:
    """The items of a Proofs cell: '`proof` (N)' alternatives joined by 'or', items separated by ','; outside the
    backticks nothing else may appear (a ',' or 'or' inside them is part of the proof)."""
    items: list[ProofItem] = []
    alternatives: list[Proof] = []
    position = 0
    expect_proof = True
    while True:
        while position < len(cell) and cell[position].isspace():
            position += 1
        if position >= len(cell):
            break
        if expect_proof:
            if cell[position] != "`":
                raise DataError(f"{where}: expected a proof in backticks at '{cell[position:position + 30]}'")
            end = cell.find("`", position + 1)
            if end < 0:
                raise DataError(f"{where}: the proof at '{cell[position:position + 30]}' has no closing backtick")
            text = cell[position + 1 : end]
            if not text.strip() or text != text.strip():
                raise DataError(f"{where}: the proof `{text}` is empty or starts or ends with a space")
            position = end + 1
            phase: int | None = None
            match = _PROOF_PHASE.match(cell, position)
            if match is not None:
                phase = int(match.group(1))
                position = match.end()
            proof = Proof(text, phase)
            problem = _proof_problem(proof)
            if problem is not None:
                raise DataError(f"{where}: `{text}`: {problem}")
            alternatives.append(proof)
            expect_proof = False
            continue
        if cell[position] == ",":
            items.append(ProofItem(tuple(alternatives)))
            alternatives = []
            expect_proof = True
            position += 1
            continue
        match = _ALTERNATIVE.match(cell, position)
        if match is None:
            raise DataError(f"{where}: expected ',' or 'or' after a proof at '{cell[position:position + 30]}'")
        expect_proof = True
        position = match.end()
    if expect_proof:
        raise DataError(f"{where}: " + ("the Proofs cell names no proof" if not items and not alternatives
                                        else "a ',' or 'or' with no proof after it"))
    items.append(ProofItem(tuple(alternatives)))
    return tuple(items)


def parse_requirements(text: str, source: str) -> list[Requirement]:
    """Every row of every '| ID | Text | Design | Closes | Proofs |' table of docs/Requirements.md (§2 and §3),
    strictly: a unique ID, Closes a phase, and a Proofs cell of parse_proofs' grammar."""
    lines = text.splitlines()
    requirements: list[Requirement] = []
    seen: dict[str, int] = {}
    tables = 0
    index = 0
    while index < len(lines):
        if tuple(_table_cells(lines[index]) or ()) != _REQUIREMENTS_HEADER:
            index += 1
            continue
        tables += 1
        separator = _table_cells(lines[index + 1]) if index + 1 < len(lines) else None
        if separator is None or len(separator) != len(_REQUIREMENTS_HEADER) or not all(
            _TABLE_SEPARATOR_CELL.fullmatch(cell) for cell in separator
        ):
            raise DataError(f"{source}:{index + 2}: the requirements table header is not followed by its separator row")
        index += 2
        while index < len(lines) and lines[index].strip().startswith("|"):
            where = f"{source}:{index + 1}"
            cells = _table_cells(lines[index])
            if cells is None or len(cells) != len(_REQUIREMENTS_HEADER):
                raise DataError(f"{where}: a requirements row has the five cells ID | Text | Design | Closes | Proofs")
            identifier, _, _, closes, proofs = cells
            if not _REQUIREMENT_ID.fullmatch(identifier):
                raise DataError(f"{where}: the ID '{identifier}' is not letters followed by digits (B1, M11)")
            if identifier in seen:
                raise DataError(f"{where}: {identifier} repeats the row of line {seen[identifier]}")
            if not _POSITIVE_INTEGER.fullmatch(closes):
                raise DataError(f"{where}: {identifier}'s Closes '{closes}' is not a phase number")
            items = parse_proofs(proofs, f"{where} ({identifier} Proofs)")
            requirements.append(Requirement(identifier, int(closes), items, index + 1))
            seen[identifier] = index + 1
            index += 1
    if not tables:
        raise DataError(f"{source} holds no requirements table (a '| ID | Text | Design | Closes | Proofs |' header)")
    return requirements


def read_requirements(root: Path) -> list[Requirement]:
    path = root / REQUIREMENTS_PATH
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        raise DataError(f"{REQUIREMENTS_PATH} does not exist") from None
    except (OSError, UnicodeDecodeError) as error:
        raise DataError(f"{REQUIREMENTS_PATH}: {error}") from None
    return parse_requirements(text, REQUIREMENTS_PATH)


def markdown_headings(text: str) -> list[str]:
    """The text of every ATX heading ('#' to '######') of a Markdown text outside its fenced code blocks."""
    headings: list[str] = []
    fence: str | None = None
    for line in text.splitlines():
        match = _FENCE.match(line)
        if match is not None:
            character = match.group("fence")[0]
            if fence is None:
                fence = character
                continue
            if character == fence:
                fence = None
                continue
        if fence is not None:
            continue
        heading = _HEADING.fullmatch(line)
        if heading is not None and heading.group("text"):
            headings.append(heading.group("text"))
    return headings


@dataclass(frozen=True)
class RecordStep:
    """One step of a GateRecord."""

    preset: str | None
    labels: tuple[str, ...]
    result: str
    empty: bool
    junit: str | None


@dataclass(frozen=True)
class GateRecordDocument:
    """A GateRecord as PlanExecution writes it (Testing.md §10.2)."""

    gate: str
    result: str
    tree_hash: str
    steps: tuple[RecordStep, ...]
    not_verified: tuple[tuple[str, str], ...]


def read_gate_record(path: Path, display: str) -> GateRecordDocument:
    """Reads a GateRecord strictly: {BuildID, FormatVersion, Gate, NotVerified[{Name, Reason}], Result, Steps[{Counts
    {Failed, NotRun, Passed, Skipped}, Empty, JUnit|null, Labels, Preset|null, Result}], TreeHash, Type}."""
    try:
        reader = _document_reader(_load_document(path, display), GATE_RECORD_TYPE, display)
        reader.get("BuildID", str)
        gate = reader.get("Gate", str)
        result = reader.get("Result", str)
        tree_hash = reader.get("TreeHash", str)
        steps_value = reader.get("Steps", list)
        not_verified_value = reader.get("NotVerified", list)
        reader.finish()
        if gate not in GATES:
            raise reader.error(f"Gate '{gate}' is not one of {', '.join(GATES)}", "Gate")
        if result not in ("Passed", "Failed"):
            raise reader.error(f"Result '{result}' is not Passed or Failed", "Result")
        steps: list[RecordStep] = []
        for index, value in enumerate(steps_value):
            step = OnyxJSON.ObjectReader(value, f"Steps[{index}]", pointer=reader.child("Steps", index), source=display)
            counts = OnyxJSON.ObjectReader(step.get("Counts", dict), "Counts", pointer=step.child("Counts"),
                                           source=display)
            for key in ("Failed", "NotRun", "Passed", "Skipped"):
                if counts.get(key, int) < 0:
                    raise counts.error(f"Counts.{key} is negative", key)
            counts.finish()
            labels = step.get("Labels", list)
            if not all(isinstance(label, str) and label for label in labels):
                raise step.error("Labels must hold label names", "Labels")
            step_result = step.get("Result", str)
            if step_result not in ("Passed", "Failed", "NotRun"):
                raise step.error(f"Result '{step_result}' is not Passed, Failed or NotRun", "Result")
            steps.append(
                RecordStep(
                    preset=step.get("Preset", (str, type(None))),
                    labels=tuple(labels),
                    result=step_result,
                    empty=step.get("Empty", bool),
                    junit=step.get("JUnit", (str, type(None))),
                )
            )
            step.finish()
        items: list[tuple[str, str]] = []
        for index, value in enumerate(not_verified_value):
            item = OnyxJSON.ObjectReader(value, f"NotVerified[{index}]", pointer=reader.child("NotVerified", index),
                                         source=display)
            items.append((item.get("Name", str), item.get("Reason", str)))
            item.finish()
        return GateRecordDocument(gate=gate, result=result, tree_hash=tree_hash, steps=tuple(steps),
                                  not_verified=tuple(items))
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None


def read_agent_run_result(path: Path, display: str, run: str) -> str:
    """The Result of an attempt's Report.json (Type AgentRunReport, Arch §12.2 step 8). Only Type, FormatVersion, Run
    and Result are read: the other fields belong to Scripts/AgentRun.py (WP 4.6), which may add to them."""
    try:
        reader = _document_reader(_load_document(path, display), AGENT_RUN_REPORT_TYPE, display)
        report_run = reader.get("Run", str)
        result = reader.get("Result", str)
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None
    if report_run != run:
        raise DataError(f"{display}: Run is '{report_run}', not '{run}'")
    if result not in ("Passed", "Failed", "HarnessError"):
        raise DataError(f"{display}: Result '{result}' is not Passed, Failed or HarnessError")
    return result


def _acceptance_kind(text: str) -> str:
    """Which acceptance rule applies to a proof or CTest name: "CI" (a CI job), "container" (a packaging container
    case, Arch D46) or "standard"."""
    if text.startswith("CI "):
        return "CI"
    if matches_any(text, CONTAINER_CASE_PATTERNS):
        return "container"
    return "standard"


@dataclass(frozen=True)
class Acceptance:
    """One NotVerified entry of the working tree's Scripts/ToolVersions.json, with the facts that decide whether it
    counts (Testing.md §10.1, §10.4)."""

    number: int
    entry: NotVerifiedEntry
    heading_exists: bool
    heading_in_head: bool
    known_issues: tuple[str, ...]
    missing_known_issues: tuple[str, ...]

    @property
    def label(self) -> str:
        return f"NotVerified entry {self.number} ('{self.entry.decision}')"

    def covers(self, text: str) -> bool:
        return matches_any(text, self.entry.items)

    def refusal(self, kind: str) -> str | None:
        """Why the entry does not count for an item of kind, or None when it counts."""
        if not self.heading_exists:
            return f"{DECISIONS_PATH} has no heading '{self.entry.decision}'"
        if kind == "CI":
            if not self.known_issues:
                return "its Reason names no known-issue file KI-<N>-<n>"
            if self.missing_known_issues:
                return (f"the known-issue file {', '.join(self.missing_known_issues)} that its Reason names does not "
                        "exist")
        if kind == "container" and self.heading_in_head:
            return (f"HEAD's {DECISIONS_PATH} already has its heading, so it is an earlier gate's acceptance, which "
                    "never counts for a container case: ask the user again (Arch D46)")
        return None


@dataclass(frozen=True)
class ProofOutcome:
    """A proof's verdict for the table: Passed, Accepted or Failed, with its evidence. acceptable says whether an
    acceptance may still hold a Failed proof (a CI job only when it failed for HEAD)."""

    result: str
    evidence: str
    acceptable: bool = True


def _table_text(text: str) -> str:
    return text.replace("|", "\\|").replace("\n", " ")


def _count(number: int, noun: str) -> str:
    return f"{number} {noun}" + ("" if number == 1 else "s")


class RequirementsCheck:
    """One --check-requirements run (Testing.md §10.1, Arch §16.6, D107): the due proofs, the evidence of the gate
    records of HEAD's tree and the acceptances of the working tree."""

    def __init__(self, context: Context, phase: int | None) -> None:
        self.context = context
        self.requested_phase = phase
        self.problems: list[str] = []
        self.presets: dict[str, Preset] = {}
        self.records: list[tuple[str, GateRecordDocument, str]] = []
        self.listed: dict[str, list[str]] = {}
        self.statuses: dict[str, list[str]] = {}
        self.preset_statuses: dict[str, dict[str, list[str]]] = {}
        self.ran_presets: list[str] = []
        self.headings: list[str] = []
        self.acceptances: list[Acceptance] = []
        self.accepted: dict[int, list[str]] = {}
        self.not_verified_lines: list[str] = []
        self.head = ""
        self.all_presets = Presets({})
        self._outcomes: dict[str, ProofOutcome] = {}

    # Inputs.
    def closing_phase(self) -> int:
        if self.requested_phase is not None:
            return self.requested_phase
        values = [value.strip() for value in self.context.git.head_trailers().get("Phase", [])]
        if len(values) == 1 and _POSITIVE_INTEGER.fullmatch(values[0]):
            return int(values[0])
        found = "no Phase: trailer" if not values else f"the Phase: trailers {', '.join(values)}"
        raise UsageError(f"--check-requirements needs --phase N: HEAD carries {found}")

    def _read_acceptances(self, tool_versions: ToolVersions) -> None:
        root = self.context.root
        try:
            text = (root / DECISIONS_PATH).read_text(encoding="utf-8")
        except FileNotFoundError:
            text = ""
            self.problems.append(f"{DECISIONS_PATH} does not exist")
        self.headings = markdown_headings(text)
        head_text = self.context.git.head_file(DECISIONS_PATH)
        head_headings = set(markdown_headings(head_text)) if head_text is not None else set()
        for number, entry in enumerate(tool_versions.not_verified, start=1):
            references: list[str] = []
            for match in _KNOWN_ISSUE_REFERENCE.finditer(entry.reason):
                reference = f"{KNOWN_ISSUES_DIRECTORY}/KI-{match.group('owner')}-{match.group('number')}.md"
                if reference not in references:
                    references.append(reference)
            acceptance = Acceptance(
                number=number,
                entry=entry,
                heading_exists=entry.decision in self.headings,
                heading_in_head=entry.decision in head_headings,
                known_issues=tuple(references),
                missing_known_issues=tuple(reference for reference in references if not (root / reference).is_file()),
            )
            if not acceptance.heading_exists:
                self.problems.append(f"{TOOL_VERSIONS_PATH} {acceptance.label} cites a heading that {DECISIONS_PATH} "
                                     "lacks: an acceptance counts only under the heading of the user's decision "
                                     "(Testing.md §10.4)")
            self.acceptances.append(acceptance)

    def _read_records(self, tree: str, gates: Sequence[str]) -> None:
        for gate in gates:
            failed = self.context.git.find_gate_record(tree, gate, failed=True)
            if failed is not None:
                self.problems.append(f"the newest {gate} gate run of HEAD's tree failed "
                                     f"({self.context.path_text(failed)}): a failed gate proves nothing, and its step "
                                     "directories hold that run's outputs; fix the failure and run the gate again")
                continue
            path = self.context.git.find_gate_record(tree, gate)
            if path is None:
                why = " (Phase 10 is due, so the release gate runs too, Arch D116)" if gate == "release" else ""
                self.problems.append(f"no {gate} GateRecord of HEAD's tree {tree}{why}: run 'python3 "
                                     f"Scripts/RunTests.py --gate {gate}' on this HEAD with a clean working tree first")
                continue
            display = self.context.path_text(path)
            try:
                record = read_gate_record(path, display)
            except DataError as error:
                self.problems.append(str(error))
                continue
            if record.gate != gate or record.tree_hash != tree:
                self.problems.append(f"{display} names gate {record.gate} and tree {record.tree_hash}, not {gate} and "
                                     f"{tree}")
                continue
            if record.result != "Passed":
                self.problems.append(f"the {gate} GateRecord of HEAD's tree ({display}) says Result {record.result}: a "
                                     "failed gate proves nothing; fix the failure and run the gate again")
                continue
            self.records.append((gate, record, display))

    def _ctest_program(self, tool_versions: ToolVersions) -> str:
        report = ToolReport()
        problems: list[str] = []
        _check_minimum(self.context, report, problems, tool_versions.requirement("CMake", "Minimum"), "ctest",
                       re.compile(r"version\s+(\d+)\.(\d+)(?:\.(\d+))?"), record_version=False)
        if problems:
            raise EnvironmentProblem("\n".join(problems))
        return report.programs["ctest"]

    def _read_evidence(self, tool_versions: ToolVersions, presets: Presets) -> None:
        """The JUnit results of the records' steps and the tests that their presets register."""
        context = self.context
        step_presets: list[str] = []
        read: set[str] = set()
        for gate, record, _ in self.records:
            for number, step in enumerate(record.steps, start=1):
                if step.preset is not None and step.preset not in step_presets:
                    step_presets.append(step.preset)
                if step.junit is None or step.junit in read:
                    continue
                read.add(step.junit)
                path = Path(step.junit) if Path(step.junit).is_absolute() else context.root / step.junit
                try:
                    results = parse_junit(path.read_text(encoding="utf-8", errors="replace"), step.junit)
                except FileNotFoundError:
                    self.problems.append(f"the {gate} GateRecord lists {step.junit} (step {number}), which does not "
                                         "exist: the gate's outputs are gone; run the gate again")
                    continue
                except (OSError, DataError) as error:
                    self.problems.append(str(error))
                    continue
                for result in results:
                    self.statuses.setdefault(result.name, []).append(result.status)
                    if step.preset is not None:
                        self.preset_statuses.setdefault(step.preset, {}).setdefault(result.name, []).append(
                            result.status
                        )
                if step.preset is not None and step.preset not in self.ran_presets:
                    self.ran_presets.append(step.preset)
        if not step_presets:
            return
        ctest = self._ctest_program(tool_versions)
        for name in step_presets:
            preset = presets.presets.get(name)
            if preset is None:
                self.problems.append(f"the records name the preset '{name}', which {PRESETS_PATH} lacks")
                continue
            self.presets[name] = preset
            if not is_configured(preset):
                self.problems.append(f"{context.path_text(preset.binary_directory)} is not configured, so 'ctest "
                                     f"--preset {name} --show-only=json-v1' cannot list the tests the records ran: run "
                                     "the gate again")
                continue
            command = f"ctest --preset {name} --show-only=json-v1"
            result = context.processes.run([ctest, "--preset", name, "--show-only=json-v1"], cwd=context.root,
                                           env=context.child_environment())
            if result.returncode != 0:
                self.problems.append(f"{command} exited {result.returncode}: {result.tail(5)}")
                continue
            try:
                tests = parse_test_listing(result.stdout, command)
            except DataError as error:
                self.problems.append(str(error))
                continue
            for test in tests:
                self.listed.setdefault(test.name, []).append(name)

    # Proofs.
    def _accept(self, text: str) -> tuple[Acceptance | None, list[str]]:
        """The first entry that covers text and counts for its kind, with why the covering entries before it did not."""
        kind = _acceptance_kind(text)
        refusals: list[str] = []
        for acceptance in self.acceptances:
            if not acceptance.covers(text):
                continue
            refusal = acceptance.refusal(kind)
            if refusal is None:
                accepted = self.accepted.setdefault(acceptance.number, [])
                if text not in accepted:
                    accepted.append(text)
                return acceptance, refusals
            refusals.append(f"{acceptance.label} covers it, but {refusal}")
        return None, refusals

    def evaluate(self, proof: Proof) -> ProofOutcome:
        cached = self._outcomes.get(proof.text)
        if cached is not None:
            return cached
        kind = proof.kind
        if kind == "Golden":
            outcome = self._golden(proof)
        elif kind == "AgentRun":
            outcome = self._agent_run(proof)
        elif kind == "CI":
            outcome = self._ci(proof)
        elif kind == "Decision":
            outcome = self._decision(proof)
        else:
            outcome = self._ctest(proof)
        if outcome.result == "Failed" and outcome.acceptable:
            acceptance, refusals = self._accept(proof.text)
            if acceptance is not None:
                outcome = ProofOutcome("Accepted", f"by {acceptance.label}: {acceptance.entry.reason} "
                                                   f"(otherwise: {outcome.evidence})")
            elif refusals:
                outcome = ProofOutcome("Failed", f"{outcome.evidence}; {'; '.join(refusals)}")
        self._outcomes[proof.text] = outcome
        return outcome

    def evaluate_item(self, item: ProofItem) -> ProofOutcome:
        outcomes = [self.evaluate(proof) for proof in item.alternatives]
        for wanted in ("Passed", "Accepted"):
            for outcome in outcomes:
                if outcome.result == wanted:
                    return outcome
        if len(outcomes) == 1:
            return outcomes[0]
        return ProofOutcome("Failed", " | ".join(f"{proof.text}: {outcome.evidence}"
                                                 for proof, outcome in zip(item.alternatives, outcomes)))

    def _ctest(self, proof: Proof) -> ProofOutcome:
        if not self.records:
            return ProofOutcome("Failed", "no passed GateRecord of HEAD's tree to read (see the problems)")
        if proof.is_glob:
            matched = sorted(name for name in self.listed if fnmatch.fnmatchcase(name, proof.text))
            if not matched:
                return ProofOutcome("Failed", "matches no test that 'ctest --show-only=json-v1' of the records' "
                                              "presets lists")
        elif proof.text in self.listed:
            matched = [proof.text]
        else:
            return ProofOutcome("Failed", "no preset of the records lists it ('ctest --show-only=json-v1')")
        accepted: list[str] = []
        failed: list[str] = []
        for name in matched:
            statuses = self.statuses.get(name, [])
            if _passed_only(statuses):
                continue
            acceptance, refusals = self._accept(name)
            if acceptance is not None:
                accepted.append(f"{name} by {acceptance.label}")
                continue
            shown = ", ".join(statuses) if statuses else "no result in the records' JUnit files"
            failed.append(f"{name} ({shown})" + "".join(f"; {refusal}" for refusal in refusals))
        if failed:
            return ProofOutcome("Failed", "did not pass: " + "; ".join(failed), acceptable=False)
        if accepted:
            return ProofOutcome("Accepted", f"{len(matched) - len(accepted)} passed; accepted: " + "; ".join(accepted))
        if proof.is_glob:
            return ProofOutcome("Passed", f"{_count(len(matched), 'test')} passed")
        return ProofOutcome("Passed", f"passed (listed by {', '.join(self.listed[proof.text])})")

    def _golden(self, proof: Proof) -> ProofOutcome:
        root = self.context.root
        suite, _, name = proof.argument.rpartition("/")
        image = root / GOLDEN_IMAGES_DIRECTORY / suite / f"{name}.png"
        if not image.is_file():
            return ProofOutcome("Failed", f"{self.context.path_text(image)} does not exist")
        if not self.records:
            return ProofOutcome("Failed", "no passed GateRecord of HEAD's tree to read (see the problems)")
        reasons: list[str] = []
        for preset_name in self.ran_presets:
            preset = self.presets.get(preset_name)
            if preset is None:
                continue
            path = preset.test_output / "Golden" / "Results" / suite / f"{name}.json"
            display = self.context.path_text(path)
            if not path.is_file():
                reasons.append(f"no {display}")
                continue
            try:
                result = read_golden_result(path, display)
            except DataError as error:
                reasons.append(str(error))
                continue
            if not result.compared or not result.passed:
                reasons.append(f"{display} says Compared {str(result.compared).lower()}, Passed "
                               f"{str(result.passed).lower()}")
                continue
            statuses = self.preset_statuses.get(preset_name, {}).get(result.test_case, [])
            if not _passed_only(statuses):
                shown = ", ".join(statuses) if statuses else "no result"
                reasons.append(f"{display} was written by '{result.test_case}', which did not pass in {preset_name}'s "
                               f"steps ({shown})")
                continue
            return ProofOutcome("Passed", f"{display}: Compared and Passed, written by '{result.test_case}', which "
                                          "passed")
        return ProofOutcome("Failed", "; ".join(reasons) if reasons else "the records list no step that ran tests")

    def _agent_run(self, proof: Proof) -> ProofOutcome:
        run = proof.argument
        directory = self.context.root / AGENT_RUNS_DIRECTORY / run / "Attempts"
        attempts: list[int] = []
        if directory.is_dir():
            for child in directory.iterdir():
                match = _ATTEMPT_DIRECTORY.fullmatch(child.name)
                if match is not None and child.is_dir():
                    attempts.append(int(match.group(1)))
        if not attempts:
            return ProofOutcome("Failed", f"no attempt under {AGENT_RUNS_DIRECTORY}/{run}/Attempts/")
        last = max(attempts)
        report = directory / f"Attempt{last}" / "Report.json"
        try:
            result = read_agent_run_result(report, self.context.path_text(report), run)
        except DataError as error:
            return ProofOutcome("Failed", str(error))
        if result == "Passed":
            return ProofOutcome("Passed", f"the last attempt, Attempt{last}, says Result Passed")
        return ProofOutcome("Failed", f"the last attempt, Attempt{last} (the one its gate counted, Arch D69), says "
                                      f"Result {result}")

    def _ci(self, proof: Proof) -> ProofOutcome:
        job = proof.argument
        preset = self.all_presets.presets.get(CI_RESULTS_PRESET)
        if preset is None:
            return ProofOutcome("Failed", f"{PRESETS_PATH} has no preset {CI_RESULTS_PRESET}", acceptable=False)
        path = preset.test_output / "CI" / f"{job}.json"
        display = self.context.path_text(path)
        if not path.is_file():
            return ProofOutcome("Failed", f"no {display}: push HEAD, then run 'python3 Scripts/RunTests.py --fetch-ci' "
                                          "(Arch D116)", acceptable=False)
        try:
            result = read_ci_job_result(path, display)
        except DataError as error:
            return ProofOutcome("Failed", str(error), acceptable=False)
        if result.job != job:
            return ProofOutcome("Failed", f"{display} says Job '{result.job}'", acceptable=False)
        if result.commit != self.head:
            return ProofOutcome("Failed", f"{display} holds the result of {result.commit[:12]}, not of HEAD "
                                          f"{self.head[:12]}: run --fetch-ci for this HEAD", acceptable=False)
        if result.passed:
            return ProofOutcome("Passed", f"{result.conclusion} for HEAD ({result.url})")
        return ProofOutcome("Failed", f"{result.conclusion} for HEAD ({result.url})")

    def _decision(self, proof: Proof) -> ProofOutcome:
        for heading in self.headings:
            if proof.argument in heading:
                return ProofOutcome("Passed", f"heading '{heading}'")
        return ProofOutcome("Failed", f"no heading of {DECISIONS_PATH} contains '{proof.argument}'")

    # The run.
    def run(self) -> int:
        context = self.context
        requirements = read_requirements(context.root)
        closing = self.closing_phase()
        due = frozenset(context.git.phase_tags() | {closing})
        head = context.git.head_commit()
        if head is None:
            raise EnvironmentProblem("HEAD names no commit, so no GateRecord belongs to it")
        self.head = head
        tree = context.git.head_tree()
        self.all_presets = read_presets(context.root, context.host_system, context.environ)
        tool_versions = read_tool_versions(context.root)
        self._read_acceptances(tool_versions)
        gates = ["phase"] + (["release"] if RELEASE_PHASE in due else [])
        self._read_records(tree, gates)
        self._read_evidence(tool_versions, self.all_presets)

        rows: list[tuple[Requirement, ProofItem, str, ProofOutcome]] = []
        not_due: dict[int, int] = {}
        for requirement in requirements:
            for item in requirement.items:
                phases = sorted({requirement.phase_of(proof) for proof in item.alternatives})
                due_phases = [phase for phase in phases if phase in due]
                if not due_phases:
                    for phase in phases[:1]:
                        not_due[phase] = not_due.get(phase, 0) + 1
                    continue
                rows.append((requirement, item, ", ".join(str(phase) for phase in due_phases),
                             self.evaluate_item(item)))
        for gate, record, _ in self.records:
            for name, reason in record.not_verified:
                acceptance, refusals = self._accept(name)
                if acceptance is None:
                    self.problems.append(f"the {gate} GateRecord reports NotVerified '{name}' ({reason}), which no "
                                         f"{TOOL_VERSIONS_PATH} NotVerified entry accepts at this gate"
                                         + "".join(f"; {refusal}" for refusal in refusals))
                else:
                    self.not_verified_lines.append(f"{name} ({gate} gate: {reason}): accepted by {acceptance.label}")
        self._print(closing, due, gates, rows, not_due, len(requirements))
        failed = any(outcome.result == "Failed" for _, _, _, outcome in rows) or bool(self.problems)
        return EXIT_FAILED if failed else EXIT_PASSED

    def _print(self, closing: int, due: frozenset[int], gates: Sequence[str],
               rows: Sequence[tuple[Requirement, ProofItem, str, ProofOutcome]], not_due: Mapping[int, int],
               row_count: int) -> None:
        say = self.context.say
        say(f"Requirements check ({REQUIREMENTS_PATH}; Arch §16.6, D107): closing phase {closing}; due phases "
            f"{', '.join(str(phase) for phase in sorted(due))}; {row_count} rows")
        for gate in gates:
            records = [display for record_gate, _, display in self.records if record_gate == gate]
            say(f"Records: {gate}: {records[0] if records else 'none (see the problems)'}")
        if RELEASE_PHASE not in due:
            say(f"Records: release: not read (Phase {RELEASE_PHASE} is not due)")
        say()
        say("| Row | Proof | Due | Result | Evidence |")
        say("|---|---|---|---|---|")
        for requirement, item, due_text, outcome in rows:
            say(f"| {requirement.identifier} | {_table_text(item.written())} | {due_text} | {outcome.result} | "
                f"{_table_text(outcome.evidence)} |")
        say()
        if self.not_verified_lines:
            say("NotVerified items of the records:")
            for line in self.not_verified_lines:
                say(f"- {line}")
        else:
            say("NotVerified items of the records: none")
        say(f"Acceptances ({TOOL_VERSIONS_PATH} NotVerified entries of the working tree):")
        if not self.acceptances:
            say("- none")
        for acceptance in self.acceptances:
            used = self.accepted.get(acceptance.number, [])
            state = "heading present" if acceptance.heading_exists else "heading missing, so it counts for nothing"
            say(f"- {acceptance.number}. '{acceptance.entry.decision}' ({state}): items "
                f"{', '.join(acceptance.entry.items)}; reason: {acceptance.entry.reason}; accepted at this gate: "
                + (", ".join(used) if used else "nothing"))
        if self.problems:
            say("Problems:")
            for problem in self.problems:
                say(f"- {problem}")
        counts = {result: sum(1 for *_, outcome in rows if outcome.result == result)
                  for result in ("Passed", "Accepted", "Failed")}
        later = ", ".join(f"{count} from phase {phase}" for phase, count in sorted(not_due.items()))
        verdict = "Failed" if counts["Failed"] or self.problems else "Passed"
        say(f"Requirements check: {verdict}: {_count(len(rows), 'due proof item')}: {counts['Passed']} passed, "
            f"{counts['Accepted']} accepted, {counts['Failed']} failed; {_count(len(self.problems), 'problem')}; not "
            f"yet due: {later or 'none'}")


def check_requirements(context: Context, phase: int | None) -> int:
    """--check-requirements [--phase N] (Testing.md §10.1, Arch §16.6, D93, D107)."""
    return RequirementsCheck(context, phase).run()


# ----------------------------------------------------------------------------------------------------------------------
# Self-test: offline and deterministic. Fakes play cmake, ctest, the compilers, the tools, the Onyx executables and
# PreCommit.py, Package.py and PlayerSymbols.py (_FakeWorld); git is faked (_FakeGit) or a temporary repository that
# reads no user or system configuration (OnyxGit.isolated_git_environment). Each case prints one line.


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


def _expect_in(fragment: str, text: str, what: str) -> None:
    if fragment not in text:
        raise _CaseFailure(f"{what}: {fragment!r} is not in {text[-3000:]!r}")


def _expect_raises(action: Callable[[], object], error_type: type[BaseException], fragment: str) -> None:
    try:
        action()
    except error_type as error:
        if fragment not in str(error):
            raise _CaseFailure(f"{error_type.__name__} {str(error)!r} does not mention {fragment!r}") from None
        return
    raise _CaseFailure(f"no {error_type.__name__} (expected one mentioning {fragment!r})")


_FIXTURE_TOOL_VERSIONS: Final[dict[str, Any]] = {
    "Containers": {
        "BaseImage": "docker.io/library/ubuntu:24.04@sha256:<WP 10.3>",
        "Status": "Approved",
        "UbuntuSnapshot": "<WP 10.3>",
    },
    "FormatVersion": 1,
    "NotVerified": [
        {
            "Decision": "2026-12-02 — Phase 1 gate",
            "Items": ["AgentRun *", "Golden System/Trifall/*", "Lint: Trifall provenance", "Trifall: *"],
            "Reason": "U5 declined: no agent run executes (Arch D118)",
        }
    ],
    "Tools": {
        "ClangFormat": {"Major": 23},
        "ClangTidy": {"Major": 23},
        "ClaudeCode": {"Minimum": "2.1.286"},
        "CMake": {"Minimum": "3.28"},
        "Git": {"Minimum": "2.41"},
        "MSVCToolset": {"Version": "14.38"},
        "Ninja": {"Minimum": "1.11"},
        "Python": {"Minimum": "3.12"},
        "VulkanSDKMacOS": {"Version": "<WP 12.3>"},
        "XcodeMacOS": {"Version": "16.0"},
    },
    "Type": "ToolVersions",
}
"""Testing.md §10.4's example document, the ToolVersions of every fixture repository."""

_LAVAPIPE_LABELS: Final = frozenset({"gpu", "golden", "scenario", "feature", "export"})
_FIXTURE_ASAN_OPTIONS: Final = (
    "halt_on_error=1:detect_stack_use_after_return=1:check_initialization_order=1:strict_init_order=1"
)
_FIXTURE_UBSAN_OPTIONS: Final = "print_stacktrace=1:halt_on_error=1"
_FIXTURE_TSAN_OPTIONS: Final = "halt_on_error=1:second_deadlock_stack=1"
_FIXTURE_ENVIRONMENT: Final = {"Architecture": "x86-64", "Compiler": "Clang 23", "MathLibrary": "glibc 2.44",
                               "Platform": "Linux"}
_FIXTURE_TARGETS: Final = {
    "unit": "OnyxUnitTests",
    "editor": "OnyxEditorTests",
    "gpu": "OnyxGPUTests",
    "golden": "OnyxGoldenTests",
    "feature": "OnyxSystemTests",
    "export": "OnyxSystemTests",
}
"""The doctest executable of each doctest label (Testing.md §2.1); the other labels hold script tests."""
_JUNIT_STATUS: Final = {
    "Passed": ("run", None, ""),
    "Failed": ("fail", "failure", "Failed"),
    "Timeout": ("fail", "failure", "Timeout"),
    "Skipped": ("notrun", "skipped", "SKIP_RETURN_CODE=77"),
    "NotRun": ("notrun", "skipped", "Fixture dependency failed"),
    "Disabled": ("disabled", None, ""),
}
"""How CTest 4.4 writes each outcome into its JUnit file (status attribute, child element, message; measured)."""


def _fixture_environment(test_output: Path, label: LabelInfo, sanitize: str) -> list[str]:
    """The list that cmake/OnyxTesting.cmake's ox_get_test_environment gives label, for the fixtures."""
    output = test_output.as_posix()
    environment = [
        f"XDG_CACHE_HOME=set:{output}/Cache",
        f"ONYX_SETTINGS_DIR=set:{output}/Settings/CTest",
        f"TMPDIR=set:{output}/Tmp",
        f"ONYX_TEST_WRITE_ROOTS=set:{output}",
        "PYTHONDONTWRITEBYTECODE=set:1",
    ]
    if label.name in _LAVAPIPE_LABELS:
        environment += ["VK_LOADER_DRIVERS_SELECT=set:*lvp*", "LP_NUM_THREADS=set:4"]
        environment += [
            f"{variable}=unset:"
            for variable in ("VK_LAYER_SETTINGS_PATH", "VK_LAYER_VALIDATE_SYNC", "VK_INSTANCE_LAYERS",
                             "VK_ICD_FILENAMES", "VK_DRIVER_FILES", "ONYX_GPU")
        ]
    if label.creates_device:
        environment.append("VK_LOADER_LAYERS_DISABLE=set:~implicit~")
        environment.append(f"MESA_SHADER_CACHE_DIR=set:{output}/MesaShaderCache")
    if sanitize == ADDRESS_SANITIZER:
        environment.append(f"ASAN_OPTIONS=set:detect_leaks={0 if label.creates_device else 1}:{_FIXTURE_ASAN_OPTIONS}")
        environment.append(f"UBSAN_OPTIONS=set:{_FIXTURE_UBSAN_OPTIONS}")
    elif sanitize == THREAD_SANITIZER:
        environment.append(f"TSAN_OPTIONS=set:{_FIXTURE_TSAN_OPTIONS}")
    return environment


@dataclass
class _FakeTest:
    """A registered test of a fake build: doctest-discovered when target is set (its list then comes from the
    target's property file), else a configure-time test; environment overrides the correct list; warning_files are
    written into its preset's TestOutput/Warnings/ (file name to text) when it runs, as a test process does."""

    name: str
    label: str
    target: str | None = None
    status: str = "Passed"
    seconds: float = 0.25
    output: str = ""
    environment: list[str] | None = None
    has_environment: bool = True
    warning_files: dict[str, str] = field(default_factory=dict)


@dataclass
class _FakePreset:
    tests: list[_FakeTest] = field(default_factory=list)
    configure_exit: int = 0
    build_exit: int = 0
    configure_output: str = ""
    build_output: str = ""
    property_overrides: dict[tuple[str, str], list[str]] = field(default_factory=dict)
    junit_text: str | None = None


class _FakeWorld:
    """Plays every program RunTests.py starts, on the build directories of a fixture repository, and records each call
    (calls) and each notable effect in order (events)."""

    def __init__(self, root: Path) -> None:
        self.root = root
        self.labels = read_test_labels(root)
        self.presets = read_presets(root, "Linux", {})
        self.calls: list[list[str]] = []
        self.events: list[str] = []
        self.fake_presets: dict[str, _FakePreset] = {}
        self.programs = {"cmake", "ctest", "ninja", "git", "clang-format", "clang-tidy", "gcc", "clang"}
        self.versions = {
            "cmake": "cmake version 4.4.3\n\nCMake suite maintained and supported by Kitware (kitware.com/cmake).",
            "ctest": "ctest version 4.4.3",
            "ninja": "1.13.2",
            "git": "git version 2.56.1",
            "clang-format": "clang-format version 23.1.2",
            "clang-format-23": "clang-format version 23.1.2",
            "clang-tidy": "LLVM (http://llvm.org/):\n  LLVM version 23.1.2\n  Optimized build.",
            "clang-tidy-23": "LLVM (http://llvm.org/):\n  LLVM version 23.1.2\n  Optimized build.",
        }
        self.missing_headers: set[str] = set()
        self.scripts: dict[str, tuple[int, str]] = {
            "PreCommit.py": (0, "audit: every commit after the bootstrap commits carries valid trailers\n"),
            "Package.py": (0, "Runtimes/Linux built; nothing installed (--no-install)\n"),
            "PlayerSymbols.py": (0, "PlayerSymbols: no editor, importer or socket symbols\n"),
        }
        self.versions_json = {
            "OnyxEditor": {"BuildID": "0123456789ab", "Configuration": "Debug", "EngineVersion": "0.1.0",
                           "Environment": dict(_FIXTURE_ENVIRONMENT), "Platform": "Linux"},
            "OnyxPlayer": {"BuildID": "0123456789ab", "Configuration": "Dist", "EngineVersion": "0.1.0",
                           "Environment": dict(_FIXTURE_ENVIRONMENT), "Platform": "Linux"},
        }
        self.build_id = "0123456789ab"
        self.runtimes_at_package: list[bool] = []
        self.pending_markers: list[dict[str, Any]] = []
        self.script_environments: dict[str, dict[str, str]] = {}
        self.environments: list[tuple[str, dict[str, str]]] = []

    def preset(self, name: str) -> _FakePreset:
        return self.fake_presets.setdefault(name, _FakePreset())

    def add(self, preset: str, *tests: _FakeTest) -> None:
        self.preset(preset).tests.extend(tests)

    def which(self, program: str, env: Mapping[str, str]) -> str | None:
        return f"/fake/bin/{program}" if program in self.programs else None

    def run(
        self,
        command: Sequence[str],
        *,
        cwd: Path,
        env: Mapping[str, str],
        capture: bool = True,
        echo: TextIO | None = None,
        input_text: str | None = None,
        log: Path | None = None,
        tail_lines: int | None = None,
    ) -> ProcessResult:
        result = self._play(command, env, input_text)
        if not capture or (echo is None and log is None and tail_lines is None):
            return result
        # As SubprocessRunner: stdout and stderr merged, each line echoed and logged, the last tail_lines kept.
        merged = result.stdout + ("\n" if result.stdout and result.stderr and not result.stdout.endswith("\n") else "")
        lines = (merged + result.stderr).splitlines(keepends=True)
        if echo is not None:
            echo.write("".join(lines))
        if log is not None:
            log.write_text("".join(lines), encoding="utf-8", newline="\n")
        kept = lines[-tail_lines:] if tail_lines is not None else lines
        return ProcessResult(result.returncode, "".join(kept), "")

    def _play(self, command: Sequence[str], env: Mapping[str, str], input_text: str | None) -> ProcessResult:
        arguments = [str(argument) for argument in command]
        self.calls.append(arguments)
        self.environments.append((" ".join(arguments[:3]), dict(env)))
        program = PurePosixPath(arguments[0].replace("\\", "/")).name
        if arguments[0] == sys.executable and len(arguments) > 1:
            name = PurePosixPath(arguments[1]).name
            self.events.append(f"script {name} {' '.join(arguments[2:])}".rstrip())
            self.script_environments[name] = dict(env)
            if name == "Package.py":
                self.runtimes_at_package.append((self.root / RUNTIMES_DIRECTORY).exists())
            if name == "CheckFiles.py" and arguments[2:] == ["pending", "--json"]:
                document = {"FormatVersion": 1, "Markers": self.pending_markers, "Type": PENDING_MARKERS_TYPE}
                return ProcessResult(0, OnyxJSON.dumps(document), "")
            code, output = self.scripts.get(name, (2, f"{name}: not played by the fake\n"))
            return ProcessResult(code, output, "")
        if program in self.versions_json:
            self.events.append(f"{program} --version --json")
            return ProcessResult(0, OnyxJSON.dumps_compact(self.versions_json[program]) + "\n", "")
        if arguments[1:] == ["--version"]:
            text = self.versions.get(program)
            return ProcessResult(0, text + "\n", "") if text is not None else ProcessResult(127, "", "not found")
        if program in ("gcc", "clang"):
            return self._compiler(input_text or "")
        if program == "cmake":
            return self._cmake(arguments[1:])
        if program == "ctest":
            return self._ctest(arguments[1:])
        return ProcessResult(127, "", f"{program}: not played by the fake")

    def _compiler(self, source: str) -> ProcessResult:
        errors = [
            f'<stdin>:1:2: error: #error "{_MISSING_HEADER_MARKER}{header}"'
            for header, _ in GLFW_X11_HEADERS
            if header in self.missing_headers and f"<{header}>" in source
        ]
        return ProcessResult(1 if errors else 0, "", "\n".join(errors))

    def _environment(self, preset: Preset, test: _FakeTest) -> list[str] | None:
        if not test.has_environment:
            return None
        if test.environment is not None:
            return test.environment
        label = self.labels.get(test.label) or self.labels.get("unit")
        assert label is not None
        return _fixture_environment(preset.test_output, label, preset.cache_variables.get("OX_SANITIZE", ""))

    def _cmake(self, arguments: list[str]) -> ProcessResult:
        if arguments[:1] == ["--preset"]:
            preset = self.presets.get(arguments[1])
            fresh = not (preset.binary_directory / "CMakeCache.txt").exists()
            self.events.append(f"configure {preset.name}" + (" fresh" if fresh else ""))
            fake = self.preset(preset.name)
            if fake.configure_exit:
                return ProcessResult(fake.configure_exit, fake.configure_output, "CMake Error: configure failed")
            binary = preset.binary_directory
            (binary / "TestOutput" / "Tmp").mkdir(parents=True, exist_ok=True)
            sanitize = preset.cache_variables.get("OX_SANITIZE", "")
            cache = f"# Fixture cache\nOX_SANITIZE:STRING={sanitize}\n"
            (binary / "CMakeCache.txt").write_text(cache, encoding="utf-8")
            (binary / "build.ninja").write_text("# Fixture\n", encoding="utf-8")
            files: dict[tuple[str, str], list[str]] = {}
            for test in fake.tests:
                label = self.labels.get(test.label)
                if test.target is not None and label is not None:
                    files[(test.target, test.label)] = _fixture_environment(preset.test_output, label, sanitize)
            files.update(fake.property_overrides)
            for (target, label_name), entries in files.items():
                path = binary / "Tests" / f"{target}-{label_name}-Properties.cmake"
                path.parent.mkdir(parents=True, exist_ok=True)
                body = "".join(f"\t[==[{entry}]==]\n" for entry in entries)
                path.write_text(
                    f"{_PROPERTIES_HEADER} (Arch D82, Design/Testing.md §2.2-§2.3); do not edit.\n"
                    f"{_PROPERTIES_SET}\n{body})\n"
                    f'if(NOT "${{{target}_{label_name}_TESTS}}" STREQUAL "")\n'
                    f"\tset_tests_properties(${{{target}_{label_name}_TESTS}}\n"
                    '\t\tPROPERTIES ENVIRONMENT_MODIFICATION "${OX_TEST_ENVIRONMENT_MODIFICATION}")\nendif()\n',
                    encoding="utf-8",
                )
            return ProcessResult(0, fake.configure_output, "")
        if arguments[:2] == ["--build", "--preset"]:
            preset = self.presets.get(arguments[2])
            self.events.append(f"build {preset.name}")
            fake = self.preset(preset.name)
            if fake.build_exit:
                return ProcessResult(fake.build_exit, fake.build_output, "ninja: build stopped: subcommand failed.")
            generated = preset.binary_directory / "Generated"
            generated.mkdir(parents=True, exist_ok=True)
            (generated / "BuildInfo.inc").write_text(f'#define OX_BUILD_INFO_BUILD_ID "{self.build_id}"\n',
                                                     encoding="utf-8")
            return ProcessResult(0, fake.build_output, "")
        return ProcessResult(2, "", f"cmake {' '.join(arguments)}: not played by the fake")

    def _ctest(self, arguments: list[str]) -> ProcessResult:
        preset = self.presets.get(arguments[1])
        fake = self.preset(preset.name)
        if "--show-only=json-v1" in arguments:
            tests: list[dict[str, Any]] = []
            for test in fake.tests:
                properties: list[dict[str, Any]] = []
                environment = self._environment(preset, test)
                if environment is not None:
                    properties.append({"name": "ENVIRONMENT_MODIFICATION", "value": environment})
                if test.label:
                    properties.append({"name": "LABELS", "value": test.label.split(";")})
                if test.target is not None:
                    command = [str(preset.binary_directory / "bin" / test.target), f"--test-case={test.name}"]
                else:
                    command = [sys.executable, str(self.root / "Scripts" / "Fixture.py")]
                tests.append({"command": command, "name": test.name, "properties": properties})
            document = {"kind": "ctestInfo", "tests": tests, "version": {"major": 1, "minor": 0}}
            return ProcessResult(0, OnyxJSON.dumps(document), "")
        options: dict[str, str] = {}
        index = 2
        while index < len(arguments):
            if arguments[index] in ("--output-junit", "-L", "-R", "-E", "-FA", "-j", "--repeat"):
                options[arguments[index]] = arguments[index + 1]
                index += 2
            else:
                options[arguments[index]] = ""
                index += 1
        labels = re.compile(options["-L"]) if "-L" in options else None
        selected = [
            test
            for test in fake.tests
            if (labels is None or labels.search(test.label))
            and ("-R" not in options or re.search(options["-R"], test.name))
            and ("-E" not in options or not re.search(options["-E"], test.name))
        ]
        selection = options["-L"] if labels is not None else f"-R {options.get('-R', '')}"
        self.events.append(f"ctest {preset.name} {selection}" + (f" -E {options['-E']}" if "-E" in options else ""))
        for test in selected:
            for name, text in test.warning_files.items():
                warning = preset.test_output / WARNINGS_DIRECTORY / name
                warning.parent.mkdir(parents=True, exist_ok=True)
                warning.write_text(text, encoding="utf-8")
        lines = ['<?xml version="1.0" encoding="UTF-8"?>', f'<testsuite name="(empty)" tests="{len(selected)}">']
        for test in selected:
            status, child, message = _JUNIT_STATUS[test.status]
            lines.append(f"\t<testcase name={quoteattr(test.name)} classname={quoteattr(test.name)} "
                         f'time="{test.seconds}" status="{status}">')
            if child is not None:
                lines.append(f"\t\t<{child} message={quoteattr(message)}/>")
            lines.append(f"\t\t<system-out>{xml_escape(test.output)}</system-out>")
            lines.append("\t</testcase>")
        lines.append("</testsuite>")
        junit = fake.junit_text if fake.junit_text is not None else "\n".join(lines) + "\n"
        Path(options["--output-junit"]).write_text(junit, encoding="utf-8")
        failed = not selected or any(test.status in ("Failed", "Timeout", "NotRun") for test in selected)
        return ProcessResult(8 if failed else 0, "", "")


@dataclass
class _FakeGit:
    """GitFacts without a repository: trees holds the successive working-tree hashes (the last one repeats); merged
    is main's Work-Package: trailers and head_merged HEAD's (None: the same as main's); head_files holds the files of
    HEAD's tree that a case reads."""

    records: Path
    hooks: str | None = HOOKS_PATH
    merged: frozenset[str] = frozenset({"1.gate", "2.0"})
    current: str | None = None
    trees: list[str] = field(default_factory=lambda: ["a" * 40])
    scenarios: list[str] = field(default_factory=list)
    head_merged: frozenset[str] | None = None
    head: str | None = "c" * 40
    head_tree_hash: str = "a" * 40
    trailers: dict[str, list[str]] = field(default_factory=lambda: {"Phase": ["2"], "Work-Package": ["2.4"]})
    head_files: dict[str, str] = field(default_factory=dict)
    tags: frozenset[int] = frozenset({1})
    remotes: dict[str, str] = field(default_factory=lambda: {"origin": "https://github.com/onyx-fixture/onyx.git"})

    def hooks_path(self) -> str | None:
        return self.hooks

    def merged_work_packages(self, ref: str = "main") -> frozenset[str]:
        if ref == "HEAD" and self.head_merged is not None:
            return self.head_merged
        if ref not in ("main", "HEAD"):
            raise _CaseFailure(f"the fake git knows no ref '{ref}'")
        return self.merged

    def current_work_package(self) -> str | None:
        return self.current

    def working_tree_hash(self) -> str:
        return self.trees.pop(0) if len(self.trees) > 1 else self.trees[0]

    def store_gate_record(self, document: Mapping[str, Any]) -> Path:
        return OnyxGit.store_gate_record(self.records, document)

    def list_files(self, directory: str) -> list[str]:
        return sorted(path for path in self.scenarios if path.startswith(directory + "/"))

    def find_gate_record(self, tree_hash: str, gate: str, failed: bool = False) -> Path | None:
        path = self.records / f"{tree_hash}-{gate}{OnyxGit.FAILED_RECORD_SUFFIX if failed else '.json'}"
        return path if path.is_file() else None

    def head_commit(self) -> str | None:
        return self.head

    def head_tree(self) -> str:
        return self.head_tree_hash

    def head_trailers(self) -> dict[str, list[str]]:
        return {key: list(values) for key, values in self.trailers.items()}

    def head_file(self, path: str) -> str | None:
        return self.head_files.get(path)

    def phase_tags(self) -> frozenset[int]:
        return self.tags

    def remote_url(self, remote: str) -> str | None:
        return self.remotes.get(remote)


class _Fixture:
    """The scratch directory of one self-test run; every case makes its own subdirectories."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self._count = 0

    def directory(self, name: str) -> Path:
        self._count += 1
        path = self.scratch / f"{self._count:02d}-{name}"
        path.mkdir(parents=True)
        return path

    def repository(self, name: str = "Repository") -> Path:
        """A fixture tree: this repository's CMakePresets.json and TestLabels.json, Testing.md §10.4's ToolVersions
        and placeholders of the scripts that the fake plays."""
        root = self.directory(name)
        shutil.copyfile(REPOSITORY_ROOT / PRESETS_PATH, root / PRESETS_PATH)
        (root / "Scripts").mkdir()
        shutil.copyfile(REPOSITORY_ROOT / TEST_LABELS_PATH, root / TEST_LABELS_PATH)
        OnyxJSON.write_file(root / TOOL_VERSIONS_PATH, _FIXTURE_TOOL_VERSIONS)
        for script in (CHECK_FILES_SCRIPT, PRECOMMIT_SCRIPT, PACKAGE_SCRIPT, PLAYER_SYMBOLS_SCRIPT):
            path = root / script
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("# Fixture: the self-test's fake process runner plays this script.\n", encoding="utf-8")
        return root

    def git(self, root: Path, **values: Any) -> _FakeGit:
        return _FakeGit(records=root / "GitCommon" / "onyx" / "gates", **values)


class _NoNetwork:
    """The urllib opener of every case that expects no request: any request fails the case."""

    def open(self, fullurl: Any, data: Any = None, timeout: float | None = None) -> Any:
        url = fullurl.full_url if isinstance(fullurl, urllib.request.Request) else str(fullurl)
        raise _CaseFailure(f"unexpected network request: {url}")


def _context(root: Path, world: _FakeWorld, git: GitFacts, environ: Mapping[str, str] | None = None,
             opener: URLOpener | None = None, clock: _FakeClock | None = None) -> Context:
    ticks = itertools.count()

    def refuse_sleep(seconds: float) -> None:
        raise _CaseFailure(f"unexpected sleep of {seconds} s")

    return Context(
        root=root,
        out=io.StringIO(),
        err=io.StringIO(),
        processes=world,
        git=git,
        environ=dict(environ) if environ is not None else {"PATH": "/fake/bin"},
        python=sys.executable,
        host_system="Linux",
        cpu_count=4,
        clock=clock if clock is not None else lambda: float(next(ticks)),
        sleep=clock.sleep if clock is not None else refuse_sleep,
        opener=opener if opener is not None else _NoNetwork(),
    )


@dataclass
class _Run:
    code: int
    out: str
    err: str
    context: Context

    def summary(self, preset: str = DEFAULT_PRESET, directory: str = "") -> dict[str, Any]:
        path = self.context.root / "build" / preset / "TestOutput" / directory / "Summary.json"
        _expect(path.is_file(), f"{self.context.path_text(path)} was not written; output:\n{self.out}{self.err}")
        value = OnyxJSON.read_file(path)
        assert isinstance(value, dict)
        return value

    def record(self, gate: str, tree: str = "a" * 40) -> dict[str, Any]:
        """The GateRecord of the newest run of gate on tree: its .failed.json when that run failed, else the passed
        one."""
        path = self.context.git.find_gate_record(tree, gate, failed=True) or self.context.git.find_gate_record(tree,
                                                                                                             gate)
        _expect(path is not None, f"no GateRecord of tree {tree} and gate {gate}; output:\n{self.out}{self.err}")
        assert path is not None
        value = OnyxJSON.read_file(path)
        assert isinstance(value, dict)
        return value


def _run(
    root: Path,
    world: _FakeWorld,
    git: GitFacts,
    *arguments: str,
    environ: Mapping[str, str] | None = None,
    opener: URLOpener | None = None,
    clock: _FakeClock | None = None,
) -> _Run:
    context = _context(root, world, git, environ, opener, clock)
    stderr = io.StringIO()
    with contextlib.redirect_stderr(stderr):
        try:
            code = main(list(arguments), context)
        except SystemExit as exit_request:
            code = int(exit_request.code or 0)
    assert isinstance(context.out, io.StringIO) and isinstance(context.err, io.StringIO)
    return _Run(code, context.out.getvalue(), context.err.getvalue() + stderr.getvalue(), context)


def _expect_code(run: _Run, code: int, what: str) -> None:
    if run.code != code:
        raise _CaseFailure(f"{what}: exit {run.code}, expected {code}; output:\n{run.out[-4000:]}\n{run.err[-2000:]}")


def _populate_gate(world: _FakeWorld, gate: str) -> None:
    """One passing test per label of every CTest step of gate, in each step's preset."""
    plan = plan_gate(gate, world.labels, world.presets, None, 4)
    for step in plan.steps:
        if step.kind != "ctest" or step.preset is None:
            continue
        for label in step.labels:
            name = f"{label.capitalize()}: passes in {step.preset.name}"
            if not any(test.name == name for test in world.preset(step.preset.name).tests):
                world.add(step.preset.name, _FakeTest(name, label, target=_FIXTURE_TARGETS.get(label)))


def _step_document(summary: Mapping[str, Any], index: int) -> dict[str, Any]:
    steps = summary["Steps"]
    _expect(index < len(steps), f"the summary has {len(steps)} steps, not {index + 1}")
    step = steps[index]
    assert isinstance(step, dict)
    return step


def _check_messages(document: Mapping[str, Any], name: str) -> tuple[str, str]:
    for check in document["Checks"]:
        if check["Name"] == name:
            return check["Result"], "\n".join(check["Messages"])
    raise _CaseFailure(f"no check '{name}' in {[check['Name'] for check in document['Checks']]}")


# Cases ----------------------------------------------------------------------------------------------------------------


def _case_test_labels(fixture: _Fixture) -> None:
    labels = read_test_labels(REPOSITORY_ROOT)
    _expect_equal(
        {label.name: label.first_test_work_package for label in labels.labels},
        {"lint": "2.3", "vendor": "2.1", "unit": "2.2", "fuzz": "2.2", "editor": "4.1", "scenario": "4.6",
         "coverage": "4.6", "gpu": "5.2", "golden": "5.4", "feature": "5.6", "perf": "7.4", "export": "10.2",
         "packaging": "10.3"},
        "first-test work packages (Testing.md §2.1)",
    )
    _expect_equal(
        labels.default_names,
        ("unit", "editor", "gpu", "golden", "scenario", "feature", "export", "coverage", "lint", "vendor"),
        "default labels",
    )
    cmake = (REPOSITORY_ROOT / "cmake" / "OnyxTesting.cmake").read_text(encoding="utf-8")

    def cmake_list(variable: str) -> list[str]:
        match = re.search(rf"^set\({variable} ([^)]*)\)$", cmake, re.MULTILINE)
        _expect(match is not None, f"cmake/OnyxTesting.cmake sets no {variable}")
        assert match is not None
        return match.group(1).split()

    _expect_equal(list(labels.names), cmake_list("OX_TEST_LABELS"), "labels and their order (OX_TEST_LABELS)")
    _expect_equal(
        sorted(label.name for label in labels.labels if label.creates_device),
        sorted(cmake_list("OX_TEST_DEVICE_LABELS")),
        "device-creating labels (OX_TEST_DEVICE_LABELS)",
    )
    text = (REPOSITORY_ROOT / TEST_LABELS_PATH).read_text(encoding="utf-8")
    _expect_equal(text, OnyxJSON.dumps(OnyxJSON.loads(text)), "Scripts/TestLabels.json in the canonical layout")


def _case_document_readers(fixture: _Fixture) -> None:
    good = OnyxJSON.loads((REPOSITORY_ROOT / TEST_LABELS_PATH).read_bytes())

    def labels_error(mutate: Callable[[Any], None], fragment: str) -> None:
        document = copy.deepcopy(good)
        mutate(document)
        _expect_raises(lambda: parse_test_labels(document, "TestLabels.json"), DataError, fragment)

    labels_error(lambda document: document["Labels"][0].update({"Defualt": True}), "did you mean 'Default'")
    labels_error(lambda document: document["Labels"][0].update({"FirstTestWorkPackage": "2.x"}), "not a work package")
    labels_error(lambda document: document["Labels"].append(dict(document["Labels"][0])), "appears twice")
    labels_error(lambda document: document.update({"FormatVersion": 2}), "VersionTooNew")
    labels_error(lambda document: document.update({"Type": "Labels"}), "not 'TestLabels'")
    labels_error(lambda document: document["Labels"][1].pop("CreatesDevice"), "needs 'CreatesDevice'")

    tools = parse_tool_versions(copy.deepcopy(_FIXTURE_TOOL_VERSIONS), "ToolVersions.json")
    _expect_equal(tools.requirement("ClangFormat", "Major").major, 23, "Tools.ClangFormat.Major")
    _expect_equal(tools.requirement("CMake", "Minimum").minimum, "3.28", "Tools.CMake.Minimum")
    _expect_equal(tools.not_verified[0].decision, "2026-12-02 — Phase 1 gate", "the standing NotVerified entry")
    _expect_raises(lambda: tools.requirement("Ninja", "Major"), DataError, "/Tools/Ninja needs 'Major'")

    def tools_error(mutate: Callable[[Any], None], fragment: str) -> None:
        document = copy.deepcopy(_FIXTURE_TOOL_VERSIONS)
        mutate(document)
        _expect_raises(lambda: parse_tool_versions(document, "ToolVersions.json"), DataError, fragment)

    tools_error(lambda document: document["Tools"]["CMake"].update({"Major": 3}), "exactly one of Major")
    tools_error(lambda document: document["NotVerified"][0].pop("Reason"), "needs 'Reason'")
    tools_error(lambda document: document["Tools"].update({"cmake": {"Minimum": "3.28"}}), "not PascalCase")
    tools_error(lambda document: document.update({"Extra": 1}), "has no field 'Extra'")
    tools_error(lambda document: document["Tools"]["Ninja"].update({"Minimum": "one"}), "is not a version")
    grant = copy.deepcopy(_FIXTURE_TOOL_VERSIONS)
    grant["AgentRunGrant"] = {"Decision": "2027-01-01 — Phase 4 gate", "MaxBudgetUSD": {"Phase4": 20}}
    _expect_equal(parse_tool_versions(grant, "ToolVersions.json").agent_run_grant,
                  AgentRunGrant("2027-01-01 — Phase 4 gate", {"Phase4": 20.0}), "AgentRunGrant")


def _case_presets(fixture: _Fixture) -> None:
    root = fixture.repository()
    presets = read_presets(root, "Linux", {})
    debug = presets.get("linux-clang-debug")
    _expect_equal(debug.binary_directory, root / "build" / "linux-clang-debug", "binaryDir through inherits")
    _expect_equal((debug.c_compiler, debug.is_clang), ("clang", True), "the Clang preset's compiler")
    gcc = presets.get("linux-gcc-debug")
    _expect_equal((gcc.c_compiler, gcc.is_clang), ("gcc", False), "the GCC preset's compiler")
    _expect_equal(presets.get("linux-clang-asan").cache_variables.get("OX_SANITIZE"), ADDRESS_SANITIZER, "OX_SANITIZE")
    _expect(not presets.get("windows-msvc-debug").available, "a Windows preset is not available on Linux")
    _expect(read_presets(root, "Windows", {}).get("windows-msvc-debug").available, "the Windows preset on Windows")
    _expect_raises(lambda: presets.get("linux-nope"), UsageError, "unknown preset 'linux-nope'")
    run = _run(root, _FakeWorld(root), fixture.git(root), "--preset", "windows-msvc-debug")
    _expect_code(run, EXIT_USAGE, "a preset that is not available on this host")
    _expect_in("not available on Linux", run.err, "message")


def _case_gate_composition(fixture: _Fixture) -> None:
    root = fixture.repository()
    labels = read_test_labels(root)
    presets = read_presets(root, "Linux", {})
    default = labels.default_names
    wp = [("ctest", "linux-clang-debug", default, None), ("ctest", "linux-gcc-debug", ("unit",), None)]
    phase = wp + [
        ("ctest", "linux-gcc-release", default, None),
        ("ctest", "linux-clang-asan", ("unit", "editor"), True),
        ("ctest", "linux-clang-asan", ("gpu", "scenario", "feature"), False),
        ("ctest", "linux-clang-tsan", ("unit", "editor"), None),
    ]
    release = phase + [
        ("dist", "linux-gcc-dist", (), None),
        ("package", None, (), None),
        ("ctest", "linux-gcc-release", ("packaging", "perf"), None),
        ("ctest", "linux-clang-fuzz", ("fuzz",), None),
    ]
    for gate, expected in (("wp", wp), ("phase", phase), ("release", release)):
        plan = plan_gate(gate, labels, presets, None, 4)
        actual = [(step.kind, step.preset.name if step.preset else None, step.labels, step.leak_sanitizer)
                  for step in plan.steps]
        _expect_equal(actual, expected, f"--gate {gate} (Arch §16.6)")
        _expect_equal(
            [step.directory_name for step in plan.steps],
            [f"Gate-{gate}-{number}" if step.preset else None for number, step in enumerate(plan.steps, start=1)],
            f"--gate {gate} step directories",
        )
        _expect(plan.ci and plan.build and plan.repeat_until_fail is None, f"--gate {gate} implies --ci and builds")
    _expect_equal(FRESH_BUILD_PRESETS["phase"], ("linux-clang-asan", "linux-clang-tsan"), "fresh sanitizer builds")


def _label(world: _FakeWorld, name: str) -> LabelInfo:
    label = world.labels.get(name)
    _expect(label is not None, f"Scripts/TestLabels.json has no label {name}")
    assert label is not None
    return label


def _case_asan_option_sets(fixture: _Fixture) -> None:
    def phase_world(name: str) -> tuple[Path, _FakeWorld, Path]:
        root = fixture.repository(name)
        world = _FakeWorld(root)
        _populate_gate(world, "phase")
        return root, world, world.presets.get("linux-clang-asan").test_output

    root, world, output = phase_world("Passing")
    run = _run(root, world, fixture.git(root), "--gate", "phase")
    _expect_code(run, EXIT_PASSED, "a phase gate whose ASan steps carry the two option sets")

    # The unit tests of the ASan build without LeakSanitizer fail by label and by step, even when their property file
    # assigns the same list (as an OnyxTesting.cmake that wrote detect_leaks=0 for unit would).
    root, world, output = phase_world("UnitWithoutLeaks")
    unit = [entry.replace("detect_leaks=1", "detect_leaks=0")
            for entry in _fixture_environment(output, _label(world, "unit"), ADDRESS_SANITIZER)]
    world.preset("linux-clang-asan").property_overrides[("OnyxUnitTests", "unit")] = unit
    for test in world.preset("linux-clang-asan").tests:
        if test.label == "unit":
            test.environment = unit
    run = _run(root, world, fixture.git(root), "--gate", "phase", "--keep-going")
    _expect_code(run, EXIT_FAILED, "unit tests of the ASan build without LeakSanitizer")
    summary = run.summary("linux-clang-asan", "Gate-phase-4")
    result, messages = _check_messages(_step_document(summary, 3), "Environment")
    _expect_equal(result, "Failed", "the environment pre-check of the ASan unit step")
    _expect_in("LeakSanitizer is on", messages, "the label rule of Arch D61")
    _expect_in("this gate step runs with LeakSanitizer", messages, "the step's option set")

    # A device-creating label with LeakSanitizer on fails too, while reordered options are equal as values.
    root, world, output = phase_world("GpuWithLeaks")
    gpu = _fixture_environment(output, _label(world, "gpu"), ADDRESS_SANITIZER)
    editor = _fixture_environment(output, _label(world, "editor"), ADDRESS_SANITIZER)
    reordered = ("ASAN_OPTIONS=set:strict_init_order=1:halt_on_error=1:check_initialization_order=1:"
                 "detect_stack_use_after_return=1:detect_leaks=1")
    for test in world.preset("linux-clang-asan").tests:
        if test.label == "gpu":
            test.environment = [entry.replace("detect_leaks=0", "detect_leaks=1") for entry in gpu]
        if test.label == "editor":
            test.environment = [reordered if entry.startswith("ASAN_OPTIONS=") else entry for entry in reversed(editor)]
    run = _run(root, world, fixture.git(root), "--gate", "phase", "--keep-going")
    _expect_code(run, EXIT_FAILED, "a gpu test of the ASan build with LeakSanitizer")
    summary = run.summary("linux-clang-asan", "Gate-phase-5")
    result, messages = _check_messages(_step_document(summary, 4), "Environment")
    _expect_in("LeakSanitizer is off for device-creating label", messages, "the label rule for gpu")
    _expect_in("this gate step runs without LeakSanitizer", messages, "the gpu step's option set")
    _expect("Editor: passes" not in messages, f"reordered ASan options must compare equal: {messages}")


def _case_usage(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    git = fixture.git(root)
    for arguments, fragment in (
        (("--gate", "wp", "--preset", "linux-clang-debug"), "--gate takes no --preset"),
        (("--gate", "wp", "--labels", "unit"), "--gate takes no --labels"),
        (("--gate", "wp", "--tests", "X"), "--gate takes no --tests"),
        (("--gate", "wp", "--no-build"), "--gate takes no --no-build"),
        (("--gate", "phase", "--repeat-until-fail", "3"), "--gate takes no --repeat-until-fail"),
        (("--keep-going",), "--keep-going needs --gate"),
        (("--labels", "unti"), "unknown label 'unti'; did you mean 'unit'?"),
        (("--labels", "unit,,lint"), "has an empty label"),
        (("--preset", "linux-nope"), "unknown preset 'linux-nope'"),
        (("--gate", "wp", "--self-test"), "exclude each other"),
        (("--fetch-ci", "--preset", "linux-clang-debug"), "--fetch-ci takes no --preset"),
        (("--gate", "nightly"), "invalid choice"),
        (("--jobs", "0"), "not a positive integer"),
    ):
        run = _run(root, world, git, *arguments)
        _expect_code(run, EXIT_USAGE, " ".join(arguments))
        _expect_in(fragment, run.err, " ".join(arguments))
    for arguments in (("--ci", "--labels", "lint"), ("--gate", "wp")):
        run = _run(root, world, git, *arguments, environ={"PATH": "/fake/bin", "ONYX_UPDATE_GOLDENS": "1"})
        _expect_code(run, EXIT_USAGE, f"ONYX_UPDATE_GOLDENS with {' '.join(arguments)}")
        _expect_in("ONYX_UPDATE_GOLDENS is set", run.err, "message")
    _expect_equal(world.calls, [], "no process runs after a usage error")


def _case_ctest_invocation(fixture: _Fixture) -> None:
    root = fixture.repository()
    presets = read_presets(root, "Linux", {})
    preset = presets.get("linux-clang-asan")
    junit = preset.test_output / "Gate-phase-4" / "JUnit.xml"
    gate = plan_gate("phase", read_test_labels(root), presets, None, 6)
    _expect_equal(
        ctest_command("ctest", gate, gate.steps[3], junit),
        ["ctest", "--preset", "linux-clang-asan", "--output-junit", str(junit), "--output-on-failure",
         "--no-tests=error", "-L", "^(unit|editor)$", "-FA", "^Coverage$", "-j", "6", "--schedule-random"],
        "the gate's CTest call without coverage (Testing.md §10.1)",
    )
    run_plan = plan_run(presets.get("linux-clang-debug"), ("unit", "coverage", "lint"), "^Unit: ", False, True, 2, 5, 8)
    junit = presets.get("linux-clang-debug").test_output / "JUnit.xml"
    _expect_equal(
        ctest_command("ctest", run_plan, run_plan.steps[0], junit),
        ["ctest", "--preset", "linux-clang-debug", "--output-junit", str(junit), "--output-on-failure",
         "--no-tests=error", "-L", "^(unit|coverage|lint)$", "-R", "^Unit: ", "-j", "2", "--repeat", "until-fail:5"],
        "the run form's CTest call with coverage, --tests, --jobs and --repeat-until-fail",
    )
    world = _FakeWorld(root)
    world.add("linux-clang-debug", _FakeTest("Lint: passes", "lint"))
    run = _run(root, world, fixture.git(root), "--labels", "lint", "--ci", "--jobs", "3")
    _expect_code(run, EXIT_PASSED, "a run form with --ci")
    ctest_calls = [call for call in world.calls if PurePosixPath(call[0]).name == "ctest" and "--output-junit" in call]
    _expect_equal(len(ctest_calls), 1, "one CTest run")
    _expect_equal(ctest_calls[0][1:3], ["--preset", "linux-clang-debug"], "the preset")
    _expect_equal(ctest_calls[0][7:], ["-L", "^(lint)$", "-FA", "^Coverage$", "-j", "3", "--schedule-random"],
                  "the CTest options of the run")
    build_calls = [call for call in world.calls if call[1:3] == ["--build", "--preset"]]
    _expect_equal(build_calls[0][3:], ["linux-clang-debug", "-j", "3"], "--jobs reaches the build")


def _case_tool_checks(fixture: _Fixture) -> None:
    root = fixture.repository()
    git = fixture.git(root)

    def world_with(**changes: Any) -> _FakeWorld:
        world = _FakeWorld(root)
        world.add("linux-clang-debug", _FakeTest("Lint: passes", "lint"), _FakeTest("Unit: passes", "unit"))
        world.add("linux-gcc-debug", _FakeTest("Lint: passes", "lint"))
        for key, value in changes.items():
            setattr(world, key, value)
        return world

    world = world_with()
    world.versions = dict(world.versions, cmake="cmake version 3.20.1")
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_ENVIRONMENT, "CMake below its minimum")
    _expect_in("cmake 3.28 or newer is required, found 3.20.1", run.err, "message")

    # git: the commit gate's minimum (patch-ids need --attr-source), Tools.Git.Minimum as for OnyxGit.py.
    world = world_with()
    world.versions = dict(world.versions, git="git version 2.40.1")
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_ENVIRONMENT, "git below its minimum")
    _expect_in("git 2.41 or newer is required, found 2.40.1 (Scripts/ToolVersions.json Tools.Git.Minimum)", run.err,
               "message")
    world = world_with()
    world.programs = world.programs - {"git"}
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_ENVIRONMENT, "git missing")
    _expect_in("git 2.41 or newer is required, but git is not on PATH", run.err, "message")

    world = world_with()
    world.programs = world.programs | {"clang-format-23"}
    world.versions = dict(world.versions, **{"clang-format": "clang-format version 18.1.3"})
    run = _run(root, world, git, "--labels", "lint")
    _expect_code(run, EXIT_PASSED, "clang-format-23 found before an older clang-format")
    _expect(["/fake/bin/clang-format-23", "--version"] in world.calls, "clang-format-23 looked up first")

    world = world_with()
    world.versions = dict(world.versions, **{"clang-format": "Ubuntu clang-format version 18.1.3 (1ubuntu1)"})
    run = _run(root, world, git, "--labels", "lint")
    _expect_code(run, EXIT_ENVIRONMENT, "clang-format of another major")
    _expect_in("clang-format 23 required, found 18; install it from apt.llvm.org", run.err, "the §10.4 message")

    world = world_with()
    world.programs = world.programs - {"clang-tidy"}
    run = _run(root, world, git, "--labels", "lint")
    _expect_code(run, EXIT_ENVIRONMENT, "clang-tidy missing for lint in a Clang preset")
    _expect_in("clang-tidy 23 required, not found", run.err, "message")
    run = _run(root, world, git, "--preset", "linux-gcc-debug", "--labels", "lint")
    _expect_code(run, EXIT_PASSED, "clang-tidy is not needed in a GCC preset")
    world = world_with()
    world.programs = world.programs - {"clang-format", "clang-tidy"}
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_PASSED, "clang-format and clang-tidy are not needed without lint")

    world = world_with(missing_headers={"X11/extensions/Xrandr.h", "X11/extensions/shape.h"})
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_ENVIRONMENT, "missing GLFW X11 headers")
    _expect_in("<X11/extensions/Xrandr.h> that GLFW needs is missing (clang cannot find it): install libxrandr-dev",
               run.err, "the Xrandr message")
    _expect_in("<X11/extensions/shape.h>", run.err, "every missing header is named")
    world = world_with()
    world.programs = world.programs - {"ninja"}
    run = _run(root, world, git, "--labels", "unit")
    _expect_code(run, EXIT_ENVIRONMENT, "Ninja missing")
    _expect_in("ninja 1.11 or newer is required, but ninja is not on PATH", run.err, "message")


def _case_hooks_path(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    run = _run(root, world, fixture.git(root, hooks=None), "--gate", "wp")
    _expect_code(run, EXIT_ENVIRONMENT, "a gate without core.hooksPath")
    _expect_in("core.hooksPath is not set, not .githooks", run.err, "message")
    run = _run(root, world, fixture.git(root, hooks="hooks"), "--gate", "wp")
    _expect_code(run, EXIT_ENVIRONMENT, "a gate with another core.hooksPath")
    _expect_equal([call for call in world.calls if PurePosixPath(call[0]).name == "cmake" and "--version" not in call],
                  [], "a refused gate configures nothing")

    # The real check through git: a temporary repository without, then with core.hooksPath.
    with _isolated_git(fixture) as home:
        del home
        repository = fixture.repository("GitRepository")
        _init_repository(repository, "2.0")
        world = _FakeWorld(repository)
        _populate_gate(world, "wp")
        run = _run(repository, world, OnyxGitFacts(repository), "--gate", "wp")
        _expect_code(run, EXIT_ENVIRONMENT, "a real repository without core.hooksPath")
        _git(repository, "config", "core.hooksPath", HOOKS_PATH)
        run = _run(repository, world, OnyxGitFacts(repository), "--gate", "wp")
        _expect_code(run, EXIT_PASSED, "a real repository with core.hooksPath .githooks")


def _case_junit_summary(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    test_output = world.presets.get(DEFAULT_PRESET).test_output
    artifact = test_output / "Golden" / "Thing.actual.png"
    long_output = "\n".join(f"line {number}" for number in range(1, 61)) + f"\nwrote {artifact.as_posix()}\n"
    world.add(
        DEFAULT_PRESET,
        _FakeTest("Unit: passes", "unit", target="OnyxUnitTests", seconds=1.5),
        _FakeTest("Unit: fails", "unit", target="OnyxUnitTests", status="Failed", seconds=0.5, output=long_output),
        _FakeTest("Editor: times out", "editor", target="OnyxEditorTests", status="Timeout", seconds=120.0),
        _FakeTest("Editor: needs a failed fixture", "editor", target="OnyxEditorTests", status="NotRun", seconds=0.0),
    )
    artifact.parent.mkdir(parents=True, exist_ok=True)
    artifact.write_bytes(b"\x89PNG fixture")
    run = _run(root, world, fixture.git(root), "--labels", "unit,editor")
    _expect_code(run, EXIT_FAILED, "a run with a failure, a timeout and a not-run test")
    summary = run.summary()
    _expect_equal((summary["Type"], summary["FormatVersion"], summary["Gate"], summary["Result"], summary["ExitCode"]),
                  (SUMMARY_TYPE, 1, None, "Failed", 1), "the summary header")
    step = _step_document(summary, 0)
    _expect_equal(step["Counts"], {"Failed": 2, "NotRun": 1, "Passed": 1, "Skipped": 0}, "Counts")
    _expect_equal(step["JUnit"], "build/linux-clang-debug/TestOutput/JUnit.xml", "the JUnit path")
    _expect_equal(step["LabelSeconds"], {"editor": 120.0, "unit": 2.0}, "LabelSeconds")
    _expect_equal([(failure["Name"], failure["Label"], failure["Reason"]) for failure in step["Failures"]],
                  [("Unit: fails", "unit", "Failed"), ("Editor: times out", "editor", "Timeout"),
                   ("Editor: needs a failed fixture", "editor", "NotRun")], "Failures")
    tail = step["Failures"][0]["OutputTail"].split("\n")
    _expect_equal(len(tail), OUTPUT_TAIL_LINES, "OutputTail keeps the last 40 lines")
    _expect_equal((tail[0], tail[-1]), ("line 22", f"wrote {artifact.as_posix()}"), "the tail's first and last line")
    _expect_equal(step["Failures"][0]["Artifacts"], ["build/linux-clang-debug/TestOutput/Golden/Thing.actual.png"],
                  "Artifacts")
    text = (test_output / "Summary.json").read_text(encoding="utf-8")
    _expect_equal(text, OnyxJSON.dumps(OnyxJSON.loads(text)), "Summary.json in the canonical layout")
    python = _version_text(tuple(sys.version_info[:3]))
    _expect_equal(summary["Tools"], {"CMake": "4.4.3", "Ninja": "1.13.2", "Python": python},
                  "the tools of a run without lint")


def _case_skips_under_ci(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Unit: passes", "unit"),
              _FakeTest("Unit: no lavapipe", "unit", status="Skipped", output="lavapipe missing\n"),
              _FakeTest("Unit: disabled", "unit", status="Disabled", output="Disabled"))
    run = _run(root, world, fixture.git(root), "--labels", "unit")
    _expect_code(run, EXIT_PASSED, "a skip and a disabled test without --ci")
    step = _step_document(run.summary(), 0)
    _expect_equal((step["Counts"], step["Failures"]), ({"Failed": 0, "NotRun": 1, "Passed": 1, "Skipped": 1}, []),
                  "counted, but no failure without --ci")
    run = _run(root, world, fixture.git(root), "--labels", "unit", "--ci")
    _expect_code(run, EXIT_FAILED, "a skip under --ci")
    failures = _step_document(run.summary(), 0)["Failures"]
    _expect_equal([(failure["Name"], failure["Reason"]) for failure in failures],
                  [("Unit: no lavapipe", "Skipped"), ("Unit: disabled", "NotRun")],
                  "the skipped and the disabled test fail under --ci")


def _case_test_warnings(fixture: _Fixture) -> None:
    """Testing.md §3, §10.2: the TestWarning documents that a step's test processes write into TestOutput/Warnings/
    reach Summary.json's Warnings and are removed; a stale one is cleared first; an invalid one fails the step."""
    mismatch = {"FormatVersion": 1, "Kind": "GoldenDriverMismatch",
                "Message": "Renderer/Lighting/SphereGrid: Mesa 26.2.4 → 26.3.0", "Type": TEST_WARNING_TYPE}
    root = fixture.repository("Valid")
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Unit: warns", "unit", target="OnyxUnitTests",
                                        warning_files={"4242-1.json": OnyxJSON.dumps(mismatch)}))
    directory = world.presets.get(DEFAULT_PRESET).test_output / WARNINGS_DIRECTORY
    directory.mkdir(parents=True)
    OnyxJSON.write_file(directory / "17-1.json", mismatch | {"Message": "left by an earlier run"})
    run = _run(root, world, fixture.git(root), "--labels", "unit")
    _expect_code(run, EXIT_PASSED, "a run whose test wrote a valid TestWarning")
    summary = run.summary()
    _expect_equal(summary["Warnings"], [{"Kind": mismatch["Kind"], "Message": mismatch["Message"]}],
                  "Warnings holds the step's document, not the stale one")
    result, messages = _check_messages(_step_document(summary, 0), "Test warnings")
    _expect_equal((result, messages), ("Passed", "1 TestWarning documents read into Warnings"), "the check")
    _expect(not directory.exists(), "the documents read are removed")
    _expect_in("Warning: GoldenDriverMismatch: Renderer/Lighting/SphereGrid", run.out, "the report names the warning")

    for name, files, fragment in (
        ("UnknownKind", {"99-1.json": OnyxJSON.dumps(mismatch | {"Kind": "GoldenMismatch"})}, "is none of"),
        ("NoMessage", {"99-1.json": OnyxJSON.dumps({k: v for k, v in mismatch.items() if k != "Message"})},
         "needs 'Message'"),
        ("OtherType", {"99-1.json": OnyxJSON.dumps(mismatch | {"Type": GOLDEN_RESULT_TYPE})}, "not 'TestWarning'"),
        ("ExtraKey", {"99-1.json": OnyxJSON.dumps(mismatch | {"Test": "Golden: x"})}, "has no field 'Test'"),
        ("NewerVersion", {"99-1.json": OnyxJSON.dumps(mismatch | {"FormatVersion": 2})}, "VersionTooNew"),
        ("NotJSON", {"99-1.json": "{\n"}, "99-1.json"),
        ("Unfinished", {".99-1.json.0123456789abcdef.tmp": "{"}, "an unfinished atomic write"),
    ):
        root = fixture.repository(name)
        world = _FakeWorld(root)
        world.add(DEFAULT_PRESET, _FakeTest("Unit: warns", "unit", target="OnyxUnitTests", warning_files=files))
        run = _run(root, world, fixture.git(root), "--labels", "unit")
        _expect_code(run, EXIT_FAILED, f"an invalid warning ({name})")
        summary = run.summary()
        step = _step_document(summary, 0)
        result, messages = _check_messages(step, "Test warnings")
        _expect_equal((result, step["Result"], summary["Warnings"]), ("Failed", "Failed", []), f"{name}: the step")
        path = f"build/{DEFAULT_PRESET}/TestOutput/{WARNINGS_DIRECTORY}/{next(iter(files))}"
        _expect_in(path, messages, f"{name}: the failure names the file")
        _expect_in(fragment, messages, f"{name}: the reason")
        _expect((root / path).is_file(), f"{name}: an invalid document stays for inspection")

    # A gate: each step reads its own preset's documents; every step directory's summary lists all, in step order.
    root = fixture.repository("Gate")
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    for preset, kind in (("linux-clang-debug", "GoldenNotCompared"), ("linux-gcc-debug", "ExpectationNotCompared")):
        document = {"FormatVersion": 1, "Kind": kind, "Message": f"written in {preset}", "Type": TEST_WARNING_TYPE}
        world.preset(preset).tests[0].warning_files = {"1-1.json": OnyxJSON.dumps(document)}
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_PASSED, "a wp gate whose steps wrote warnings")
    expected = [{"Kind": "GoldenNotCompared", "Message": "written in linux-clang-debug"},
                {"Kind": "ExpectationNotCompared", "Message": "written in linux-gcc-debug"}]
    for preset, number in (("linux-clang-debug", 1), ("linux-gcc-debug", 2)):
        _expect_equal(run.summary(preset, f"Gate-wp-{number}")["Warnings"], expected, f"the summary of step {number}")


# Verbatim CTest 4.4.3 output of a probe project (abridged to the tests below), so the parsers are proven on the
# real formats as well as on the fake's.
_CTEST_LISTING_SAMPLE: Final = """{
  "backtraceGraph" :
  {
    "commands" : [ "add_test" ],
    "files" : [ "/work/Probe/CMakeLists.txt" ],
    "nodes" : [ { "file" : 0 }, { "command" : 0, "file" : 0, "line" : 10, "parent" : 0 } ]
  },
  "kind" : "ctestInfo",
  "tests" :
  [
    {
      "backtrace" : 1,
      "command" : [ "/work/Probe/Build/bin/OnyxProbeTests", "--test-case=Probe: passes", "--no-intro=true",
                    "--no-version=true" ],
      "name" : "Probe: passes",
      "properties" :
      [
        { "name" : "ENVIRONMENT_MODIFICATION", "value" : [ "XDG_CACHE_HOME=set:/work/Probe/Build/TestOutput/Cache",
          "TMPDIR=set:/work/Probe/Build/TestOutput/Tmp", "PYTHONDONTWRITEBYTECODE=set:1" ] },
        { "name" : "LABELS", "value" : [ "gpu" ] },
        { "name" : "PROCESSORS", "value" : 4 },
        { "name" : "SKIP_RETURN_CODE", "value" : 77 },
        { "name" : "TIMEOUT", "value" : 300.0 },
        { "name" : "WORKING_DIRECTORY", "value" : "/work/Probe/Build/Tests" }
      ]
    },
    {
      "backtrace" : 1,
      "name" : "NotRun: missing",
      "properties" : [ { "name" : "WORKING_DIRECTORY", "value" : "/work/Probe/Build" } ]
    }
  ],
  "version" : { "major" : 1, "minor" : 0 }
}
"""
_CTEST_JUNIT_SAMPLE: Final = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="(empty)"
\ttests="8"
\tfailures="3"
\tdisabled="1"
\tskipped="3"
\thostname=""
\ttime="1"
\ttimestamp="2026-12-03T14:29:56"
\t>
\t<testcase name="Pass: one" classname="Pass: one" time="0.00359515" status="run">
\t\t<properties/>
\t\t<system-out></system-out>
\t</testcase>
\t<testcase name="Fail: one" classname="Fail: one" time="0.00303409" status="fail">
\t\t<failure message="Failed"/>
\t\t<properties/>
\t\t<system-out></system-out>
\t</testcase>
\t<testcase name="Skip: one" classname="Skip: one" time="0.000828236" status="notrun">
\t\t<skipped message="SKIP_RETURN_CODE=77"/>
\t\t<properties/>
\t\t<system-out>skipping
</system-out>
\t</testcase>
\t<testcase name="Timeout: one" classname="Timeout: one" time="1.00323" status="fail">
\t\t<failure message="Timeout"/>
\t\t<properties/>
\t\t<system-out></system-out>
\t</testcase>
\t<testcase name="NotRun: missing" classname="NotRun: missing" time="0" status="notrun">
\t\t<skipped message="Unable to find executable"/>
\t\t<properties/>
\t\t<system-out>Unable to find executable: /nonexistent/program</system-out>
\t</testcase>
\t<testcase name="Disabled: one" classname="Disabled: one" time="0" status="disabled">
\t\t<properties/>
\t\t<system-out>Disabled</system-out>
\t</testcase>
\t<testcase name="Env: one" classname="Env: one" time="0.00136213" status="run">
\t\t<properties>
\t\t\t<property name="cmake_labels" value="unit"/>
\t\t</properties>
\t\t<system-out>A=x B=y=z:w
line 1
</system-out>
\t</testcase>
\t<testcase name="NeedsFixture" classname="NeedsFixture" time="0" status="notrun">
\t\t<skipped message="Fixture dependency failed"/>
\t\t<properties/>
\t\t<system-out>Failed test dependencies: FixtureSetup</system-out>
\t</testcase>
</testsuite>
"""


def _case_real_formats(fixture: _Fixture) -> None:
    tests = parse_test_listing(_CTEST_LISTING_SAMPLE, "show-only")
    _expect_equal([(test.name, test.labels, test.executable_name) for test in tests],
                  [("Probe: passes", ("gpu",), "OnyxProbeTests"), ("NotRun: missing", (), None)], "the listing")
    expected = ("XDG_CACHE_HOME=set:/work/Probe/Build/TestOutput/Cache",
                "TMPDIR=set:/work/Probe/Build/TestOutput/Tmp", "PYTHONDONTWRITEBYTECODE=set:1")
    _expect_equal(tests[0].environment, expected, "ENVIRONMENT_MODIFICATION as a JSON list")
    _expect_equal(tests[1].environment, None, "a test without ENVIRONMENT_MODIFICATION")
    results = parse_junit(_CTEST_JUNIT_SAMPLE, "JUnit.xml")
    _expect_equal([(result.name, result.status) for result in results],
                  [("Pass: one", "Passed"), ("Fail: one", "Failed"), ("Skip: one", "Skipped"),
                   ("Timeout: one", "Timeout"), ("NotRun: missing", "NotRun"), ("Disabled: one", "Disabled"),
                   ("Env: one", "Passed"), ("NeedsFixture", "NotRun")], "every CTest outcome")
    _expect_equal((results[3].seconds, results[2].output, results[6].output), (1.00323, "skipping\n",
                                                                              "A=x B=y=z:w\nline 1\n"),
                  "times and outputs")
    _expect_raises(lambda: parse_junit("<testsuite><testcase/></testsuite>", "Bad.xml"), DataError, "without a name")
    _expect_raises(lambda: parse_junit("<testsuite", "Bad.xml"), DataError, "Bad.xml")


def _marker(case: str | None, work_package: str | None, file: str = "Tests/Unit/Core/LogTests.cpp",
            line: int = 1) -> dict[str, Any]:
    """One entry of CheckFiles.py's PendingMarkers document."""
    return {"Case": case, "File": file, "Line": line, "WorkPackage": work_package}


def _case_pending_listing(fixture: _Fixture) -> None:
    text = OnyxJSON.dumps({"FormatVersion": 1, "Markers": [_marker("Log: SetFile appends", "2.4", line=17),
                                                           _marker(None, None, "Tests/Unit/X.cpp", 3)],
                           "Type": PENDING_MARKERS_TYPE})
    markers = parse_pending_markers(text, "CheckFiles.py pending --json")
    _expect_equal([(marker.name, marker.work_package, marker.location) for marker in markers],
                  [("Log: SetFile appends", "2.4", "Tests/Unit/Core/LogTests.cpp:17"),
                   (None, None, "Tests/Unit/X.cpp:3")], "the markers CheckFiles lists")
    _expect_in("not a work package literal", "\n".join(pending_marker_problems(markers, "wp", frozenset())),
               "a marker without a work package literal fails a gate")
    _expect_raises(lambda: parse_pending_markers('{"FormatVersion": 1, "Markers": [], "Type": "Markers"}', "listing"),
                   DataError, "not 'PendingMarkers'")
    _expect_raises(lambda: parse_pending_markers(
        OnyxJSON.dumps({"FormatVersion": 1, "Markers": [dict(_marker("A: b", "2.4"), Column=1)],
                        "Type": PENDING_MARKERS_TYPE}), "listing"), DataError, "has no field 'Column'")
    root = fixture.repository()
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Lint: passes", "lint"))
    world.scripts["CheckFiles.py"] = (1, "CheckFiles: not a git work tree\n")
    (root / CHECK_FILES_SCRIPT).unlink()
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_FAILED, "a run whose pending markers cannot be listed")
    _expect_in("Scripts/CheckFiles.py does not exist, so the OX_TEST_PENDING markers cannot be listed",
               _check_messages(run.summary(), "Pending markers")[1], "message")


def _case_pending_rule(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    world.pending_markers = [_marker("Log: SetFile appends", "2.2", line=1), _marker("Log: renders", "5.2", line=5)]
    _populate_gate(world, "phase")
    merged = frozenset({"1.gate", "2.0", "2.2", "2.3"})
    run = _run(root, world, fixture.git(root, merged=merged), "--labels", "lint")
    _expect_code(run, EXIT_PASSED, "the run form lists pending markers without failing")
    _expect_equal([(entry["Name"], entry["WorkPackage"], entry["File"], entry["Line"])
                   for entry in run.summary()["Pending"]],
                  [("Log: SetFile appends", "2.2", "Tests/Unit/Core/LogTests.cpp", 1),
                   ("Log: renders", "5.2", "Tests/Unit/Core/LogTests.cpp", 5)], "Pending")
    run = _run(root, world, fixture.git(root, merged=merged), "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "--gate wp with a marker naming a merged work package")
    record = run.record("wp")
    _expect_equal((record["Result"], [step["Result"] for step in record["Steps"]]), ("Failed", ["NotRun", "NotRun"]),
                  "the gate stops before its steps and records the failure")
    summary = run.summary(DEFAULT_PRESET, "Gate-wp-1")
    _expect_equal(([step["Result"] for step in summary["Steps"]], _check_messages(summary, "Pending markers")[0]),
                  (["NotRun", "NotRun"], "Failed"), "the first step's directory holds the stopped gate's summary")
    _expect_in("OX_TEST_PENDING(\"2.2\"), but 2.2 has merged", run.out, "the merged marker is named")
    _expect("OX_TEST_PENDING(\"5.2\"), but" not in run.out, "a marker of an unmerged work package passes --gate wp")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.3"})), "--gate", "wp")
    _expect_code(run, EXIT_PASSED, "--gate wp while no marker names a merged work package")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.3"}), current="5.2"), "--gate",
               "wp")
    _expect_code(run, EXIT_FAILED, "--gate wp in the worktree of the work package that a marker names")
    _expect_in("OX_TEST_PENDING(\"5.2\"), and 5.2 is the work package under test", run.out, "the own marker is named")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.3"}), current="5.2"), "--labels",
               "lint")
    _expect_code(run, EXIT_PASSED, "the run form in that worktree lists the marker without failing")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.3"})), "--gate", "phase")
    _expect_code(run, EXIT_FAILED, "--gate phase with any marker")
    _expect_in('--gate phase allows no pending marker', run.out, "message")


def _case_environment_precheck(fixture: _Fixture) -> None:
    def world_for(name: str) -> tuple[Path, _FakeWorld, Path]:
        root = fixture.repository(name)
        world = _FakeWorld(root)
        world.add(DEFAULT_PRESET, _FakeTest("GPU: draws", "gpu", target="OnyxGPUTests"),
                  _FakeTest("Lint: passes", "lint"), _FakeTest("Unit: passes", "unit", target="OnyxUnitTests"))
        return root, world, world.presets.get(DEFAULT_PRESET).test_output

    root, world, output = world_for("Values")
    lint = world.labels.get("lint")
    assert lint is not None
    reordered = list(reversed(_fixture_environment(output, lint, "")))
    world.preset(DEFAULT_PRESET).tests[1].environment = [
        entry.replace("/Tmp", "/Tmp/.") if entry.startswith("TMPDIR=") else entry for entry in reordered
    ]
    run = _run(root, world, fixture.git(root), "--labels", "gpu,lint,unit")
    _expect_code(run, EXIT_PASSED, "lists equal as values (order, a normalized path)")

    gpu = world.labels.get("gpu")
    assert gpu is not None
    seeds: list[tuple[str, int, Callable[[list[str]], list[str]], str]] = [
        ("WrongValue", 0, lambda entries: [entry.replace("LP_NUM_THREADS=set:4", "LP_NUM_THREADS=set:8")
                                           for entry in entries],
         "differs from OnyxGPUTests-gpu-Properties.cmake: LP_NUM_THREADS is LP_NUM_THREADS=set:8, expected "
         "LP_NUM_THREADS=set:4"),
        ("NoMesaCache", 0, lambda entries: [entry for entry in entries
                                            if not entry.startswith("MESA_SHADER_CACHE_DIR")],
         "'GPU: draws' does not set MESA_SHADER_CACHE_DIR"),
        ("NoTmp", 1, lambda entries: [entry for entry in entries if not entry.startswith("TMPDIR=")],
         "'Lint: passes' does not set TMPDIR"),
        ("NoCache", 1, lambda entries: [entry for entry in entries if not entry.startswith("XDG_CACHE_HOME=")],
         "'Lint: passes' does not set XDG_CACHE_HOME"),
        ("NoSettings", 2, lambda entries: [entry for entry in entries if not entry.startswith("ONYX_SETTINGS_DIR=")],
         "'Unit: passes' does not set ONYX_SETTINGS_DIR"),
        ("NoBytecodeRule", 1, lambda entries: [entry for entry in entries
                                               if not entry.startswith("PYTHONDONTWRITEBYTECODE=")],
         "'Lint: passes' does not set PYTHONDONTWRITEBYTECODE"),
        ("TmpOutside", 1, lambda entries: [("TMPDIR=set:/tmp" if entry.startswith("TMPDIR=") else entry)
                                           for entry in entries],
         "'Lint: passes' sets TMPDIR to /tmp, outside its preset's"),
        ("NoWriteRoot", 2, lambda entries: [entry for entry in entries
                                            if not entry.startswith("ONYX_TEST_WRITE_ROOTS=")],
         "'Unit: passes' does not set ONYX_TEST_WRITE_ROOTS"),
        ("WriteRootOutside", 1, lambda entries: [("ONYX_TEST_WRITE_ROOTS=set:/"
                                                  if entry.startswith("ONYX_TEST_WRITE_ROOTS=") else entry)
                                                 for entry in entries],
         "'Lint: passes' sets ONYX_TEST_WRITE_ROOTS to /, outside its preset's"),
        ("StrayAsan", 2, lambda entries: entries + ["ASAN_OPTIONS=set:detect_leaks=1"],
         "'Unit: passes' sets ASAN_OPTIONS, which a build with OX_SANITIZE '' does not use"),
    ]
    for name, index, mutate, fragment in seeds:
        root, world, output = world_for(name)
        test = world.preset(DEFAULT_PRESET).tests[index]
        label = world.labels.get(test.label)
        assert label is not None
        test.environment = mutate(_fixture_environment(output, label, ""))
        run = _run(root, world, fixture.git(root), "--labels", "gpu,lint,unit")
        _expect_code(run, EXIT_FAILED, f"the seeded environment {name}")
        result, messages = _check_messages(_step_document(run.summary(), 0), "Environment")
        _expect_equal(result, "Failed", f"{name}: the Environment check")
        _expect_in(fragment, messages, name)
        _expect(not any("--output-junit" in call for call in world.calls), f"{name}: CTest does not run")

    # A cmake/OnyxTesting.cmake that lost the test write guard's root gives it to no list, so every test agrees with
    # its property file (T19), and only the variables that every test must set find it
    root, world, output = world_for("NoWriteRootAnywhere")
    fake = world.preset(DEFAULT_PRESET)
    for test in fake.tests:
        label = world.labels.get(test.label)
        assert label is not None
        test.environment = [entry for entry in _fixture_environment(output, label, "")
                            if not entry.startswith("ONYX_TEST_WRITE_ROOTS=")]
        if test.target is not None:
            fake.property_overrides[(test.target, test.label)] = test.environment
    run = _run(root, world, fixture.git(root), "--labels", "gpu,lint,unit")
    _expect_code(run, EXIT_FAILED, "a test write guard root that no list sets")
    result, messages = _check_messages(_step_document(run.summary(), 0), "Environment")
    _expect_equal(result, "Failed", "NoWriteRootAnywhere: the Environment check")
    for name in ("GPU: draws", "Lint: passes", "Unit: passes"):
        _expect_in(f"'{name}' does not set ONYX_TEST_WRITE_ROOTS (it must be set at or below", messages,
                   "NoWriteRootAnywhere")
    _expect("differs from" not in messages and "assign different lists" not in messages,
            f"NoWriteRootAnywhere: every list agrees with its property file: {messages}")

    root, world, output = world_for("RawAddTest")
    world.add(DEFAULT_PRESET, _FakeTest("Lint: raw add_test", "lint", has_environment=False))
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_FAILED, "a test registered without the label's environment")
    _expect_in("'Lint: raw add_test' has no ENVIRONMENT_MODIFICATION",
               _check_messages(_step_document(run.summary(), 0), "Environment")[1], "message")

    # Two targets of one label whose property files differ: each test is compared with its own file, and the files'
    # disagreement is the one problem.
    root, world, output = world_for("TwoTargets")
    unit = world.labels.get("unit")
    assert unit is not None
    other = _fixture_environment(output, unit, "") + ["ONYX_EXTRA=set:1"]
    world.add(DEFAULT_PRESET, _FakeTest("Other: passes", "unit", target="OnyxOtherTests", environment=other))
    world.preset(DEFAULT_PRESET).property_overrides[("OnyxOtherTests", "unit")] = other
    run = _run(root, world, fixture.git(root), "--labels", "unit")
    _expect_code(run, EXIT_FAILED, "two property files of one label that differ")
    messages = _check_messages(_step_document(run.summary(), 0), "Environment")[1]
    _expect_in("OnyxUnitTests-unit-Properties.cmake and OnyxOtherTests-unit-Properties.cmake assign different lists",
               messages, "the files' disagreement")
    _expect("differs from" not in messages, f"each test matches its own property file: {messages}")

    root, world, output = world_for("ConfigureTimeGPU")
    world.add(DEFAULT_PRESET, _FakeTest("GPU: helper", "gpu", environment=[
        entry for entry in _fixture_environment(output, gpu, "") if not entry.startswith("LP_NUM_THREADS")]))
    run = _run(root, world, fixture.git(root), "--labels", "gpu")
    _expect_code(run, EXIT_FAILED, "a configure-time test against its label's property file")
    _expect_in("'GPU: helper': its ENVIRONMENT_MODIFICATION differs from OnyxGPUTests-gpu-Properties.cmake: "
               "LP_NUM_THREADS is missing", _check_messages(_step_document(run.summary(), 0), "Environment")[1],
               "message")


def _case_names_and_labels(fixture: _Fixture) -> None:
    tests = [
        RegisteredTest("Log: Writes", ("unit",), None, None),
        RegisteredTest("log: writes", ("unit",), None, None),
        RegisteredTest("Log: matches *", ("unit",), None, None),
        RegisteredTest("Log: any?", ("unit",), None, None),
        RegisteredTest("Log: unlabelled", (), None, None),
        RegisteredTest("Log: twice", ("unit", "lint"), None, None),
        RegisteredTest("Log: unknown", ("nightly",), None, None),
        RegisteredTest("OnyxUnitTests_NOT_BUILT-d3647c8", (), ("OnyxUnitTests_NOT_BUILT-d3647c8",), None),
        RegisteredTest("Log: 8 threads \u00d7 10,000 messages", ("unit",), None, None),
        RegisteredTest("Log: V0 \u2192 V1", ("unit",), None, None),
        RegisteredTest("Log: a\ttab", ("unit",), None, None),
        RegisteredTest("Log: a delete\x7f", ("unit",), None, None),
        RegisteredTest("Log: every printable ASCII character !\"#$%&'()+,-./09:<=>@AZ[\\]^_`az{|}~", ("unit",), None,
                       None),
    ]
    problems = check_test_names(tests)
    names = "\n".join(problems)
    _expect_in("'log: writes' duplicates 'Log: Writes'", names, "a case-insensitive duplicate")
    _expect_in("'Log: matches *': a test name must not contain '*' or '?'", names, "'*'")
    _expect_in("'Log: any?'", names, "'?'")
    for name, character in (("'Log: 8 threads \\xd7 10,000 messages'", "U+00D7"), ("'Log: V0 \\u2192 V1'", "U+2192"),
                            ("'Log: a\\ttab'", "U+0009"), ("'Log: a delete\\x7f'", "U+007F")):
        _expect_in(f"{name}: a test name holds only printable ASCII (0x20-0x7E), not {character}", names,
                   f"the name {name}")
    _expect_in("on Windows CMake decodes them in the console or ANSI code page", names, "the reason")
    _expect(all(problem.isascii() for problem in problems), "the messages quote a name in ASCII escapes")
    _expect(not any("every printable ASCII character" in problem for problem in problems),
            "every character from 0x20 to 0x7E is accepted (but '*' and '?', the filters)")
    labels = "\n".join(check_test_labels(tests, read_test_labels(REPOSITORY_ROOT)))
    _expect_in("'Log: unlabelled' has no label", labels, "no label")
    _expect_in("'Log: twice' has several labels", labels, "several labels")
    _expect_in("'Log: unknown' has the unknown label 'nightly'", labels, "an unknown label")
    _expect_in("the test executable OnyxUnitTests is not built", labels, "an unbuilt executable")
    root = fixture.repository()
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Lint: Passes", "lint"), _FakeTest("lint: passes", "lint"))
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_FAILED, "duplicate names fail the pre-check")
    _expect_equal(_check_messages(_step_document(run.summary(), 0), "Test names")[0], "Failed", "the Test names check")


def _case_empty_selection(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Lint: passes", "lint"))
    run = _run(root, world, fixture.git(root), "--labels", "unit,lint")
    _expect_code(run, EXIT_PASSED, "unit without tests before 2.2 merged, next to populated lint")
    _expect_in("label unit has no registered test yet; allowed until work package 2.2 merges",
               _check_messages(_step_document(run.summary(), 0), "Label selection")[1], "message")
    _expect(any(call[-1] != "--show-only=json-v1" and "^(unit|lint)$" in call for call in world.calls),
            "CTest runs the populated label")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.2"})), "--labels", "unit,lint")
    _expect_code(run, EXIT_FAILED, "unit without tests after 2.2 merged")
    _expect_in("label unit has no registered test, but its first-test work package 2.2 has merged",
               _check_messages(_step_document(run.summary(), 0), "Label selection")[1], "message")
    run = _run(root, world, fixture.git(root, current="2.2"), "--labels", "unit,lint")
    _expect_code(run, EXIT_FAILED, "unit without tests in 2.2's own worktree")
    _expect_in("2.2 is the work package under test", run.out, "message")
    calls_before = len(world.calls)
    run = _run(root, world, fixture.git(root), "--labels", "unit,vendor")
    _expect_code(run, EXIT_PASSED, "a step of only labels without tests")
    step = _step_document(run.summary(), 0)
    _expect_equal((step["Empty"], step["Result"], step["JUnit"]), (True, "Passed", None), "an Empty step")
    _expect(not any("--output-junit" in call for call in world.calls[calls_before:]), "an Empty step runs no CTest")

    # A real worktree of the work package under test (OnyxWorkPackage.json in its own git directory, OnyxGit).
    with _isolated_git(fixture):
        repository = fixture.repository("GitRepository")
        _init_repository(repository, "2.3")
        worktree = repository.parent / "Worktree"
        _git(repository, "worktree", "add", "--quiet", "-b", "wp/2.2-core", str(worktree))
        document = OnyxGit.WorkPackageDocument("2.2", "core", "wp/2.2-core", ("Onyx/Source/Onyx/Core/**",), (), False,
                                               DEFAULT_PRESET)
        OnyxJSON.write_file(OnyxGit.work_package_document_path(worktree), document.to_json())
        world = _FakeWorld(worktree)
        world.add(DEFAULT_PRESET, _FakeTest("Lint: passes", "lint"))
        run = _run(worktree, world, OnyxGitFacts(worktree), "--labels", "unit,lint")
        _expect_code(run, EXIT_FAILED, "unit without tests in the real 2.2 worktree")
        _expect_in("2.2 is the work package under test", run.out, "message")
        run = _run(repository, _FakeWorld(repository), OnyxGitFacts(repository), "--labels", "unit")
        _expect_code(run, EXIT_PASSED, "the main checkout of that repository is not 2.2's worktree")
        _git(repository, "commit", "--quiet", "--allow-empty", "--message", "Core: Fixture",
             "--message", "Phase: 2\nWork-Package: 2.2")
        run = _run(repository, _FakeWorld(repository), OnyxGitFacts(repository), "--labels", "unit")
        _expect_code(run, EXIT_FAILED, "unit without tests once a Work-Package: 2.2 trailer is on main")


def _case_gate_steps_and_record(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "phase")
    run = _run(root, world, fixture.git(root), "--gate", "phase")
    _expect_code(run, EXIT_PASSED, "a passing phase gate")
    record = run.record("phase")
    _expect_equal((record["Type"], record["FormatVersion"], record["Gate"], record["Result"], record["TreeHash"],
                   record["BuildID"], record["NotVerified"]),
                  (GATE_RECORD_TYPE, 1, "phase", "Passed", "a" * 40, "0123456789ab", []), "the GateRecord header")
    junits = [step["JUnit"] for step in record["Steps"]]
    _expect_equal(junits[3:5], ["build/linux-clang-asan/TestOutput/Gate-phase-4/JUnit.xml",
                                "build/linux-clang-asan/TestOutput/Gate-phase-5/JUnit.xml"],
                  "two steps of one preset keep separate JUnit files")
    four = (root / junits[3]).read_text(encoding="utf-8")
    five = (root / junits[4]).read_text(encoding="utf-8")
    _expect("Unit: passes" in four and "Gpu: passes" not in four, "step 4's JUnit file holds unit and editor tests")
    _expect("Gpu: passes" in five and "Unit: passes" not in five, "step 5's JUnit file holds gpu, scenario, feature")
    _expect_equal([(step["Preset"], step["Labels"], step["Result"], step["Empty"]) for step in record["Steps"]][:2],
                  [("linux-clang-debug", list(world.labels.default_names), "Passed", False),
                   ("linux-gcc-debug", ["unit"], "Passed", False)], "the record's steps")
    summaries = [root / PurePosixPath(junit).parent / "Summary.json" for junit in junits]
    texts = {path.read_text(encoding="utf-8") for path in summaries}
    _expect_equal(len(texts), 1, "every step directory holds the gate's one summary")
    summary = OnyxJSON.loads(texts.pop())
    assert isinstance(summary, dict)
    _expect_equal((summary["Gate"], len(summary["Steps"]), summary["Result"]), ("phase", 6, "Passed"), "the summary")
    _expect_equal(summary["DurationSeconds"], round(sum(step["DurationSeconds"] for step in summary["Steps"]), 1),
                  "DurationSeconds sums the steps")
    _expect_equal([_check_messages(summary, name)[0] for name in
                   ("Pending markers", "PreCommit audit", "FeatureMatrix", "Scenario environments", "Working tree")],
                  ["Passed", "Passed", "Skipped", "Skipped", "Passed"], "the phase gate's checks")


def _case_failed_run_record(fixture: _Fixture) -> None:
    """A failed gate run is stored as <tree>-<gate>.failed.json beside the passed record of its tree, which it never
    replaces (the record a commit's Tests: trailer names); a passed run removes the failed record."""
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    git = fixture.git(root)
    tree = "a" * 40
    _expect_code(_run(root, world, git, "--gate", "wp"), EXIT_PASSED, "the first, passing wp gate")
    passed = git.find_gate_record(tree, "wp")
    _expect(passed is not None and git.find_gate_record(tree, "wp", failed=True) is None, "only the passed record")
    assert passed is not None
    kept = passed.read_bytes()
    world.preset(DEFAULT_PRESET).tests[0].status = "Failed"
    run = _run(root, world, git, "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "a failing rerun of the same tree")
    failed = git.find_gate_record(tree, "wp", failed=True)
    _expect(failed is not None, "the failed run is stored as <tree>-wp.failed.json")
    _expect_equal(passed.read_bytes(), kept, "the failed rerun leaves the passed record untouched")
    _expect_in(f"GateRecord: {failed}", run.out, "the report names the record it wrote")
    _expect_equal(run.record("wp")["Result"], "Failed", "the newest run's record")
    world.preset(DEFAULT_PRESET).tests[0].status = "Passed"
    _expect_code(_run(root, world, git, "--gate", "wp"), EXIT_PASSED, "a passing rerun")
    _expect(git.find_gate_record(tree, "wp", failed=True) is None, "a passing run removes the failed record")


def _case_phase_then_release(fixture: _Fixture) -> None:
    """Arch D116's order while Phase 10 is due: --gate phase, --gate release, then --check-requirements over both
    records of the tree. The fresh sanitizer builds of each gate keep the other gate's step directories, so the JUnit
    files that both records list exist, also after a phase rerun."""
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "release")
    git = fixture.git(root, merged=frozenset({"1.gate", "2.0", "2.3", "10.4"}), tags=frozenset(range(1, 10)),
                      trailers={"Phase": ["10"], "Work-Package": ["10.4"]})

    def junits(gate: str) -> list[str]:
        return [step["JUnit"] for step in _run_record(git, gate)["Steps"] if step["JUnit"] is not None]

    _expect_code(_run(root, world, git, "--gate", "phase"), EXIT_PASSED, "--gate phase")
    phase_junits = junits("phase")
    _expect(any("linux-clang-asan" in junit for junit in phase_junits), f"the phase record lists ASan steps: "
            f"{phase_junits}")
    release = _run(root, world, git, "--gate", "release")
    _expect_code(release, EXIT_PASSED, "--gate release")
    missing = [junit for junit in phase_junits if not (root / junit).is_file()]
    _expect(not missing, f"the release gate kept the phase gate's JUnit files; missing: {missing}")
    _expect_in("keeping Gate-phase-4, Gate-phase-5 of the other gates", release.out, "the kept step directories")
    (root / "docs").mkdir(exist_ok=True)
    (root / DECISIONS_PATH).write_text("# Log\n\n## 2026-12-02 — Phase 1 gate\n", encoding="utf-8")
    (root / REQUIREMENTS_PATH).write_text(
        "| ID | Text | Design | Closes | Proofs |\n|---|---|---|---|---|\n"
        "| B3 | Sanitized units | Testing.md | 2 | `Unit: passes in linux-clang-asan`, `Fuzz: passes in "
        "linux-clang-fuzz` |\n", encoding="utf-8")
    OnyxJSON.write_file(root / TOOL_VERSIONS_PATH, dict(_FIXTURE_TOOL_VERSIONS, NotVerified=[]))
    check = _run(root, world, git, "--check-requirements", "--phase", "10")
    _expect_code(check, EXIT_PASSED, "--check-requirements over the phase and the release record")
    release_junits = junits("release")
    _expect_code(_run(root, world, git, "--gate", "phase"), EXIT_PASSED, "a rerun of --gate phase")
    missing = [junit for junit in release_junits if not (root / junit).is_file()]
    _expect(not missing, f"the phase rerun kept the release gate's JUnit files; missing: {missing}")
    _expect_code(_run(root, world, git, "--check-requirements", "--phase", "10"), EXIT_PASSED,
                 "--check-requirements after the phase rerun")
    world.preset("linux-clang-asan").tests[0].status = "Failed"
    _expect_code(_run(root, world, git, "--gate", "phase"), EXIT_FAILED, "a failing phase rerun")
    check = _run(root, world, git, "--check-requirements", "--phase", "10")
    _expect_code(check, EXIT_FAILED, "--check-requirements after a failing phase rerun of the tree")
    _expect_in("the newest phase gate run of HEAD's tree failed", check.out, "the failed rerun is named")


def _run_record(git: _FakeGit, gate: str, tree: str = "a" * 40) -> dict[str, Any]:
    """The passed GateRecord of gate on tree in a fake git's records directory."""
    path = git.find_gate_record(tree, gate)
    _expect(path is not None, f"no passed {gate} GateRecord of {tree}")
    assert path is not None
    value = OnyxJSON.read_file(path)
    assert isinstance(value, dict)
    return value


def _case_token_isolation(fixture: _Fixture) -> None:
    """ONYX_CI_TOKEN reaches no child of a run or gate and none of their outputs (Arch D117: never logged or
    written)."""
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "phase")
    token = "token-value-of-the-self-test"
    run = _run(root, world, fixture.git(root), "--gate", "phase",
               environ={"PATH": "/fake/bin", CI_TOKEN_VARIABLE: token})
    _expect_code(run, EXIT_PASSED, "a phase gate with ONYX_CI_TOKEN in its environment")
    _expect(len(world.environments) > 10, "the fake world saw the gate's children")
    leaked = sorted({command for command, environment in world.environments if CI_TOKEN_VARIABLE in environment})
    _expect(not leaked, f"no child receives ONYX_CI_TOKEN: {leaked}")
    written = [path for path in (root / "build").rglob("*") if path.is_file() and token.encode() in path.read_bytes()]
    _expect(not written and token not in run.out + run.err, f"the token is never written or printed: {written}")


def _case_tree_hash(fixture: _Fixture) -> None:
    with _isolated_git(fixture):
        repository = fixture.repository("GitRepository")
        (repository / "Tracked.txt").write_text("one\n", encoding="utf-8")
        _init_repository(repository, "2.0")
        _git(repository, "config", "core.hooksPath", HOOKS_PATH)
        (repository / "Tracked.txt").write_text("two\n", encoding="utf-8")
        _git(repository, "add", "Tracked.txt")
        (repository / "Tracked.txt").write_text("three\n", encoding="utf-8")
        (repository / "Untracked.txt").write_text("new\n", encoding="utf-8")
        index = Path(_git(repository, "rev-parse", "--path-format=absolute", "--git-path", "index").strip())
        index_before = index.read_bytes()
        status_before = _git(repository, "status", "--porcelain")
        world = _FakeWorld(repository)
        _populate_gate(world, "wp")
        run = _run(repository, world, OnyxGitFacts(repository), "--gate", "wp")
        _expect_code(run, EXIT_PASSED, "a wp gate in a temporary repository")
        _expect_equal(index.read_bytes(), index_before, "the real index is untouched")
        _expect_equal(_git(repository, "status", "--porcelain"), status_before, "git status is unchanged")
        records = sorted(OnyxGit.records_dir(repository, "gates").glob("*-wp.json"))
        _expect_equal(len(records), 1, "one GateRecord")
        record = OnyxJSON.read_file(records[0])
        assert isinstance(record, dict)
        copy_root = repository.parent / "Copy"
        shutil.copytree(repository, copy_root, symlinks=True)
        _git(copy_root, "add", "--all")
        expected = _git(copy_root, "write-tree").strip()
        _expect_equal(record["TreeHash"], expected, "TreeHash is the working tree with its untracked file")
        _expect_equal(records[0].name, f"{expected}-wp.json", "the record's name")
        _expect_equal(records[0].parent, OnyxGit.common_dir(repository) / "onyx" / "gates", "the record's directory")


def _case_tree_changed(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    git = fixture.git(root, trees=["a" * 40, "b" * 40])
    run = _run(root, world, git, "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "a working tree that changed during the gate")
    _expect_in("the working tree changed during the gate", run.out, "message")
    _expect(not git.records.exists() or not any(git.records.iterdir()), "no GateRecord is written")


def _case_removals(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "phase")
    presets = world.presets
    for name in ("linux-clang-debug", "linux-gcc-debug", "linux-gcc-release"):
        runtime = presets.get(name).binary_directory / "bin" / "Runtimes" / "Linux" / "OnyxPlayer"
        runtime.parent.mkdir(parents=True)
        runtime.write_text("old runtime\n", encoding="utf-8")
    stale = presets.get("linux-clang-debug").test_output / "Gate-phase-9" / "JUnit.xml"
    stale.parent.mkdir(parents=True)
    stale.write_text("<testsuite/>\n", encoding="utf-8")
    for name in ("linux-clang-asan", "linux-clang-tsan"):
        binary = presets.get(name).binary_directory
        binary.mkdir(parents=True)
        for file_name in ("CMakeCache.txt", "build.ninja", "Marker"):
            (binary / file_name).write_text("# configured earlier\n", encoding="utf-8")
    run = _run(root, world, fixture.git(root), "--gate", "phase")
    _expect_code(run, EXIT_PASSED, "the phase gate")
    for name in ("linux-clang-debug", "linux-gcc-debug", "linux-gcc-release"):
        _expect(not (presets.get(name).binary_directory / "bin" / "Runtimes").exists(), f"{name}: bin/Runtimes removed")
    _expect(not stale.exists(), "an earlier gate's step directory is removed")
    for name in ("linux-clang-asan", "linux-clang-tsan"):
        _expect(not (presets.get(name).binary_directory / "Marker").exists(), f"{name}: built from clean")
        _expect(f"configure {name} fresh" in world.events, f"{name}: configured in a fresh build directory")
    events = world.events
    _expect(events.index("ctest linux-gcc-release " + f"^({'|'.join(world.labels.default_names)})$")
            < events.index("configure linux-clang-asan fresh"), "the sanitizer directories go right before their steps")

    root = fixture.repository("Wp")
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    marker = world.presets.get("linux-clang-asan").binary_directory / "Marker"
    marker.parent.mkdir(parents=True)
    marker.write_text("kept\n", encoding="utf-8")
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_PASSED, "the wp gate")
    _expect(marker.exists(), "--gate wp leaves the sanitizer build directories alone")
    _expect_raises(lambda: remove_tree(run.context, root.parent), EnvironmentProblem, "does not lie below")


def _case_release_not_verified(fixture: _Fixture) -> None:
    def release_world(name: str, package: tuple[int, str], container_status: str = "Skipped",
                      native_status: str = "Passed") -> tuple[Path, _FakeWorld]:
        root = fixture.repository(name)
        world = _FakeWorld(root)
        world.add("linux-gcc-release",
                  _FakeTest("Packaging.DistParity: ExportParity with the linux-gcc-dist runtime", "packaging",
                            status=native_status),
                  _FakeTest("Packaging.Export: an export with it is Distributable true", "packaging",
                            status=container_status),
                  _FakeTest("Packaging.Runtime: Runtimes/Linux passes CheckGlibc", "packaging",
                            status=container_status))
        _populate_gate(world, "release")
        world.scripts["Package.py"] = package
        runtime = root / RUNTIMES_DIRECTORY / "OnyxPlayer"
        runtime.parent.mkdir(parents=True)
        runtime.write_text("an earlier tree's runtime\n", encoding="utf-8")
        return root, world

    reason = "Package.py: rootless podman is not installed; install it (Design/Export.md §16)"
    root, world = release_world("Unavailable", (3, f"checking podman\n{reason}\n"))
    run = _run(root, world, fixture.git(root), "--gate", "release")
    _expect_code(run, EXIT_PASSED, "--gate release after Package.py exited 3")
    _expect_equal(world.runtimes_at_package, [False], "build/Runtimes/Linux/ is removed before Package.py runs")
    _expect_in("script Package.py --platform linux --container podman --no-install", "\n".join(world.events),
               "Package.py's arguments")
    expected = [
        {"Name": name, "Reason": f"Package.py exited 3: {reason}"}
        for name in ("Packaging.Export: an export with it is Distributable true",
                     "Packaging.Runtime: Runtimes/Linux passes CheckGlibc")
    ]
    _expect_equal(run.record("release")["NotVerified"], expected, "the GateRecord's NotVerified items")
    _expect_equal(run.summary("linux-gcc-release", "Gate-release-9")["NotVerified"], expected,
                  "Summary.json's NotVerified items")
    _expect_in("script PlayerSymbols.py", "\n".join(world.events), "the Dist step runs PlayerSymbols")
    _expect_in("OnyxPlayer --version --json", "\n".join(world.events), "the Dist step runs OnyxPlayer --version --json")

    root, world = release_world("NativeSkip", (3, f"{reason}\n"), container_status="Skipped", native_status="Skipped")
    run = _run(root, world, fixture.git(root), "--gate", "release")
    _expect_code(run, EXIT_FAILED, "a native packaging case that skips after Package.py exited 3")

    root, world = release_world("BuildFailed", (1, "the container build failed\n"))
    run = _run(root, world, fixture.git(root), "--gate", "release")
    _expect_code(run, EXIT_BUILD, "Package.py exit 1 fails the gate with exit 3")
    _expect_equal([step["Result"] for step in run.record("release")["Steps"]][7:],
                  ["Failed", "NotRun", "NotRun"], "the gate stops at the failed Package.py step")

    root, world = release_world("SkipAfterBuild", (0, "built\n"))
    run = _run(root, world, fixture.git(root), "--gate", "release")
    _expect_code(run, EXIT_FAILED, "a container case that skips after Package.py succeeded")
    failures = _step_document(run.summary("linux-gcc-release", "Gate-release-9"), 8)["Failures"]
    _expect_equal(sorted((failure["Name"], failure["Reason"]) for failure in failures),
                  [("Packaging.Export: an export with it is Distributable true", "Skipped"),
                   ("Packaging.Runtime: Runtimes/Linux passes CheckGlibc", "Skipped")], "the skips are failures")


def _case_feature_matrix(fixture: _Fixture) -> None:
    root = fixture.repository()
    context = _context(root, _FakeWorld(root), fixture.git(root))
    _expect_equal(check_feature_matrix(context, []).result, "Skipped", "no FeatureMatrix.json yet")
    presets = read_presets(root, "Linux", {})
    debug = presets.get("linux-clang-debug")
    gcc = presets.get("linux-gcc-release")

    def outcome(preset: Preset, number: int, labels: tuple[str, ...], results: list[tuple[str, str]]) -> StepOutcome:
        step = StepPlan(number=number, kind="ctest", preset=preset, labels=labels,
                        directory_name=gate_directory_name("phase", number))
        return StepOutcome(plan=step, result="Passed", junit=preset.test_output / f"Gate-phase-{number}" / "JUnit.xml",
                           results=[TestResult(name, status, 0.1, "", "") for name, status in results])

    outcomes = [
        outcome(debug, 1, ("unit", "golden", "feature"), [("Transform: composes", "Passed"),
                                                         ("AutoExposure: adapts", "Passed"),
                                                         ("Golden: sphere", "Failed"), ("Golden: cube", "Passed"),
                                                         ("FeatureTest: editor play.step run passes", "Passed")]),
        outcome(gcc, 3, ("unit",), [("AutoExposure: adapts", "Failed"), ("Transform: composes", "Passed")]),
    ]
    for name, compared, passed, case in (("Sphere", True, True, "Golden: sphere"), ("Cube", True, True, "Golden: cube"),
                                         ("Plane", False, True, "Golden: cube")):
        path = debug.test_output / "Golden" / "Results" / "Renderer" / f"{name}.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        OnyxJSON.write_file(path, {"Compared": compared, "FormatVersion": 1, "Passed": passed, "TestCase": case,
                                   "Type": GOLDEN_RESULT_TYPE})
    coverage = debug.test_output / "Coverage"
    coverage.mkdir(parents=True)

    def record(file_name: str, main_run: bool, statuses: dict[str, str]) -> None:
        cases = [{"Checks": 1, "EndFrame": 10, "Line": 3, "Message": "", "Name": name, "Script": "Assets/Tests/A.lua",
                  "StartFrame": 0, "Status": status} for name, status in statuses.items()]
        OnyxJSON.write_file(coverage / file_name, {
            "FormatVersion": 1, "MainRun": main_run, "Pid": 42, "Producer": "OnyxEditor",
            "TestCase": "FeatureTest: editor play.step run passes", "Type": TEST_CASE_RECORD_TYPE,
            "Tests": {"Cases": cases, "Failed": 0, "Passed": len(cases), "Pending": 0, "Total": len(cases)}})

    record("TestCases.OnyxEditor.42.json", False, {"Camera: WorldToScreen": "Passed"})
    matrix = root / FEATURE_MATRIX_PATH
    matrix.parent.mkdir(parents=True)

    def evaluate(rows: list[tuple[str, list[str]]]) -> Check:
        OnyxJSON.write_file(matrix, {"FormatVersion": 1, "Rows": [{"Feature": feature, "Tests": tests}
                                                                  for feature, tests in rows],
                                     "Type": FEATURE_MATRIX_TYPE})
        return check_feature_matrix(context, outcomes)

    check = evaluate([
        ("Transform.Translation", ["Transform: *"]),
        ("PostProcess.ExposureMode=Automatic", ["AutoExposure: *"]),
        ("Render:Lit", ["Golden Renderer/Sphere"]),
        ("Render:Shadows", ["Golden Renderer/Cube"]),
        ("Render:Bloom", ["Golden Renderer/Plane"]),
        ("Camera.Projection=Orthographic", ["FeatureTest Camera: WorldToScreen"]),
        ("Import:.glb", ["Import: *"]),
    ])
    _expect_equal(check.result, "Failed", "the feature matrix with failing entries")
    messages = "\n".join(check.messages)
    _expect("Transform.Translation" not in messages, f"a passed CTest glob passes: {messages}")
    _expect_in("PostProcess.ExposureMode=Automatic: 'AutoExposure: *' did not pass in this gate: AutoExposure: adapts "
               "(Passed, Failed)", messages, "a test that passed in one step and failed in another")
    _expect_in("Render:Lit: 'Golden Renderer/Sphere' has no compared and passed result from a case that passed",
               messages, "a golden result written by a case that did not pass")
    _expect("Render:Shadows" not in messages, "a golden result of a passed case passes")
    _expect_in("Render:Bloom", messages, "a golden result that was not compared")
    _expect_in("Camera.Projection=Orthographic: 'FeatureTest Camera: WorldToScreen' has no main-run record", messages,
               "a FeatureTest entry decided only by an error-path record")
    _expect_in("Import:.glb: 'Import: *' matches no test", messages, "a glob matching nothing")

    record("TestCases.OnyxEditor.43.json", True, {"Camera: WorldToScreen": "Passed"})
    record("TestCases.OnyxPlayer.44.json", True, {"Camera: WorldToScreen": "Failed"})
    check = evaluate([("Camera.Projection=Orthographic", ["FeatureTest Camera: WorldToScreen"])])
    _expect_in("is not Passed in every main-run record", "\n".join(check.messages), "every main-run record must pass")
    record("TestCases.OnyxPlayer.44.json", True, {"Camera: WorldToScreen": "Passed"})
    check = evaluate([("Transform.Translation", ["Transform: composes"]), ("Render:Shadows", ["Golden Renderer/Cube"]),
                      ("Camera.Projection=Orthographic", ["FeatureTest Camera: WorldToScreen"])])
    _expect_equal((check.result, check.messages), ("Passed", ["3 entries of 3 rows passed"]), "every entry passed")

    # Wired into a gate: an entry that matches no test of the gate fails it after the steps.
    root = fixture.repository("Gate")
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    matrix = root / FEATURE_MATRIX_PATH
    matrix.parent.mkdir(parents=True)
    OnyxJSON.write_file(matrix, {"FormatVersion": 1, "Rows": [{"Feature": "Rigidbody.Mass", "Tests": ["Physics: *"]}],
                                 "Type": FEATURE_MATRIX_TYPE})
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "a gate whose FeatureMatrix entry did not pass")
    _expect_equal(run.record("wp")["Result"], "Failed", "the GateRecord of a gate whose FeatureMatrix check failed")
    _expect_equal(_check_messages(run.summary(DEFAULT_PRESET, "Gate-wp-1"), "FeatureMatrix")[0], "Failed",
                  "the gate's FeatureMatrix check")


def _case_scenario_environment(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    git = fixture.git(root)
    context = _context(root, world, git)
    presets = read_presets(root, "Linux", {})
    _expect_equal(check_scenario_environments(context, presets).result, "Skipped", "no scenario yet")
    scenarios = root / SCENARIOS_DIRECTORY
    scenarios.mkdir(parents=True)
    equal = OnyxJSON.dumps_compact({"Environment": _FIXTURE_ENVIRONMENT})
    other = OnyxJSON.dumps_compact({"Environment": dict(_FIXTURE_ENVIRONMENT, MathLibrary="glibc 2.43")})
    request = '{"jsonrpc":"2.0","id":1,"method":"editor.get_status","params":{}}'
    (scenarios / "Equal.jsonl").write_text(f'{{"Comment":"x"}}\n{equal}\n{request}\n', encoding="utf-8")
    (scenarios / "Plain.jsonl").write_text(f"{request}\n{other}\n", encoding="utf-8")
    git.scenarios = [f"{SCENARIOS_DIRECTORY}/Equal.jsonl", f"{SCENARIOS_DIRECTORY}/Plain.jsonl"]
    check = check_scenario_environments(context, presets)
    _expect_equal(check.result, "Passed", "an equal directive; a line after the first request is no directive")
    _expect(["OnyxEditor", "--version", "--json"] == [PurePosixPath(world.calls[-1][0]).name] + world.calls[-1][1:],
            "the reference preset's OnyxEditor --version --json is read")
    _expect_equal(PurePosixPath(world.calls[-1][0]).parent.as_posix(),
                  (root / "build" / REFERENCE_PRESET / "bin").as_posix(), "OnyxEditor of build/linux-clang-debug")
    (scenarios / "Other.jsonl").write_text(f"{other}\n{request}\n", encoding="utf-8")
    git.scenarios.append(f"{SCENARIOS_DIRECTORY}/Other.jsonl")
    check = check_scenario_environments(context, presets)
    _expect_equal(check.result, "Failed", "a directive of another environment")
    _expect_in(f"{SCENARIOS_DIRECTORY}/Other.jsonl: Environment", "\n".join(check.messages), "the scenario is named")

    root = fixture.repository("Gate")
    world = _FakeWorld(root)
    _populate_gate(world, "phase")
    (root / SCENARIOS_DIRECTORY).mkdir(parents=True)
    (root / SCENARIOS_DIRECTORY / "Other.jsonl").write_text(f"{other}\n{request}\n", encoding="utf-8")
    git = fixture.git(root, scenarios=[f"{SCENARIOS_DIRECTORY}/Other.jsonl"])
    run = _run(root, world, git, "--gate", "phase")
    _expect_code(run, EXIT_FAILED, "--gate phase with a scenario of another environment")
    run = _run(root, world, git, "--gate", "wp")
    _expect_code(run, EXIT_PASSED, "--gate wp does not check scenario environments")


def _case_audit(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "phase")
    world.scripts["PreCommit.py"] = (1, "audit: 9f2c1e0 carries no generated trailers\n")
    run = _run(root, world, fixture.git(root), "--gate", "phase")
    _expect_code(run, EXIT_FAILED, "--gate phase with a failing audit")
    _expect_in("script PreCommit.py audit", "\n".join(world.events), "PreCommit.py audit runs")
    _expect(not any(event.startswith("ctest") for event in world.events), "the gate stops before its steps")
    world.events.clear()
    run = _run(root, world, fixture.git(root), "--gate", "phase", "--keep-going")
    _expect_code(run, EXIT_FAILED, "--keep-going still fails")
    _expect(any(event.startswith("ctest linux-clang-tsan") for event in world.events), "--keep-going runs every step")
    world.events.clear()
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_PASSED, "--gate wp runs no audit")
    _expect(not any("PreCommit.py" in event for event in world.events), "no audit in --gate wp")


def _case_stop_and_build_failures(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    world.preset(DEFAULT_PRESET).tests[0].status = "Failed"
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "a failing test in step 1")
    _expect_equal([step["Result"] for step in run.record("wp")["Steps"]], ["Failed", "NotRun"], "the gate stops")
    run = _run(root, world, fixture.git(root), "--gate", "wp", "--keep-going")
    _expect_equal([step["Result"] for step in run.record("wp")["Steps"]], ["Failed", "Passed"], "--keep-going")

    root = fixture.repository("Configure")
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Lint: passes", "lint"))
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_PASSED, "the first run")
    _expect_equal([event for event in world.events if event.startswith(("configure", "build"))],
                  ["configure linux-clang-debug fresh", "build linux-clang-debug"],
                  "an unconfigured preset is configured")
    world.events.clear()
    run = _run(root, world, fixture.git(root), "--labels", "lint", "--no-build")
    _expect_equal([event for event in world.events if event.startswith(("configure", "build"))],
                  ["configure linux-clang-debug"],
                  "a configured preset is configured again, so a changed preset reaches the build; --no-build builds "
                  "nothing")
    world.preset(DEFAULT_PRESET).build_exit = 1
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_BUILD, "a failed build")
    _expect_equal(_check_messages(_step_document(run.summary(), 0), "Build")[0], "Failed", "the Build check")
    root = fixture.repository("ConfigureFails")
    world = _FakeWorld(root)
    world.preset(DEFAULT_PRESET).configure_exit = 1
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_BUILD, "a failed configure")


def _case_invalid_documents(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    _populate_gate(world, "wp")
    matrix = root / FEATURE_MATRIX_PATH
    matrix.parent.mkdir(parents=True)
    matrix.write_text('{"FormatVersion": 1, "Rows": [], "Type": "FeatureMatrix", "Rows": []}\n', encoding="utf-8")
    run = _run(root, world, fixture.git(root), "--gate", "wp")
    _expect_code(run, EXIT_FAILED, "a gate with an invalid FeatureMatrix.json")
    _expect_equal(run.record("wp")["Result"], "Failed", "the GateRecord is still written")
    result, messages = _check_messages(run.summary(DEFAULT_PRESET, "Gate-wp-1"), "FeatureMatrix")
    _expect_equal(result, "Failed", "the FeatureMatrix check")
    _expect_in("FeatureMatrix.json: /Rows: repeated key 'Rows'", messages, "the strict reader's message")

    root = fixture.repository("CorruptJUnit")
    world = _FakeWorld(root)
    world.add(DEFAULT_PRESET, _FakeTest("Lint: passes", "lint"))
    world.preset(DEFAULT_PRESET).junit_text = "<testsuite><testcase name=\"Lint: passes\" status=\"run\""
    run = _run(root, world, fixture.git(root), "--labels", "lint")
    _expect_code(run, EXIT_FAILED, "a JUnit file that is not XML")
    result, messages = _check_messages(_step_document(run.summary(), 0), "CTest")
    _expect_equal(result, "Failed", "the CTest check")
    _expect_in("build/linux-clang-debug/TestOutput/JUnit.xml:", messages, "the file is named")


def _case_temporary_directory(fixture: _Fixture) -> None:
    root = fixture.repository()
    inside = root / "build" / "Mine"
    inside.mkdir(parents=True)
    context = _context(root, _FakeWorld(root), fixture.git(root), {"TMPDIR": str(inside)})
    _expect_equal(context.temporary_directory(), inside, "a TMPDIR inside the repository is kept")
    for value in ("/tmp", "build/Mine", str(root / "build" / "Missing")):
        context = _context(root, _FakeWorld(root), fixture.git(root), {"TMPDIR": value})
        _expect_equal(context.temporary_directory(), root / "build" / "Tmp", f"TMPDIR {value} is replaced")
    _expect_equal(context.child_environment()["PYTHONDONTWRITEBYTECODE"], "1", "children write no bytecode")


def _case_black_box(fixture: _Fixture) -> None:
    """The real command line in a temporary repository whose PATH holds fake tools: a run writes Summary.json and
    leaves 'git status --porcelain' unchanged, without __pycache__ (no PYTHONDONTWRITEBYTECODE given)."""
    with _isolated_git(fixture):
        repository = fixture.directory("BlackBox")
        scripts = repository / "Scripts"
        scripts.mkdir()
        # CheckFiles.py imports CheckLayering.py and Vendor.py (the standard header list of include-directories).
        for name in ("RunTests.py", "OnyxJSON.py", "OnyxGit.py", "TestLabels.json", "CheckFiles.py",
                     "CheckLayering.py", "Vendor.py"):
            shutil.copyfile(_SCRIPTS_DIRECTORY / name, scripts / name)
        OnyxJSON.write_file(scripts / "ToolVersions.json", _FIXTURE_TOOL_VERSIONS)
        for name in (PRESETS_PATH, ".gitignore"):
            shutil.copyfile(REPOSITORY_ROOT / name, repository / name)
        source = repository / "Tests" / "Unit" / "Core" / "LogTests.cpp"
        source.parent.mkdir(parents=True)
        source.write_text('#include "oxpch.h"\n\nTEST_CASE("Log: SetFile appends" * OX_TEST_PENDING("2.4"))\n{\n}\n',
                          encoding="utf-8")
        _git(repository, "init", "--quiet")
        _git(repository, "add", "--all")
        _git(repository, "commit", "--quiet", "--message", "Build: Fixture", "--message", "Phase: 2\nWork-Package: 2.0")
        tools = fixture.directory("FakeTools")
        specification = tools / "Specification.json"
        OnyxJSON.write_file(specification, {"Root": str(repository), "Tests": {
            DEFAULT_PRESET: [{"Label": "lint", "Name": "Lint: passes"}]}})
        for program in ("cmake", "ctest", "ninja", "clang-format", "clang-format-23", "clang-tidy", "clang-tidy-23",
                        "gcc", "clang"):
            path = tools / program
            path.write_text(
                f"#!{sys.executable}\nimport sys\nsys.dont_write_bytecode = True\n"
                f"sys.path.insert(0, {str(scripts)!r})\nimport RunTests\n"
                f"sys.exit(RunTests._fake_tool_main({str(specification)!r}, {program!r}, sys.argv[1:]))\n",
                encoding="utf-8",
            )
            path.chmod(0o755)
        git_program = shutil.which("git")
        _expect(git_program is not None, "git is on PATH")
        assert git_program is not None
        environment = {key: value for key, value in os.environ.items() if key != "PYTHONDONTWRITEBYTECODE"}
        environment["PATH"] = os.pathsep.join([str(tools), str(Path(git_program).parent)])
        environment["TMPDIR"] = str(repository / "build" / "Tmp")
        status_before = _git(repository, "status", "--porcelain", "--untracked-files=all")
        completed = subprocess.run(
            [sys.executable, str(scripts / "RunTests.py"), "--labels", "lint,unit"],
            cwd=repository, env=environment, capture_output=True, text=True, check=False,
        )
        _expect_equal(completed.returncode, 0, f"exit code; output:\n{completed.stdout}\n{completed.stderr}")
        _expect_equal(_git(repository, "status", "--porcelain", "--untracked-files=all"), status_before,
                      "git status --porcelain is unchanged")
        ignored = _git(repository, "status", "--porcelain", "--ignored", "--untracked-files=all")
        _expect("__pycache__" not in ignored, f"no __pycache__ was written: {ignored}")
        summary = OnyxJSON.read_file(repository / "build" / DEFAULT_PRESET / "TestOutput" / "Summary.json")
        assert isinstance(summary, dict)
        _expect_equal((summary["Result"], summary["Steps"][0]["Counts"]["Passed"], summary["Steps"][0]["JUnit"]),
                      ("Passed", 1, "build/linux-clang-debug/TestOutput/JUnit.xml"), "the black-box run's summary")
        _expect_equal(summary["Pending"], [{"File": "Tests/Unit/Core/LogTests.cpp", "Line": 3,
                                            "Name": "Log: SetFile appends", "WorkPackage": "2.4"}],
                      "the marker that the real CheckFiles.py lists")

        # A console whose encoding lacks a character of the help ('§') prints an escape instead of failing.
        environment.pop("PYTHONUTF8", None)
        environment["PYTHONIOENCODING"] = "ascii:strict"
        completed = subprocess.run([sys.executable, str(scripts / "RunTests.py"), "--help"], cwd=repository,
                                   env=environment, capture_output=True, check=False)
        _expect_equal(completed.returncode, 0, f"--help on an ASCII console; stderr:\n{completed.stderr!r}")
        _expect(b"Arch \\xa716.6" in completed.stdout and completed.stdout.isascii(), "the help escapes '\u00a7'")


def _fake_tool_main(specification: str, program: str, arguments: Sequence[str]) -> int:
    """Entry of the fake tools of the black-box case: plays program through a _FakeWorld."""
    spec = OnyxJSON.read_file(specification)
    assert isinstance(spec, dict)
    world = _FakeWorld(Path(spec["Root"]))
    for preset, tests in spec["Tests"].items():
        for test in tests:
            world.add(preset, _FakeTest(test["Name"], test["Label"], target=test.get("Target")))
    input_text = sys.stdin.read() if list(arguments[-1:]) == ["-"] else None
    result = world.run([program, *arguments], cwd=Path.cwd(), env=os.environ, input_text=input_text)
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    return result.returncode


@contextlib.contextmanager
def _isolated_git(fixture: _Fixture) -> Iterable[Path]:
    """os.environ without any user or system git configuration, for the temporary repositories of a case."""
    home = fixture.directory("Home")
    with OnyxGit.applied_environment(OnyxGit.isolated_git_environment(home)):
        yield home


def _git(root: Path, *arguments: str) -> str:
    return OnyxGit.run_git(list(arguments), root)


def _init_repository(root: Path, work_package: str) -> None:
    """Makes root a repository whose one commit carries the Work-Package: trailer work_package; build/ is ignored, as
    in this repository, so the build directories never reach a tree hash."""
    (root / ".gitignore").write_text("/build/\n", encoding="utf-8")
    _git(root, "init", "--quiet")
    _git(root, "add", "--all")
    _git(root, "commit", "--quiet", "--message", "Build: Fixture", "--message",
         f"Phase: {work_package.partition('.')[0]}\nWork-Package: {work_package}")


# Cases of --ci-job, --check-origin, --fetch-ci and --check-requirements --------------------------------------------

_FIXTURE_CI_JOBS: Final[dict[str, Any]] = {
    "FormatVersion": 1,
    "Jobs": {
        "linux-fixture": {
            "Steps": [
                {"From": "2.3", "Labels": ["unit", "lint"], "Preset": "linux-gcc-debug"},
                {"Exclude": "^Lint: slow", "From": "2.3", "Labels": ["lint"], "Preset": "linux-clang-debug"},
                {"From": "4.1", "Labels": ["editor"], "Preset": "linux-clang-debug"},
                {"From": "2.3", "Preset": "linux-clang-debug", "Tests": "^Unit: named$"},
                {"Command": ["python3", "Scripts/Fixture.py", "--check"], "From": "2.3", "Preset": "linux-clang-debug"},
            ]
        },
        "release-fixture": {
            "Steps": [{"Command": ["cmake", "--preset", "linux-gcc-dist"], "From": "10.3", "Preset": "linux-gcc-dist"}]
        },
    },
    "Type": "CiJobs",
}
"""A CiJobs document: merged and unmerged steps, an Exclude, a Tests step and a Command step."""


def _case_ci_job(fixture: _Fixture) -> None:
    def job_world(name: str) -> tuple[Path, _FakeWorld]:
        root = fixture.repository(name)
        (root / "Scripts" / "Ci").mkdir()
        OnyxJSON.write_file(root / CI_JOBS_PATH, _FIXTURE_CI_JOBS)
        world = _FakeWorld(root)
        world.add("linux-gcc-debug", _FakeTest("Lint: passes", "lint"))
        world.add("linux-clang-debug", _FakeTest("Lint: passes", "lint"),
                  _FakeTest("Lint: slow", "lint", status="Failed"),
                  _FakeTest("Unit: named", "unit", target="OnyxUnitTests"),
                  _FakeTest("Unit: other", "unit", target="OnyxUnitTests", status="Failed"))
        world.scripts["Fixture.py"] = (0, "the fixture command passed\n")
        return root, world

    # main lacks 2.3 while HEAD's history has it: the From filter and the empty-selection rule read HEAD.
    head = frozenset({"1.gate", "2.0", "2.3"})
    root, world = job_world("Merged")
    stale = world.presets.get("linux-clang-debug").test_output / "CI-linux-fixture-9" / "JUnit.xml"
    stale.parent.mkdir(parents=True)
    stale.write_text("<testsuite/>\n", encoding="utf-8")
    run = _run(root, world, fixture.git(root, merged=frozenset({"1.gate", "2.0"}), head_merged=head),
               "--ci-job", "linux-fixture")
    _expect_code(run, EXIT_PASSED, "the merged steps of a job")
    _expect_equal([event for event in world.events if event.startswith(("ctest", "script Fixture.py"))],
                  ["ctest linux-gcc-debug ^(unit|lint)$", "ctest linux-clang-debug ^(lint)$ -E ^Lint: slow",
                   "ctest linux-clang-debug -R ^Unit: named$", "script Fixture.py --check"],
                  "the steps whose From work package merged on HEAD, Exclude passed as -E")
    _expect_in("step 3 (linux-clang-debug: editor) waits for work package 4.1", run.out, "the unmerged step is named")
    runs = [call for call in world.calls if PurePosixPath(call[0]).name == "ctest" and "--output-junit" in call]
    _expect("-L" not in runs[2] and runs[2][runs[2].index("-R") + 1] == "^Unit: named$",
            "a Tests step selects no label")
    _expect(all("--schedule-random" in call for call in runs), "--ci-job implies --ci")
    _expect(not stale.exists(), "an earlier run's step directory of the job is removed")
    summary = run.summary("linux-gcc-debug", "CI-linux-fixture-1")
    _expect_equal((summary["Gate"], summary["Result"], [step["Labels"] for step in summary["Steps"]]),
                  (None, "Passed", [["unit", "lint"], ["lint"], [], []]), "the job's summary")
    _expect_equal([step["JUnit"] for step in summary["Steps"]],
                  ["build/linux-gcc-debug/TestOutput/CI-linux-fixture-1/JUnit.xml",
                   "build/linux-clang-debug/TestOutput/CI-linux-fixture-2/JUnit.xml",
                   "build/linux-clang-debug/TestOutput/CI-linux-fixture-3/JUnit.xml", None],
                  "each step's own directory")
    _expect_in("label unit has no registered test yet; allowed until work package 2.2 merges",
               _check_messages(_step_document(summary, 0), "Label selection")[1], "the empty-selection rule")
    environment = world.script_environments["Fixture.py"]
    output = world.presets.get("linux-clang-debug").test_output
    _expect_equal((environment["TMPDIR"], environment["XDG_CACHE_HOME"], environment["VK_LOADER_LAYERS_DISABLE"]),
                  (str(output / "Tmp"), str(output / "Tmp" / "Cache"), "~implicit~"),
                  "a Command step runs with its preset's verification environment")

    # Once 2.2 is on HEAD's history, unit without tests fails its step, and the job stops there.
    root, world = job_world("UnitMerged")
    run = _run(root, world, fixture.git(root, head_merged=head | {"2.2"}), "--ci-job", "linux-fixture")
    _expect_code(run, EXIT_FAILED, "a label without tests after its first-test work package merged on HEAD")
    _expect_in("label unit has no registered test, but its first-test work package 2.2 has merged", run.out, "message")
    _expect_equal([step["Result"] for step in run.summary("linux-gcc-debug", "CI-linux-fixture-1")["Steps"]],
                  ["Failed", "NotRun", "NotRun", "NotRun"], "the job stops at its first failed step")

    calls = len(world.calls)
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "release-fixture")
    _expect_code(run, EXIT_PASSED, "a job none of whose steps has merged")
    _expect_equal((world.calls[calls:], "none of its 1 steps has merged yet" in run.out), ([], True), "nothing runs")
    run = _run(root, world, fixture.git(root, head_merged=head, head=None), "--ci-job", "release-fixture")
    _expect_code(run, EXIT_ENVIRONMENT, "a job in a checkout whose HEAD names no commit")
    _expect_in("HEAD names no commit", run.err, "message")
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixtur")
    _expect_code(run, EXIT_USAGE, "an unknown job")
    _expect_in("unknown CI job 'linux-fixtur'; did you mean 'linux-fixture'?", run.err, "message")

    labels = read_test_labels(root)
    for mutate, fragment in (
        (lambda document: document["Jobs"]["linux-fixture"]["Steps"][0].update({"Tests": "^A$"}),
         "needs exactly one of Labels, Tests and Command"),
        (lambda document: document["Jobs"]["release-fixture"]["Steps"][0].update({"Exclude": "^A$"}),
         "Exclude must be a non-empty regular expression beside Labels or Tests"),
        (lambda document: document["Jobs"]["linux-fixture"]["Steps"][0].update({"Labels": ["unti"]}),
         "names the unknown label 'unti'"),
        (lambda document: document["Jobs"]["linux-fixture"]["Steps"][0].update({"From": "2.x"}),
         "From '2.x' is not a work package N.k"),
        (lambda document: document["Jobs"]["linux-fixture"]["Steps"][0].update({"Presets": "x"}),
         "has no field 'Presets'"),
        (lambda document: document["Jobs"].update({"Linux": document["Jobs"]["release-fixture"]}),
         "the job name 'Linux'"),
    ):
        document = copy.deepcopy(_FIXTURE_CI_JOBS)
        mutate(document)
        _expect_raises(lambda: parse_ci_jobs(document, "Jobs.json", labels), DataError, fragment)

    # The committed Scripts/Ci/Jobs.json is read by the same strict reader and names known presets.
    jobs = read_ci_jobs(REPOSITORY_ROOT, read_test_labels(REPOSITORY_ROOT))
    presets = read_presets(REPOSITORY_ROOT, "Linux", {})
    for steps in jobs.values():
        for step in steps:
            presets.get(step.preset)
    _expect({"linux-gcc13", "linux-clang", "linux-asan", "windows-min", "windows", "macos"} <= set(jobs),
            f"{CI_JOBS_PATH} holds the jobs of Testing.md §12: {sorted(jobs)}")

    context = _context(root, world, fixture.git(root))
    context.host_system = "Windows"
    tools = ToolReport(programs={"cmake": "/fake/bin/cmake"})
    _expect_equal(resolve_command(context, ("build/x/bin/OnyxEditor", "run"), tools),
                  [str(root / "build" / "x" / "bin" / "OnyxEditor.exe"), "run"], "a relative program on Windows")
    _expect_equal(resolve_command(context, ("cmake", "--preset", "p"), tools), ["/fake/bin/cmake", "--preset", "p"],
                  "cmake is the checked tool")
    _expect_equal(resolve_command(context, ("python3", "Scripts/Package.py"), tools)[0], sys.executable,
                  "python3 is this interpreter")


_FIXTURE_NINJA_OUTPUT: Final = (
    "[1/4] Building CXX object Onyx/CMakeFiles/Onyx.dir/A.cpp.o\n"
    "FAILED: Onyx/CMakeFiles/Onyx.dir/B.cpp.o \n"
    "/usr/bin/clang++ -IVendor/GLM -c Onyx/Source/B.cpp\n"
    "In file included from Onyx/Source/B.cpp:1:\n"
    "Vendor/GLM/VERSION:1:1: error: unknown type name 'Name'\n"
    "[2/4] Building CXX object Onyx/CMakeFiles/Onyx.dir/C.cpp.o\n"
    "FAILED: Onyx/CMakeFiles/Onyx.dir/D.cpp.o \n"
    "/usr/bin/clang++ -c Onyx/Source/D.cpp\n"
)
"""A Ninja build with two failed edges, as the build output of a fake preset (the fake adds Ninja's last line)."""

_FIXTURE_CMAKE_OUTPUT: Final = (
    "-- The C compiler identification is Clang 23.1.2\n"
    "CMake Error at cmake/OnyxTesting.cmake:30 (message):\n"
    "  OnyxTesting.cmake needs doctest_discover_tests\n"
    "Call Stack (most recent call first):\n"
    "  CMakeLists.txt:40 (include)\n"
    "\n"
    "\n"
    "-- Configuring incomplete, errors occurred!\n"
)


def _annotation_lines(output: str) -> list[str]:
    return [line for line in output.splitlines() if line.startswith("::")]


def _workflow_message(command: str) -> str:
    """The message of a '::error title=...::<message>' workflow command, its escapes undone as the runner does."""
    message = command.split("::", 2)[2]
    return message.replace("%0D", "\r").replace("%0A", "\n").replace("%25", "%")


def _case_ci_diagnostics(fixture: _Fixture) -> None:
    def job_world(name: str) -> tuple[Path, _FakeWorld]:
        root = fixture.repository(name)
        (root / "Scripts" / "Ci").mkdir()
        OnyxJSON.write_file(root / CI_JOBS_PATH, _FIXTURE_CI_JOBS)
        world = _FakeWorld(root)
        world.add("linux-gcc-debug", _FakeTest("Lint: passes", "lint"))
        world.add("linux-clang-debug", _FakeTest("Lint: passes", "lint"),
                  _FakeTest("Unit: named", "unit", target="OnyxUnitTests"))
        world.scripts["Fixture.py"] = (0, "the fixture command passed\n")
        return root, world

    head = frozenset({"1.gate", "2.0", "2.3"})
    actions = {"PATH": "/fake/bin", "GITHUB_ACTIONS": "true"}

    # A failed build: the output streams, Build.log holds all of it, the check quotes Ninja's first FAILED: block and
    # GitHub gets it as one annotation.
    root, world = job_world("BuildFailure")
    world.preset("linux-gcc-debug").build_exit = 1
    world.preset("linux-gcc-debug").build_output = _FIXTURE_NINJA_OUTPUT
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture", environ=actions)
    _expect_code(run, EXIT_BUILD, "a CI job whose build fails")
    log = world.presets.get("linux-gcc-debug").test_output / "CI-linux-fixture-1" / BUILD_LOG_NAME
    _expect_equal(log.read_text(encoding="utf-8"), _FIXTURE_NINJA_OUTPUT + "ninja: build stopped: subcommand failed.",
                  "Build.log holds the whole output")
    _expect_in("[1/4] Building CXX object Onyx/CMakeFiles/Onyx.dir/A.cpp.o\nFAILED:", run.out, "the build streams")
    result, messages = _check_messages(_step_document(run.summary("linux-gcc-debug", "CI-linux-fixture-1"), 0), "Build")
    block = ("FAILED: Onyx/CMakeFiles/Onyx.dir/B.cpp.o \n/usr/bin/clang++ -IVendor/GLM -c Onyx/Source/B.cpp\n"
             "In file included from Onyx/Source/B.cpp:1:\nVendor/GLM/VERSION:1:1: error: unknown type name 'Name'")
    _expect_equal((result, messages), ("Failed", "cmake --build --preset linux-gcc-debug exited 1; the whole output is "
                                       "in build/linux-gcc-debug/TestOutput/CI-linux-fixture-1/Build.log\n" + block),
                  "the Build check quotes the first failed edge only")
    expected = error_annotation("linux-fixture: Build", "Step 1: linux-gcc-debug: unit lint\n" + messages)
    _expect_equal(_annotation_lines(run.out), [expected], "one annotation for the failed build")
    _expect(expected.startswith("::error title=linux-fixture%3A Build::Step 1: linux-gcc-debug: unit lint%0Acmake "),
            f"the workflow command's escapes: {expected[:120]}")
    _expect("\n" not in expected and "%0AFAILED: Onyx/CMakeFiles/Onyx.dir/B.cpp.o %0A" in expected,
            "one line, with the block's line breaks escaped")

    # Without GITHUB_ACTIONS the job prints no workflow command; the log and the excerpt stay.
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture")
    _expect_code(run, EXIT_BUILD, "the failed build outside GitHub Actions")
    _expect_equal((_annotation_lines(run.out), log.is_file()), ([], True), "no annotation outside GitHub Actions")

    # A run outside --ci-job lets configure and build write to the console: no log, no excerpt, no annotation.
    run = _run(root, world, fixture.git(root, head_merged=head), "--preset", "linux-gcc-debug", "--labels", "lint",
               environ=actions)
    _expect_code(run, EXIT_BUILD, "the failed build in the run form")
    output = world.presets.get("linux-gcc-debug").test_output
    _expect_equal((_annotation_lines(run.out), (output / BUILD_LOG_NAME).exists(), "[1/4]" in run.out),
                  ([], False, False), "the run form neither captures nor annotates")
    _expect_equal(_check_messages(_step_document(run.summary("linux-gcc-debug"), 0), "Build")[1],
                  "cmake --build --preset linux-gcc-debug exited 1", "the run form's Build message")

    # A failed configure quotes its first CMake Error message, up to the next line at column 0.
    root, world = job_world("ConfigureFailure")
    world.preset("linux-gcc-debug").configure_exit = 1
    world.preset("linux-gcc-debug").configure_output = _FIXTURE_CMAKE_OUTPUT
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture", environ=actions)
    _expect_code(run, EXIT_BUILD, "a CI job whose configure fails")
    directory = world.presets.get("linux-gcc-debug").test_output / "CI-linux-fixture-1"
    _expect_equal(((directory / CONFIGURE_LOG_NAME).read_text(encoding="utf-8"), (directory / BUILD_LOG_NAME).exists()),
                  (_FIXTURE_CMAKE_OUTPUT + "CMake Error: configure failed", False), "Configure.log; no build ran")
    messages = _check_messages(_step_document(run.summary("linux-gcc-debug", "CI-linux-fixture-1"), 0), "Configure")[1]
    _expect(messages.endswith("\nCMake Error at cmake/OnyxTesting.cmake:30 (message):\n  OnyxTesting.cmake needs "
                              "doctest_discover_tests\nCall Stack (most recent call first):\n  CMakeLists.txt:40 "
                              "(include)"), f"the CMake Error block, without the lines around it:\n{messages}")
    _expect_equal(len(_annotation_lines(run.out)), 1, "one annotation for the failed configure")

    # A failed Command step logs its output and quotes its last lines when no block explains it.
    root, world = job_world("CommandFailure")
    world.scripts["Fixture.py"] = (1, "".join(f"check {number}\n" for number in range(1, 81)))
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture", environ=actions)
    _expect_code(run, EXIT_FAILED, "a CI job whose Command step fails")
    directory = world.presets.get("linux-clang-debug").test_output / "CI-linux-fixture-4"
    _expect_equal(len((directory / COMMAND_LOG_NAME).read_text(encoding="utf-8").splitlines()), 80, "Command.log")
    summary = run.summary("linux-gcc-debug", "CI-linux-fixture-1")
    messages = _check_messages(_step_document(summary, 3), "python3 Scripts/Fixture.py --check")[1].splitlines()
    _expect_equal((messages[1], messages[-1], len(messages)), ("check 21", "check 80", 1 + EXCERPT_LINES),
                  "the last 60 lines")
    _expect_equal(len(_annotation_lines(run.out)), 1, "one annotation for the failed command")

    # Failed tests: one annotation each with result, label and output tail, at most 8, then one that counts the rest.
    root, world = job_world("TestFailures")
    world.add("linux-gcc-debug", *(_FakeTest(f"Unit: fails {number}", "unit", status="Failed",
                                             output=f"TestCase {number}\nCHECK( {number} == 0 ) is NOT correct!\n")
                                   for number in range(10)))
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture", environ=actions)
    _expect_code(run, EXIT_FAILED, "a CI job whose tests fail")
    lines = _annotation_lines(run.out)
    _expect_equal(len(lines), MAX_ANNOTATIONS, "8 test annotations and one for the rest")
    message = "Failed (label unit; step 1: linux-gcc-debug: unit lint)\nTestCase 0\nCHECK( 0 == 0 ) is NOT correct!"
    _expect_equal(lines[0], error_annotation("linux-fixture: Unit: fails 0", message), "a failed test's annotation")
    _expect(lines[-1].startswith("::error title=linux-fixture%3A and 2 more::2 more failures, listed in the job log "
                                 "and Summary.json:%0AUnit: fails 8%0AUnit: fails 9"), f"the last one: {lines[-1]}")

    # A failed test's long output: its annotation keeps the first line and the end of the output within the bound
    # that GitHub's runner keeps (4096 UTF-16 code units), and marks the cut.
    root, world = job_world("LongTestOutput")
    long_output = "".join(f"line {number}: {'x' * 300}\n" for number in range(39)) + "the end of the output\n"
    world.add("linux-gcc-debug", _FakeTest("Unit: fails loudly", "unit", status="Failed", output=long_output))
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixture", environ=actions)
    _expect_code(run, EXIT_FAILED, "a CI job whose test fails with a long output")
    message = _workflow_message(_annotation_lines(run.out)[0])
    _expect(len(message.encode("utf-16-le")) // 2 <= ANNOTATION_MESSAGE_UNITS, f"bounded: {len(message)} units")
    _expect(message.startswith("Failed (label unit; step 1: linux-gcc-debug: unit lint)\n[...]\nline ")
            and message.endswith("\nthe end of the output"), f"the first line and the end of the output: {message}")
    failures = _step_document(run.summary("linux-gcc-debug", "CI-linux-fixture-1"), 0)["Failures"]
    _expect(str(failures[0]["OutputTail"]).rstrip("\n").endswith("the end of the output")
            and len(str(failures[0]["OutputTail"])) > ANNOTATION_MESSAGE_UNITS, "Summary.json keeps the whole tail")

    # An error that ends the job before its checks is annotated too.
    run = _run(root, world, fixture.git(root, head_merged=head), "--ci-job", "linux-fixtur", environ=actions)
    _expect_code(run, EXIT_USAGE, "an unknown job")
    _expect_equal(_annotation_lines(run.out)[:1], [error_annotation("linux-fixtur: RunTests.py", (
        "unknown CI job 'linux-fixtur'; did you mean 'linux-fixture'? (Scripts/Ci/Jobs.json has linux-fixture, "
        "release-fixture)"))], "the fatal error's annotation")
    run = _run(root, world, fixture.git(root, head_merged=head), "--preset", "linux-fixtur", environ=actions)
    _expect_equal((run.code, _annotation_lines(run.out)), (EXIT_USAGE, []), "no annotation outside --ci-job")

    # The workflow-command escapes of the toolkit, and the bounds of an excerpt.
    _expect_equal((escape_workflow_data("a:b,c%d\r\ne"), escape_workflow_property("a:b,c%d\r\ne")),
                  ("a:b,c%25d%0D%0Ae", "a%3Ab%2Cc%25d%0D%0Ae"), "escapeData and escapeProperty")
    many = [f"line {number}" for number in range(100)]
    _expect_equal(bounded_excerpt(many).splitlines(), many[:EXCERPT_LINES] + ["[...]"], "at most 60 lines")
    wide = bounded_excerpt(["x" * 5000, "y" * 5000])
    _expect(len(wide.encode("utf-8")) <= EXCERPT_BYTES + 20 and wide.endswith("[...]"), "at most 8 KiB")
    _expect_equal(bounded_excerpt(["z" * 2000]), "z" * EXCERPT_LINE_CHARACTERS + " [...]", "a long line is cut")
    _expect_equal((ninja_failure_block(["[1/2] ok", "ninja: no work to do."]), cmake_error_block(["-- done"])),
                  (None, None), "no block in output without one")
    _expect_equal(failure_excerpt(None, "a\nb\n", (ninja_failure_block,)), "a\nb", "the tail without a block")
    _expect_equal(ninja_failure_block(["FAILED: x", *(f"{number}" for number in range(100))]),
                  ["FAILED: x", *(f"{number}" for number in range(EXCERPT_LINES))], "a block stops after 61 lines")

    # A 'CMake Error: ' message (cmSystemTools::Error) goes on at column 0 up to a blank, '-- ' or 'CMake ' line.
    presets = ["-- preamble", "CMake Error: Could not read presets from D:/a/Onyx/Onyx:",
               'Invalid preset: "windows-msvc-debug"', "", "CMake Error: a second message"]
    _expect_equal(cmake_error_block(presets), presets[1:3], "the presets error with its reason")
    generator = ["CMake Error: Error: generator : Ninja",
                 "Does not match the generator used previously: Unix Makefiles",
                 "Either remove the CMakeCache.txt file and CMakeFiles directory or choose a different binary "
                 "directory.",
                 "-- Configuring incomplete, errors occurred!"]
    _expect_equal(cmake_error_block(generator), generator[:3], "the generator mismatch with its reason")
    located = ["CMake Error at CMakeLists.txt:3 (message):", "  why", "Unindented text"]
    _expect_equal(cmake_error_block(located), located[:2], "a 'CMake Error at' message ends at column 0")

    # Annotation messages fit the 4096 UTF-16 code units that GitHub's runner keeps: whole lines and a marked cut.
    def units(text: str) -> int:
        return len(text.encode("utf-16-le")) // 2

    short = "Step 1: a short message\nwith two lines"
    _expect_equal(annotation_message(short), short, "a short message stays whole")
    head = annotation_message("\n".join(f"{number:03d} {'h' * 96}" for number in range(100)))
    _expect(units(head) <= ANNOTATION_MESSAGE_UNITS and head.startswith("000 h") and head.endswith("h\n[...]"),
            f"the first lines and the marker: {head[-40:]!r}")
    tail_lines = [f"{number:03d} {'t' * 96}" for number in range(99)]
    tail = annotation_message("\n".join(["Failed (label unit)", *tail_lines]), keep_end=True)
    _expect(units(tail) <= ANNOTATION_MESSAGE_UNITS and tail.startswith("Failed (label unit)\n[...]\n")
            and tail.endswith("098 " + "t" * 96), f"the first line and the last lines: {tail[:60]!r}")
    wide = annotation_message("\U0001d11e" * 3000)
    _expect(units(wide) <= ANNOTATION_MESSAGE_UNITS and wide.endswith("\U0001d11e\n[...]"),
            "a line beyond the bound is cut in UTF-16 code units")


def _case_subprocess_streaming(fixture: _Fixture) -> None:
    """SubprocessRunner with echo, log and tail_lines on a real child: merged streams, UTF-8 with replacement, LF."""
    directory = fixture.directory("Streaming")
    child = ("import sys\n"
             "sys.stderr.buffer.write(b'from stderr\\n')\n"
             "sys.stderr.flush()\n"
             "out = sys.stdout.buffer\n"
             "out.write(b'caf\\xe9 \\xe2\\x86\\x92\\r\\n')\n"
             "for index in range(300):\n"
             "    out.write(b'line %d\\n' % index)\n"
             "out.write(b'last line without a newline')\n"
             "sys.exit(3)\n")
    echo = io.StringIO()
    log = directory / "Child.log"
    result = SubprocessRunner().run([sys.executable, "-c", child], cwd=directory, env=dict(os.environ), echo=echo,
                                    log=log, tail_lines=CAPTURE_TAIL_LINES)
    lines = (["from stderr\n", "caf� →\n"] + [f"line {index}\n" for index in range(300)]
             + ["last line without a newline"])
    _expect_equal(result.returncode, 3, "the child's exit code")
    _expect_equal(log.read_bytes(), "".join(lines).encode("utf-8"), "the log: every line, UTF-8, LF, invalid bytes "
                  "replaced")
    _expect_equal(echo.getvalue(), "".join(lines), "every line is echoed")
    _expect_equal((result.stdout, result.stderr), ("".join(lines[-CAPTURE_TAIL_LINES:]), ""),
                  "only the last 200 lines stay")
    missing = SubprocessRunner().run([str(directory / "NoSuchProgram")], cwd=directory, env=dict(os.environ),
                                     log=directory / "Missing.log", tail_lines=CAPTURE_TAIL_LINES)
    _expect_equal((missing.returncode, missing.stderr), (127, f"{directory / 'NoSuchProgram'}: not found"),
                  "a program that cannot start")
    _expect_equal(failure_excerpt(directory / "Missing.log", missing.tail(CAPTURE_TAIL_LINES), ()),
                  f"{directory / 'NoSuchProgram'}: not found", "its excerpt names it")

    # A process that the child starts inherits the output pipe and outlives the child: the run returns once the drain
    # time after the child's exit has passed, says why in the output and the log, and records nothing after that. The
    # grandchild gets the pipe as its stdout explicitly (on Windows Popen passes a pipe on only so), and it waits for a
    # release file (at most 600 s), so it still holds the pipe when the run returns.
    release = directory / "Release"
    grandchild = ("import os, sys, time\n"
                  "deadline = time.monotonic() + 600\n"
                  "while not os.path.exists(sys.argv[1]) and time.monotonic() < deadline:\n"
                  "    time.sleep(0.05)\n"
                  "print('grandchild released', flush=True)\n")
    parent = ("import subprocess, sys\n"
              f"subprocess.Popen([sys.executable, '-c', {grandchild!r}, sys.argv[1]], stdin=subprocess.DEVNULL,\n"
              "                 stdout=sys.stdout, stderr=subprocess.STDOUT)\n"
              "print('child done', flush=True)\n")
    held_echo = io.StringIO()
    try:
        held = SubprocessRunner(drain_seconds=0.2).run(
            [sys.executable, "-c", parent, os.fspath(release)], cwd=directory, env=dict(os.environ), echo=held_echo,
            log=directory / "Held.log", tail_lines=CAPTURE_TAIL_LINES)
    finally:
        release.write_text("released\n", encoding="utf-8")
    notice = "but a process that it started still holds its output pipe, so reading stopped 0.2 seconds after that exit"
    _expect_equal(held.returncode, 0, "the child's exit code while its grandchild holds the pipe")
    _expect("child done\n" in held.stdout and notice in held.stdout, f"the output says why: {held.stdout!r}")
    _expect(notice in (directory / "Held.log").read_text(encoding="utf-8") and notice in held_echo.getvalue(),
            "the log and the echo say why")
    # The released grandchild prints and exits, and the reader thread then reaches the end of the pipe and ends,
    # having recorded nothing after the run returned.
    for thread in threading.enumerate():
        if thread.name == "RunTests output":
            thread.join(60)
    _expect(not any(thread.name == "RunTests output" for thread in threading.enumerate()), "the reader thread ended")
    late = held_echo.getvalue() + (directory / "Held.log").read_text(encoding="utf-8")
    _expect("grandchild released" not in late, f"nothing is recorded after the run returned: {late!r}")

    # A console in a code page without the character writes an escape instead of raising UnicodeEncodeError.
    strict = io.TextIOWrapper(io.BytesIO(), encoding="cp1252")
    _expect_raises(lambda: strict.write("V0 → V1\n"), UnicodeEncodeError, "can't encode")
    raw = io.BytesIO()
    stream = io.TextIOWrapper(raw, encoding="cp1252")
    configure_console(stream, io.StringIO())
    stream.write("V0 → V1, § kept\n")
    stream.flush()
    _expect_equal((raw.getvalue(), stream.encoding), (b"V0 \\u2192 V1, \xa7 kept\n", "cp1252"),
                  "backslash escapes in the stream's own encoding")


def _case_fetch_ci_annotations(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    git = fixture.git(root)
    results = world.presets.get(CI_RESULTS_PRESET).test_output / "CI"
    github = _FakeGitHub(_FakeClock())
    github.jobs = [("linux-gcc13", "success"), ("macos", "failure"), ("windows", "failure"),
                   ("windows-min", "cancelled"), ("zz-unreadable", "failure")]
    github.annotations[2] = [
        {"annotation_level": "failure", "blob_href": "https://github.com/o/r/blob/c/.github", "end_column": None,
         "end_line": 1, "message": "Step 1: macos-debug: unit\ncmake --build --preset macos-debug exited 3",
         "path": ".github", "raw_details": None, "start_column": None, "start_line": 1, "title": "macos: Build"},
        {"annotation_level": "failure", "end_line": 39, "message": "Process completed with exit code 3.",
         "path": ".github", "start_line": 39, "title": None},
    ]
    github.annotation_refusals[3] = 403
    github.annotations[5] = {"message": "not a list"}
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=github.clock)
    _expect_code(run, EXIT_FAILED, "a run with failed jobs")
    reads = [request.url for request in github.requests if "/check-runs/" in request.url]
    _expect_equal(reads, [f"{GITHUB_API_ROOT}/repos/{_FAKE_REPOSITORY}/check-runs/{number}/annotations?per_page=100"
                          for number in (2, 3, 4, 5)], "one request for each job that did not succeed, by name")
    _expect_in("Annotations of macos (failure, " + f"{github.run_url()}/job/2):\n"
               "  failure: macos: Build [.github:1]\n"
               "    Step 1: macos-debug: unit\n"
               "    cmake --build --preset macos-debug exited 3\n"
               "  failure: (no title) [.github:39]\n"
               "    Process completed with exit code 3.\n"
               "  (2 annotations, written to build/linux-clang-debug/TestOutput/CI/macos.Annotations.json)\n",
               run.out, "the annotations under their job")
    _expect_in("Annotations of windows (failure, ", run.out, "the refused job")
    _expect_in("answered 403 Forbidden", run.out, "the refusal is printed and the fetch goes on")
    _expect_in("  none (written to build/linux-clang-debug/TestOutput/CI/windows-min.Annotations.json)", run.out,
               "a cancelled job without annotations")
    _expect_in("is not a list of annotations", run.out, "an unreadable answer")
    path = results / "macos.Annotations.json"
    _expect_equal(OnyxJSON.read_file(path), {
        "Annotations": [
            {"EndLine": 1, "Level": "failure", "Message": "Step 1: macos-debug: unit\ncmake --build --preset "
             "macos-debug exited 3", "Path": ".github", "RawDetails": "", "StartLine": 1, "Title": "macos: Build"},
            {"EndLine": 39, "Level": "failure", "Message": "Process completed with exit code 3.", "Path": ".github",
             "RawDetails": "", "StartLine": 39, "Title": ""},
        ],
        "CheckRun": 2, "FormatVersion": 1, "Job": "macos", "Type": CI_ANNOTATIONS_TYPE}, "the annotations document")
    text = path.read_text(encoding="utf-8")
    _expect_equal(text, OnyxJSON.dumps(OnyxJSON.loads(text)), "written in the canonical layout")
    _expect_equal(sorted(entry.name for entry in results.iterdir()),
                  ["linux-gcc13.json", "macos.Annotations.json", "macos.json", "windows-min.Annotations.json",
                   "windows-min.json", "windows.json", "zz-unreadable.json"], "no file for a refused or unreadable one")
    _expect_equal(read_ci_job_result(results / "macos.json", "macos.json").document()["Conclusion"], "failure",
                  "the CiJobResult is unchanged by the annotations")
    _expect_raises(lambda: parse_annotations([{"annotation_level": "error", "message": "m"}], "u"), GitHubError,
                   "without an annotation_level")

    # <job>.Annotations.json never overwrites another job's result, also where letter case is ignored.
    github = _FakeGitHub(_FakeClock())
    github.jobs = [("macos", "failure"), ("Macos.annotations", "success")]
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=github.clock)
    _expect_code(run, EXIT_FAILED, "a job named like another job's annotations")
    _expect_in("the job 'Macos.annotations' of", run.err, "the colliding job")
    _expect_in("would share its file Macos.annotations.json with the annotations of the job 'macos'", run.err,
               "message")


class _FakeClock:
    """A monotonic clock that only sleep() advances; every sleep is recorded."""

    def __init__(self) -> None:
        self.now = 0.0
        self.sleeps: list[float] = []

    def __call__(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.sleeps.append(seconds)
        self.now += seconds


def _http_headers(values: Mapping[str, str]) -> email.message.Message:
    headers = email.message.Message()
    for key, value in values.items():
        headers[key] = value
    return headers


class _FakeHttpResponse:
    """What urllib's opener returns for a 2xx answer: status, headers, read() and the context manager protocol."""

    def __init__(self, status: int, body: bytes, headers: Mapping[str, str]) -> None:
        self.status = status
        self.headers = _http_headers(headers)
        self._body = body

    def read(self) -> bytes:
        return self._body

    def __enter__(self) -> _FakeHttpResponse:
        return self

    def __exit__(self, *details: object) -> None:
        return None


@dataclass(frozen=True)
class _FakeRequest:
    url: str
    headers: dict[str, str]
    time: float


_FAKE_RUN_ID: Final = 7001
_FAKE_REPOSITORY: Final = "onyx-fixture/onyx"


class _FakeGitHub:
    """A stubbed urllib opener playing GitHub's REST API for one repository: GET /repos/<o>/<r>, the workflow runs of a
    commit (the ci.yml run's status follows timeline on the fake clock), the run's jobs, which it refuses to list
    before the run completed, and the annotations of a job's check run (the job's id; annotation_refusals answers
    that status instead). failure makes every request answer that status with those headers, network_failure raise
    URLError. Each request is recorded with its headers (lower-case names) and the clock's time."""

    def __init__(self, clock: _FakeClock | None = None) -> None:
        self.clock = clock if clock is not None else _FakeClock()
        self.private = False
        self.head = "c" * 40
        self.timeline: list[tuple[float, str | None]] = [(0.0, "completed")]
        self.jobs: list[tuple[str, str]] = [("linux-gcc13", "success"), ("windows", "success")]
        self.failure: tuple[int, dict[str, str]] | None = None
        self.network_failure = False
        self.annotations: dict[int, Any] = {}
        self.annotation_refusals: dict[int, int] = {}
        self.requests: list[_FakeRequest] = []

    def open(self, fullurl: Any, data: Any = None, timeout: float | None = None) -> _FakeHttpResponse:
        if not isinstance(fullurl, urllib.request.Request) or timeout is None:
            raise _CaseFailure("a GitHub request must be a urllib Request with a timeout")
        url = fullurl.full_url
        self.requests.append(_FakeRequest(url, {key.lower(): value for key, value in fullurl.header_items()},
                                          self.clock.now))
        if self.network_failure:
            raise urllib.error.URLError("[Errno -3] Temporary failure in name resolution")
        if self.failure is not None:
            status, headers = self.failure
            raise urllib.error.HTTPError(url, status, http.client.responses.get(status, ""), _http_headers(headers),
                                         io.BytesIO(b'{"message": "Fixture refusal"}'))
        parts = urllib.parse.urlsplit(url)
        if parts.scheme != "https" or parts.hostname != GITHUB_API_HOST:
            raise _CaseFailure(f"a request outside {GITHUB_API_ROOT}: {url}")
        query = dict(urllib.parse.parse_qsl(parts.query))
        base = f"/repos/{_FAKE_REPOSITORY}"
        if parts.path == base:
            return self._json({"full_name": _FAKE_REPOSITORY, "private": self.private})
        if parts.path == f"{base}/actions/runs":
            return self._json(self._runs(query))
        if parts.path == f"{base}/actions/runs/{_FAKE_RUN_ID}/jobs":
            return self._json(self._jobs(query))
        annotations = re.fullmatch(rf"{re.escape(base)}/check-runs/([1-9][0-9]*)/annotations", parts.path)
        if annotations is not None:
            check_run = int(annotations.group(1))
            if query != {"per_page": str(ANNOTATIONS_PER_PAGE)}:
                raise _CaseFailure(f"the annotations are read in one page of {ANNOTATIONS_PER_PAGE}: {url}")
            status = self.annotation_refusals.get(check_run)
            if status is not None:
                raise urllib.error.HTTPError(url, status, http.client.responses.get(status, ""), _http_headers({}),
                                             io.BytesIO(b'{"message": "Fixture refusal"}'))
            return self._json(self.annotations.get(check_run, []))
        raise urllib.error.HTTPError(url, 404, "Not Found", _http_headers({}), io.BytesIO(b'{"message": "Not Found"}'))

    def status(self) -> str | None:
        current: str | None = None
        for start, status in self.timeline:
            if self.clock.now >= start:
                current = status
        return current

    def run_url(self) -> str:
        return f"https://github.com/{_FAKE_REPOSITORY}/actions/runs/{_FAKE_RUN_ID}"

    def _runs(self, query: Mapping[str, str]) -> dict[str, Any]:
        # Another workflow's run of the same commit and a ci.yml run of another commit are never the run of HEAD.
        runs: list[dict[str, Any]] = [
            {"conclusion": "failure", "event": "push", "head_sha": self.head, "html_url": "https://github.com/o/r/1",
             "id": 9001, "path": ".github/workflows/other.yml", "status": "completed"},
            {"conclusion": "failure", "event": "push", "head_sha": "d" * 40, "html_url": "https://github.com/o/r/2",
             "id": 9002, "path": CI_WORKFLOW_PATH, "status": "completed"},
        ]
        status = self.status()
        if status is not None:
            runs.append({"conclusion": "success" if status == "completed" else None, "event": "push",
                         "head_sha": self.head, "html_url": self.run_url(), "id": _FAKE_RUN_ID,
                         "path": CI_WORKFLOW_PATH, "status": status})
        if "head_sha" in query:
            runs = [run for run in runs if run["head_sha"] == query["head_sha"]]
        return {"total_count": len(runs), "workflow_runs": runs}

    def _jobs(self, query: Mapping[str, str]) -> dict[str, Any]:
        if self.status() != "completed":
            raise _CaseFailure("the jobs were read before the run completed")
        per_page = int(query.get("per_page", "30"))
        page = int(query.get("page", "1"))
        first = (page - 1) * per_page
        jobs = [
            {"conclusion": conclusion, "head_sha": self.head, "html_url": f"{self.run_url()}/job/{number}",
             "id": number, "name": name, "run_id": _FAKE_RUN_ID, "status": "completed"}
            for number, (name, conclusion) in enumerate(self.jobs[first:first + per_page], start=first + 1)
        ]
        return {"jobs": jobs, "total_count": len(self.jobs)}

    @staticmethod
    def _json(document: Any) -> _FakeHttpResponse:
        return _FakeHttpResponse(200, OnyxJSON.dumps_compact(document).encode("utf-8"),
                                 {"Content-Type": "application/json; charset=utf-8", "X-RateLimit-Remaining": "59"})


def _written_nowhere(root: Path, secret: str) -> bool:
    data = secret.encode("utf-8")
    return not any(data in path.read_bytes() for path in root.rglob("*") if path.is_file())


_FIXTURE_TOKEN: Final = "fixture-token-7c1e94b2"
_REFUSALS: Final[tuple[tuple[int, dict[str, str], str], ...]] = (
    (401, {}, "answered 401 Unauthorized"),
    (403, {}, "answered 403 Forbidden"),
    (404, {}, "answered 404 Not Found"),
    (403, {"X-RateLimit-Remaining": "0", "X-RateLimit-Reset": "1796000000"}, "rate limit is reached"),
    (429, {"Retry-After": "60"}, "rate limit is reached"),
)
"""The refusals of Arch D117 that name ONYX_CI_TOKEN: 401, 403, 404 and an exhausted rate limit (403 with
x-ratelimit-remaining 0, or 429)."""


def _case_check_origin(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    git = fixture.git(root)
    for url in (f"https://github.com/{_FAKE_REPOSITORY}", f"https://github.com/{_FAKE_REPOSITORY}.git",
                f"git@github.com:{_FAKE_REPOSITORY}", f"git@github.com:{_FAKE_REPOSITORY}.git",
                f"ssh://git@github.com/{_FAKE_REPOSITORY}", f"ssh://git@github.com/{_FAKE_REPOSITORY}.git"):
        github = _FakeGitHub()
        run = _run(root, world, git, "--check-origin", "origin", url, opener=github)
        _expect_code(run, EXIT_PASSED, f"a public repository at {url}")
        _expect_equal([request.url for request in github.requests], [f"{GITHUB_API_ROOT}/repos/{_FAKE_REPOSITORY}"],
                      f"{url}: one GET of the repository")
        headers = github.requests[0].headers
        _expect_equal((headers.get("authorization"), headers.get("accept"), headers.get("x-github-api-version"),
                       headers.get("user-agent")),
                      (None, "application/vnd.github+json", GITHUB_API_VERSION, GITHUB_USER_AGENT),
                      f"{url}: the request headers, unauthenticated without ONYX_CI_TOKEN")
        _expect_in("is public", run.out, "the passing message")

    github = _FakeGitHub()
    github.private = True
    run = _run(root, world, git, "--check-origin", "origin", f"https://github.com/{_FAKE_REPOSITORY}", opener=github)
    _expect_code(run, EXIT_ENVIRONMENT, "a private repository")
    _expect_in("is private", run.err, "message")

    for url in ("https://gitlab.com/onyx-fixture/onyx.git", "http://github.com/onyx-fixture/onyx",
                "https://github.com.example.org/onyx-fixture/onyx", "https://github.com/onyx-fixture",
                "https://github.com/onyx-fixture/onyx/tree/main", "git@gitlab.com:onyx-fixture/onyx.git",
                "/srv/git/onyx.git", "https://github.com/onyx-fixture/..", "ssh://git@github.com:22/onyx-fixture/onyx",
                "https://token-in-url-5e3a@github.com/onyx-fixture/onyx.git"):
        github = _FakeGitHub()
        run = _run(root, world, git, "--check-origin", "origin", url, opener=github)
        _expect_code(run, EXIT_ENVIRONMENT, f"the URL {url}")
        _expect_equal(github.requests, [], f"{url}: no request")
        _expect_in("only a GitHub repository URL is accepted", run.err, url)
        _expect("token-in-url-5e3a" not in run.out + run.err, "a credential in a remote URL is never printed")

    for status, headers, fragment in _REFUSALS:
        for environ in ({"PATH": "/fake/bin"}, {"PATH": "/fake/bin", CI_TOKEN_VARIABLE: _FIXTURE_TOKEN}):
            github = _FakeGitHub()
            github.failure = (status, headers)
            run = _run(root, world, git, "--check-origin", "origin", f"git@github.com:{_FAKE_REPOSITORY}.git",
                       environ=environ, opener=github)
            what = f"{status} {headers} {'with' if CI_TOKEN_VARIABLE in environ else 'without'} the token"
            _expect_code(run, EXIT_ENVIRONMENT, what)
            _expect_in(fragment, run.err, what)
            _expect_in(CI_TOKEN_VARIABLE, run.err, f"{what}: the message names ONYX_CI_TOKEN")
            sent = github.requests[0].headers.get("authorization")
            _expect_equal(sent, f"Bearer {_FIXTURE_TOKEN}" if CI_TOKEN_VARIABLE in environ else None,
                          f"{what}: the token is sent only when set")
            _expect(_FIXTURE_TOKEN not in run.out + run.err, f"{what}: the token is never printed")
    github = _FakeGitHub()
    github.failure = (403, {"X-RateLimit-Remaining": "0", "X-RateLimit-Reset": "1796000000"})
    run = _run(root, world, git, "--check-origin", "origin", f"https://github.com/{_FAKE_REPOSITORY}", opener=github)
    _expect_in("resets at 2026-11-30 00:53:20 UTC", run.err, "the rate limit's reset time")

    github = _FakeGitHub()
    github.network_failure = True
    run = _run(root, world, git, "--check-origin", "origin", f"https://github.com/{_FAKE_REPOSITORY}", opener=github)
    _expect_code(run, EXIT_ENVIRONMENT, "a network failure")
    _expect_in("could not be reached", run.err, "message")

    github = _FakeGitHub()
    run = _run(root, world, git, "--check-origin", "origin", f"https://github.com/{_FAKE_REPOSITORY}",
               environ={"PATH": "/fake/bin", CI_TOKEN_VARIABLE: _FIXTURE_TOKEN}, opener=github)
    _expect_code(run, EXIT_PASSED, "a public repository read with the token")
    _expect_equal(github.requests[0].headers.get("authorization"), f"Bearer {_FIXTURE_TOKEN}", "the bearer token")
    _expect(_FIXTURE_TOKEN not in run.out + run.err and _written_nowhere(root, _FIXTURE_TOKEN),
            "the token is neither printed nor written")

    # The real opener follows a redirect only within https://api.github.com/, and never with the token.
    handler = GitHubRedirectHandler()
    request = github_request(f"{GITHUB_API_ROOT}/repos/{_FAKE_REPOSITORY}", _FIXTURE_TOKEN)
    moved = handler.redirect_request(request, None, 301, "Moved Permanently", _http_headers({}),
                                     f"{GITHUB_API_ROOT}/repositories/42")
    _expect(moved is not None and moved.full_url == f"{GITHUB_API_ROOT}/repositories/42", "a redirect within the API")
    assert moved is not None
    _expect("authorization" not in {key.lower() for key, _ in moved.header_items()}, "no token after a redirect")
    for target in ("https://example.org/repositories/42", "http://api.github.com/repositories/42"):
        _expect(handler.redirect_request(request, None, 301, "Moved Permanently", _http_headers({}), target) is None,
                f"a redirect to {target} is refused")


def _case_fetch_ci(fixture: _Fixture) -> None:
    root = fixture.repository()
    world = _FakeWorld(root)
    git = fixture.git(root)
    results = world.presets.get(CI_RESULTS_PRESET).test_output / "CI"
    results.mkdir(parents=True)
    stale = results / "removed-job.json"
    stale.write_text("{}\n", encoding="utf-8")

    # Queued after 5 minutes, running after 10, completed after 20: the runs are read once every 5 minutes, the jobs
    # only once the run completed, one request per 100 jobs, without an Authorization header.
    clock = _FakeClock()
    github = _FakeGitHub(clock)
    github.timeline = [(0.0, None), (300.0, "queued"), (600.0, "in_progress"), (1200.0, "completed")]
    github.jobs = [(f"job-{number:03d}", "success") for number in range(1, 102)]
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=clock)
    _expect_code(run, EXIT_PASSED, "a run that completes after 20 minutes")
    run_reads = [request for request in github.requests if "/actions/runs?" in request.url]
    job_reads = [request for request in github.requests if "/jobs?" in request.url]
    _expect_equal([request.time for request in run_reads], [0.0, 300.0, 600.0, 900.0, 1200.0],
                  "the run is read once every 5 minutes")
    _expect_equal([request.time for request in job_reads], [1200.0, 1200.0], "the jobs: once completed, two pages")
    _expect_in(f"head_sha={'c' * 40}", run_reads[0].url, "the runs of HEAD's commit")
    _expect(all("authorization" not in request.headers for request in github.requests), "unauthenticated requests")
    _expect(not stale.exists(), "the results of an earlier fetch are replaced")
    _expect_equal(len(list(results.iterdir())), 101, "one CiJobResult per job")
    path = results / "job-001.json"
    _expect_equal(OnyxJSON.read_file(path), {"Commit": "c" * 40, "Conclusion": "success", "FormatVersion": 1,
                                             "Job": "job-001", "Type": CI_RESULT_TYPE,
                                             "Url": f"{github.run_url()}/job/1"}, "a CiJobResult")
    text = path.read_text(encoding="utf-8")
    _expect_equal(text, OnyxJSON.dumps(OnyxJSON.loads(text)), "written in the canonical layout")

    # With ONYX_CI_TOKEN every request carries it, nothing prints or writes it; a failed job exits 1.
    clock = _FakeClock()
    github = _FakeGitHub(clock)
    github.jobs = [("linux-gcc13", "success"), ("macos", "failure")]
    run = _run(root, world, git, "--fetch-ci", environ={"PATH": "/fake/bin", CI_TOKEN_VARIABLE: _FIXTURE_TOKEN},
               opener=github, clock=clock)
    _expect_code(run, EXIT_FAILED, "a run with a failed job")
    _expect(all(request.headers.get("authorization") == f"Bearer {_FIXTURE_TOKEN}" for request in github.requests),
            "the token goes with every request")
    _expect(_FIXTURE_TOKEN not in run.out + run.err and _written_nowhere(root, _FIXTURE_TOKEN),
            "the token is neither printed nor written")
    _expect_equal(read_ci_job_result(results / "macos.json", "macos.json").conclusion, "failure", "the failed job")
    _expect_in("did not succeed (macos)", run.out, "the failed job is named")

    # No run of HEAD 15 minutes after the start: exit 4 with the Actions URL after four reads.
    clock = _FakeClock()
    github = _FakeGitHub(clock)
    github.timeline = [(0.0, None)]
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=clock)
    _expect_code(run, EXIT_ENVIRONMENT, "no run of HEAD")
    _expect_in(f"https://github.com/{_FAKE_REPOSITORY}/actions", run.err, "the repository's Actions URL")
    _expect_equal(([request.time for request in github.requests], clock.now), ([0.0, 300.0, 600.0, 900.0], 900.0),
                  "four reads in 15 minutes")

    # A run that has not completed 6 hours after the start: exit 4 with its URL; the jobs are never read.
    clock = _FakeClock()
    github = _FakeGitHub(clock)
    github.timeline = [(0.0, "queued"), (600.0, "in_progress")]
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=clock)
    _expect_code(run, EXIT_ENVIRONMENT, "a run that never completes")
    _expect_in(github.run_url(), run.err, "the run's URL")
    times = [request.time for request in github.requests]
    _expect(all(later - earlier >= FETCH_POLL_SECONDS for earlier, later in zip(times, times[1:])),
            "at most one read every 5 minutes")
    _expect_equal((len(times), times[-1]), (73, FETCH_COMPLETION_SECONDS), "reads until 6 hours after the start")
    _expect(not any("/jobs" in request.url for request in github.requests), "no jobs request")

    for status, headers, fragment in _REFUSALS:
        clock = _FakeClock()
        github = _FakeGitHub(clock)
        github.failure = (status, headers)
        run = _run(root, world, git, "--fetch-ci", opener=github, clock=clock)
        _expect_code(run, EXIT_ENVIRONMENT, f"--fetch-ci with {status} {headers}")
        _expect_in(fragment, run.err, f"{status}")
        _expect_in(CI_TOKEN_VARIABLE, run.err, f"{status}: the message names ONYX_CI_TOKEN")
    github = _FakeGitHub()
    github.network_failure = True
    run = _run(root, world, git, "--fetch-ci", opener=github, clock=_FakeClock())
    _expect_code(run, EXIT_ENVIRONMENT, "--fetch-ci after a network failure")

    for remotes, fragment in (({}, "has no remote 'origin'"),
                              ({"origin": "https://gitlab.com/o/r.git"}, "not a GitHub repository URL")):
        github = _FakeGitHub()
        run = _run(root, world, fixture.git(root, remotes=remotes), "--fetch-ci", opener=github, clock=_FakeClock())
        _expect_code(run, EXIT_ENVIRONMENT, fragment)
        _expect_in(fragment, run.err, "message")
        _expect_equal(github.requests, [], f"{fragment}: no request")


def _case_git_facts(fixture: _Fixture) -> None:
    """The git questions of --ci-job, --fetch-ci and --check-requirements through Scripts/OnyxGit.py in a temporary
    repository, and --check-requirements end to end with them: the phase from HEAD's trailer, HEAD's
    docs/Decisions.md beside the working tree's."""
    with _isolated_git(fixture):
        repository = fixture.repository("GitFacts")
        decisions = repository / DECISIONS_PATH
        decisions.parent.mkdir(parents=True)
        decisions.write_text("# Onyx Decision Log\n\n## 2026-12-02 — Phase 1 gate\n\nFixture.\n", encoding="utf-8")
        (repository / REQUIREMENTS_PATH).write_text(
            "| ID | Text | Design | Closes | Proofs |\n|---|---|---|---|---|\n"
            "| B4 | x | y | 1 | `Decision Phase 1 gate` |\n| B6 | x | y | 2 | `Decision Phase 2 gate` |\n",
            encoding="utf-8")
        _init_repository(repository, "2.0")
        for tag in ("phase-1", "phase-1-rc", "phase-02"):
            _git(repository, "tag", tag)
        _git(repository, "checkout", "--quiet", "-b", "wp/2.3-tooling")
        _git(repository, "commit", "--quiet", "--allow-empty", "--message", "Tools: Fixture",
             "--message", "Phase: 2\nWork-Package: 2.3")
        _git(repository, "remote", "add", "origin", f"git@github.com:{_FAKE_REPOSITORY}.git")
        with decisions.open("a", encoding="utf-8") as stream:
            stream.write("\n## 2026-12-03 — Phase 2 gate\n\nOnly in the working tree.\n")
        facts = OnyxGitFacts(repository)
        _expect_equal(facts.phase_tags(), frozenset({1}), "only phase-<k> tags name gated phases")
        _expect_equal(facts.head_trailers().get("Phase"), ["2"], "HEAD's Phase: trailer")
        _expect_equal((facts.merged_work_packages("HEAD"), facts.merged_work_packages("main")),
                      (frozenset({"2.0", "2.3"}), frozenset({"2.0"})), "HEAD's history and main's")
        head_decisions = facts.head_file(DECISIONS_PATH) or ""
        _expect("Phase 1 gate" in head_decisions and "Phase 2 gate" not in head_decisions,
                "docs/Decisions.md of HEAD's tree, not of the working tree")
        _expect_equal(facts.head_file("docs/Missing.md"), None, "a file that HEAD lacks")
        tree = facts.head_tree()
        _expect_equal(tree, _git(repository, "rev-parse", "HEAD^{tree}").strip(), "HEAD's tree")
        _expect_equal((facts.head_commit(), facts.remote_url("origin"), facts.remote_url("upstream")),
                      (_git(repository, "rev-parse", "HEAD").strip(), f"git@github.com:{_FAKE_REPOSITORY}.git", None),
                      "HEAD's commit and the remotes")
        gates = OnyxGit.common_dir(repository) / "onyx" / "gates"
        _expect(facts.find_gate_record(tree, "phase") is None and not gates.exists(),
                "looking for a GateRecord creates nothing")
        OnyxJSON.write_file(OnyxGit.gate_record_path(repository, tree, "phase"), {
            "BuildID": "0123456789ab", "FormatVersion": 1, "Gate": "phase", "NotVerified": [], "Result": "Passed",
            "Steps": [], "TreeHash": tree, "Type": GATE_RECORD_TYPE})
        _expect_equal(facts.find_gate_record(tree, "phase"), gates / f"{tree}-phase.json", "the record of HEAD's tree")
        run = _run(repository, _FakeWorld(repository), facts, "--check-requirements")
        _expect_code(run, EXIT_PASSED, "--check-requirements through OnyxGit")
        _expect_in("closing phase 2; due phases 1, 2", run.out, "the phase from HEAD's trailer and the phase-1 tag")
        _expect_in("| B6 | `Decision Phase 2 gate` | 2 | Passed | heading '2026-12-03 — Phase 2 gate' |", run.out,
                   "a heading of the working tree's docs/Decisions.md")
        # A checkout that git refuses (a container job's workspace without safe.directory) must not look like a
        # history in which no step has merged, which would pass every CI job without running it.
        (repository / CI_JOBS_PATH).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(REPOSITORY_ROOT / CI_JOBS_PATH, repository / CI_JOBS_PATH)
        with OnyxGit.applied_environment({"GIT_TEST_ASSUME_DIFFERENT_OWNER": "1"}):
            _expect_raises(lambda: OnyxGitFacts(repository).merged_work_packages("HEAD"), OnyxGit.GitError,
                           "dubious ownership")
            refused = _run(repository, _FakeWorld(repository), OnyxGitFacts(repository), "--ci-job", "linux-gcc13")
            _expect_code(refused, EXIT_ENVIRONMENT, "--ci-job in a repository that git refuses")
            _expect_in("dubious ownership", refused.err, "the refusal names git's reason")


def _junit_text(results: Sequence[tuple[str, str]]) -> str:
    """A CTest JUnit file of (name, status) results, as CTest 4.4 writes each outcome (_JUNIT_STATUS)."""
    lines = ['<?xml version="1.0" encoding="UTF-8"?>', f'<testsuite name="(empty)" tests="{len(results)}">']
    for name, status in results:
        attribute, child, message = _JUNIT_STATUS[status]
        lines.append(f'\t<testcase name={quoteattr(name)} classname={quoteattr(name)} time="0.5" status="{attribute}">')
        if child is not None:
            lines.append(f"\t\t<{child} message={quoteattr(message)}/>")
        lines.append("\t\t<system-out></system-out>")
        lines.append("\t</testcase>")
    lines.append("</testsuite>")
    return "\n".join(lines) + "\n"


RecordStepSpecification = tuple[str | None, tuple[str, ...], list[tuple[str, str]] | None]
"""A fixture GateRecord step: preset (None: Package.py), labels, results ((name, status); None: no JUnit file)."""


@dataclass
class _RecordSpecification:
    steps: list[RecordStepSpecification]
    not_verified: list[tuple[str, str]] = field(default_factory=list)
    result: str = "Passed"
    directory: str = "Gate"


class _RequirementsWorld:
    """A fixture repository for --check-requirements, written by check(): docs/Requirements.md rows, docs/Decisions.md
    headings of the working tree and of HEAD, the NotVerified entries of Scripts/ToolVersions.json, known-issue files,
    GateRecords (by gate and tree) with their JUnit files, each preset's test listing (its build directory
    configured), golden images and results, agent-run attempts and CI results."""

    def __init__(self, fixture: _Fixture, name: str) -> None:
        self.root = fixture.repository(name)
        self.world = _FakeWorld(self.root)
        self.git = fixture.git(self.root, tags=frozenset(range(1, 10)), trailers={"Phase": ["10"],
                                                                               "Work-Package": ["10.4"]})
        self.rows: list[tuple[str, int, str]] = []
        self.headings: list[str] = []
        self.head_headings: list[str] = []
        self.not_verified: list[dict[str, Any]] = copy.deepcopy(_FIXTURE_TOOL_VERSIONS["NotVerified"])
        self.known_issues: list[str] = []
        self.records: dict[tuple[str, str], _RecordSpecification] = {}
        self.listings: dict[str, list[str]] = {}
        self.goldens: dict[str, tuple[bool, dict[str, Any] | None]] = {}
        self.attempts: dict[str, list[str]] = {}
        self.ci_results: dict[str, tuple[str, str]] = {}

    def preset(self, name: str) -> Preset:
        return self.world.presets.get(name)

    def write(self) -> None:
        root = self.root
        lines = ["# Fixture requirements", "", "| ID | Text | Design | Closes | Proofs |", "|---|---|---|---|---|"]
        lines += [f"| {identifier} | A fixture row. | Arch §16.6 | {closes} | {proofs} |"
                  for identifier, closes, proofs in self.rows]
        (root / "docs" / "KnownIssues").mkdir(parents=True, exist_ok=True)
        (root / REQUIREMENTS_PATH).write_text("\n".join(lines) + "\n", encoding="utf-8")

        def decisions(headings: Sequence[str]) -> str:
            sections = "".join(f"## {heading}\n\nA fixture decision.\n\n" for heading in headings)
            return f"# Onyx Decision Log\n\n{sections}```text\n## A fenced line, no heading\n```\n"

        (root / DECISIONS_PATH).write_text(decisions(self.headings), encoding="utf-8")
        self.git.head_files[DECISIONS_PATH] = decisions(self.head_headings)
        for name in self.known_issues:
            (root / KNOWN_ISSUES_DIRECTORY / f"{name}.md").write_text(f"# {name}\n", encoding="utf-8")
        document = copy.deepcopy(_FIXTURE_TOOL_VERSIONS)
        document["NotVerified"] = self.not_verified
        OnyxJSON.write_file(root / TOOL_VERSIONS_PATH, document)
        self.git.records.mkdir(parents=True, exist_ok=True)
        for (gate, tree), specification in self.records.items():
            steps: list[dict[str, Any]] = []
            for number, (preset_name, labels, results) in enumerate(specification.steps, start=1):
                junit: str | None = None
                counts = {"Failed": 0, "NotRun": 0, "Passed": 0, "Skipped": 0}
                if preset_name is not None and results is not None:
                    directory = f"{specification.directory}-{gate}-{number}"
                    path = self.preset(preset_name).test_output / directory / "JUnit.xml"
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(_junit_text(results), encoding="utf-8")
                    junit = path.relative_to(root).as_posix()
                    for _, status in results:
                        counts[{"Timeout": "Failed", "Disabled": "NotRun"}.get(status, status)] += 1
                steps.append({"Counts": counts, "Empty": preset_name is not None and results is None, "JUnit": junit,
                              "Labels": list(labels), "Preset": preset_name, "Result": "Passed"})
            OnyxJSON.write_file(self.git.records / f"{tree}-{gate}.json", {
                "BuildID": "0123456789ab", "FormatVersion": 1, "Gate": gate,
                "NotVerified": [{"Name": name, "Reason": reason} for name, reason in specification.not_verified],
                "Result": specification.result, "Steps": steps, "TreeHash": tree, "Type": GATE_RECORD_TYPE})
        for preset_name, names in self.listings.items():
            self.world.add(preset_name, *(_FakeTest(name, "unit") for name in names))
            binary = self.preset(preset_name).binary_directory
            binary.mkdir(parents=True, exist_ok=True)
            (binary / "CMakeCache.txt").write_text("# Fixture cache\nOX_SANITIZE:STRING=\n", encoding="utf-8")
            (binary / "build.ninja").write_text("# Fixture\n", encoding="utf-8")
        for golden, (image, result) in self.goldens.items():
            suite, _, name = golden.rpartition("/")
            if image:
                path = root / GOLDEN_IMAGES_DIRECTORY / suite / f"{name}.png"
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"\x89PNG fixture")
            if result is not None:
                fields = {key: value for key, value in result.items() if key != "Preset"}
                path = self.preset(result["Preset"]).test_output / "Golden" / "Results" / suite / f"{name}.json"
                path.parent.mkdir(parents=True, exist_ok=True)
                OnyxJSON.write_file(path, {"FormatVersion": 1, "Type": GOLDEN_RESULT_TYPE, **fields})
        for run, outcomes in self.attempts.items():
            for number, outcome in enumerate(outcomes, start=1):
                path = root / AGENT_RUNS_DIRECTORY / run / "Attempts" / f"Attempt{number}" / "Report.json"
                path.parent.mkdir(parents=True, exist_ok=True)
                OnyxJSON.write_file(path, {"Attempt": number, "FormatVersion": 1, "Result": outcome, "Run": run,
                                           "Type": AGENT_RUN_REPORT_TYPE})
        for job, (conclusion, commit) in self.ci_results.items():
            path = self.preset(CI_RESULTS_PRESET).test_output / "CI" / f"{job}.json"
            path.parent.mkdir(parents=True, exist_ok=True)
            OnyxJSON.write_file(path, CiJobResult(commit, conclusion, job, f"https://github.com/o/r/job/{job}")
                                .document())

    def check(self, *arguments: str) -> _Run:
        self.write()
        return _run(self.root, self.world, self.git, "--check-requirements", *arguments)


_PHASE_TEN_GATE: Final = "2027-06-01 — Phase 10 gate"
_CONTAINER_CASE: Final = "Packaging.Export: an export is Distributable true"


def _accepting_world(fixture: _Fixture, name: str) -> _RequirementsWorld:
    """The closing of Phase 10 (tags phase-1 to phase-9, HEAD's Phase: 10) in which every due proof holds: a glob with
    '*' mid-name, an ASan-only test, a record with an Empty step, D118's acceptance of agent runs without attempts, and
    working-tree-only acceptances of a container case and of a failed CI job; the release record is read, (11)
    proofs are not due, and a stale JUnit file and another tree's record are never read."""
    world = _RequirementsWorld(fixture, name)
    world.rows = [
        ("A1", 2, "`Lint: passes`, `Robustness: * corpus never crashes or asserts`, "
                  "`Sanitizers: ASan reports a seeded heap overflow`"),
        ("A2", 1, "`Decision Phase 1 gate`, `Golden Renderer/Lighting/SphereGrid` (6)"),
        ("A3", 10, "`Packaging.DistParity: *`, `Packaging.Export: *`, `CI linux-asan`, `CI linux-gcc13`"),
        ("A4", 12, "`AgentRun Phase4` (4), `AgentRun WorkflowRepository` (10), `Unit: missing` (3) or "
                   "`Unit: composes` (3)"),
        ("A5", 12, "`Missing: never registered` (11), `AgentRun Trifall`"),
    ]
    world.headings = [_PHASE_TEN_GATE, "2026-12-02 — Phase 1 gate", "2026-12-01 — Pre-Phase-1 user decisions"]
    world.head_headings = world.headings[1:]
    world.not_verified.append({"Decision": _PHASE_TEN_GATE, "Items": ["Packaging.Export: *"],
                               "Reason": "Package.py exited 3: rootless podman is not installed (Arch D46)"})
    world.not_verified.append({"Decision": _PHASE_TEN_GATE, "Items": ["CI linux-asan"],
                               "Reason": "the distro validation layer lacks VK_EXT_layer_settings "
                                         "(docs/KnownIssues/KI-10-1.md)"})
    world.known_issues = ["KI-10-1"]
    debug = [("Lint: passes", "Passed"), ("Robustness: Pak corpus never crashes or asserts", "Passed"),
             ("Robustness: Scene corpus never crashes or asserts", "Passed"), ("Unit: composes", "Passed"),
             ("Golden: SphereGrid", "Passed")]
    asan = [("Sanitizers: ASan reports a seeded heap overflow", "Passed"), ("Unit: composes", "Passed")]
    phase: list[RecordStepSpecification] = [
        ("linux-clang-debug", ("unit", "golden", "lint"), debug),
        ("linux-gcc-debug", ("unit",), None),
        ("linux-clang-asan", ("unit", "editor"), asan),
    ]
    world.records[("phase", "a" * 40)] = _RecordSpecification(steps=phase)
    world.records[("release", "a" * 40)] = _RecordSpecification(
        steps=[*copy.deepcopy(phase), (None, (), None),
               ("linux-gcc-release", ("packaging", "perf"),
                [("Packaging.DistParity: ExportParity with the Dist runtime", "Passed"),
                 (_CONTAINER_CASE, "Skipped")])],
        not_verified=[(_CONTAINER_CASE, "Package.py exited 3: rootless podman is not installed")],
    )
    world.records[("phase", "b" * 40)] = _RecordSpecification(
        steps=[("linux-clang-debug", ("lint",), [("Lint: passes", "Failed")])], result="Failed", directory="Stale")
    world.listings = {
        "linux-clang-debug": [name for name, _ in debug],
        "linux-gcc-debug": ["Lint: passes"],
        "linux-clang-asan": [name for name, _ in asan],
        "linux-gcc-release": ["Packaging.DistParity: ExportParity with the Dist runtime", _CONTAINER_CASE],
    }
    world.goldens["Renderer/Lighting/SphereGrid"] = (True, {"Compared": True, "Passed": True,
                                                            "Preset": "linux-clang-debug",
                                                            "TestCase": "Golden: SphereGrid"})
    world.ci_results = {"linux-asan": ("failure", "c" * 40), "linux-gcc13": ("success", "c" * 40)}
    stale = world.preset("linux-clang-debug").test_output / "JUnit.xml"
    stale.parent.mkdir(parents=True, exist_ok=True)
    stale.write_text(_junit_text([("Lint: passes", "Failed")]), encoding="utf-8")
    return world


def _table_row(output: str, row: str, proof: str) -> str:
    for line in output.splitlines():
        if line.startswith(f"| {row} | {proof}"):
            return line
    raise _CaseFailure(f"no table row '{row} | {proof}' in:\n{output[-3000:]}")


def _case_requirements_grammar(fixture: _Fixture) -> None:
    text = "\n".join([
        "| Kind | Written as | Satisfied when |", "|---|---|---|", "| CTest | `Name` | listed |", "",
        "| ID | Text | Design | Closes | Proofs |", "|---|---|---|---|---|",
        "| B1 | Pipes \\| stay text. | Arch §1 | 12 | `CI linux-gcc13` (2), `Scene: 1,000 seeded operations`, "
        "`Robustness: * corpus never crashes or asserts` or `Golden Renderer/Lighting/SphereGrid` (6) |",
        "| M2 | Text. | Arch §2 | 3 | `Decision Pre-Phase-1 user decisions` (1),`AgentRun Phase4` (4) or "
        "`A \\| B: escaped` |", "",
    ])
    requirements = parse_requirements(text, "Requirements.md")
    _expect_equal([(requirement.identifier, requirement.closes, requirement.line) for requirement in requirements],
                  [("B1", 12, 7), ("M2", 3, 8)], "the rows of the requirements table only")
    _expect_equal([item.written() for item in requirements[0].items],
                  ["`CI linux-gcc13` (2)", "`Scene: 1,000 seeded operations`",
                   "`Robustness: * corpus never crashes or asserts` or `Golden Renderer/Lighting/SphereGrid` (6)"],
                  "items, a ',' and an 'or' inside backticks, alternatives and (N)")
    proofs = [proof for item in requirements[0].items + requirements[1].items for proof in item.alternatives]
    _expect_equal([(proof.kind, proof.argument, proof.is_glob) for proof in proofs],
                  [("CI", "linux-gcc13", False), ("CTest", "Scene: 1,000 seeded operations", False),
                   ("CTest", "Robustness: * corpus never crashes or asserts", True),
                   ("Golden", "Renderer/Lighting/SphereGrid", False),
                   ("Decision", "Pre-Phase-1 user decisions", False), ("AgentRun", "Phase4", False),
                   ("CTest", "A | B: escaped", False)], "the proof kinds")
    _expect_equal([requirements[0].phase_of(proof) for proof in requirements[0].items[2].alternatives], [12, 6],
                  "a proof's own (N), else its row's Closes")
    header = "| ID | Text | Design | Closes | Proofs |\n|---|---|---|---|---|\n"
    for row, fragment in (
        ("| B1 | x | y | 2 | `A`, |", "a ',' or 'or' with no proof after it"),
        ("| B1 | x | y | 2 | `A` and `B` |", "expected ',' or 'or' after a proof"),
        ("| B1 | x | y | 2 | `A |", "has no closing backtick"),
        ("| B1 | x | y | 2 |  |", "names no proof"),
        ("| B1 | x | y | two | `A` |", "Closes 'two' is not a phase number"),
        ("| B1 | x | y | 2 | `Golden Grid` |", "a Golden proof names one image"),
        ("| B1 | x | y | 2 | `AgentRun Phase 4` |", "an AgentRun proof names one run"),
        ("| B1 | x | y | 2 | ` A` |", "starts or ends with a space"),
        ("| B1 | x | y | 2 | `A` |\n| B1 | x | y | 3 | `B` |", "B1 repeats the row of line 3"),
        ("| B1 | x | 2 | `A` |", "has the five cells"),
    ):
        _expect_raises(lambda: parse_requirements(header + row + "\n", "R.md"), DataError, fragment)
    _expect_raises(lambda: parse_requirements("# Nothing\n", "R.md"), DataError, "holds no requirements table")
    _expect_equal(markdown_headings("# A\n## B ##\n```\n# C\n```\n~~~\n## D\n~~~\n#E\n### F\n"), ["A", "B", "F"],
                  "headings outside fenced blocks, closing hashes stripped")

    real = read_requirements(REPOSITORY_ROOT)
    identifiers = {requirement.identifier for requirement in real}
    expected = {f"B{number}" for number in range(1, 35)} | {f"M{number}" for number in range(1, 12)}
    _expect(expected <= identifiers, f"docs/Requirements.md lists B1-B34 and M1-M11: {sorted(expected - identifiers)}")
    _expect(all(requirement.items for requirement in real), "every row of docs/Requirements.md names proofs")


def _case_requirements_accepted(fixture: _Fixture) -> None:
    world = _accepting_world(fixture, "Accepting")
    run = world.check()
    _expect_code(run, EXIT_PASSED, "every due proof holds (closing Phase 10 from HEAD's Phase: trailer)")
    output = run.out
    _expect_in("closing phase 10; due phases 1, 2, 3, 4, 5, 6, 7, 8, 9, 10", output, "the due set")
    _expect_in(f"Records: release: {world.git.records.relative_to(world.root).as_posix()}/{'a' * 40}-release.json",
               output, "the release record is read while Phase 10 is due")
    for row, proof, result in (
        ("A1", "`Lint: passes`", "Passed"),
        ("A1", "`Robustness: * corpus never crashes or asserts`", "Passed"),
        ("A1", "`Sanitizers: ASan reports a seeded heap overflow`", "Passed"),
        ("A2", "`Decision Phase 1 gate`", "Passed"),
        ("A2", "`Golden Renderer/Lighting/SphereGrid` (6)", "Passed"),
        ("A3", "`Packaging.DistParity: *`", "Passed"),
        ("A3", "`Packaging.Export: *`", "Accepted"),
        ("A3", "`CI linux-asan`", "Accepted"),
        ("A3", "`CI linux-gcc13`", "Passed"),
        ("A4", "`AgentRun Phase4` (4)", "Accepted"),
        ("A4", "`AgentRun WorkflowRepository` (10)", "Accepted"),
        ("A4", "`Unit: missing` (3) or `Unit: composes` (3)", "Passed"),
    ):
        _expect_in(f"| {result} |", _table_row(output, row, proof), f"{row} {proof}")
    _expect("`Missing: never registered`" not in output and "`AgentRun Trifall`" not in output,
            "proofs of phases not due are not demanded")
    _expect_in("2 tests passed", _table_row(output, "A1", "`Robustness: *"), "the glob with '*' mid-name")
    _expect_in(f"{_CONTAINER_CASE} (release gate: Package.py exited 3: rootless podman is not installed): accepted by "
               f"NotVerified entry 2 ('{_PHASE_TEN_GATE}')", output, "the record's NotVerified item is accepted")
    _expect_in("accepted at this gate: AgentRun Phase4, AgentRun WorkflowRepository", output,
               "the table lists every accepted item")
    _expect_in("12 due proof items: 8 passed, 4 accepted, 0 failed; 0 problems", output, "the summary line")


def _case_requirements_rejected(fixture: _Fixture) -> None:
    def remove_entry(world: _RequirementsWorld, item: str) -> None:
        world.not_verified = [entry for entry in world.not_verified if item not in entry["Items"]]

    def set_result(world: _RequirementsWorld, gate: str, step: int, name: str, status: str) -> None:
        specification = world.records[(gate, "a" * 40)]
        _, _, results = specification.steps[step]
        assert results is not None
        results[:] = [(test, status if test == name else old) for test, old in results]

    def golden_case_failed(world: _RequirementsWorld) -> None:
        set_result(world, "phase", 0, "Golden: SphereGrid", "Failed")
        set_result(world, "release", 0, "Golden: SphereGrid", "Failed")

    def last_attempt_failed(world: _RequirementsWorld) -> None:
        remove_entry(world, "AgentRun *")
        world.attempts = {"Phase4": ["Passed", "Failed"], "WorkflowRepository": ["Passed"]}

    def golden_not_compared(world: _RequirementsWorld) -> None:
        image, result = world.goldens["Renderer/Lighting/SphereGrid"]
        assert result is not None
        result["Compared"] = False

    mutations: list[tuple[str, Callable[[_RequirementsWorld], None], str]] = [
        ("an unlisted CTest proof", lambda world: world.rows.append(("A6", 2, "`Unlisted: never registered`")),
         "| A6 | `Unlisted: never registered` | 2 | Failed | no preset of the records lists it"),
        ("a glob that matches no listed test", lambda world: world.rows.append(("A6", 2, "`Absent: *`")),
         "| A6 | `Absent: *` | 2 | Failed | matches no test"),
        ("a CI result of another commit, even of an accepted job",
         lambda world: world.ci_results.update({"linux-gcc13": ("success", "d" * 40),
                                                "linux-asan": ("failure", "d" * 40)}),
         "| A3 | `CI linux-asan` | 10 | Failed | build/linux-clang-debug/TestOutput/CI/linux-asan.json holds the "
         "result of dddddddddddd, not of HEAD cccccccccccc"),
        ("a golden proof without its image", lambda world: world.goldens.update(
            {"Renderer/Lighting/SphereGrid": (False, world.goldens["Renderer/Lighting/SphereGrid"][1])}),
         "Tests/Golden/Images/Renderer/Lighting/SphereGrid.png does not exist"),
        ("a glob matching a failed test",
         lambda world: set_result(world, "phase", 0, "Robustness: Scene corpus never crashes or asserts", "Failed"),
         "did not pass: Robustness: Scene corpus never crashes or asserts (Failed, Passed)"),
        ("a test that passed in one step and failed in another",
         lambda world: set_result(world, "phase", 2, "Unit: composes", "Failed"),
         "Unit: composes: did not pass: Unit: composes (Passed, Failed, Passed, Passed)"),
        ("a golden result without Compared", golden_not_compared, "says Compared false, Passed true"),
        ("a golden result written by a case that did not pass", golden_case_failed,
         "was written by 'Golden: SphereGrid', which did not pass in linux-clang-debug's steps (Failed, Failed)"),
        ("a missing Decision heading", lambda world: world.rows.append(("A6", 1, "`Decision Phase 3 gate`")),
         "no heading of docs/Decisions.md contains 'Phase 3 gate'"),
        ("a CI summary that failed", lambda world: remove_entry(world, "CI linux-asan"),
         "| A3 | `CI linux-asan` | 10 | Failed | failure for HEAD"),
        ("an AgentRun whose last attempt did not pass", last_attempt_failed,
         "the last attempt, Attempt2 (the one its gate counted, Arch D69), says Result Failed"),
        ("a NotVerified item of a record that no entry accepts",
         lambda world: remove_entry(world, "Packaging.Export: *"),
         f"the release GateRecord reports NotVerified '{_CONTAINER_CASE}'"),
        ("an entry whose Decision heading does not exist",
         lambda world: world.not_verified.append({"Decision": "2027-07-01 — Phase 11 gate", "Items": ["CoEditing: *"],
                                                  "Reason": "accepted at a gate that has no heading"}),
         "NotVerified entry 4 ('2027-07-01 — Phase 11 gate') cites a heading that docs/Decisions.md lacks"),
        ("an accepted CI job without its known-issue file", lambda world: world.known_issues.clear(),
         "the known-issue file docs/KnownIssues/KI-10-1.md that its Reason names does not exist"),
        ("a container case accepted only by an earlier gate's entry",
         lambda world: world.head_headings.append(_PHASE_TEN_GATE),
         "already has its heading, so it is an earlier gate's acceptance"),
    ]
    for name, mutate, fragment in mutations:
        world = _accepting_world(fixture, name.replace(" ", "-")[:40])
        mutate(world)
        run = world.check()
        _expect_code(run, EXIT_FAILED, name)
        _expect_in(fragment, run.out, name)
        _expect_in("Requirements check: Failed", run.out, f"{name}: the verdict")


def _case_requirements_due_set(fixture: _Fixture) -> None:
    def release_only(name: str, tags: frozenset[int], release: bool) -> _RequirementsWorld:
        world = _accepting_world(fixture, name)
        world.git.tags = tags
        world.rows = [("D1", 12, "`Packaging.DistParity: *` (10), `Lint: passes`")]
        if not release:
            del world.records[("release", "a" * 40)]
        return world

    # A Phase 11 gate after Phase 10 reads Packaging.DistParity from the release record and fails without one.
    world = release_only("ElevenAfterTen", frozenset(range(1, 11)), release=True)
    run = world.check("--phase", "11")
    _expect_code(run, EXIT_PASSED, "a Phase 11 gate after Phase 10 with the release record")
    _expect_in("| Passed |", _table_row(run.out, "D1", "`Packaging.DistParity: *` (10)"),
               "read from the release record")
    world = release_only("ElevenAfterTenNoRelease", frozenset(range(1, 11)), release=False)
    run = world.check("--phase", "11")
    _expect_code(run, EXIT_FAILED, "a Phase 11 gate after Phase 10 without the release record")
    _expect_in(f"no release GateRecord of HEAD's tree {'a' * 40} (Phase 10 is due", run.out, "message")

    # A Phase 11 gate held before Phase 10 demands no (10) proof and reads no release record.
    world = release_only("ElevenFirst", frozenset(range(1, 10)), release=False)
    run = world.check("--phase", "11")
    _expect_code(run, EXIT_PASSED, "a Phase 11 gate before Phase 10")
    _expect("Packaging.DistParity" not in run.out, "no (10) proof is due")
    _expect_in("Records: release: not read (Phase 10 is not due)", run.out, "no release record is read")

    world = _accepting_world(fixture, "NoTrailer")
    world.git.trailers = {"Work-Package": ["10.4"]}
    run = world.check()
    _expect_code(run, EXIT_USAGE, "no --phase and no Phase: trailer on HEAD")
    _expect_in("--check-requirements needs --phase N: HEAD carries no Phase: trailer", run.err, "message")

    world = _accepting_world(fixture, "NoPhaseRecord")
    del world.records[("phase", "a" * 40)]
    run = world.check()
    _expect_code(run, EXIT_FAILED, "no phase record of HEAD's tree")
    _expect_in(f"no phase GateRecord of HEAD's tree {'a' * 40}", run.out, "message")
    _expect_in("| A1 | `Lint: passes` | 2 | Passed |", run.out, "the release record still proves its tests")

    world = _accepting_world(fixture, "FailedRecord")
    world.records[("phase", "a" * 40)].result = "Failed"
    run = world.check()
    _expect_code(run, EXIT_FAILED, "a phase record whose Result is Failed")
    _expect_in("says Result Failed: a failed gate proves nothing", run.out, "message")

    world = _accepting_world(fixture, "Unconfigured")
    world.write()
    (world.preset("linux-clang-asan").binary_directory / "CMakeCache.txt").unlink()
    run = _run(world.root, world.world, world.git, "--check-requirements")
    _expect_code(run, EXIT_FAILED, "a record's preset whose build directory is not configured")
    _expect_in("build/linux-clang-asan is not configured", run.out, "message")
    _expect(not any(call[1:3] == ["--preset", "linux-clang-asan"] for call in world.world.calls),
            "ctest never lists an unconfigured build directory (it would create one and list nothing)")


# The cases in run order.
_SELF_TEST_CASES: Final[tuple[tuple[str, Callable[[_Fixture], None]], ...]] = (
    ("TestLabels.json: Testing.md §2.1's first tests and defaults, OnyxTesting.cmake's labels", _case_test_labels),
    ("readers: TestLabels and ToolVersions reject unknown keys, bad values, newer versions", _case_document_readers),
    ("presets: binaryDir, compiler and condition through inherits; unknown preset exits 2", _case_presets),
    ("gate composition equals Arch §16.6 (steps, labels, directories, fresh sanitizer builds)", _case_gate_composition),
    ("the two ASan option sets of D61 by label and by step, compared as values", _case_asan_option_sets),
    ("usage: --gate with --preset, --labels or --tests, ONYX_UPDATE_GOLDENS under --ci exit 2", _case_usage),
    ("the CTest call of §10.1: label regex, -FA ^Coverage$, --schedule-random, -R, -j", _case_ctest_invocation),
    ("tool checks: minimums (git's too), clang-format-23 first, wrong major, X11 headers exit 4", _case_tool_checks),
    ("hooks-path precheck: a gate refuses unless core.hooksPath is .githooks (exit 4)", _case_hooks_path),
    ("JUnit to Summary.json: Counts, Failures with OutputTail and Artifacts, LabelSeconds", _case_junit_summary),
    ("a skip or a disabled test passes without --ci and fails under --ci", _case_skips_under_ci),
    ("TestWarning documents of TestOutput/Warnings/ reach Summary.json's Warnings; an invalid one fails the step",
     _case_test_warnings),
    ("CTest 4.4's own --show-only=json-v1 and JUnit formats, every outcome", _case_real_formats),
    ("pending markers: CheckFiles.py's F13 listing is read strictly; without it the check fails",
     _case_pending_listing),
    ("pending markers: a merged WP fails --gate wp, any marker --gate phase; the run lists them", _case_pending_rule),
    ("environment pre-check: property files as values; wrong lists and missing variables fail",
     _case_environment_precheck),
    ("test names unique case-insensitively, without * or ?, printable ASCII; one known label per test",
     _case_names_and_labels),
    ("T27: empty labels before and after their first-test WP, beside populated ones, in the WP's worktree",
     _case_empty_selection),
    ("gate steps: separate JUnit files per step that the GateRecord lists; the gate's summary",
     _case_gate_steps_and_record),
    ("a failed gate run is stored beside the passed record of its tree and never replaces it",
     _case_failed_run_record),
    ("Arch D116: --gate phase, --gate release, --check-requirements; fresh sanitizer builds keep the other gate's "
     "steps", _case_phase_then_release),
    ("ONYX_CI_TOKEN reaches no child of a gate and none of its outputs", _case_token_isolation),
    ("GateRecord: TreeHash of the working tree with untracked files; the real index untouched", _case_tree_hash),
    ("a working tree that changes during a gate fails it and writes no GateRecord", _case_tree_changed),
    ("gates remove bin/Runtimes/ and, under --gate phase, the sanitizer build directories", _case_removals),
    ("--gate release: Package.py exit 3 records NotVerified; exit 1 and skips after success fail",
     _case_release_not_verified),
    ("FeatureMatrix post-run check: CTest, Golden and FeatureTest entries; skipped without the file",
     _case_feature_matrix),
    ("scenario Environment check of --gate phase against OnyxEditor --version --json", _case_scenario_environment),
    ("PreCommit.py audit runs under --gate phase; its failure fails the gate", _case_audit),
    ("a gate stops at its first failed step unless --keep-going; configure and build failures exit 3",
     _case_stop_and_build_failures),
    ("an invalid document met during a run fails its check; the summary and GateRecord remain",
     _case_invalid_documents),
    ("children's TMPDIR stays inside the repository", _case_temporary_directory),
    ("black box: the command line with fake tools leaves git status unchanged, no __pycache__", _case_black_box),
    ("--ci-job: steps whose From WP merged on HEAD, Exclude as -E, Tests and Command steps, T27, strict Jobs.json",
     _case_ci_job),
    ("--ci-job: logs, the excerpt of a failed configure, build or command, GitHub annotations capped at 9",
     _case_ci_diagnostics),
    ("SubprocessRunner: echo, log and a bounded tail on a real child; console streams escape what they cannot encode",
     _case_subprocess_streaming),
    ("--check-origin: each GitHub URL form public, private and other hosts refused, 401/403/404, rate limit, network",
     _case_check_origin),
    ("--fetch-ci: runs every 5 min, jobs after completion, token only when set, 15-minute and 6-hour limits, refusals",
     _case_fetch_ci),
    ("--fetch-ci: the annotations of each job that did not succeed, printed and written; refusals do not stop it",
     _case_fetch_ci_annotations),
    ("--check-requirements: the Requirements.md grammar ('or', (N), ',' in backticks) and the real file",
     _case_requirements_grammar),
    ("--check-requirements accepts: mid-name glob, ASan-only test, Empty step, D118, working-tree acceptances",
     _case_requirements_accepted),
    ("--check-requirements rejects each seeded violation of Testing.md §18 and Roadmap Phase 2",
     _case_requirements_rejected),
    ("--check-requirements: due set of tags plus the closing phase, the release record, missing or failed records",
     _case_requirements_due_set),
    ("git facts of --ci-job, --fetch-ci, --check-requirements via OnyxGit in a temporary repository, end to end",
     _case_git_facts),
)


def run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="RunTestsSelfTest-", dir=OnyxGit.scratch_parent(os.environ)))
    failures = 0
    try:
        fixture = _Fixture(scratch)
        for name, case in _SELF_TEST_CASES:
            try:
                case(fixture)
            except _CaseFailure as failure:
                failures += 1
                print(f"FAIL {name}: {failure}")
            except Exception as error:  # an unexpected exception fails the case, not the whole self-test
                failures += 1
                print(f"FAIL {name}: unexpected {type(error).__name__}: {error}")
            else:
                print(f"PASS {name}")
    finally:
        OnyxGit.remove_tree(scratch)
    print(f"RunTests self-test: {len(_SELF_TEST_CASES) - failures} of {len(_SELF_TEST_CASES)} cases passed")
    return EXIT_FAILED if failures else EXIT_PASSED


# ----------------------------------------------------------------------------------------------------------------------
# Command line

_MODE_OPTIONS: Final[dict[str, frozenset[str]]] = {
    "run": frozenset({"preset", "labels", "tests", "jobs", "no_build", "repeat_until_fail", "ci"}),
    "gate": frozenset({"gate", "keep_going", "jobs", "ci"}),
    "check-requirements": frozenset({"check_requirements", "phase"}),
    "ci-job": frozenset({"ci_job", "jobs"}),
    "fetch-ci": frozenset({"fetch_ci"}),
    "check-origin": frozenset({"check_origin"}),
    "self-test": frozenset({"self_test"}),
}
"""The options each mode accepts; any other given option is a usage error (exit 2)."""

_OPTION_NAMES: Final = {
    "preset": "--preset",
    "labels": "--labels",
    "tests": "--tests",
    "jobs": "--jobs",
    "no_build": "--no-build",
    "repeat_until_fail": "--repeat-until-fail",
    "ci": "--ci",
    "gate": "--gate",
    "keep_going": "--keep-going",
    "check_requirements": "--check-requirements",
    "phase": "--phase",
    "ci_job": "--ci-job",
    "fetch_ci": "--fetch-ci",
    "check_origin": "--check-origin",
    "self_test": "--self-test",
}


def _positive_integer(text: str) -> int:
    try:
        value = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f"'{text}' is not an integer") from None
    if value < 1:
        raise argparse.ArgumentTypeError(f"'{text}' is not a positive integer")
    return value


def _parser() -> argparse.ArgumentParser:
    summary, _, details = (__doc__ or "").partition("\n\n")
    parser = argparse.ArgumentParser(
        prog="RunTests.py",
        usage="%(prog)s [--preset P] [--labels L[,L...]] [--tests REGEX] [--jobs N] [--no-build]\n"
        "                   [--repeat-until-fail N] [--ci]\n"
        "       %(prog)s --gate wp|phase|release [--keep-going] [--jobs N]\n"
        "       %(prog)s --check-requirements [--phase N]\n"
        "       %(prog)s --ci-job JOB [--jobs N]\n"
        "       %(prog)s --fetch-ci\n"
        "       %(prog)s --check-origin REMOTE URL\n"
        "       %(prog)s --self-test",
        description=summary + "\n\n" + details.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + details.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--preset", metavar="P", help=f"configure, build and test preset P (default {DEFAULT_PRESET})")
    parser.add_argument(
        "--labels", metavar="L[,L...]", help="labels to run (default: the default labels of Scripts/TestLabels.json)"
    )
    parser.add_argument("--tests", metavar="REGEX", help="only the tests matching the CTest regular expression (-R)")
    parser.add_argument(
        "--jobs", metavar="N", type=_positive_integer, help="parallel build jobs and CTest processes (default: CPUs)"
    )
    parser.add_argument("--no-build", action="store_true", help="skip 'cmake --build' (the preset is still configured)")
    parser.add_argument(
        "--repeat-until-fail", metavar="N", type=_positive_integer, help="run each test up to N times until it fails"
    )
    parser.add_argument(
        "--ci", action="store_true", help="skips and not-run tests fail, random order, ONYX_UPDATE_GOLDENS refused"
    )
    parser.add_argument("--gate", choices=GATES, help="run a gate: wp, phase or release (Arch §16.6)")
    parser.add_argument("--keep-going", action="store_true", help="with --gate: run every step after a failure too")
    parser.add_argument(
        "--check-requirements", action="store_true",
        help="the requirements check of Arch §16.6 over docs/Requirements.md (D107)"
    )
    parser.add_argument(
        "--phase", metavar="N", type=_positive_integer,
        help="with --check-requirements: the phase being closed (default: the Phase: trailer of HEAD)"
    )
    parser.add_argument("--ci-job", metavar="JOB", help="CI only: run the merged steps of JOB in Scripts/Ci/Jobs.json")
    parser.add_argument(
        "--fetch-ci", action="store_true",
        help="wait for the ci.yml run of HEAD on origin and write build/linux-clang-debug/TestOutput/CI/<job>.json"
    )
    parser.add_argument(
        "--check-origin", nargs=2, metavar=("REMOTE", "URL"),
        help="pre-push hook: exit 0 only when URL is a public GitHub repository"
    )
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test and exit")
    return parser


def _mode(arguments: argparse.Namespace) -> str:
    modes = [
        mode
        for mode, given in (
            ("gate", arguments.gate is not None),
            ("check-requirements", arguments.check_requirements),
            ("ci-job", arguments.ci_job is not None),
            ("fetch-ci", arguments.fetch_ci),
            ("check-origin", arguments.check_origin is not None),
            ("self-test", arguments.self_test),
        )
        if given
    ]
    if len(modes) > 1:
        raise UsageError(" and ".join(_OPTION_NAMES[mode.replace("-", "_")] for mode in modes) + " exclude each other")
    return modes[0] if modes else "run"


def _given_options(arguments: argparse.Namespace) -> list[str]:
    defaults = {"no_build": False, "ci": False, "keep_going": False, "check_requirements": False, "fetch_ci": False,
                "self_test": False}
    return [name for name in _OPTION_NAMES if getattr(arguments, name) not in (None, defaults.get(name))]


def _check_mode_options(mode: str, arguments: argparse.Namespace) -> None:
    refused = [name for name in _given_options(arguments) if name not in _MODE_OPTIONS[mode]]
    if not refused:
        return
    names = ", ".join(_OPTION_NAMES[name] for name in refused)
    if mode == "gate":
        raise UsageError(f"--gate takes no {names}: a gate runs the fixed steps of Arch §16.6 (Testing.md §10.1)")
    if mode == "run":
        raise UsageError(f"{names} needs " + (
            "--gate" if "keep_going" in refused else
            "--check-requirements" if "phase" in refused else "its mode"))
    raise UsageError(f"{_OPTION_NAMES[mode.replace('-', '_')]} takes no {names}")


def default_context(environ: Mapping[str, str] | None = None) -> Context:
    environment = dict(os.environ if environ is None else environ)
    return Context(
        root=REPOSITORY_ROOT,
        out=sys.stdout,
        err=sys.stderr,
        processes=SubprocessRunner(),
        git=OnyxGitFacts(REPOSITORY_ROOT),
        environ=environment,
        python=sys.executable,
        host_system=platform.system(),
        cpu_count=os.cpu_count() or 1,
    )


def configure_console(*streams: TextIO) -> None:
    """Makes each stream write a character that its encoding lacks as a backslash escape instead of raising
    UnicodeEncodeError, keeping the encoding: a Windows console in code page 1252 cannot print every test name, path
    or compiler message, and a crash there would hide the failure being reported."""
    for stream in streams:
        if isinstance(stream, io.TextIOWrapper):
            stream.reconfigure(errors="backslashreplace")


def main(argv: Sequence[str] | None = None, context: Context | None = None) -> int:
    if context is None:
        configure_console(sys.stdout, sys.stderr)
    parser = _parser()
    arguments = parser.parse_args(argv)
    context = context or default_context()
    job: str | None = arguments.ci_job
    try:
        mode = _mode(arguments)
        _check_mode_options(mode, arguments)
        if mode == "self-test":
            return run_self_test()
        if mode == "check-requirements":
            return check_requirements(context, arguments.phase)
        if mode == "ci-job":
            return run_ci_job(context, arguments.ci_job, arguments.jobs)
        if mode == "fetch-ci":
            return fetch_ci(context)
        if mode == "check-origin":
            return check_origin(context, arguments.check_origin[0], arguments.check_origin[1])
        if mode == "gate":
            gate = arguments.gate

            def plan_factory(labels: TestLabels, presets: Presets) -> RunPlan:
                plan = plan_gate(gate, labels, presets, arguments.jobs, context.cpu_count)
                return RunPlan(**{**plan.__dict__, "keep_going": arguments.keep_going})

            return run_tests(context, plan_factory)

        def run_plan_factory(labels: TestLabels, presets: Presets) -> RunPlan:
            preset = presets.get(arguments.preset or DEFAULT_PRESET)
            step_labels = labels.default_names
            if arguments.labels is not None:
                step_labels = parse_labels(arguments.labels, labels)
            return plan_run(
                preset,
                step_labels,
                arguments.tests,
                arguments.ci,
                not arguments.no_build,
                arguments.jobs,
                arguments.repeat_until_fail,
                context.cpu_count,
            )

        return run_tests(context, run_plan_factory)
    except UsageError as error:
        parser.print_usage(context.err)
        print(f"RunTests.py: error: {error}", file=context.err)
        annotate_fatal_error(context, job, str(error))
        return EXIT_USAGE
    except EnvironmentProblem as error:
        for line in str(error).splitlines():
            print(f"RunTests.py: error: {line}", file=context.err)
        annotate_fatal_error(context, job, str(error))
        return EXIT_ENVIRONMENT
    except OnyxGit.GitError as error:
        print(f"RunTests.py: error: {error}", file=context.err)
        annotate_fatal_error(context, job, str(error))
        return EXIT_ENVIRONMENT
    except (DataError, OnyxJSON.JSONError) as error:
        print(f"RunTests.py: error: {error}", file=context.err)
        annotate_fatal_error(context, job, str(error))
        return EXIT_FAILED
    except KeyboardInterrupt:
        print("RunTests.py: interrupted", file=context.err)
        return EXIT_FAILED


if __name__ == "__main__":
    sys.exit(main())
