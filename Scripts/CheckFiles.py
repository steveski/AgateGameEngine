#!/usr/bin/env python3
"""CheckFiles.py: the file-hygiene lint of the Onyx repository (docs/Design/Testing.md §9.5, docs/Architecture.md
§2, §3.5).

'files' applies the rules below to every file git tracks or would add (the untracked files that .gitignore does not
exclude), read from the working tree; the third-party trees Vendor/<Name>/ are out of scope (Vendor/CMakeLists.txt,
Vendor/Vendor.json and the glue in Vendor/Integration/ are Onyx-owned), and the content-locked agent project
Examples/Trifall/ skips F1-F4 and F19 (Arch D114). C, C++ and GLSL are read after stripping comments and literal
contents (CheckLayering.py's lexer), Python through the tokenize module, Lua and CMake with their own lexers.

  F1   Text files are valid UTF-8 without a byte order mark.
  F2   Text files use LF only; files whose .gitattributes eol is crlf (.bat, .cmd, .ps1) keep CRLF.
  F3   A non-empty text file ends with a newline and no line ends with a space or a tab.
       (A text file is one that .gitattributes does not mark binary or -text and, for text=auto, that holds no NUL
       byte in its first 8000 bytes, as git decides.)
  F4   In the comments of C, C++, GLSL, CMake, Python and Lua files, TODO appears only as
       "TODO(<Area>): KI-<WP>-<n> <text>" with an existing, not Closed docs/KnownIssues/KI-<WP>-<n>.md and <Area> a
       module or one of Editor, Automation, Player, Tools, Build, Vendor, Tests, Docs; FIXME, XXX and HACK never
       (Arch D67, CodeStyle §5). Markers inside string literals are text, not comments.
  F5   No generated file: api.json, onyx.d.lua, commands.json, compile_commands.json, CMakeUserPresets.json, *.spv,
       *.oxpak, *.oxmesh, *.oxtex, *.oxenv, *.oxmodel, *.oxclip, *.actual.png, *.diff.png, or anything inside a
       .onyx/, build/ or Exports/ directory (Arch D25, D59, D96).
  F6   File and folder names under */Source/, */Shaders/ and Tests/ are PascalCase (the part before the first "."
       of a file name); oxpch.*, Main.cpp, CMakeLists.txt, Tests.cmake and names starting with "." are exceptions.
  F7   Onyx-owned C and C++ headers start with the line "#pragma once"; a .cpp of a target that precompiles oxpch.h
       (Onyx, OnyxTools, OnyxEditorLib, OnyxTestSupport and the test executables, i.e. Onyx/Source/,
       OnyxTools/Source/OnyxTools/, OnyxEditor/Source/OnyxEditor/, Tests/{Support,Unit,Editor,GPU,Golden,System}/,
       Tests/Fuzz/Entries/, Tests/Perf/<Module>/ and Tests/Robustness/*.cpp) starts its code with #include "oxpch.h".
  F8   In Onyx/Source/Onyx/, each .Field("X", &T::Y of a DescribeType has X equal to Y (Scene.md §3.1).
  F9   No *_clock::now (qualified by std::chrono:: or not), no alias of a std::chrono clock ("= std::chrono::
       steady_clock", "typedef std::chrono::system_clock"), no "using namespace std::chrono" or using-declaration of
       a clock, and no time(, rand( or std::random_device in Tests/{Unit,Editor,GPU,Golden,System}/.
  F10  Every NOLINT, NOLINTNEXTLINE and NOLINTBEGIN of an Onyx-owned C or C++ comment names its checks and gives a
       reason, "NOLINT(<check>[,<check>...]): <reason>"; NOLINTEND names its checks.
  F11  Tests/Sanitizers/*.supp and Tests/Sanitizers/Ignorelist.txt: every entry is "<type>:<pattern>" with a type
       its sanitizer knows, follows (directly or in a block of entries) a "# <reason>; KI-<WP>-<n>" line naming an
       existing, not Closed known-issue file, names third-party code only (no Onyx frame, library or source, no
       pattern of wildcards alone; ignorelist src: patterns start with */Vendor/<Name>/) and, in the ignorelist,
       sits under an [address], [undefined] or [thread] section (Arch §3.2, D98).
  F12  GLSL function definitions and declarations under */Shaders/ are PascalCase (main excepted); parameters and
       recognised local declarations are camelCase (CodeStyle §6).
  F13  Each OX_TEST_PENDING marker of Tests/** takes a string literal "N.k"; 'pending' lists the markers for
       RunTests.py (T17).
  F14  No identifier, file or folder name writes a listed acronym of Scripts/Acronyms.json in another casing
       (GpuError, Json, Uuid) at a word boundary (Arch D87, CodeStyle §1). Words are split at "_", ".", "-" and at
       case changes (UIText is UI + Text); an all-lower-case word is never an acronym violation, which is how
       camelCase starts one (jsonText) and how Python's snake_case and module names write words (parse_json, gpu),
       so F14 judges Python identifiers by their PascalCase and camelCase words only; the third-party proper names
       of CodeStyle §1 (ImGui, ImGuizmo, EnTT, NVRHI, GLFW, Vulkan, MoltenVK, Lua, Jolt, Mesa, NlohmannJson) are
       taken out of a name wherever they appear in it before its words are judged (ImGuiRenderer.h, OnImGuiRender,
       Shaders/ImGui/ pass; ImGuiJsonDump.h and WriteImGuiJsonDump fail on Json). Checked: identifiers of
       Onyx-owned C and C++ (not Vendor/Integration/, which is exempt from naming), GLSL under */Shaders/, Lua under
       Tests/FeatureTest/ and every Onyx-owned Python file; file and folder names under */Source/, */Shaders/,
       Tests/ and Scripts/. Skipped: tokens whose qualifier chain holds a third-party namespace or prefix
       (nvrhi::CpuAccessMode, std::chrono::duration, JPH::, ImGuiIO::Fonts; a template-id qualifier counts by its
       template name) or that the global scope qualifies directly ("::GetCurrentProcessId", a C or OS API, also
       after a keyword: "return ::GetCurrentProcessId()"), member names after "." or "->" (C, C++, GLSL, Python; a
       pack's "..." is no member access), names with a third-party prefix (ImGui..., Im<Upper>, ma_, stbi, stbtt,
       cgltf, glfw, vk, Vk, VK_, lua_, gl_, ...) and #include lines; Onyx's own qualified names (Onyx::GpuError,
       Renderer::JsonStats, ::Onyx::UuidSeed, also after a keyword) are checked.
  F15  No CMake command, command keyword, variable, property, policy, generator expression, presets schema version,
       preset field or preset macro newer than CMake 3.28, per Scripts/CMakeCompat.json (compiled from the official
       CMake 3.29-4.5 release notes); cmake_minimum_required and cmake_policy(VERSION) name at most 3.28, and a
       newer policy is set only under "if(POLICY CMP<NNNN>)": every policy numbered from CMP0156 (the first after
       CMake 3.28's CMP0155) on, listed in the data or not, since policies are numbered in release order. Checked:
       every Onyx-owned CMakeLists.txt and *.cmake file and CMakePresets.json.
  F16  Under */Source/ and Tests/, a file or folder name that contains Windows, Win32, Win, MacOS, Darwin, Apple,
       Posix, Unix or Linux as a whole PascalCase word (at the start or after a lower-case letter, a digit or "_",
       and followed by an upper-case letter, a digit, "." or the end) is an <OS>/ folder or a <Name><OS>.<ext> file
       with OS one of Linux, Windows, MacOS, Posix (Arch D88); Window.h and EditorWindow/ pass.
  F17  In a request line of Tests/Scenarios/**/*.jsonl, a param that accepts an absolute path (project.create and
       project.open Path, asset.import Sources, project.export OutputDirectory and PlayerRuntime, player.run
       Directory, docs.export OutputDirectory; Automation.md §10.4) is relative or starts with ${ProjectDir},
       ${ScenarioDir}, ${TempDir} or ${InputsDir}; no decoded string of any line (keys included, Expect pointers
       excluded) contains /home/, /Users/, /root/ or <drive>:/Users/ (<drive>:\\Users\\); every line is a JSON object
       (Arch D95).
  F18  In the C and C++ files of Tests/**, every doctest test case outside a preprocessor directive (TEST_CASE,
       TEST_CASE_CLASS, TEST_CASE_FIXTURE, TEST_CASE_TEMPLATE, TEST_CASE_TEMPLATE_DEFINE and the SCENARIO forms, also
       spelled DOCTEST_...) is named by string literals, adjacent ones joined and only decorators ('* ...') after
       them, and the name they spell (escapes decoded, raw literals included) holds no ';': the pinned
       doctestAddTests.cmake reads the --list-test-cases output as a CMake list, so CTest would register the parts
       of such a name, which select no case, and the case would never run (Testing.md §2.4). No preprocessor
       directive but an #include or #import names one of these macros: the cases of a macro that wraps or aliases
       one have names that this scan never reads, so such a macro needs F18 extended first.
  F19  No line of a C, C++ or GLSL file is wider than 120 columns (CodeStyle §2, .clang-format's ColumnLimit), also
       where clang-format leaves a line as it is: comments (ReflowComments: Never) and raw string literals, which it
       never splits (it splits ordinary ones, BreakStringLiterals). Columns count as clang-format counts them: a tab
       advances to the next multiple of 4, a wide or full-width East Asian character (East_Asian_Width W or F) takes
       2, a non-spacing or enclosing combining mark (Mn, Me) none and every other code point 1. Each such line is
       reported with its width. Checked: every C, C++ and GLSL file outside Vendor/<Name>/, Vendor/Integration/
       included, which Format.py formats too.

Commands:
  files [--staged | --changed [--base REF]] [PATH ...]
                   Check the files (all candidates, the staged ones or the changed ones, narrowed to PATHs) against
                   F1-F19. --staged selects 'git diff --cached --name-only --diff-filter=ACMR HEAD' (every staged
                   file while HEAD does not exist yet); --changed the files changed since the merge base of --base
                   (default main) and HEAD, untracked files that are not ignored included; files are read from the
                   working tree.
  downloads --preset P
                   Configure preset P into a scratch build directory (under $TMPDIR when that names a directory
                   inside this repository, as CTest's TestOutput/Tmp does, else under build/Tmp/; never the preset's
                   own build directory) with "--trace-expand --trace-format=json-v1 --trace-redirect" and
                   FETCHCONTENT_FULLY_DISCONNECTED=ON, and fail if any executed command is FetchContent_*,
                   ExternalProject_Add* or file(DOWNLOAD) (Arch §3.5); the scratch directory is removed afterwards.
  pending [--json]
                   List the OX_TEST_PENDING markers of Tests/** as "path:line: N.k "case"" lines, or with --json as
                   one canonical PendingMarkers document {FormatVersion, Markers[{Case, File, Line, WorkPackage}],
                   Type} on stdout (Case is null when the marker decorates no TEST_CASE). RunTests.py reads it (T17).
  include-directories --build-dir DIR
                   Read DIR/compile_commands.json, clang's JSON compilation database: the "arguments" of each entry,
                   or its "command" split as clang's tools split it (POSIX shell rules; Windows rules on Windows).
                   Collect every include directory: -I, -isystem, -iquote, -idirafter, -isystem-after, -cxx-isystem,
                   --include-directory and --include-directory-after, joined or followed by the directory, and for a
                   cl or clang-cl compiler /I, -I, /external:I, -external:I, /imsvc and -imsvc; a relative directory
                   is relative to the entry's "directory", and an @FILE response file inside the work tree or DIR is
                   read (one elsewhere fails). Only the include directories that lie inside the work tree or DIR are
                   listed: that is decided by their path alone, followed part by part with lstat and readlink (a
                   symbolic link, and on Windows a directory junction or another name-surrogate reparse point, is a
                   link), so no include directory or response file outside them (a system directory, a link's target)
                   is ever listed, opened or stat'ed; only the two tree roots themselves are resolved, as
                   os.path.realpath does. Fail when a file or directory directly inside a listed directory has, letter
                   case ignored, the name of a C or C++ standard library header (Scripts/StandardHeaders.json, which
                   Vendor.py shares): macOS and Windows fold case, so '#include <version>' would open a VERSION file
                   there before the toolchain's own header. Also fail when no include directory lies inside the work
                   tree or DIR: the database then describes another tree, and nothing would be checked.

Options:
  --root DIR       Work on the git work tree whose top level is DIR instead of the one that holds this script; its own
                   Scripts/Acronyms.json, Scripts/CMakeCompat.json, Scripts/StandardHeaders.json and docs/KnownIssues/
                   are read.
  --self-test      Run the offline self-test: every rule's seeded violations and allowed forms in temporary git
                   repositories, 'downloads' on temporary CMake projects and 'include-directories' on temporary
                   compile databases, under $TMPDIR when that names a directory inside this repository, else under
                   build/Tmp/; it removes them afterwards.

Usage:
    python3 Scripts/CheckFiles.py [--root DIR] files [--staged | --changed [--base REF]] [PATH ...]
    python3 Scripts/CheckFiles.py [--root DIR] downloads --preset P
    python3 Scripts/CheckFiles.py [--root DIR] pending [--json]
    python3 Scripts/CheckFiles.py [--root DIR] include-directories --build-dir DIR
    python3 Scripts/CheckFiles.py --self-test

Exit codes:
    0  no violation, no download command, no include directory entry named like a standard header (or the self-test
       passed)
    1  a violation, an unreadable file or data file, a download command at configure time, a configure that
       failed, a standard header's name in an include directory, a compile database that is missing, unreadable or
       names no include directory inside the trees, or a failed self-test case
    2  usage error: bad arguments, an unknown preset, a --base revision that does not exist or shares no history
       with HEAD, a PATH that does not exist or lies outside the work tree, a --root that is not a work tree's top
       level, a --build-dir that is not a directory
    4  environment: git or cmake is missing, or this script does not lie in a git work tree

API: check_paths, pending_markers (PendingMarker), CheckContext, load_context, lex_cmake, lex_lua, line_width,
miscased_words, parse_trace, split_command, include_directories, load_compile_database, IncludeTrees,
check_include_directories. Scripts import it as a sibling module: 'import CheckFiles' from Scripts/.
"""

import argparse
import builtins
import dataclasses
import io
import keyword
import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import tokenize
import unicodedata
from collections.abc import Callable, Iterable, Iterator, Mapping, Sequence
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any, Final

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/CheckFiles.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

# No bytecode beside the scripts (Arch §16.1): the sibling modules imported below are never cached in __pycache__.
sys.dont_write_bytecode = True
_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared modules live next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import CheckLayering  # noqa: E402
import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402
import Vendor  # noqa: E402
from CheckLayering import Comment, Violation  # noqa: E402

REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent
"""The top level of the work tree that holds this script, the default --root."""

ACRONYMS_PATH: Final = PurePosixPath("Scripts/Acronyms.json")
CMAKE_COMPAT_PATH: Final = PurePosixPath("Scripts/CMakeCompat.json")
STANDARD_HEADERS_PATH: Final = PurePosixPath("Scripts/StandardHeaders.json")
"""The C and C++ standard header names that include-directories checks, shared with Vendor.py sync and verify."""
COMPILE_DATABASE_NAME: Final = "compile_commands.json"
KNOWN_ISSUES_DIRECTORY: Final = PurePosixPath("docs/KnownIssues")
DEFAULT_BASE: Final = "main"
CONTENT_LOCKED: Final = "Examples/Trifall/"
"""The agent project that git stores under its own .gitattributes; F1-F4 and F19 skip it (Arch D114)."""

C_FAMILY_SUFFIXES: Final = CheckLayering.C_FAMILY_SUFFIXES
HEADER_SUFFIXES: Final = CheckLayering.HEADER_SUFFIXES
GLSL_SUFFIXES: Final = frozenset({".vert", ".frag", ".comp", ".geom", ".tesc", ".tese", ".glsl", ".glslh"})
F12_SUFFIXES: Final = frozenset({".vert", ".frag", ".comp", ".glslh"})
ONYX_CODE_ROOTS: Final = ("Onyx/", "OnyxEditor/", "OnyxPlayer/", "OnyxShaderTools/", "OnyxTools/", "Tests/", "Tools/")
"""Where Onyx C and C++ code lives (Arch §2); Vendor/Integration/ is the one other, naming-exempt place."""
INTEGRATION_DIRECTORY: Final = "Vendor/Integration/"
MAX_LINE_COLUMNS: Final = 120
"""F19's limit, CodeStyle §2 and .clang-format's ColumnLimit."""
TAB_COLUMNS: Final = 4
"""The tab width of CodeStyle §2 and .clang-format's TabWidth: a tab advances to the next multiple of it."""

AREAS: Final = frozenset(
    {
        "Core", "Platform", "RHI", "Asset", "Scene", "Renderer", "Physics", "Audio", "Script", "Runtime",
        "Editor", "Automation", "Player", "Tools", "Build", "Vendor", "Tests", "Docs",
    }
)
"""The <Area> of a TODO and of a known-issue file: a module name or one of the commit areas (Arch §17.5)."""

GENERATED_NAMES: Final = frozenset(
    {"api.json", "onyx.d.lua", "commands.json", "compile_commands.json", "CMakeUserPresets.json"}
)
GENERATED_SUFFIXES: Final = (
    ".spv", ".oxpak", ".oxmesh", ".oxtex", ".oxenv", ".oxmodel", ".oxclip", ".actual.png", ".diff.png"
)
"""Built or cooked outputs (Arch §8.3: the cooked .ox* formats live in the cache and paks only, D59)."""
GENERATED_DIRECTORIES: Final = frozenset({".onyx", "build", "Exports"})

PASCAL_CASE: Final = re.compile(r"[A-Z][A-Za-z0-9]*\Z")
CAMEL_CASE: Final = re.compile(r"[a-z][A-Za-z0-9]*\Z")
F6_EXCEPTIONS: Final = frozenset({"Main.cpp", "CMakeLists.txt", "Tests.cmake"})

PRECOMPILED_HEADER_SOURCES: Final = CheckLayering.PathPatterns(
    [
        "Onyx/Source/**",
        "OnyxEditor/Source/OnyxEditor/**",
        "OnyxTools/Source/OnyxTools/**",
        "Tests/Editor/**",
        "Tests/Fuzz/Entries/**",
        "Tests/GPU/**",
        "Tests/Golden/**",
        "Tests/Perf/*/**",
        "Tests/Robustness/*.cpp",
        "Tests/Support/**",
        "Tests/System/**",
        "Tests/Unit/**",
    ]
)
"""The .cpp files of the targets that precompile oxpch.h (Testing.md §9.5 F7; the globs of Onyx/, OnyxTools/,
OnyxEditor/ and Tests/CMakeLists.txt). OnyxEditor/Source/Main.cpp, OnyxPlayer, the tools and the other Tests/
directories (stand-in executables, the vendor smoke target, the naming samples) precompile nothing."""

DETERMINISTIC_TEST_DIRECTORIES: Final = ("Tests/Unit/", "Tests/Editor/", "Tests/GPU/", "Tests/Golden/", "Tests/System/")
F9_PATTERNS: Final = (
    re.compile(r"\b(?:std::chrono::)?\w+_clock::now\b"),
    re.compile(r"(?:=|\btypedef)[ \t\n]*(?:std::)?(?:chrono::)?\w+_clock\b(?![ \t\n]*::)"),
    re.compile(r"\busing[ \t\n]+(?:namespace[ \t\n]+std::chrono\b|std::chrono::\w+_clock\b)"),
    re.compile(r"(?<![\w.>])(?:std::)?time[ \t]*\([ \t]*(?:(?:nullptr|NULL|0)[ \t]*\)|&|\))"),
    re.compile(r"(?<![\w.>])rand[ \t]*\("),
    re.compile(r"\bstd::random_device\b"),
)

SANITIZER_DIRECTORY: Final = "Tests/Sanitizers/"
IGNORELIST: Final = "Ignorelist.txt"
SANITIZER_TYPES: Final = {
    "Asan.supp": frozenset(
        {"alloc_dealloc_mismatch", "interceptor_name", "interceptor_via_fun", "interceptor_via_lib", "odr_violation"}
    ),
    "Lsan.supp": frozenset({"leak"}),
    "Tsan.supp": frozenset({"called_from_lib", "deadlock", "mutex", "race", "race_top", "signal", "thread"}),
    IGNORELIST: frozenset({"fun", "global", "mainfile", "src", "type"}),
}
"""The entry types of each suppression file (the comment headers of Tests/Sanitizers/) and of the ignorelist."""
IGNORELIST_SECTIONS: Final = frozenset({"address", "undefined", "thread"})
ONYX_PATH_SEGMENTS: Final = frozenset(
    {"Onyx", "OnyxEditor", "OnyxPlayer", "OnyxShaderTools", "OnyxTools", "Tests", "Tools"}
)

SCENARIO_DIRECTORY: Final = "Tests/Scenarios/"
SCENARIO_PATH_PARAMETERS: Final = {
    "asset.import": ("Sources",),
    "docs.export": ("OutputDirectory",),
    "player.run": ("Directory",),
    "project.create": ("Path",),
    "project.export": ("OutputDirectory", "PlayerRuntime"),
    "project.open": ("Path",),
}
"""The params that accept an absolute path (Automation.md §10.4's ValidateProjectPath exceptions); every other path
param is project-relative by ValidateProjectPath at run time."""
SCENARIO_VARIABLES: Final = ("InputsDir", "ProjectDir", "ScenarioDir", "TempDir")
"""The variables a scenario string may start with (Automation.md §13)."""
HOME_PREFIX: Final = re.compile(r"/home/|/Users/|/root/|[A-Za-z]:(?i:[\\/]users[\\/])")

OS_WORD: Final = re.compile(
    r"(?:^|(?<=[a-z0-9_]))(Windows|Win32|Win|MacOS|Darwin|Apple|Posix|Unix|Linux)(?=[A-Z0-9.]|$)"
)
OS_NAMES: Final = ("Linux", "MacOS", "Posix", "Windows")
OS_FILE: Final = re.compile(r"[A-Za-z0-9_]+(?:Linux|MacOS|Posix|Windows)\.[^/]+\Z")

PRESETS_FILE: Final = "CMakePresets.json"

_WORD: Final = re.compile(r"[A-Z]+(?=[A-Z][a-z])|[A-Z][a-z]+|[A-Z]+|[a-z]+|[0-9]+")
_IDENTIFIER: Final = re.compile(r"(?<![\w$])[A-Za-z_][A-Za-z0-9_]*")
_THIRD_PARTY_PREFIX: Final = re.compile(
    r"(?:ImGuizmo|ImGui|Im(?=[A-Z0-9])|IM_|IMGUI_|ma_|MA_|stbi|STBI|stbtt|STBTT|stb_|STB_|cgltf|CGLTF|glfw|GLFW"
    r"|_glfw|vk(?=[A-Z])|Vk(?=[A-Z])|VK_|PFN_|lua_|luaL_|luaopen_|luai_|LUA_|LUAI_|JPH_|GLM_|glslang_|GLSLANG_"
    r"|SPDLOG_|FMT_|JSON_|NLOHMANN_|ENTT_|SOL_|DOCTEST_|ASIO_|NVRHI_|gl_|GL_|SMikkTSpace|genTangSpace)"
)
_THIRD_PARTY_NAMESPACES: Final = frozenset(
    {
        "ImGui", "ImGuizmo", "JPH", "asio", "doctest", "entt", "fmt", "glm", "glslang", "nlohmann", "nvrhi", "sol",
        "spdlog", "spv", "std", "vk",
    }
)

THIRD_PARTY_NAMES: Final = (
    "EnTT", "GLFW", "ImGui", "ImGuizmo", "Jolt", "Lua", "Mesa", "MoltenVK", "NlohmannJson", "NVRHI", "Vulkan",
)
"""The third-party proper names of CodeStyle §1, which keep their spelling (not acronyms): F14 takes them out of a
name, wherever they appear in it, before it judges the words (ImGuiRenderer.h, OnImGuiRender, Shaders/ImGui/)."""
_THIRD_PARTY_NAME: Final = re.compile(
    "|".join(re.escape(name) for name in sorted(THIRD_PARTY_NAMES, key=len, reverse=True))
)

_MARKER: Final = re.compile(r"\b(TODO|FIXME|XXX|HACK)\b")
_TODO_FORM: Final = re.compile(r"TODO\((?P<area>[^()\s]*)\): (?P<id>KI-\d+(?:\.\d+)?-[1-9][0-9]*) \S")
_CLOSED_STATUS: Final = re.compile(r"^- \*\*Status:\*\* Closed\b", re.M)
_NOLINT: Final = re.compile(r"\bNOLINT(NEXTLINE|BEGIN|END)?\b")
_NOLINT_FORM: Final = re.compile(r"NOLINT(?:NEXTLINE|BEGIN|END)?\((?P<checks>[^()]*)\)(?P<rest>[^\n]*)")
_NOLINT_CHECK: Final = re.compile(r"[A-Za-z0-9*?._-]+\Z")
_NOLINT_REASON: Final = re.compile(r"[ \t]*:[ \t]*[^\s*/]")
_FIELD: Final = re.compile(
    r"\.Field\s*(?:<[^<>;]*>)?\s*\(\s*\"((?:[^\"\\\n]|\\.)*)\"\s*,\s*&\s*((?:[A-Za-z_]\w*\s*::\s*)+)([A-Za-z_]\w*)"
)
_PENDING: Final = re.compile(r"\bOX_TEST_PENDING\b")
_PENDING_CALL: Final = re.compile(r"OX_TEST_PENDING[ \t]*\([ \t\n]*\"(?P<package>[^\"\\\n]*)\"[ \t\n]*\)")
_PENDING_PACKAGE: Final = re.compile(r"[0-9]+\.[0-9]+\Z")
_TEST_CASE_MACRO: Final = re.compile(r"\b(TEST_CASE_FIXTURE|TEST_CASE_TEMPLATE|TEST_CASE|SCENARIO)\s*\(")
_STRING_LITERAL: Final = re.compile(r"\"((?:[^\"\\\n]|\\.)*)\"")
_REASON_LINE: Final = re.compile(r"#[ \t]*(?P<reason>\S.*?)[ \t]*;[ \t]*(?P<id>KI-\d+(?:\.\d+)?-[1-9][0-9]*)[ \t]*\Z")
_SANITIZER_ENTRY: Final = re.compile(r"(?P<type>[a-z_]+):(?P<pattern>\S.*)\Z")
_SECTION: Final = re.compile(r"\[(?P<name>[^\]]*)\]\Z")
_WILDCARDS_ONLY: Final = re.compile(r"[\s*?.\[\]\\/:=]*\Z")
_VENDOR_SOURCE: Final = re.compile(r"\*/Vendor/(?P<name>[^/*?\[\]]+)/")
_ABSOLUTE_PATH: Final = re.compile(r"[/\\]|[A-Za-z]:[\\/]")
_CMAKE_VARIABLE: Final = re.compile(r"\$(?:CACHE)?\{([A-Za-z0-9_./+-]+)\}")
_CMAKE_GENEX: Final = re.compile(r"\$<([A-Za-z_][A-Za-z0-9_]*)")
_CMAKE_TARGET_PROPERTY: Final = re.compile(r"\$<TARGET_PROPERTY:(?:[^,>]*,)?([A-Za-z_][A-Za-z0-9_]*)>")
_CMAKE_VERSION: Final = re.compile(r"[0-9]+(?:\.[0-9]+)*")
_PRESET_MACRO: Final = re.compile(r"\$\{([A-Za-z]+)\}")
_POLICY: Final = re.compile(r"CMP([0-9]{4})")
_PROPERTY_PAIR_COMMANDS: Final = frozenset(
    {"set_target_properties", "set_source_files_properties", "set_directory_properties", "set_tests_properties"}
)


# ----------------------------------------------------------------------------------------------------------------------
# Paths and file kinds


def is_vendored(path: str) -> bool:
    """True for a file inside a third-party tree Vendor/<Name>/ (Vendor/Integration/ is Onyx-owned glue)."""
    parts = path.split("/")
    return len(parts) >= 3 and parts[0] == "Vendor" and parts[1] != "Integration"


def is_content_locked(path: str) -> bool:
    return path.startswith(CONTENT_LOCKED)


def is_cmake(path: str) -> bool:
    name = PurePosixPath(path).name
    return name == "CMakeLists.txt" or name.endswith(".cmake")


def is_python(path: str, data: bytes) -> bool:
    """True for a .py file or an extensionless script whose shebang names Python."""
    if path.endswith(".py"):
        return True
    if PurePosixPath(path).suffix:
        return False
    first_line = data.split(b"\n", 1)[0]
    return first_line.startswith(b"#!") and b"python" in first_line


def is_onyx_code(path: str) -> bool:
    """True for Onyx C and C++ code that the naming rules cover (not Vendor/Integration/)."""
    return path.startswith(ONYX_CODE_ROOTS)


def _scoped_parts(path: str, scopes: Sequence[str]) -> tuple[list[str], list[str]] | None:
    """Splits a path at its scope: a top-level directory scope ("Tests/", "Scripts/") or else the first */Source/ or
    */Shaders/ folder (by the names in scopes). Returns (the parts up to the scope folder, the parts below it), or None
    outside every scope."""
    parts = path.split("/")
    for scope in scopes:
        if scope.endswith("/") and parts[0] == scope[:-1] and len(parts) > 1:
            return parts[:1], parts[1:]
    for index in range(1, len(parts) - 1):
        if parts[index] in scopes:
            return parts[: index + 1], parts[index + 1:]
    return None


def _named_parts(path: str, scopes: Sequence[str]) -> Iterator[tuple[str, str, bool]]:
    """(the path of the part, its name, whether it is the file) for every folder and the file below a scope."""
    scoped = _scoped_parts(path, scopes)
    if scoped is None:
        return
    prefix, below = scoped
    for index, name in enumerate(below):
        yield "/".join(prefix + below[: index + 1]), name, index == len(below) - 1


# ----------------------------------------------------------------------------------------------------------------------
# Data: acronyms, CMake compatibility, known issues


class DataError(ValueError):
    """A data file (Scripts/Acronyms.json, Scripts/CMakeCompat.json) is missing or malformed."""


def _version(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


_LANGUAGES: Final = (
    "ASM", "ASM-ATT", "ASM_MARMASM", "ASM_MASM", "ASM_NASM", "C", "CSharp", "CUDA", "CXX", "Fortran", "HIP", "ISPC",
    "Java", "OBJC", "OBJCXX", "RC", "Rust", "SYCL", "Swift",
)
_LANGUAGE_PATTERN: Final = "(?:" + "|".join(re.escape(name) for name in sorted(_LANGUAGES, key=len, reverse=True)) + ")"
_PLACEHOLDER: Final = re.compile(r"<([A-Za-z_-]+)>")


def _template_regex(name: str) -> re.Pattern[str]:
    """A CMakeCompat name with placeholders (<LANG>, <CONFIG>, <PROJECT-NAME>, ...) as a full-match regex."""
    parts: list[str] = []
    position = 0
    for match in _PLACEHOLDER.finditer(name):
        parts.append(re.escape(name[position:match.start()]))
        placeholder = match.group(1)
        if placeholder == "LANG":
            parts.append(_LANGUAGE_PATTERN)
        elif placeholder == "PROJECT-NAME":
            parts.append(r"[A-Za-z0-9_.+-]+")
        else:
            parts.append(r"[A-Za-z0-9_]+")
        position = match.end()
    parts.append(re.escape(name[position:]))
    return re.compile("".join(parts) + r"\Z")


class _NameTable:
    """Names (with placeholders) mapped to the CMake version that added them."""

    def __init__(self, names: Mapping[str, str]) -> None:
        self.exact = {name: version for name, version in names.items() if "<" not in name}
        self.templates = [(name, _template_regex(name), version) for name, version in names.items() if "<" in name]

    def lookup(self, token: str) -> tuple[str, str] | None:
        """(the listed name, its version) for a token, or None."""
        if token in self.exact:
            return token, self.exact[token]
        for name, regex, version in self.templates:
            if regex.match(token):
                return name, version
        return None


@dataclasses.dataclass(frozen=True)
class CommandKeyword:
    """A command form that a CMake release added: the commands it applies to, the sub-command (first argument) it
    needs, if any, and the keywords or argument prefixes that mark it."""

    commands: frozenset[str]
    sub_commands: frozenset[str]
    keywords: frozenset[str]
    prefixes: tuple[str, ...]
    version: str


@dataclasses.dataclass(frozen=True)
class PresetField:
    """A presets field that a CMake release added; path segments are keys, "*" one segment, "**" any number."""

    path: tuple[str, ...]
    version: str
    value: object
    has_value: bool


@dataclasses.dataclass(frozen=True)
class CMakeCompat:
    """Scripts/CMakeCompat.json: what each CMake release after the supported one added."""

    maximum: tuple[int, ...]
    maximum_text: str
    commands: Mapping[str, str]
    command_keywords: tuple[CommandKeyword, ...]
    variables: _NameTable
    properties: _NameTable
    policies: Mapping[str, str]
    first_newer_policy: int
    generator_expressions: Mapping[str, str]
    preset_fields: tuple[PresetField, ...]
    preset_macros: Mapping[str, str]
    preset_schema_versions: Mapping[int, str]


def _read_version_map(reader: OnyxJSON.ObjectReader, key: str) -> dict[str, str]:
    value = reader.get(key, dict)
    for name, version in value.items():
        if not isinstance(version, str) or not re.fullmatch(r"[0-9]+\.[0-9]+", version):
            raise reader.error(f"{reader.owner}.{key} values must be versions such as \"3.29\"", key, name)
    return dict(value)


def _string_set(reader: OnyxJSON.ObjectReader, key: str) -> frozenset[str]:
    values = reader.get(key, list, [])
    if not all(isinstance(value, str) and value for value in values):
        raise reader.error(f"{reader.owner}.{key} must hold non-empty strings", key)
    return frozenset(values)


def _first_newer_policy(reader: OnyxJSON.ObjectReader, policies: Mapping[str, str]) -> int:
    """The number of the first policy after the supported CMake: the smallest one of Policies, whose keys must be
    CMP<NNNN> names without a gap up to the newest one (policies are numbered in release order)."""
    numbers: list[int] = []
    for name in policies:
        match = _POLICY.fullmatch(name)
        if match is None:
            raise reader.error(f"Policies holds '{name}', which is no CMP<NNNN> policy name", "Policies", name)
        numbers.append(int(match.group(1)))
    if not numbers:
        raise reader.error("Policies must list the policies newer than the supported CMake", "Policies")
    missing = sorted(set(range(min(numbers), max(numbers) + 1)) - set(numbers))
    if missing:
        raise reader.error(f"Policies skips CMP{missing[0]:04d}: policies are numbered without gaps", "Policies")
    return min(numbers)


def _read_command_keyword(item: object, pointer: str, source: str) -> CommandKeyword:
    entry = OnyxJSON.ObjectReader(item, "CommandKeyword", pointer=pointer, source=source)
    commands = _string_set(entry, "Commands")
    keyword_entry = CommandKeyword(
        commands=frozenset(name.lower() for name in commands),
        sub_commands=_string_set(entry, "SubCommands"),
        keywords=_string_set(entry, "Keywords"),
        prefixes=tuple(sorted(_string_set(entry, "Prefixes"))),
        version=entry.get("Version", str),
    )
    entry.finish()
    if not commands or not (keyword_entry.sub_commands or keyword_entry.keywords or keyword_entry.prefixes):
        raise entry.error("a CommandKeyword names Commands and SubCommands, Keywords or Prefixes")
    return keyword_entry


def _read_preset_field(item: object, pointer: str, source: str) -> PresetField:
    entry = OnyxJSON.ObjectReader(item, "PresetField", pointer=pointer, source=source)
    field_path = entry.get("Path", str)
    has_value = entry.has("Value")
    value = entry.get("Value", (type(None), bool, int, float, str, list, dict), None)
    field = PresetField(tuple(field_path.split("/")), entry.get("Version", str), value, has_value)
    entry.finish()
    return field


def load_cmake_compat(path: Path) -> CMakeCompat:
    """Reads Scripts/CMakeCompat.json strictly. Raises DataError."""
    source = os.fspath(path)
    try:
        reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "CMakeCompat", source=source)
        if reader.get("Type", str) != "CMakeCompat":
            raise reader.error("Type must be \"CMakeCompat\"", "Type")
        if reader.get("FormatVersion", int) != 1:
            raise reader.error("FormatVersion must be 1", "FormatVersion")
        reader.get("Description", str)
        reader.get("Sources", list)
        maximum = reader.get("MaximumVersion", str)
        keywords = tuple(
            _read_command_keyword(item, reader.child("CommandKeywords", index), source)
            for index, item in enumerate(reader.get("CommandKeywords", list))
        )
        fields = tuple(
            _read_preset_field(item, reader.child("PresetFields", index), source)
            for index, item in enumerate(reader.get("PresetFields", list))
        )
        schema_versions: dict[int, str] = {}
        for key, version in reader.get("PresetSchemaVersions", dict).items():
            if not key.isdigit() or not isinstance(version, str):
                raise reader.error(
                    "PresetSchemaVersions maps schema versions to CMake versions", "PresetSchemaVersions", key
                )
            schema_versions[int(key)] = version
        policies = _read_version_map(reader, "Policies")
        compat = CMakeCompat(
            maximum=_version(maximum),
            maximum_text=maximum,
            commands={name.lower(): version for name, version in _read_version_map(reader, "Commands").items()},
            command_keywords=keywords,
            variables=_NameTable(_read_version_map(reader, "Variables")),
            properties=_NameTable(_read_version_map(reader, "Properties")),
            policies=policies,
            first_newer_policy=_first_newer_policy(reader, policies),
            generator_expressions=_read_version_map(reader, "GeneratorExpressions"),
            preset_fields=fields,
            preset_macros=_read_version_map(reader, "PresetMacros"),
            preset_schema_versions=schema_versions,
        )
        reader.finish()
        return compat
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None
    except OSError as error:
        raise DataError(f"{source}: cannot read the file: {error.strerror or error}") from None


def load_acronyms(path: Path) -> frozenset[str]:
    """Reads Scripts/Acronyms.json strictly (Arch D87). Raises DataError."""
    source = os.fspath(path)
    try:
        reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "Acronyms", source=source)
        if reader.get("Type", str) != "Acronyms" or reader.get("FormatVersion", int) != 1:
            raise reader.error("an Acronyms document has Type \"Acronyms\" and FormatVersion 1")
        acronyms = reader.get("Acronyms", list)
        reader.finish()
    except OnyxJSON.JSONError as error:
        raise DataError(str(error)) from None
    except OSError as error:
        raise DataError(f"{source}: cannot read the file: {error.strerror or error}") from None
    if not acronyms or not all(isinstance(item, str) and re.fullmatch(r"[A-Z][A-Z0-9]*", item) for item in acronyms):
        raise DataError(f"{source}: /Acronyms must list upper-case acronyms")
    return frozenset(acronyms)


@dataclasses.dataclass
class CheckContext:
    """Everything a check needs besides the file: the work tree, the data files, a known-issue cache and the folders
    already reported."""

    root: Path
    acronyms: frozenset[str]
    compat: CMakeCompat
    _known_issues: dict[str, str | None] = dataclasses.field(default_factory=dict)
    _reported_folders: set[tuple[str, str]] = dataclasses.field(default_factory=set)

    def first_report_of_folder(self, rule: str, folder: str) -> bool:
        """True the first time a folder-name rule reports a folder, so a folder is named once, not once per file."""
        key = (rule, folder)
        if key in self._reported_folders:
            return False
        self._reported_folders.add(key)
        return True

    def known_issue_problem(self, identifier: str) -> str | None:
        """None when docs/KnownIssues/<identifier>.md exists and is not Closed, else the reason."""
        if identifier not in self._known_issues:
            path = self.root / KNOWN_ISSUES_DIRECTORY / f"{identifier}.md"
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except FileNotFoundError:
                self._known_issues[identifier] = f"{KNOWN_ISSUES_DIRECTORY}/{identifier}.md does not exist"
            except OSError as error:
                self._known_issues[identifier] = f"{KNOWN_ISSUES_DIRECTORY}/{identifier}.md cannot be read: {error}"
            else:
                closed = _CLOSED_STATUS.search(text) is not None
                self._known_issues[identifier] = f"{identifier} is Closed" if closed else None
        return self._known_issues[identifier]


def load_context(root: Path) -> CheckContext:
    """The context of the work tree at root, its data files included. Raises DataError."""
    return CheckContext(root, load_acronyms(root / ACRONYMS_PATH), load_cmake_compat(root / CMAKE_COMPAT_PATH))


# ----------------------------------------------------------------------------------------------------------------------
# Lexers: Python (tokenize), Lua and CMake


@dataclasses.dataclass(frozen=True)
class Identifier:
    line: int
    name: str


def python_tokens(text: str) -> tuple[list[Comment], list[Identifier]] | str:
    """The comments and checked identifiers (NAME tokens that are no keyword and follow no ".") of Python source, or
    the tokenize error."""
    comments: list[Comment] = []
    identifiers: list[Identifier] = []
    previous: tokenize.TokenInfo | None = None
    skipped = (tokenize.NL, tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT, tokenize.COMMENT)
    try:
        for token in tokenize.generate_tokens(io.StringIO(text).readline):
            if token.type == tokenize.COMMENT:
                comments.append(Comment(token.start[0], token.string))
            elif token.type == tokenize.NAME and not keyword.iskeyword(token.string):
                attribute = previous is not None and previous.type == tokenize.OP and previous.string == "."
                if not attribute:
                    identifiers.append(Identifier(token.start[0], token.string))
            if token.type not in skipped:
                previous = token
    except (tokenize.TokenError, SyntaxError) as error:
        return f"cannot tokenize the Python source: {error}"
    return comments, identifiers


_LONG_BRACKET: Final = re.compile(r"\[(=*)\[")


def _long_bracket_bounds(text: str, bracket: re.Match[str]) -> tuple[int, int]:
    """(the end of the contents, the offset after the closing bracket) of the Lua long bracket or CMake bracket
    argument that bracket opens; both are len(text) when it is unterminated."""
    close = text.find("]" + bracket.group(1) + "]", bracket.end())
    if close < 0:
        return len(text), len(text)
    return close, close + len(bracket.group(1)) + 2


def lex_lua(text: str) -> tuple[list[Comment], list[Identifier]]:
    """The comments and identifiers of Lua source; strings and long strings are skipped."""
    comments: list[Comment] = []
    identifiers: list[Identifier] = []
    index, length, line = 0, len(text), 1
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            index += 1
            continue
        if text.startswith("--", index):
            bracket = _LONG_BRACKET.match(text, index + 2)
            if bracket is not None:
                end = _long_bracket_bounds(text, bracket)[1]
            else:
                newline = text.find("\n", index)
                end = length if newline < 0 else newline
            comments.append(Comment(line, text[index:end]))
            line += text.count("\n", index, end)
            index = end
            continue
        if character in "\"'":
            end = index + 1
            while end < length and text[end] != character and text[end] != "\n":
                end += 2 if text[end] == "\\" else 1
            line += text.count("\n", index, min(end + 1, length))
            index = end + 1
            continue
        bracket = _LONG_BRACKET.match(text, index)
        if bracket is not None:
            end = _long_bracket_bounds(text, bracket)[1]
            line += text.count("\n", index, end)
            index = end
            continue
        if character.isalpha() or character == "_":
            end = index + 1
            while end < length and (text[end].isalnum() or text[end] == "_"):
                end += 1
            identifiers.append(Identifier(line, text[index:end]))
            index = end
            continue
        if character.isdigit():
            end = index + 1
            while end < length and (text[end].isalnum() or text[end] in "._"):
                end += 1
            index = end
            continue
        index += 1
    return comments, identifiers


@dataclasses.dataclass(frozen=True)
class CMakeArgument:
    text: str
    kind: str  # "unquoted", "quoted" or "bracket"
    line: int


@dataclasses.dataclass(frozen=True)
class CMakeCommand:
    name: str
    line: int
    arguments: tuple[CMakeArgument, ...]


def _cmake_comment_end(text: str, index: int) -> int:
    """The offset after the line comment or bracket comment that starts at the "#" at index."""
    bracket = _LONG_BRACKET.match(text, index + 1)
    if bracket is not None:
        return _long_bracket_bounds(text, bracket)[1]
    newline = text.find("\n", index)
    return len(text) if newline < 0 else newline


def _cmake_quoted_end(text: str, index: int) -> int:
    """The offset of the closing quote of the quoted argument that opens at index (len(text) if unterminated)."""
    position = index + 1
    while position < len(text) and text[position] != '"':
        position += 2 if text[position] == "\\" else 1
    return min(position, len(text))


def _cmake_unquoted_end(text: str, index: int) -> int:
    """The offset after the unquoted argument at index; an embedded quoted part (the legacy form) belongs to it."""
    end = index
    length = len(text)
    while end < length and text[end] not in " \t\r\n()#":
        if text[end] == "\\":
            end += 2
        elif text[end] == '"':
            end = _cmake_quoted_end(text, end) + 1
        else:
            end += 1
    return min(end, length)


def lex_cmake(text: str) -> tuple[list[CMakeCommand], list[Comment]]:
    """The command invocations (name, line, arguments) and comments of CMake source."""
    commands: list[CMakeCommand] = []
    comments: list[Comment] = []
    index, length, line = 0, len(text), 1
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            index += 1
            continue
        if character in " \t\r":
            index += 1
            continue
        if character == "#":
            end = _cmake_comment_end(text, index)
            comments.append(Comment(line, text[index:end]))
            line += text.count("\n", index, end)
            index = end
            continue
        if character.isalpha() or character == "_":
            end = index + 1
            while end < length and (text[end].isalnum() or text[end] == "_"):
                end += 1
            name = text[index:end]
            position = end
            while position < length and text[position] in " \t":
                position += 1
            if position < length and text[position] == "(":
                command_line = line
                arguments, index, line = _cmake_arguments(text, position + 1, line, comments)
                commands.append(CMakeCommand(name, command_line, tuple(arguments)))
                continue
            index = end
            continue
        index += 1
    return commands, comments


def _cmake_arguments(
    text: str, index: int, line: int, comments: list[Comment]
) -> tuple[list[CMakeArgument], int, int]:
    """The arguments of the invocation whose "(" precedes index, the offset after its ")" and the line there."""
    arguments: list[CMakeArgument] = []
    depth = 1
    length = len(text)
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            index += 1
            continue
        if character in " \t\r":
            index += 1
            continue
        if character == "#":
            end = _cmake_comment_end(text, index)
            comments.append(Comment(line, text[index:end]))
            line += text.count("\n", index, end)
            index = end
            continue
        if character == "(":
            depth += 1
            index += 1
            continue
        if character == ")":
            depth -= 1
            index += 1
            if depth == 0:
                return arguments, index, line
            continue
        if character == '"':
            end = _cmake_quoted_end(text, index)
            content = text[index + 1:end]
            arguments.append(CMakeArgument(content, "quoted", line))
            line += content.count("\n")
            index = end + 1
            continue
        bracket = _LONG_BRACKET.match(text, index)
        if bracket is not None:
            content_end, end = _long_bracket_bounds(text, bracket)
            arguments.append(CMakeArgument(text[bracket.end():content_end], "bracket", line))
            line += text.count("\n", index, end)
            index = end
            continue
        end = _cmake_unquoted_end(text, index)
        arguments.append(CMakeArgument(text[index:end], "unquoted", line))
        line += text.count("\n", index, end)
        index = end
    return arguments, index, line


# ----------------------------------------------------------------------------------------------------------------------
# F14: acronyms


def miscased_words(name: str, acronyms: frozenset[str]) -> list[str]:
    """The words of name (split at "_", ".", "-" and case changes) that are a listed acronym in another casing; an
    all-lower-case word never counts (camelCase starts, snake_case and module names), and the third-party proper
    names of CodeStyle §1 (THIRD_PARTY_NAMES: ImGui, NlohmannJson, ...) are taken out of the name first, so they split
    it like a "_" (OnImGuiRender is On + Render, ImGuiJsonDump is Json + Dump)."""
    found: list[str] = []
    for part in re.split(r"[_.\-]+", _THIRD_PARTY_NAME.sub("_", name)):
        for word in _WORD.findall(part):
            upper = word.upper()
            if upper in acronyms and word != upper and not word.islower():
                found.append(word)
    return found


def _preceding(code: str, position: int) -> tuple[str, int]:
    """The two characters before position after skipping whitespace, and the offset of the last of them."""
    index = position - 1
    while index >= 0 and code[index] in " \t\r\n":
        index -= 1
    return code[max(index - 1, 0):index + 1], index


_CPP_KEYWORDS: Final = frozenset(
    {
        # C++20 [lex.key]: the keywords, then the alternative representations of operators that it reserves
        "alignas", "alignof", "asm", "auto", "bool", "break", "case", "catch", "char", "char16_t", "char32_t",
        "char8_t", "class", "co_await", "co_return", "co_yield", "concept", "const", "const_cast", "consteval",
        "constexpr", "constinit", "continue", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else",
        "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int",
        "long", "mutable", "namespace", "new", "noexcept", "nullptr", "operator", "private", "protected", "public",
        "register", "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static", "static_assert",
        "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef",
        "typeid", "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while",
        "and", "and_eq", "bitand", "bitor", "compl", "not", "not_eq", "or", "or_eq", "xor", "xor_eq",
    }
)
"""Every C++20 keyword and alternative representation. None names a scope, so a "::" right after one starts at the
global scope ("return ::GetCurrentProcessId();", "struct Holder : public ::Base", "typedef ::Base Alias;"): F14 skips
the global-qualified name instead of judging the keyword as its qualifier."""


def _qualifier_before(code: str, separator: int) -> tuple[str, int]:
    """The identifier that qualifies a name through the "::" whose first ':' is at separator, and the offset where it
    begins; a template-id qualifier (Name<...>::) gives its template name. ("", separator) for the global scope, also
    after a keyword ("return ::GetCurrentProcessId()"), or a qualifier that is no identifier."""
    end = separator - 1
    while end >= 0 and code[end] in " \t\r\n":
        end -= 1
    if end >= 0 and code[end] == ">":
        depth = 0
        while end >= 0:
            if code[end] == ">":
                depth += 1
            elif code[end] == "<":
                depth -= 1
                if depth == 0:
                    break
            end -= 1
        end -= 1
        while end >= 0 and code[end] in " \t\r\n":
            end -= 1
    begin = end
    while begin >= 0 and (code[begin].isalnum() or code[begin] == "_"):
        begin -= 1
    qualifier = code[begin + 1:end + 1]
    if qualifier in _CPP_KEYWORDS:
        return "", separator
    return qualifier, begin + 1


def _is_skipped_token(code: str, start: int, name: str) -> bool:
    """True for a token that F14 skips: a third-party prefix, a member after "." or "->" (not after a pack's "..."),
    a name whose qualifier chain holds a third-party namespace or prefix (nvrhi::CpuAccessMode::Read,
    std::chrono::duration, ImGuiIO::Fonts), or a name directly qualified by the global scope ("::GetCurrentProcessId",
    a C or OS API). Onyx's own qualified names (Onyx::GpuError, Renderer::JsonStats, ::Onyx::Uuid) are checked."""
    if _THIRD_PARTY_PREFIX.match(name):
        return True
    before, index = _preceding(code, start)
    if (before.endswith(".") and before != "..") or before == "->":
        return True
    immediate = True
    while before == "::":
        qualifier, begin = _qualifier_before(code, index - 1)
        if not qualifier:
            return immediate
        if qualifier in _THIRD_PARTY_NAMESPACES or _THIRD_PARTY_PREFIX.match(qualifier):
            return True
        immediate = False
        before, index = _preceding(code, begin)
    return False


def _c_identifiers(lexed: CheckLayering.LexedSource) -> Iterator[Identifier]:
    """The identifiers of C, C++ or GLSL code that F14 checks."""
    include_lines = {include.line for include in lexed.includes}
    for match in _IDENTIFIER.finditer(lexed.code):
        line = lexed.line_of(match.start())
        if line in include_lines or _is_skipped_token(lexed.code, match.start(), match.group(0)):
            continue
        yield Identifier(line, match.group(0))


# ----------------------------------------------------------------------------------------------------------------------
# Rules


class _FileCheck:
    """The rules for one file; report() collects the violations."""

    def __init__(self, context: CheckContext, path: str, data: bytes, attributes: Mapping[str, str]) -> None:
        self.context = context
        self.path = path
        self.data = data
        self.attributes = attributes
        self.text = data.decode("utf-8", errors="replace")
        self.suffix = PurePosixPath(path).suffix
        self.violations: list[Violation] = []
        self._lexed: CheckLayering.LexedSource | None = None

    @property
    def lexed(self) -> CheckLayering.LexedSource:
        if self._lexed is None:
            self._lexed = CheckLayering.lex_c_source(self.text)
        return self._lexed

    def report(self, line: int, rule: str, message: str) -> None:
        self.violations.append(Violation(self.path, line, rule, message))

    def is_text(self) -> bool:
        """A text file as git decides: the binary and text attributes first, else no NUL in the first 8000 bytes."""
        if self.attributes.get("binary") == "set" or self.attributes.get("text") == "unset":
            return False
        if self.attributes.get("text") == "set":
            return True
        return b"\0" not in self.data[:8000]

    def run(self) -> list[Violation]:
        self.check_generated()
        self.check_pascal_case_names()
        self.check_platform_names()
        self.check_acronym_names()
        if not self.is_text() or is_content_locked(self.path):
            return self.violations
        self.check_encoding()
        self.check_line_endings()
        self.check_whitespace()
        self.check_markers()
        if self.suffix in C_FAMILY_SUFFIXES or self.suffix in GLSL_SUFFIXES:
            self.check_line_width()
        path = self.path
        if self.suffix in C_FAMILY_SUFFIXES:
            self.check_pragma_and_pch()
            self.check_nolint()
            if path.startswith("Onyx/Source/Onyx/"):
                self.check_fields()
            if path.startswith(DETERMINISTIC_TEST_DIRECTORIES):
                self.check_determinism()
            if path.startswith("Tests/"):
                self.check_pending()
                self.check_case_names()
            if is_onyx_code(path):
                self.check_identifiers(_c_identifiers(self.lexed))
        if path.startswith(SANITIZER_DIRECTORY) and (path.endswith(".supp") or path.endswith("/" + IGNORELIST)):
            self.check_sanitizer_list()
        if self.suffix in GLSL_SUFFIXES and "/Shaders/" in path:
            if self.suffix in F12_SUFFIXES:
                self.check_glsl_names()
            self.check_identifiers(_c_identifiers(self.lexed))
        if is_python(path, self.data):
            tokens = python_tokens(self.text)
            if not isinstance(tokens, str):
                self.check_identifiers(tokens[1])
        if self.suffix == ".lua" and path.startswith("Tests/FeatureTest/"):
            self.check_identifiers(lex_lua(self.text)[1])
        if is_cmake(path):
            self.check_cmake()
        if path == PRESETS_FILE:
            self.check_presets()
        if path.startswith(SCENARIO_DIRECTORY) and path.endswith(".jsonl"):
            self.check_scenario()
        return self.violations

    # F1-F3 ------------------------------------------------------------------------------------------------------------

    def check_encoding(self) -> None:
        if self.data.startswith(b"\xef\xbb\xbf"):
            self.report(1, "F1", "the file starts with a UTF-8 byte order mark (CodeStyle §2)")
        try:
            self.data.decode("utf-8")
        except UnicodeDecodeError as error:
            line = self.data[: error.start].count(b"\n") + 1
            self.report(line, "F1", f"invalid UTF-8 at byte offset {error.start} (CodeStyle §2)")

    def _crlf_file(self) -> bool:
        return self.attributes.get("eol") == "crlf"

    def check_line_endings(self) -> None:
        if self._crlf_file() or b"\r" not in self.data:
            return
        lines = [index + 1 for index, line in enumerate(self.data.split(b"\n")) if b"\r" in line]
        more = f" (and {len(lines) - 1} more lines)" if len(lines) > 1 else ""
        self.report(lines[0], "F2", f"carriage return: Onyx text files use LF line endings{more} (CodeStyle §2)")

    def check_whitespace(self) -> None:
        if not self.data:
            return
        lines = self.data.split(b"\n")
        if not self.data.endswith(b"\n"):
            self.report(len(lines), "F3", "the file does not end with a newline (CodeStyle §2)")
        crlf = self._crlf_file()
        trailing: list[int] = []
        for index, line in enumerate(lines):
            if crlf and line.endswith(b"\r"):
                line = line[:-1]
            if line.endswith((b" ", b"\t")):
                trailing.append(index + 1)
        if trailing:
            more = f" (and {len(trailing) - 1} more lines)" if len(trailing) > 1 else ""
            self.report(trailing[0], "F3", f"trailing whitespace{more} (CodeStyle §2)")

    # F4 ---------------------------------------------------------------------------------------------------------------

    def _comments(self) -> list[Comment] | None:
        """The comments of a C, C++, GLSL, CMake, Lua or Python file; None for other files and for Python that does
        not tokenize (reported)."""
        if self.suffix in C_FAMILY_SUFFIXES or self.suffix in GLSL_SUFFIXES:
            return list(self.lexed.comments)
        if is_cmake(self.path):
            return lex_cmake(self.text)[1]
        if self.suffix == ".lua":
            return lex_lua(self.text)[0]
        if is_python(self.path, self.data):
            tokens = python_tokens(self.text)
            if isinstance(tokens, str):
                self.report(1, "F4", f"{tokens}, so its comments cannot be checked (Arch D67)")
                return None
            return tokens[0]
        return None

    def check_markers(self) -> None:
        for comment in self._comments() or []:
            for match in _MARKER.finditer(comment.text):
                line = comment.line + comment.text.count("\n", 0, match.start())
                problem = self._marker_problem(comment.text, match)
                if problem is not None:
                    self.report(line, "F4", problem)

    def _marker_problem(self, text: str, match: re.Match[str]) -> str | None:
        marker = match.group(1)
        if marker != "TODO":
            return (
                f"{marker} is not allowed; write TODO(<Area>): KI-<WP>-<n> <text> with its known-issue file "
                "(Arch D67, CodeStyle §5)"
            )
        form = _TODO_FORM.match(text, match.start())
        if form is None:
            return "TODO without the form TODO(<Area>): KI-<WP>-<n> <text> (Arch D67, CodeStyle §5)"
        if form.group("area") not in AREAS:
            return f"TODO({form.group('area')}): the area is not a module or a commit area (Arch D67)"
        problem = self.context.known_issue_problem(form.group("id"))
        if problem is not None:
            return f"TODO cites {form.group('id')}, but {problem} (Arch D67)"
        return None

    # F5, F6, F14 names, F16 -------------------------------------------------------------------------------------------

    def check_generated(self) -> None:
        parts = self.path.split("/")
        name = parts[-1]
        reason = None
        if name in GENERATED_NAMES or name.endswith(GENERATED_SUFFIXES):
            reason = name
        else:
            reason = next((f"{part}/" for part in parts[:-1] if part in GENERATED_DIRECTORIES), None)
        if reason is not None:
            self.report(1, "F5", f"{reason} is a generated file or location and is never committed (Arch D25, D96)")

    def check_pascal_case_names(self) -> None:
        for part_path, name, is_file in _named_parts(self.path, ("Tests/", "Source", "Shaders")):
            if name.startswith("."):
                continue
            if is_file:
                if name in F6_EXCEPTIONS or name.startswith("oxpch."):
                    continue
                if not PASCAL_CASE.match(name.split(".", 1)[0]):
                    self.report(1, "F6", f"the file name {name} is not PascalCase (CodeStyle §1)")
            elif not PASCAL_CASE.match(name) and self.context.first_report_of_folder("F6", part_path):
                self.report(1, "F6", f"the folder {part_path}/ is not PascalCase (CodeStyle §1)")

    def check_platform_names(self) -> None:
        for part_path, name, is_file in _named_parts(self.path, ("Tests/", "Source")):
            words = [match.group(1) for match in OS_WORD.finditer(name)]
            if not words:
                continue
            names = ", ".join(words)
            allowed = ", ".join(OS_NAMES)
            if is_file:
                if len(words) == 1 and OS_FILE.match(name) and name.split(".", 1)[0].endswith(words[0]):
                    continue
                self.report(
                    1,
                    "F16",
                    f"the file name {name} names an OS ({names}); a platform source is <Name><OS>.<ext> or lives in "
                    f"an <OS>/ folder, OS one of {allowed} (Arch D88)",
                )
            elif name not in OS_NAMES and self.context.first_report_of_folder("F16", part_path):
                self.report(
                    1,
                    "F16",
                    f"the folder {part_path}/ names an OS ({names}); a platform folder is one of {allowed} (Arch D88)",
                )

    def check_acronym_names(self) -> None:
        for part_path, name, is_file in _named_parts(self.path, ("Tests/", "Scripts/", "Source", "Shaders")):
            words = miscased_words(name, self.context.acronyms)
            if words and (is_file or self.context.first_report_of_folder("F14", part_path)):
                shown = f"file name {name}" if is_file else f"folder {part_path}/"
                self.report(
                    1, "F14", f"the {shown} writes {', '.join(words)} in another casing than Scripts/Acronyms.json "
                    "(Arch D87)"
                )

    # F7-F10, F13, F18 -------------------------------------------------------------------------------------------------

    def check_pragma_and_pch(self) -> None:
        if not (is_onyx_code(self.path) or self.path.startswith(INTEGRATION_DIRECTORY)):
            return
        if self.suffix in HEADER_SUFFIXES:
            if self.text.split("\n", 1)[0].rstrip("\r") != "#pragma once":
                self.report(1, "F7", "a header starts with the line #pragma once (CodeStyle §3)")
            return
        if self.suffix != ".cpp" or not PRECOMPILED_HEADER_SOURCES.matches(self.path):
            return
        code = self.lexed.code
        first = len(code) - len(code.lstrip())
        if not re.match(r"#[ \t]*include[ \t]*\"oxpch\.h\"", code[first:]):
            self.report(
                self.lexed.line_of(first) if first < len(code) else 1,
                "F7",
                "this target precompiles oxpch.h, so its .cpp files start with #include \"oxpch.h\" (CodeStyle §3)",
            )

    def check_nolint(self) -> None:
        if not (is_onyx_code(self.path) or self.path.startswith(INTEGRATION_DIRECTORY)):
            return
        for comment in self.lexed.comments:
            for match in _NOLINT.finditer(comment.text):
                line = comment.line + comment.text.count("\n", 0, match.start())
                kind = f"NOLINT{match.group(1) or ''}"
                form = _NOLINT_FORM.match(comment.text, match.start())
                if form is None:
                    self.report(
                        line, "F10", f"{kind} names its checks and gives a reason: {kind}(<check>): <reason> "
                        "(Testing.md §9.2)"
                    )
                    continue
                checks = [check.strip() for check in form.group("checks").split(",")]
                named = all(_NOLINT_CHECK.match(check) for check in checks) and any(check != "*" for check in checks)
                if not named:
                    self.report(
                        line, "F10", f"{kind} names the clang-tidy checks it silences, not \"*\" (Testing.md §9.2)"
                    )
                elif match.group(1) != "END" and not _NOLINT_REASON.match(form.group("rest")):
                    self.report(
                        line, "F10", f"{kind}({form.group('checks')}) gives its reason after a colon (Testing.md §9.2)"
                    )

    def check_fields(self) -> None:
        lexed = self.lexed
        for match in _FIELD.finditer(lexed.code_with_literals):
            field, member = match.group(1), match.group(3)
            if field != member:
                self.report(
                    lexed.line_of(match.start()),
                    "F8",
                    f".Field(\"{field}\", &...::{member}: the field name equals the member name (Scene.md §3.1)",
                )

    def check_determinism(self) -> None:
        for pattern in F9_PATTERNS:
            for match in pattern.finditer(self.lexed.code):
                token = " ".join(match.group(0).split())
                self.report(
                    self.lexed.line_of(match.start()),
                    "F9",
                    f"{token}: tests use constant seeds and injected clocks (Testing.md §2.4)",
                )

    def check_pending(self) -> None:
        for marker in _pending_markers(self.path, self.lexed):
            if marker.work_package is None:
                self.report(
                    marker.line,
                    "F13",
                    "OX_TEST_PENDING takes one string literal naming a work package \"N.k\" (Testing.md §2.4, T17)",
                )

    def check_case_names(self) -> None:
        for line, name in _test_case_names(self.lexed):
            if name is None:
                self.report(
                    line,
                    "F18",
                    "the test case's name is not string literals followed at most by decorators, so no check can "
                    "read it for ';' (Testing.md §2.4)",
                )
            elif ";" in name:
                shown = name.encode("utf-8", "backslashreplace").decode("utf-8")
                self.report(
                    line,
                    "F18",
                    f"the test case name \"{shown}\" holds a ';': CTest splits a discovered name there, so its parts "
                    "select no case and the case never runs; join the clauses with ',', 'while' or 'and' "
                    "(Testing.md §2.4)",
                )
        for line, macro in _case_macro_directives(self.lexed):
            self.report(
                line,
                "F18",
                f"a preprocessor directive names the doctest case macro {macro}, so the cases of the macro it defines "
                "would be registered under names that no check reads for ';'; use the case macros directly, or "
                "extend rule F18 to that macro first (Testing.md §2.4, §9.5)",
            )

    def check_identifiers(self, identifiers: Iterable[Identifier]) -> None:
        reported: set[tuple[int, str]] = set()
        for identifier in identifiers:
            words = miscased_words(identifier.name, self.context.acronyms)
            if words and (identifier.line, identifier.name) not in reported:
                reported.add((identifier.line, identifier.name))
                self.report(
                    identifier.line,
                    "F14",
                    f"{identifier.name} writes {', '.join(words)} in another casing than Scripts/Acronyms.json "
                    "(Arch D87, CodeStyle §1)",
                )

    # F11 --------------------------------------------------------------------------------------------------------------

    def check_sanitizer_list(self) -> None:
        name = PurePosixPath(self.path).name
        ignorelist = name == IGNORELIST
        types = SANITIZER_TYPES.get(name)
        reason: str | None = None  # "valid" or "invalid" while entries follow a reason line
        section: str | None = None
        for number, raw in enumerate(self.text.split("\n"), start=1):
            line = raw.strip()
            if not line:
                reason = None
                continue
            if line.startswith("#"):
                reason = self._reason_line(number, line)
                continue
            section_match = _SECTION.match(line)
            if section_match is not None:
                reason = None
                section = self._section(number, section_match.group("name"), ignorelist)
                continue
            entry = _SANITIZER_ENTRY.match(line)
            if entry is None:
                self.report(number, "F11", "not a comment, a section or a <type>:<pattern> entry (Arch D98)")
                continue
            entry_type, pattern = entry.group("type"), entry.group("pattern").strip()
            if types is not None and entry_type not in types:
                self.report(
                    number, "F11", f"{entry_type}: is not an entry type of {name}; use {', '.join(sorted(types))} "
                    "(Arch D98)"
                )
            if reason is None:
                self.report(
                    number, "F11", "the entry does not follow a \"# <reason>; KI-<WP>-<n>\" line (Arch D67, D98)"
                )
            if ignorelist and section is None:
                self.report(
                    number, "F11", "the entry sits under no [address], [undefined] or [thread] section (Arch §3.2, D98)"
                )
            problem = self._onyx_code_in(entry_type, pattern)
            if problem is not None:
                self.report(number, "F11", f"{problem}; sanitizer entries name third-party code only (Arch §3.2, D98)")

    def _reason_line(self, number: int, line: str) -> str | None:
        """The state after a comment line: "valid" or "invalid" for a reason line (an invalid one is reported), None
        for any other comment."""
        match = _REASON_LINE.match(line)
        if match is None:
            return None
        problem = self.context.known_issue_problem(match.group("id"))
        if problem is None:
            return "valid"
        self.report(number, "F11", f"the reason line cites {match.group('id')}, but {problem} (Arch D67, D98)")
        return "invalid"

    def _section(self, number: int, name: str, ignorelist: bool) -> str | None:
        if not ignorelist:
            self.report(number, "F11", "a suppression file has no sections (Arch D98)")
            return None
        if name not in IGNORELIST_SECTIONS:
            self.report(
                number, "F11", f"unknown section [{name}]; use [address], [undefined] or [thread] (Arch §3.2, D98)"
            )
            return None
        return name

    def _onyx_code_in(self, entry_type: str, pattern: str) -> str | None:
        """Why the pattern names Onyx code (or could), or None for a third-party pattern."""
        if _WILDCARDS_ONLY.match(pattern):
            return f"the pattern {pattern} would match Onyx code too"
        if any(name.startswith("Onyx") for name in re.findall(r"[A-Za-z_][A-Za-z0-9_]*", pattern)):
            return f"the pattern {pattern} names an Onyx frame, library or source"
        segments = [segment for segment in re.split(r"[/\\]", pattern) if segment]
        for index, segment in enumerate(segments):
            integration = segment == "Integration" and index > 0 and segments[index - 1] == "Vendor"
            if segment in ONYX_PATH_SEGMENTS or integration:
                return f"the pattern {pattern} names an Onyx source"
        if entry_type == "src" and PurePosixPath(self.path).name == IGNORELIST:
            vendor = _VENDOR_SOURCE.match(pattern)
            if vendor is None:
                return f"the source pattern {pattern} does not start with */Vendor/<Name>/"
            name = vendor.group("name")
            if name == "Integration" or not (self.context.root / "Vendor" / name).is_dir():
                return f"the source pattern {pattern} names no vendored tree"
        return None

    # F12 --------------------------------------------------------------------------------------------------------------

    def check_glsl_names(self) -> None:
        for line, name, kind in glsl_names(self.lexed):
            if kind == "function":
                if name != "main" and not PASCAL_CASE.match(name):
                    self.report(line, "F12", f"the GLSL function {name} is not PascalCase (CodeStyle §6)")
            elif not CAMEL_CASE.match(name):
                self.report(line, "F12", f"the GLSL {kind} {name} is not camelCase (CodeStyle §6)")

    # F15 --------------------------------------------------------------------------------------------------------------

    def _newer(self, version: str) -> bool:
        return _version(version) > self.context.compat.maximum

    def _policy_version(self, policy: str) -> str | None:
        """The CMake release that added a policy newer than the supported one, else None. Policies are numbered in
        release order, so every CMP<NNNN> from the first one Scripts/CMakeCompat.json lists (CMP0156, the first after
        CMake 3.28's CMP0155) is newer, listed or not; the list gives the release for the message."""
        match = _POLICY.fullmatch(policy)
        compat = self.context.compat
        if match is None or not compat.policies:
            return None
        listed = compat.policies.get(policy)
        if listed is not None:
            return listed if self._newer(listed) else None
        if int(match.group(1)) >= compat.first_newer_policy:
            return f"later than {max(compat.policies.values(), key=_version)} (a policy that CMakeCompat.json lacks)"
        return None

    def _report_cmake(self, line: int, what: str, version: str) -> None:
        self.report(
            line,
            "F15",
            f"{what} needs CMake {version}; Onyx supports CMake {self.context.compat.maximum_text} (Arch §1, §3.3)",
        )

    def check_cmake(self) -> None:
        compat = self.context.compat
        commands, _ = lex_cmake(self.text)
        guarded: set[str] = set()
        for command in commands:
            if command.name.lower() in ("if", "elseif"):
                texts = [argument.text for argument in command.arguments]
                guarded.update(texts[index + 1] for index, text in enumerate(texts[:-1]) if text == "POLICY")
        for command in commands:
            name = command.name.lower()
            arguments = command.arguments
            if name in compat.commands and self._newer(compat.commands[name]):
                self._report_cmake(command.line, f"the command {command.name}()", compat.commands[name])
            self._check_command_keywords(command)
            if name in ("cmake_minimum_required", "cmake_policy") and len(arguments) > 1:
                if arguments[0].text == "VERSION":
                    minimum = arguments[1].text.split("...", 1)[0]
                    if _CMAKE_VERSION.fullmatch(minimum) and _version(minimum)[:2] > compat.maximum[:2]:
                        self._report_cmake(arguments[1].line, f"{command.name}(VERSION {arguments[1].text})", minimum)
            if name == "cmake_policy" and len(arguments) >= 2 and arguments[0].text in ("SET", "GET"):
                policy = arguments[1].text
                version = self._policy_version(policy)
                if version is not None and policy not in guarded:
                    what = f"the policy {policy} (set it only under if(POLICY {policy}))"
                    self._report_cmake(arguments[1].line, what, version)
            for argument in self._property_arguments(command):
                found = compat.properties.lookup(argument.text)
                if found is not None and self._newer(found[1]):
                    self._report_cmake(argument.line, f"the property {argument.text}", found[1])
            for argument in arguments:
                self._check_cmake_argument(argument)

    def _check_command_keywords(self, command: CMakeCommand) -> None:
        name = command.name.lower()
        arguments = command.arguments
        first = arguments[0].text if arguments and arguments[0].kind == "unquoted" else None
        for entry in self.context.compat.command_keywords:
            if name not in entry.commands or not self._newer(entry.version):
                continue
            if entry.sub_commands and first not in entry.sub_commands:
                continue
            if entry.keywords:
                rest = arguments[1:] if entry.sub_commands else arguments
                for argument in rest:
                    if argument.kind == "unquoted" and argument.text in entry.keywords:
                        inner = f"{first} ... {argument.text}" if entry.sub_commands else argument.text
                        self._report_cmake(argument.line, f"{command.name}({inner})", entry.version)
            elif entry.sub_commands:
                self._report_cmake(arguments[0].line, f"{command.name}({first})", entry.version)
            for argument in arguments:
                prefix = next((item for item in entry.prefixes if argument.text.startswith(item)), None)
                if prefix is not None and argument.kind != "bracket":
                    self._report_cmake(argument.line, f"{command.name}({prefix}...)", entry.version)

    @staticmethod
    def _property_arguments(command: CMakeCommand) -> list[CMakeArgument]:
        """The arguments of a command that name properties."""
        name = command.name.lower()
        arguments = list(command.arguments)
        texts = [argument.text for argument in arguments]
        if name in ("set_property", "get_property", "define_property"):
            return [arguments[index + 1] for index, text in enumerate(texts[:-1]) if text == "PROPERTY"]
        if name in _PROPERTY_PAIR_COMMANDS or name.startswith("ox_"):
            if "PROPERTIES" not in texts:
                return []
            return arguments[texts.index("PROPERTIES") + 1::2]
        if name == "cmake_print_properties" and "PROPERTIES" in texts:
            return arguments[texts.index("PROPERTIES") + 1:]
        if name == "get_target_property" and len(arguments) >= 3:
            return [arguments[2]]
        if name == "get_source_file_property" and len(arguments) >= 3:
            return [arguments[-1]]
        if name == "get_directory_property" and len(arguments) >= 2 and "DEFINITION" not in texts:
            return [arguments[-1]]
        if name in ("get_test_property", "get_cmake_property") and len(arguments) >= 2:
            return [arguments[1]]
        return []

    def _check_cmake_argument(self, argument: CMakeArgument) -> None:
        compat = self.context.compat
        text = argument.text
        for match in _CMAKE_VARIABLE.finditer(text):
            found = compat.variables.lookup(match.group(1))
            if found is not None and self._newer(found[1]):
                line = argument.line + text.count("\n", 0, match.start())
                self._report_cmake(line, f"the variable {match.group(1)}", found[1])
        for match in _CMAKE_GENEX.finditer(text):
            version = compat.generator_expressions.get(match.group(1))
            if version is not None and self._newer(version):
                line = argument.line + text.count("\n", 0, match.start())
                self._report_cmake(line, f"the generator expression $<{match.group(1)}>", version)
        for match in _CMAKE_TARGET_PROPERTY.finditer(text):
            found = compat.properties.lookup(match.group(1))
            if found is not None and self._newer(found[1]):
                self._report_cmake(argument.line, f"the property {match.group(1)}", found[1])
        if argument.kind == "unquoted" and "$" not in text:
            found = compat.variables.lookup(text)
            if found is not None and self._newer(found[1]):
                self._report_cmake(argument.line, f"the variable {text}", found[1])

    def check_presets(self) -> None:
        compat = self.context.compat
        try:
            document = OnyxJSON.loads(self.data, source=self.path)
        except OnyxJSON.JSONError as error:
            self.report(error.line or 1, "F15", f"{error.message} (Arch §3.4)")
            return
        if not isinstance(document, dict):
            self.report(1, "F15", "CMakePresets.json holds an object (Arch §3.4)")
            return
        version = document.get("version")
        if isinstance(version, int) and version in compat.preset_schema_versions:
            what = f"presets schema version {version}"
            self._report_cmake(self._key_line("version"), what, compat.preset_schema_versions[version])
        elif isinstance(version, int) and version > max(compat.preset_schema_versions, default=version):
            self.report(
                self._key_line("version"),
                "F15",
                f"presets schema version {version} is newer than every CMake release Scripts/CMakeCompat.json knows; "
                f"Onyx supports CMake {compat.maximum_text} (Arch §1, §3.4)",
            )
        minimum = document.get("cmakeMinimumRequired")
        if isinstance(minimum, dict):
            major, minor = minimum.get("major", 0), minimum.get("minor", 0)
            if isinstance(major, int) and isinstance(minor, int) and (major, minor) > compat.maximum[:2]:
                self._report_cmake(self._key_line("cmakeMinimumRequired"), "cmakeMinimumRequired", f"{major}.{minor}")
        for path, value in _json_walk(document, ()):
            for field in compat.preset_fields:
                if not _path_matches(field.path, path) or (field.has_value and value != field.value):
                    continue
                if self._newer(field.version):
                    self._report_cmake(self._key_line(path[-1]), f"the preset field {'/'.join(path)}", field.version)
            if isinstance(value, str):
                for macro in _PRESET_MACRO.findall(value):
                    added = compat.preset_macros.get(macro)
                    if added is not None and self._newer(added):
                        self._report_cmake(self._key_line(path[-1]), f"the preset macro ${{{macro}}}", added)

    def _key_line(self, key: str) -> int:
        """The line of the first occurrence of the JSON key in the text (line 1 when absent)."""
        position = self.text.find(f"\"{key}\"")
        return self.text.count("\n", 0, position) + 1 if position >= 0 else 1

    # F17 --------------------------------------------------------------------------------------------------------------

    def check_scenario(self) -> None:
        for number, line in enumerate(self.text.split("\n"), start=1):
            if not line.strip():
                continue
            try:
                value = OnyxJSON.loads(line, source=f"{self.path}:{number}")
            except OnyxJSON.JSONError as error:
                self.report(number, "F17", f"not a JSON line: {error.message} (Automation.md §13)")
                continue
            if not isinstance(value, dict):
                self.report(number, "F17", "a scenario line is a JSON object (Automation.md §13)")
                continue
            for text in _scenario_strings(value):
                match = HOME_PREFIX.search(text)
                if match is not None:
                    message = f"the string \"{text}\" holds the home-directory prefix {match.group(0)} (Arch D95)"
                    self.report(number, "F17", message)
            method = value.get("method")
            params = value.get("params")
            if not isinstance(method, str) or not isinstance(params, dict):
                continue
            for parameter in SCENARIO_PATH_PARAMETERS.get(method, ()):
                values = params.get(parameter)
                for item in values if isinstance(values, list) else [values]:
                    problem = _scenario_path_problem(item) if isinstance(item, str) else None
                    if problem is not None:
                        self.report(number, "F17", f"{method} {parameter} \"{item}\" {problem} (Arch D95)")

    # F19 --------------------------------------------------------------------------------------------------------------

    def check_line_width(self) -> None:
        for number, line in enumerate(self.text.split("\n"), start=1):
            columns = line_width(line.removesuffix("\r"))
            if columns > MAX_LINE_COLUMNS:
                message = (
                    f"the line is {columns} columns wide, more than {MAX_LINE_COLUMNS} (a tab advances to the next "
                    f"multiple of {TAB_COLUMNS}; CodeStyle §2)"
                )
                self.report(number, "F19", message)


def _json_walk(value: object, path: tuple[str, ...]) -> Iterator[tuple[tuple[str, ...], object]]:
    """(path, value) for every member and element below value; array indices are path segments too."""
    if isinstance(value, dict):
        for key, child in value.items():
            yield (*path, key), child
            yield from _json_walk(child, (*path, key))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield (*path, str(index)), child
            yield from _json_walk(child, (*path, str(index)))


def _path_matches(pattern: Sequence[str], path: Sequence[str]) -> bool:
    if not pattern:
        return not path
    head = pattern[0]
    if head == "**":
        return any(_path_matches(pattern[1:], path[index:]) for index in range(len(path) + 1))
    if not path:
        return False
    return (head == "*" or head == path[0]) and _path_matches(pattern[1:], path[1:])


def _scenario_strings(value: object) -> Iterator[str]:
    """Every decoded string of a scenario line, keys included, except the Path pointer of an Expect."""
    if isinstance(value, dict):
        for key, child in value.items():
            yield key
            if key == "Expect" and isinstance(child, dict):
                for expect_key, expect_child in child.items():
                    yield expect_key
                    if not (expect_key == "Path" and isinstance(expect_child, str)):
                        yield from _scenario_strings(expect_child)
            else:
                yield from _scenario_strings(child)
    elif isinstance(value, list):
        for child in value:
            yield from _scenario_strings(child)
    elif isinstance(value, str):
        yield value


def _scenario_path_problem(value: str) -> str | None:
    variables = ", ".join("${" + name + "}" for name in SCENARIO_VARIABLES)
    if value.startswith("${"):
        name, closed, _ = value[2:].partition("}")
        if not closed or name not in SCENARIO_VARIABLES:
            return f"starts with an unknown variable; use one of {variables}"
        return None
    if _ABSOLUTE_PATH.match(value):
        return f"is an absolute path; write it relative or starting with one of {variables}"
    return None


# ----------------------------------------------------------------------------------------------------------------------
# GLSL names (F12)

_GLSL_TYPES: Final = frozenset(
    ["void", "bool", "int", "uint", "float", "double", "atomic_uint", "float16_t", "int64_t", "uint64_t"]
    + [f"{prefix}vec{size}" for prefix in ("", "b", "i", "u", "d", "f16", "i64", "u64") for size in (2, 3, 4)]
    + [
        f"{prefix}mat{size}"
        for prefix in ("", "d")
        for size in ("2", "3", "4", "2x2", "2x3", "2x4", "3x2", "3x3", "3x4", "4x2", "4x3", "4x4")
    ]
    + [
        f"{prefix}{kind}{dimension}"
        for prefix in ("", "i", "u")
        for kind in ("sampler", "image", "texture")
        for dimension in (
            "1D", "2D", "3D", "Cube", "2DRect", "1DArray", "2DArray", "CubeArray", "Buffer", "2DMS", "2DMSArray"
        )
    ]
    + ["sampler", "samplerShadow", "sampler2DShadow", "sampler2DArrayShadow", "samplerCubeShadow"]
    + ["samplerCubeArrayShadow"]
)
_GLSL_QUALIFIERS: Final = frozenset(
    {
        "const", "highp", "mediump", "lowp", "precise", "in", "out", "inout", "flat", "smooth", "noperspective",
        "invariant", "coherent", "volatile", "restrict", "readonly", "writeonly", "shared", "uniform", "buffer",
        "centroid", "sample", "patch",
    }
)
_GLSL_STATEMENT_WORDS: Final = frozenset(
    {
        "if", "for", "while", "switch", "return", "else", "do", "case", "default", "break", "continue", "discard",
        "struct", "layout",
    }
)
_GLSL_TOKEN: Final = re.compile(r"[A-Za-z_][A-Za-z0-9_]*|[0-9][A-Za-z0-9_.]*|\S")
_DECLARATION_FOLLOWERS: Final = frozenset({"=", ";", ",", "["})


def glsl_names(lexed: CheckLayering.LexedSource) -> list[tuple[int, str, str]]:
    """(line, name, kind) for every GLSL function definition or declaration at file scope ("function"), each of its
    parameters ("parameter") and every recognised local declaration in a function body ("local"): a GLSL type or a
    struct of the file followed by a name and "=", ";", "," or "["."""
    directive_lines = {directive.line for directive in lexed.directives()}
    tokens = [
        (match.group(0), lexed.line_of(match.start()))
        for match in _GLSL_TOKEN.finditer(lexed.code)
        if lexed.line_of(match.start()) not in directive_lines
    ]
    structs = {tokens[index + 1][0] for index in range(len(tokens) - 1) if tokens[index][0] == "struct"}
    types = _GLSL_TYPES | structs
    names: list[tuple[int, str, str]] = []
    contexts: list[str] = []  # "function" or "block" for every open brace
    declaration_depth: int | None = None
    parentheses = 0
    index = 0
    while index < len(tokens):
        token = tokens[index][0]
        previous = tokens[index - 1][0] if index > 0 else ""
        following = [item[0] for item in tokens[index + 1:index + 3]]
        in_function = bool(contexts) and contexts[-1] == "function"
        if token == "{":
            contexts.append("function" if in_function else "block")
        elif token == "}":
            if contexts:
                contexts.pop()
            declaration_depth = None
        elif token == "(":
            parentheses += 1
        elif token == ")":
            parentheses = max(parentheses - 1, 0)
        elif token == ";" and declaration_depth == parentheses:
            declaration_depth = None
        elif not contexts and _is_function_name(token, previous, following):
            close = _matching_parenthesis(tokens, index + 1)
            after = tokens[close + 1][0] if close + 1 < len(tokens) else ""
            if after in ("{", ";"):
                names.append((tokens[index][1], token, "function"))
                names.extend(_glsl_parameters(tokens[index + 2:close]))
                if after == "{":
                    contexts.append("function")
                index = close + 2
                continue
        elif in_function and token in types and len(following) == 2 and previous != ".":
            name, follower = following
            if _is_identifier(name) and name not in types and follower in _DECLARATION_FOLLOWERS:
                names.append((tokens[index + 1][1], name, "local"))
                declaration_depth = parentheses
                index += 2
                continue
        elif in_function and token == "," and declaration_depth == parentheses and len(following) == 2:
            name, follower = following
            if _is_identifier(name) and follower in _DECLARATION_FOLLOWERS:
                names.append((tokens[index + 1][1], name, "local"))
        index += 1
    return names


def _is_identifier(token: str) -> bool:
    return bool(token) and (token[0].isalpha() or token[0] == "_")


def _is_function_name(token: str, previous: str, following: Sequence[str]) -> bool:
    """True for the name of a file-scope function: an identifier after a type and before "("."""
    return (
        _is_identifier(token)
        and bool(following)
        and following[0] == "("
        and _is_identifier(previous)
        and previous not in _GLSL_STATEMENT_WORDS
        and token not in _GLSL_STATEMENT_WORDS
    )


def _matching_parenthesis(tokens: Sequence[tuple[str, int]], open_index: int) -> int:
    depth = 0
    for index in range(open_index, len(tokens)):
        if tokens[index][0] == "(":
            depth += 1
        elif tokens[index][0] == ")":
            depth -= 1
            if depth == 0:
                return index
    return len(tokens) - 1


def _glsl_parameters(tokens: Sequence[tuple[str, int]]) -> list[tuple[int, str, str]]:
    """The named parameters of a GLSL parameter list (array suffixes and qualifiers skipped; "void" names none)."""
    parameters: list[tuple[int, str, str]] = []
    current: list[tuple[str, int]] = []
    brackets = 0
    for token, line in [*tokens, (",", 0)]:
        if token == "[":
            brackets += 1
        elif token == "]":
            brackets = max(brackets - 1, 0)
        elif brackets:
            continue
        elif token == ",":
            words = [item for item in current if _is_identifier(item[0]) and item[0] not in _GLSL_QUALIFIERS]
            if len(words) >= 2:
                parameters.append((words[-1][1], words[-1][0], "parameter"))
            current = []
        else:
            current.append((token, line))
    return parameters


# ----------------------------------------------------------------------------------------------------------------------
# F13: pending markers


@dataclasses.dataclass(frozen=True)
class PendingMarker:
    """One OX_TEST_PENDING marker: its file and line, the work package it names (None when its argument is not one
    string literal "N.k") and the name of the case it decorates (None when none is found)."""

    file: str
    line: int
    work_package: str | None
    case: str | None


def _unescape(text: str) -> str:
    return re.sub(r"\\(.)", lambda match: {"n": "\n", "t": "\t"}.get(match.group(1), match.group(1)), text)


def _case_name(lexed: CheckLayering.LexedSource, marker: int) -> str | None:
    """The first string literal argument (adjacent literals joined) of the TEST_CASE, TEST_CASE_FIXTURE,
    TEST_CASE_TEMPLATE or SCENARIO whose argument list holds the marker."""
    macros = list(_TEST_CASE_MACRO.finditer(lexed.code, 0, marker))
    if not macros:
        return None
    open_parenthesis = macros[-1].end() - 1
    segment = lexed.code[open_parenthesis:marker]
    if segment.count("(") - segment.count(")") < 1:
        return None
    text = lexed.code_with_literals
    pieces: list[str] = []
    end = -1
    for literal in _STRING_LITERAL.finditer(text, open_parenthesis, marker):
        if pieces and text[end:literal.start()].strip():
            break
        pieces.append(_unescape(literal.group(1)))
        end = literal.end()
    return "".join(pieces) if pieces else None


def _pending_markers(path: str, lexed: CheckLayering.LexedSource) -> list[PendingMarker]:
    directive_lines = {directive.line for directive in lexed.directives()}
    markers: list[PendingMarker] = []
    for match in _PENDING.finditer(lexed.code):
        line = lexed.line_of(match.start())
        if line in directive_lines:
            continue
        call = _PENDING_CALL.match(lexed.code_with_literals, match.start())
        package = call.group("package") if call is not None else None
        if package is not None and not _PENDING_PACKAGE.match(package):
            package = None
        markers.append(PendingMarker(path, line, package, _case_name(lexed, match.start())))
    return markers


def pending_markers(root: Path, files: Iterable[str]) -> list[PendingMarker]:
    """The OX_TEST_PENDING markers of the C and C++ files under Tests/ among files (repository-relative)."""
    markers: list[PendingMarker] = []
    for path in files:
        if not path.startswith("Tests/") or PurePosixPath(path).suffix not in C_FAMILY_SUFFIXES:
            continue
        text = (root / path).read_bytes().decode("utf-8", errors="replace")
        if "OX_TEST_PENDING" in text:
            markers.extend(_pending_markers(path, CheckLayering.lex_c_source(text)))
    return markers


# ----------------------------------------------------------------------------------------------------------------------
# F18: test-case names


_CASE_MACRO_NAMES: Final = (
    r"TEST_CASE_TEMPLATE_DEFINE|TEST_CASE_TEMPLATE|TEST_CASE_FIXTURE|TEST_CASE_CLASS|TEST_CASE"
    r"|SCENARIO_TEMPLATE_DEFINE|SCENARIO_TEMPLATE|SCENARIO_METHOD|SCENARIO_CLASS|SCENARIO"
)
"""The doctest macros that register a test case under a name, as a regular-expression alternation (longest first)."""

_CASE_MACRO: Final = re.compile(rf"\b(?:DOCTEST_)?(?P<macro>{_CASE_MACRO_NAMES})\s*\(")
"""A call of a case macro: the name is its first argument, or the second for TEST_CASE_FIXTURE and SCENARIO_METHOD,
whose first names the fixture class (TEST_CASE_TEMPLATE_INVOKE and _APPLY name no case). SUBCASE names never reach
CTest."""

_CASE_MACRO_NAME: Final = re.compile(rf"\b(?:DOCTEST_)?(?:{_CASE_MACRO_NAMES})\b")
"""A case macro named as a whole token, called or not, as a macro definition that wraps or aliases it names it."""

_INCLUDE_DIRECTIVE: Final = re.compile(r"[ \t]*#[ \t]*(?:include|include_next|import)\b")
"""The first line of a directive whose header name LexedSource.code keeps: a file name, not a macro."""

_FIXTURE_CASE_MACROS: Final = frozenset({"TEST_CASE_FIXTURE", "SCENARIO_METHOD"})
_NAME_LITERAL: Final = re.compile(
    r"\s*(?:\"(?P<body>(?:[^\"\\\n]|\\[\s\S])*)\""
    r"|R\"(?P<delimiter>[^()\\\s\"]{0,16})\((?P<raw>[\s\S]*?)\)(?P=delimiter)\")"
)
"""A string literal of a test-case name, after whitespace: an ordinary one (line splices included) or a raw one."""

_ESCAPE: Final = re.compile(
    r"\\(?:(?P<octal>[0-7]{1,3})|x(?P<hex>[0-9A-Fa-f]+)|u(?P<short>[0-9A-Fa-f]{4})|U(?P<long>[0-9A-Fa-f]{8})|\n"
    r"|(?P<other>[\s\S]))"
)
_SIMPLE_ESCAPES: Final = {"n": "\n", "t": "\t", "r": "\r", "a": "\a", "b": "\b", "f": "\f", "v": "\v"}


def _c_string_value(body: str) -> str:
    """The text that the body of an ordinary C or C++ string literal stands for: simple, octal, hexadecimal and
    universal escapes decoded, line splices removed."""

    def decode(match: re.Match[str]) -> str:
        if match.group("octal") is not None:
            return chr(int(match.group("octal"), 8))
        number = match.group("hex") or match.group("short") or match.group("long")
        if number is not None:
            return chr(min(int(number, 16), 0x10FFFF))
        other = match.group("other")
        return "" if other is None else _SIMPLE_ESCAPES.get(other, other)

    return _ESCAPE.sub(decode, body)


def _directive_lines(code: str) -> set[int]:
    """The 1-based lines of the preprocessor directives of code, their continuation lines included."""
    lines = code.split("\n")
    numbers: set[int] = set()
    index = 0
    while index < len(lines):
        if lines[index].lstrip().startswith("#"):
            numbers.add(index + 1)
            while lines[index].rstrip().endswith("\\") and index + 1 < len(lines):
                index += 1
                numbers.add(index + 1)
        index += 1
    return numbers


def _macro_arguments(code: str, open_parenthesis: int) -> list[tuple[int, int]]:
    """The (start, end) offsets of the arguments of the macro call whose '(' is at open_parenthesis, split as the
    preprocessor splits them, at the commas outside nested parentheses (code holds no literal contents); an unclosed
    call ends at the end of code."""
    arguments: list[tuple[int, int]] = []
    depth = 0
    start = open_parenthesis + 1
    for position in range(open_parenthesis + 1, len(code)):
        character = code[position]
        if character == "(":
            depth += 1
        elif character == ")":
            if depth == 0:
                arguments.append((start, position))
                return arguments
            depth -= 1
        elif character == "," and depth == 0:
            arguments.append((start, position))
            start = position + 1
    arguments.append((start, len(code)))
    return arguments


def _test_case_names(lexed: CheckLayering.LexedSource) -> list[tuple[int, str | None]]:
    """(line, name) of every doctest test case that a C or C++ text registers outside preprocessor directives: the
    name is the text of the string literals that open its name argument (adjacent ones joined), which only doctest
    decorators ('* doctest::skip()', '* OX_TEST_PENDING("N.k")') may follow, and None for a name argument of another
    form, which no source scan can read. The line is that of the name's first literal, else of the macro."""
    directive_lines = _directive_lines(lexed.code)
    text = lexed.code_with_literals
    names: list[tuple[int, str | None]] = []
    for match in _CASE_MACRO.finditer(lexed.code):
        line = lexed.line_of(match.start())
        if line in directive_lines:
            continue
        arguments = _macro_arguments(lexed.code, match.end() - 1)
        index = 1 if match.group("macro") in _FIXTURE_CASE_MACROS else 0
        if index >= len(arguments):
            names.append((line, None))
            continue
        start, end = arguments[index]
        pieces: list[str] = []
        position = start
        while (literal := _NAME_LITERAL.match(text, position, end)) is not None:
            if not pieces:
                line = lexed.line_of(literal.start() + len(literal.group(0)) - len(literal.group(0).lstrip()))
            body = literal.group("body")
            pieces.append(_c_string_value(body) if body is not None else literal.group("raw"))
            position = literal.end()
        rest = text[position:end].strip()
        names.append((line, "".join(pieces) if pieces and (not rest or rest.startswith("*")) else None))
    return names


def _case_macro_directives(lexed: CheckLayering.LexedSource) -> list[tuple[int, str]]:
    """(line, macro) of every line of a preprocessor directive (continuation lines included, #include and #import
    header names excepted) that names a case macro outside comments and literals: a macro defined so registers cases
    under names that _test_case_names() never sees, as '#define OX_CASE(name) TEST_CASE(name)' or an alias without
    arguments would."""
    lines = lexed.code.split("\n")
    found: list[tuple[int, str]] = []
    include = False
    for number in sorted(_directive_lines(lexed.code)):
        text = lines[number - 1]
        if text.lstrip().startswith("#"):  # the first line of a directive
            include = _INCLUDE_DIRECTIVE.match(text) is not None
        match = None if include else _CASE_MACRO_NAME.search(text)
        if match is not None:
            found.append((number, match.group(0)))
    return found


# ----------------------------------------------------------------------------------------------------------------------
# F19: line width


def line_width(line: str) -> int:
    """The columns of line as clang-format counts them (F19): a tab advances to the next multiple of TAB_COLUMNS, a
    wide or full-width East Asian character takes 2, a non-spacing or enclosing combining mark none and every other code
    point 1."""
    columns = 0
    for character in line:
        if character == "\t":
            columns += TAB_COLUMNS - columns % TAB_COLUMNS
        elif unicodedata.category(character) in ("Mn", "Me"):
            continue
        elif unicodedata.east_asian_width(character) in ("W", "F"):
            columns += 2
        else:
            columns += 1
    return columns


# ----------------------------------------------------------------------------------------------------------------------
# Checking files


def git_attributes(root: Path, paths: Sequence[str]) -> dict[str, dict[str, str]]:
    """The binary, text and eol attributes of each path, as 'git check-attr' reports them ("set", "unset",
    "unspecified" or a value)."""
    result: dict[str, dict[str, str]] = {path: {} for path in paths}
    if not paths:
        return result
    command = ["check-attr", "-z", "--stdin", "binary", "text", "eol"]
    fields = OnyxGit.run_git(command, root, input="\0".join(paths) + "\0").split("\0")
    for index in range(0, len(fields) - 2, 3):
        path, attribute, value = fields[index], fields[index + 1], fields[index + 2]
        if path in result:
            result[path][attribute] = value
    return result


def _rule_order(rule: str) -> int:
    return int(rule[1:]) if rule[1:].isdigit() else 0


def check_paths(context: CheckContext, paths: Sequence[str]) -> list[Violation]:
    """Applies F1-F19 to the repository-relative paths (files that exist under context.root)."""
    attributes = git_attributes(context.root, paths)
    violations: list[Violation] = []
    for path in paths:
        try:
            data = (context.root / path).read_bytes()
        except OSError as error:
            violations.append(Violation(path, 1, "IO", f"cannot read the file: {error.strerror or error}"))
            continue
        violations.extend(_FileCheck(context, path, data, attributes.get(path, {})).run())
    return sorted(set(violations), key=lambda item: (item.path, item.line, _rule_order(item.rule), item.message))


# ----------------------------------------------------------------------------------------------------------------------
# downloads


@dataclasses.dataclass(frozen=True)
class DownloadCommand:
    """One executed download command of a configure trace."""

    file: str
    line: int
    command: str
    arguments: tuple[str, ...]


def parse_trace(lines: Iterable[str]) -> list[DownloadCommand]:
    """The FetchContent_*, ExternalProject_Add* and file(DOWNLOAD) commands of a --trace-format=json-v1 trace."""
    found: list[DownloadCommand] = []
    for line in lines:
        if not line.strip():
            continue
        try:
            record = OnyxJSON.loads(line, source="trace")
        except OnyxJSON.JSONError:
            continue
        if not isinstance(record, dict) or not isinstance(record.get("cmd"), str):
            continue
        command = str(record["cmd"])
        lower = command.lower()
        raw_arguments = record.get("args")
        arguments = [item for item in raw_arguments if isinstance(item, str)] if isinstance(raw_arguments, list) else []
        file_download = lower == "file" and bool(arguments) and arguments[0] == "DOWNLOAD"
        if lower.startswith("fetchcontent_") or lower.startswith("externalproject_add") or file_download:
            trace_line = record.get("line")
            found.append(
                DownloadCommand(
                    str(record.get("file", "")),
                    trace_line if isinstance(trace_line, int) else 0,
                    command,
                    tuple(arguments),
                )
            )
    return found


def configure_presets(root: Path) -> list[str]:
    """The non-hidden configure presets of root's CMakePresets.json and CMakeUserPresets.json."""
    names: list[str] = []
    for file_name in ("CMakePresets.json", "CMakeUserPresets.json"):
        path = root / file_name
        if not path.is_file():
            continue
        document = OnyxJSON.read_file(path)
        presets = document.get("configurePresets", []) if isinstance(document, dict) else []
        for preset in presets if isinstance(presets, list) else []:
            if isinstance(preset, dict) and isinstance(preset.get("name"), str) and not preset.get("hidden", False):
                names.append(str(preset["name"]))
    return names


def _report_downloads(root: Path, downloads: Sequence[DownloadCommand]) -> None:
    for download in downloads:
        location = download.file
        try:
            location = Path(location).resolve().relative_to(root.resolve()).as_posix()
        except ValueError:
            pass
        shown = " ".join(download.arguments[:2])
        print(
            f"{location}:{download.line}: [Downloads] {download.command}({shown} ...) runs at configure time; "
            "builds never download (Arch §3.5, D19)"
        )


def run_downloads(root: Path, preset: str) -> int:
    """'downloads --preset P'; returns the exit code."""
    try:
        presets = configure_presets(root)
    except (OnyxJSON.JSONError, OSError) as error:
        print(f"CheckFiles: cannot read the presets: {error}", file=sys.stderr)
        return 1
    if preset not in presets:
        known = ", ".join(presets) or "none"
        print(f"CheckFiles: downloads: no configure preset {preset}; the presets are {known}", file=sys.stderr)
        return 2
    cmake = shutil.which("cmake")
    if cmake is None:
        print("CheckFiles: downloads: cmake was not found on PATH", file=sys.stderr)
        return 4
    scratch = Path(tempfile.mkdtemp(prefix=f"CheckFilesDownloads-{preset}-", dir=OnyxGit.scratch_parent()))
    try:
        trace = scratch / "Trace.json"
        # cmake reads the presets from its working directory, the work tree (cmake(1) --preset); -B overrides the
        # preset's binaryDir, so the preset's own build directory is never touched.
        command = [
            cmake,
            "--preset",
            preset,
            "-B",
            os.fspath(scratch / "Build"),
            "--trace-expand",
            "--trace-format=json-v1",
            f"--trace-redirect={trace}",
            "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
        ]
        completed = subprocess.run(command, cwd=root, capture_output=True, text=True, check=False)
        downloads: list[DownloadCommand] = []
        if trace.is_file():
            with trace.open(encoding="utf-8", errors="replace") as stream:
                downloads = parse_trace(stream)
        _report_downloads(root, downloads)
        if completed.returncode != 0:
            print("\n".join((completed.stdout + completed.stderr).strip().splitlines()[-40:]))
            print(f"CheckFiles: downloads: configuring {preset} failed with exit code {completed.returncode}")
            return 1
        if not trace.is_file():
            print(f"CheckFiles: downloads: cmake wrote no trace for {preset}")
            return 1
        if downloads:
            print(f"CheckFiles: downloads: {len(downloads)} download command(s) while configuring {preset}")
            return 1
        print(f"CheckFiles: downloads: configuring {preset} runs no FetchContent, ExternalProject or file(DOWNLOAD)")
        return 0
    finally:
        OnyxGit.remove_tree(scratch)


# ----------------------------------------------------------------------------------------------------------------------
# Include directories that shadow standard headers (include-directories)

_LAUNCHERS: Final = frozenset({"buildcache", "ccache", "distcc", "icecc", "sccache"})
"""Compiler launchers that may precede the compiler in a compile command."""
_MSVC_DRIVER: Final = re.compile(r"(?:clang-)?cl(?:-[0-9][0-9.]*)?")
"""cl and clang-cl (file name without .exe, lower case): their include options start with / or -."""
GNU_INCLUDE_OPTIONS: Final = (
    "-I", "-isystem", "-isystem-after", "-iquote", "-idirafter", "-cxx-isystem", "--include-directory",
    "--include-directory-after",
)
"""GCC and Clang options that name an include directory, joined (a '--' option with '=') or as the next argument."""
MSVC_INCLUDE_OPTIONS: Final = ("/I", "-I", "/external:I", "-external:I", "/imsvc", "-imsvc")
"""cl and clang-cl options that name an include directory, joined or as the next argument."""
_MAXIMUM_LINK_HOPS: Final = 40
"""Symbolic links that one path may pass, as Linux allows (ELOOP)."""
_NAME_SURROGATE_BIT: Final = 0x20000000
"""The bit of a Windows reparse tag that marks a name surrogate, a reparse point that names another path: a symbolic
link, a directory junction or another link (IsReparseTagNameSurrogate of the Windows SDK)."""
_EXTENDED_PREFIX: Final = "\\\\?\\"
"""The extended-length prefix '\\\\?\\' that os.readlink gives a Windows link's absolute target."""
_MAXIMUM_RESPONSE_FILE_DEPTH: Final = 8


class CompileDatabaseError(ValueError):
    """A compile database, compile command or response file that cannot be read, split or checked."""


@dataclasses.dataclass(frozen=True)
class DatabaseCommand:
    """One entry of a compile database: its working directory, its arguments and its source file, as written."""

    directory: str
    arguments: tuple[str, ...]
    file: str


def split_command(command: str, windows: bool) -> list[str]:
    """Splits a command line as clang's tools split a compile database's "command": by the Windows rules of the
    Microsoft C runtime when windows (whitespace separates outside double quotes; 2n backslashes before a quote give n
    backslashes and the quote opens or closes quoting, 2n+1 give n and a literal quote; "" inside quotes is a quote;
    other backslashes are literal), else as a POSIX shell does (shlex). Raises CompileDatabaseError for an unterminated
    quote of a POSIX command."""
    if not windows:
        try:
            return shlex.split(command)
        except ValueError as error:
            raise CompileDatabaseError(f"cannot split the command: {error}") from None
    arguments: list[str] = []
    token: list[str] = []
    in_token = False
    quoted = False
    index = 0
    while index < len(command):
        character = command[index]
        if character == "\\":
            end = index
            while end < len(command) and command[end] == "\\":
                end += 1
            count = end - index
            if end < len(command) and command[end] == '"':
                token.append("\\" * (count // 2))
                if count % 2:
                    token.append('"')
                    end += 1
            else:
                token.append("\\" * count)
            in_token = True
            index = end
        elif character == '"':
            if quoted and command.startswith('"', index + 1):
                token.append('"')
                index += 2
            else:
                quoted = not quoted
                index += 1
            in_token = True
        elif character in " \t\r\n" and not quoted:
            if in_token:
                arguments.append("".join(token))
                token.clear()
                in_token = False
            index += 1
        else:
            token.append(character)
            in_token = True
            index += 1
    if in_token:
        arguments.append("".join(token))
    return arguments


def _driver_index(arguments: Sequence[str]) -> int:
    """The index of the compiler among arguments: the first one that is no compiler launcher such as ccache."""
    for index, argument in enumerate(arguments):
        if _program_name(argument) not in _LAUNCHERS:
            return index
    return len(arguments)


def _program_name(argument: str) -> str:
    """A program's file name in lower case without .exe; '/' and '\\' both separate directories."""
    return PureWindowsPath(argument).name.lower().removesuffix(".exe")


def is_msvc_driver(arguments: Sequence[str]) -> bool:
    """True when the compiler of a compile command is cl or clang-cl, whose options may start with '/'."""
    index = _driver_index(arguments)
    return index < len(arguments) and _MSVC_DRIVER.fullmatch(_program_name(arguments[index])) is not None


def include_directories(arguments: Sequence[str]) -> list[str]:
    """The include directories that a compile command's arguments name, in their order: GNU_INCLUDE_OPTIONS, or
    MSVC_INCLUDE_OPTIONS for cl and clang-cl, joined or followed by the directory. GCC's -I- and a sysroot-relative
    '=DIR' or '$SYSROOT/DIR' name no directory of the build."""
    msvc = is_msvc_driver(arguments)
    options = MSVC_INCLUDE_OPTIONS if msvc else GNU_INCLUDE_OPTIONS
    prefixes = sorted(
        ((f"{option}=" if option.startswith("--") else option) for option in options), key=len, reverse=True
    )
    found: list[str] = []
    index = _driver_index(arguments) + 1
    while index < len(arguments):
        argument = arguments[index]
        index += 1
        if argument in options:
            if index < len(arguments):
                found.append(arguments[index])
                index += 1
            continue
        prefix = next((prefix for prefix in prefixes if argument.startswith(prefix)), None)
        if prefix is not None and len(argument) > len(prefix):
            found.append(argument[len(prefix) :])
    return [directory for directory in found if directory != "-" and not directory.startswith(("=", "$SYSROOT"))]


def load_compile_database(path: Path, windows: bool) -> list[DatabaseCommand]:
    """Reads a JSON compilation database (clang's format: an array of objects with an absolute "directory", a "file"
    and "arguments" or a "command" string, which split_command splits; other keys, such as "output", are not read).
    Raises CompileDatabaseError."""
    source = os.fspath(path)
    try:
        document = OnyxJSON.read_file(path)
    except OnyxJSON.JSONError as error:
        raise CompileDatabaseError(str(error)) from None
    except OSError as error:
        raise CompileDatabaseError(f"{source}: cannot read the file: {error.strerror or error}") from None
    if not isinstance(document, list):
        raise CompileDatabaseError(f"{source}: a compile database is an array, not {OnyxJSON.describe_type(document)}")
    commands: list[DatabaseCommand] = []
    for index, entry in enumerate(document):
        try:
            reader = OnyxJSON.ObjectReader(entry, "compile command", pointer=f"/{index}", source=source)
            directory = reader.get("directory", str)
            if not os.path.isabs(directory):
                raise reader.error("directory must be an absolute path", "directory")
            file = reader.get("file", str)
            listed = reader.get("arguments", list, None)
            command = reader.get("command", str, None)
            if listed is not None:
                if not listed or not all(isinstance(argument, str) for argument in listed):
                    raise reader.error("arguments must be a non-empty array of strings", "arguments")
                arguments = tuple(listed)
            elif command is not None:
                try:
                    arguments = tuple(split_command(command, windows))
                except CompileDatabaseError as error:
                    raise reader.error(str(error), "command") from None
                if not arguments:
                    raise reader.error("command is empty", "command")
            else:
                raise reader.error("a compile command needs 'arguments' or 'command'")
        except OnyxJSON.JSONError as error:
            raise CompileDatabaseError(str(error)) from None
        commands.append(DatabaseCommand(directory, arguments, file))
    return commands


def is_link(mode: int, reparse_tag: int) -> bool:
    """True when an os.lstat result, its st_mode and (on Windows, else 0) its st_reparse_tag, names another path: a
    symbolic link, or on Windows any name-surrogate reparse point, a directory junction included, which os.lstat
    reports as a directory or a file (Python sets S_IFLNK for IO_REPARSE_TAG_SYMLINK only)."""
    return stat.S_ISLNK(mode) or bool(reparse_tag & _NAME_SURROGATE_BIT)


def link_target(target: str, windows: bool) -> str:
    """The path to follow for os.readlink's answer target. On Windows os.readlink gives an absolute target in the
    extended-length form ('\\\\?\\C:\\Dir', '\\\\?\\UNC\\server\\share\\Dir'), which is turned into the plain drive or
    UNC form that the trees are spelled in; any other target, a volume GUID path included, is returned unchanged (it
    then lies outside every tree). On POSIX a backslash is an ordinary character of a name."""
    if not windows or not target.startswith(_EXTENDED_PREFIX):
        return target
    rest = target[len(_EXTENDED_PREFIX) :]
    if rest[:4].upper() == "UNC\\":
        return "\\\\" + rest[4:]
    if len(rest) >= 2 and rest[0].isascii() and rest[0].isalpha() and rest[1] == ":":
        return rest
    return target


class IncludeTrees:
    """The directory trees that include-directories may touch: the work tree and the build tree, each spelled as
    given and as resolved, compared part by part after os.path.normcase. A path is judged by its spelling alone, so no
    include directory or response file outside the trees is ever listed, opened or stat'ed; only the two tree roots
    themselves are resolved (os.path.realpath, which stats their ancestors)."""

    def __init__(self, work_tree: Path, build_tree: Path) -> None:
        self.work_tree = Path(os.path.abspath(work_tree))
        spellings = (work_tree, Path(os.path.realpath(work_tree)), build_tree, Path(os.path.realpath(build_tree)))
        keys = {self._key(Path(os.path.abspath(spelling)).parts) for spelling in spellings}
        self._roots = sorted(keys, key=len, reverse=True)
        self._work_trees = [Path(os.path.abspath(work_tree)), Path(os.path.realpath(work_tree))]

    @staticmethod
    def _key(parts: Sequence[str]) -> tuple[str, ...]:
        return tuple(os.path.normcase(part) for part in parts)

    def prefix(self, parts: Sequence[str]) -> int | None:
        """How many leading parts spell a tree root (the longest that matches), or None when parts lie outside."""
        key = self._key(parts)
        for root in self._roots:
            if key[: len(root)] == root:
                return len(root)
        return None

    def contains(self, path: str | os.PathLike[str]) -> bool:
        """True when the absolute path's spelling lies inside a tree, judged without touching the file system."""
        return self.prefix(Path(path).parts) is not None

    def locate(self, path: str) -> tuple[Path, int] | None:
        """(physical path, st_mode) of an absolute path whose spelling lies inside a tree: its parts are followed one
        by one with os.lstat, links (is_link: symbolic links, and on Windows junctions and the other name surrogates)
        with os.readlink and '..' as the parent of the physical directory reached so far. None when the path does not
        exist, passes more than 40 links, holds a link that os.readlink cannot read, or would leave the trees: the
        walk stops before it touches any path outside them, the target of a link included."""
        pending = list(Path(path).parts)
        hops = 0
        while True:
            count = self.prefix(pending)
            if count is None:
                return None
            current = Path(*pending[:count])
            rest = pending[count:]
            mode: int | None = None
            for index, part in enumerate(rest):
                if part == "..":
                    current = current.parent
                    mode = None
                    if not self.contains(current):
                        return None
                    continue
                candidate = current / part
                try:
                    status = os.lstat(candidate)
                except OSError:
                    return None
                mode = status.st_mode
                if is_link(mode, getattr(status, "st_reparse_tag", 0)):
                    hops += 1
                    if hops > _MAXIMUM_LINK_HOPS:
                        return None
                    try:
                        # Windows raises ValueError for a name surrogate that is neither a symbolic link nor a junction.
                        target = link_target(os.readlink(candidate), windows=os.name == "nt")
                    except (OSError, ValueError):
                        return None
                    pending = [*(current / target).parts, *rest[index + 1 :]]
                    break
                current = candidate
            else:
                if mode is None:
                    try:
                        mode = os.lstat(current).st_mode
                    except OSError:
                        return None
                return current, mode

    def display(self, path: Path) -> str:
        """path relative to the work tree when it lies inside it (as given or resolved), else absolute; with '/'."""
        for work_tree in self._work_trees:
            if self._key(path.parts)[: len(work_tree.parts)] == self._key(work_tree.parts):
                relative = PurePosixPath(*path.parts[len(work_tree.parts) :])
                return relative.as_posix() if relative.parts else "."
        return path.as_posix()


def _read_response_file(path: Path) -> str:
    with open(path, encoding="utf-8", errors="replace") as stream:
        return stream.read()


def expand_response_files(
    arguments: Sequence[str], directory: str, trees: IncludeTrees, depth: int = 0
) -> list[str]:
    """arguments with every '@FILE' replaced by the arguments of the response file FILE (relative to directory), split
    by the rules of the compile command's driver (Windows rules for cl and clang-cl), recursively. Raises
    CompileDatabaseError for a response file that does not exist or lies outside the trees, whose include directories
    could then not be checked."""
    windows = is_msvc_driver(arguments)
    expanded: list[str] = []
    for argument in arguments:
        if not argument.startswith("@") or len(argument) == 1:
            expanded.append(argument)
            continue
        if depth >= _MAXIMUM_RESPONSE_FILE_DEPTH:
            raise CompileDatabaseError(f"response files nest deeper than {_MAXIMUM_RESPONSE_FILE_DEPTH} at {argument}")
        path = os.path.join(directory, argument[1:])
        located = trees.locate(path) if trees.contains(path) else None
        if located is None or not stat.S_ISREG(located[1]):
            raise CompileDatabaseError(
                f"the response file {argument} (in {directory}) is not a file inside the work tree or the build tree, "
                "so the include directories it may name cannot be checked"
            )
        try:
            text = _read_response_file(located[0])
        except OSError as error:
            raise CompileDatabaseError(f"cannot read the response file {path}: {error.strerror or error}") from None
        try:
            inner = split_command(text, windows)
        except CompileDatabaseError as error:
            raise CompileDatabaseError(f"the response file {path}: {error}") from None
        expanded.extend(expand_response_files([arguments[0], *inner], directory, trees, depth + 1)[1:])
    return expanded


@dataclasses.dataclass(frozen=True)
class ShadowingEntry:
    """A file or directory directly inside an include directory whose name, letter case ignored, is a standard
    header's."""

    directory: str
    """The include directory as IncludeTrees.display shows it."""
    name: str
    header: str
    commands: int
    """How many compile commands name the directory."""
    example: str
    """The "file" of the first of them."""

    def __str__(self) -> str:
        # Worded for files and directories alike: '#include <version>' opens a file VERSION, while Clang and GCC pass
        # over a directory and MSVC's handling of one is unverified.
        noun = "compile command" if self.commands == 1 else "compile commands"
        return (
            f"{self.directory}/{self.name}: [IncludeDirectories] its name is the standard header <{self.header}> when "
            "letter case is ignored, so on the case-insensitive file systems of macOS and Windows a compiler can find "
            f"it before its own <{self.header}>: {self.directory} is an include directory of {self.commands} {noun} "
            f"(the first compiles {self.example})"
        )


@dataclasses.dataclass
class IncludeDirectoryReport:
    """What check_include_directories found."""

    commands: int
    checked: list[str]
    """The include directories inside the trees whose entries were checked, as IncludeTrees.display shows them."""
    outside: int
    """Distinct include directories outside the trees, judged by their spelling and never touched."""
    absent: int
    """Distinct include directories inside the trees that do not exist, are no directory or lead out of the trees
    through a symbolic link."""
    entries: list[ShadowingEntry]


def check_include_directories(
    commands: Sequence[DatabaseCommand], trees: IncludeTrees, headers: Mapping[str, str]
) -> IncludeDirectoryReport:
    """Collects the include directories of every command (response files expanded, relative ones resolved against the
    command's directory) and lists those inside trees for entries whose case-folded name is in headers, which maps
    case-folded names to header names. Touches only paths inside trees. Raises CompileDatabaseError."""
    located: dict[str, Path | None] = {}
    outside: set[str] = set()
    absent: set[str] = set()
    usage: dict[Path, tuple[int, str]] = {}
    for command in commands:
        arguments = expand_response_files(command.arguments, command.directory, trees)
        named: set[Path] = set()
        for value in include_directories(arguments):
            path = os.path.join(command.directory, value)
            if path not in located:
                found = trees.locate(path) if trees.contains(path) else None
                located[path] = found[0] if found is not None and stat.S_ISDIR(found[1]) else None
                if located[path] is None:
                    spelling = os.path.normcase(os.path.normpath(path))
                    (absent if trees.contains(path) else outside).add(spelling)
            directory = located[path]
            if directory is None or directory in named:
                continue
            named.add(directory)
            count, example = usage.get(directory, (0, command.file))
            usage[directory] = (count + 1, example)
    entries: list[ShadowingEntry] = []
    checked: list[str] = []
    for directory in sorted(usage, key=lambda item: trees.display(item)):
        display = trees.display(directory)
        checked.append(display)
        try:
            with os.scandir(directory) as listing:
                names = sorted(item.name for item in listing)
        except OSError as error:
            reason = error.strerror or error
            raise CompileDatabaseError(f"cannot list the include directory {display}: {reason}") from None
        count, example = usage[directory]
        for name in names:
            header = headers.get(name.casefold())
            if header is not None:
                entries.append(ShadowingEntry(display, name, header, count, _example_path(example, trees)))
    return IncludeDirectoryReport(len(commands), checked, len(outside), len(absent), entries)


def _example_path(file: str, trees: IncludeTrees) -> str:
    """A command's source file as messages show it: relative to the work tree when its spelling lies inside it."""
    path = Path(file)
    return trees.display(path) if path.is_absolute() else file


def run_include_directories(root: Path, build_directory: str) -> int:
    """'include-directories --build-dir DIR'; returns the exit code."""
    build = Path(os.path.abspath(build_directory))
    if not build.is_dir():
        print(f"CheckFiles: include-directories: --build-dir {build_directory} is not a directory", file=sys.stderr)
        return 2
    try:
        headers = Vendor.load_standard_headers(root / STANDARD_HEADERS_PATH)
    except Vendor.VendorError as error:
        print(f"CheckFiles: {error}", file=sys.stderr)
        return 1
    trees = IncludeTrees(root, build)
    try:
        commands = load_compile_database(build / COMPILE_DATABASE_NAME, windows=os.name == "nt")
        report = check_include_directories(commands, trees, headers)
    except CompileDatabaseError as error:
        print(f"CheckFiles: include-directories: {error}", file=sys.stderr)
        return 1
    for entry in report.entries:
        print(entry)
    skipped = (
        f"{report.outside} outside the work tree and the build tree, judged by their path alone, and {report.absent} "
        "absent ones were not listed"
    )
    if not report.checked:
        print(
            f"CheckFiles: include-directories: none of the include directories of the {report.commands} compile "
            f"commands in {trees.display(build / COMPILE_DATABASE_NAME)} lies inside the work tree {root} or the "
            f"build tree ({skipped}): the database does not describe a build of this work tree"
        )
        return 1
    if report.entries:
        directories = len({entry.directory for entry in report.entries})
        print(
            f"CheckFiles: include-directories: {len(report.entries)} entries in {directories} of "
            f"{len(report.checked)} include directories take a standard header's name ({skipped})"
        )
        return 1
    print(
        f"CheckFiles: include-directories: no entry of the {len(report.checked)} include directories of "
        f"{report.commands} compile commands takes a standard header's name ({skipped})"
    )
    return 0


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="CheckFiles.py",
        usage="%(prog)s [--root DIR] files [--staged | --changed [--base REF]] [PATH ...]\n"
        "       %(prog)s [--root DIR] downloads --preset P\n"
        "       %(prog)s [--root DIR] pending [--json]\n"
        "       %(prog)s [--root DIR] include-directories --build-dir DIR\n"
        "       %(prog)s --self-test",
        description=documentation.partition("\nCommands:")[0].rstrip(),
        epilog="Commands:" + documentation.partition("\nCommands:")[2].partition("\nAPI")[0].rstrip(),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--root", metavar="DIR", help="the top level of the git work tree to work on")
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    commands = parser.add_subparsers(dest="command", metavar="COMMAND")
    files = commands.add_parser(
        "files", prog="CheckFiles.py files", help="check files against F1-F19", description="Check files against F1-F19"
    )
    selection = files.add_mutually_exclusive_group()
    selection.add_argument("--staged", action="store_true", help="check the staged files (git diff --cached HEAD)")
    selection.add_argument(
        "--changed", action="store_true", help="check the files changed since the merge base of --base"
    )
    files.add_argument("--base", metavar="REF", help=f"the base revision of --changed (default: {DEFAULT_BASE})")
    files.add_argument("paths", nargs="*", metavar="PATH", help="files and directories that narrow the selection")
    downloads = commands.add_parser(
        "downloads",
        prog="CheckFiles.py downloads",
        help="fail on download commands while configuring a preset",
        description="Configure a preset into a scratch build directory and fail on FetchContent_*, "
        "ExternalProject_Add* or file(DOWNLOAD).",
    )
    downloads.add_argument("--preset", required=True, metavar="P", help="the configure preset")
    pending = commands.add_parser(
        "pending",
        prog="CheckFiles.py pending",
        help="list the OX_TEST_PENDING markers",
        description="List the OX_TEST_PENDING markers of Tests/.",
    )
    pending.add_argument("--json", action="store_true", help="print one canonical PendingMarkers document")
    include = commands.add_parser(
        "include-directories",
        prog="CheckFiles.py include-directories",
        help="fail on a standard header's name directly inside an include directory of a build",
        description="Read DIR/compile_commands.json and fail when a file or directory directly inside one of its "
        "include directories that lies in the work tree or the build tree takes a C or C++ standard header's name "
        "when letter case is ignored.",
    )
    include.add_argument("--build-dir", required=True, metavar="DIR", help="the build tree with compile_commands.json")
    return parser


def _pending_document(markers: Sequence[PendingMarker]) -> dict[str, OnyxJSON.JSONValue]:
    return {
        "FormatVersion": 1,
        "Markers": [
            {"Case": marker.case, "File": marker.file, "Line": marker.line, "WorkPackage": marker.work_package}
            for marker in markers
        ],
        "Type": "PendingMarkers",
    }


def _select(root: Path, arguments: argparse.Namespace) -> list[str]:
    """The files the command works on. Raises CheckLayering.SelectionError."""
    if arguments.command == "pending":
        return CheckLayering.select_files(
            root,
            staged=False,
            changed=False,
            base=DEFAULT_BASE,
            paths=[],
            predicate=lambda path: path.startswith("Tests/"),
        )
    return CheckLayering.select_files(
        root,
        staged=arguments.staged,
        changed=arguments.changed,
        base=arguments.base or DEFAULT_BASE,
        paths=arguments.paths,
        predicate=lambda path: not is_vendored(path),
    )


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.command is not None or arguments.root is not None:
            parser.error("--self-test takes no command or option")
        return _run_self_test()
    if arguments.command is None:
        parser.error("a command (files, downloads, pending or include-directories) or --self-test is required")
    if arguments.command == "files" and arguments.base is not None and not arguments.changed:
        parser.error("--base needs --changed")
    try:
        root = CheckLayering.work_tree_root(arguments.root)
    except CheckLayering.SelectionError as error:
        print(f"CheckFiles: {error}", file=sys.stderr)
        return 2 if error.usage else 4
    if arguments.command == "downloads":
        return run_downloads(root, arguments.preset)
    if arguments.command == "include-directories":
        return run_include_directories(root, arguments.build_dir)
    try:
        files = _select(root, arguments)
    except CheckLayering.SelectionError as error:
        print(f"CheckFiles: {error}", file=sys.stderr)
        return 2 if error.usage else 4
    if arguments.command == "pending":
        markers = pending_markers(root, files)
        if arguments.json:
            sys.stdout.write(OnyxJSON.dumps(_pending_document(markers)))
        else:
            for marker in markers:
                case = f" \"{marker.case}\"" if marker.case is not None else ""
                print(f"{marker.file}:{marker.line}: {marker.work_package or '<invalid>'}{case}")
        return 0
    try:
        context = load_context(root)
    except DataError as error:
        print(f"CheckFiles: {error}", file=sys.stderr)
        return 1
    try:
        violations = check_paths(context, files)
    except OnyxGit.GitError as error:
        print(f"CheckFiles: {error}", file=sys.stderr)
        return 4
    for violation in violations:
        print(violation)
    noun = "file" if len(files) == 1 else "files"
    if violations:
        failed = len({item.path for item in violations})
        print(f"CheckFiles: {len(violations)} violation(s) in {failed} of {len(files)} {noun}")
        return 1
    print(f"CheckFiles: {len(files)} {noun} clean")
    return 0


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


Expected = set[tuple[str, int, str]]
Files = Mapping[str, str | bytes]


class _Sandbox:
    """Temporary git repositories whose git processes read no user or system configuration."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.counter = 0
        home = scratch / "Home"
        home.mkdir(exist_ok=True)
        self.environment = OnyxGit.isolated_git_environment(home)

    def git(self, root: Path, *args: str) -> str:
        return OnyxGit.run_git([*OnyxGit.SELF_TEST_GIT_OPTIONS, *args], root, env=self.environment)

    def repository(self, files: Files) -> Path:
        self.counter += 1
        root = self.scratch / f"Case{self.counter:02d}"
        root.mkdir()
        self.git(root, "init", "--quiet")
        self.write(root, files)
        return root

    @staticmethod
    def write(root: Path, files: Files) -> None:
        for relative, content in files.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content if isinstance(content, bytes) else content.encode("utf-8"))

    def run_script(self, root: Path, *args: str) -> subprocess.CompletedProcess[str]:
        environment = dict(os.environ)
        for key, value in self.environment.items():
            if value is None:
                environment.pop(key, None)
            else:
                environment[key] = value
        return subprocess.run(
            [sys.executable, os.fspath(Path(__file__).resolve()), "--root", os.fspath(root), *args],
            cwd=root,
            env=environment,
            capture_output=True,
            text=True,
            check=False,
        )


_GITATTRIBUTES: Final = "* text=auto eol=lf\n*.bat text eol=crlf\n*.png binary\n*.spv binary\n"
_PCH: Final = '#include "oxpch.h"\n'
_CASE_NAMES_SOURCE: Final = (
    _PCH
    + 'TEST_CASE("Name: one; two")\n{\n}\n'
    + 'TEST_CASE(\n\t"Name: a long name, "\n\t"split; over lines" * OX_TEST_PENDING("2.4"))\n{\n}\n'
    + 'TEST_CASE_FIXTURE(Fixture, "Name: fixture\\x3b escaped")\n{\n}\n'
    + 'TEST_CASE_TEMPLATE(R"(Name: raw; template)", T, int, float)\n{\n}\n'
    + 'SCENARIO("Name: scenario;")\n{\n}\n'
    + "TEST_CASE(kName)\n{\n}\n"
    + 'TEST_CASE("Name: " OX_SUFFIX)\n{\n}\n'
    + '// TEST_CASE("Name: a comment; ignored")\n'
    + 'TEST_CASE("Name: clean, while it passes" * doctest::description("a; b"))\n{\n'
    + '\tSUBCASE("Name: a subcase; never registered")\n\t{\n\t}\n'
    + '\tconst char* text = "TEST_CASE(\\"x; y\\")";\n}\n'
    + "#define OX_CASE(name) \\\n\tTEST_CASE(name)\n"
    + "#define OX_SCENARIO DOCTEST_SCENARIO\n"
    + "#define OX_INVOKE TEST_CASE_TEMPLATE_INVOKE\n"
    + '#include "Tests/Support/TEST_CASE.h" // TEST_CASE("Name: in a comment; ignored")\n'
    + '#pragma message("TEST_CASE(\\"Name: in a string; ignored\\")")\n'
    + "TEST_CASE_TEMPLATE_INVOKE(Types, int);\n"
    + 'DOCTEST_TEST_CASE("Name: spelled; with the prefix")\n{\n}\n'
)
"""A test source for rule F18, whose violations _cases() names by a fragment of their line."""


def _line_of(text: str, fragment: str) -> int:
    """The 1-based line of the first occurrence of fragment in text."""
    return text[: text.index(fragment)].count("\n") + 1


def _known_issue(identifier: str, status: str = "Open") -> str:
    return f"# {identifier}: a seeded issue\n\n- **Status:** {status}\n- **Area:** Tests\n- **Plan:** none\n"


def _json_line(value: OnyxJSON.JSONValue) -> str:
    return OnyxJSON.dumps_compact(value) + "\n"


def _request(identifier: int, method: str, params: OnyxJSON.JSONValue) -> str:
    return _json_line({"id": identifier, "jsonrpc": "2.0", "method": method, "params": params})


def _scenario() -> str:
    """A scenario whose lines 2, 6, 8 and 9 break F17 and whose other lines pass."""
    hud = {"Components": {"UIText": {"Text": "R: Restart"}}, "Name": "Hud", "Op": "Create"}
    pause = {"Components": {"UIText": {"Text": "~ Paused ~"}}, "Name": "Pause", "Op": "Create"}
    return (
        _json_line({"Environment": {"Platform": "Linux"}})
        + _request(1, "asset.import", {"Sources": ["/abs/Inputs/Crate.png"]})
        + _request(2, "asset.import", {"Sources": ["${InputsDir}/Crate.png", "Inputs/Board.png"]})
        + _request(3, "scene.batch", {"Ops": [hud, pause]})
        + _json_line({"Expect": {"Equals": 2, "Id": 3, "Path": "/result/Count"}})
        + _request(4, "project.open", {"Path": "${HomeDir}/Game"})
        + _request(5, "player.run", {"Directory": "${ProjectDir}/Exports/X"})
        + _json_line({"Comment": "recorded in C:\\Users\\Player\\Game"})
        + "not json\n"
    )


def _cases(acronyms: frozenset[str], compat: CMakeCompat, sandbox: _Sandbox) -> list[tuple[str, Callable[[], None]]]:
    def tree(files: Files, expected: Expected) -> Callable[[], None]:
        def run() -> None:
            root = sandbox.repository({".gitattributes": _GITATTRIBUTES, **files})
            context = CheckContext(root, acronyms, compat)
            violations = check_paths(context, sorted(path for path in files if not is_vendored(path)))
            actual = {(item.path, item.line, item.rule) for item in violations}
            if actual != expected:
                extra = "; ".join(str(item) for item in violations if (item.path, item.line, item.rule) not in expected)
                raise _CaseFailure(f"unexpected [{extra}], missing {sorted(expected - actual)}")
            for item in violations:
                _expect(item.message.endswith(")"), f"diagnostic without a citation: {item}")

        return run

    pch = _PCH
    case_names = "Tests/Unit/Core/CaseNameTests.cpp"
    case_names_text = _CASE_NAMES_SOURCE
    case_name_violations = (
        '"Name: one; two"',
        '"Name: a long name, "',
        '"Name: fixture\\x3b escaped"',
        'R"(Name: raw; template)"',
        '"Name: scenario;"',
        "TEST_CASE(kName)",
        "TEST_CASE(\"Name: \" OX_SUFFIX)",
        "\tTEST_CASE(name)",
        "#define OX_SCENARIO",
        '"Name: spelled; with the prefix"',
    )
    engine = "Onyx/Source/Onyx"
    lighting = "Onyx/Shaders/Include/Lighting.glslh"
    clock_tests = "Tests/Unit/Core/ClockTests.cpp"
    width_source = f"{engine}/Core/Width.cpp"
    width_lines = (
        "// " + "x" * 117,  # 2: exactly 120 columns
        "// " + "x" * 118,  # 3: 121
        "\t// " + "x" * 113,  # 4: a leading tab takes 4 columns, so 120
        "\t// " + "x" * 114,  # 5: 121
        "//\t" + "x" * 116,  # 6: an inner tab after 2 columns advances to column 4, so 120
        "// x\t" + "x" * 113,  # 7: a tab after 4 columns advances to column 8, so 121
        "// " + "\u00e9" * 117,  # 8: 120 columns of two-byte characters
        "// " + "\u754c" * 58 + "x",  # 9: a wide character takes 2 columns, so 120
        "// " + "\u754c" * 59,  # 10: 121
        "// " + "e\u0301" * 117,  # 11: a combining mark takes none, so 120
    )
    width_text = pch + "".join(line + "\n" for line in width_lines)
    cases: list[tuple[str, Callable[[], None]]] = [
        (
            "F1-F3: CRLF, a missing final newline, trailing space and tab, a BOM and invalid UTF-8 fail; a .bat "
            "keeps CRLF; a binary file passes",
            tree(
                {
                    "docs/Crlf.md": "line one\r\nline two\r\n",
                    "docs/NoNewline.md": "no final newline",
                    "docs/Trailing.md": "trailing space \nfine\ntrailing tab\t\n",
                    "docs/Bom.md": b"\xef\xbb\xbfwith a byte order mark\n",
                    "docs/Latin1.md": b"caf\xe9\n",
                    "Scripts/Build.bat": "@echo off\r\necho done\r\n",
                    "Tests/Golden/Images/Renderer/Sphere.png": b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR \n",
                    "docs/Empty.md": "",
                },
                {
                    ("docs/Crlf.md", 1, "F2"),
                    ("docs/NoNewline.md", 1, "F3"),
                    ("docs/Trailing.md", 1, "F3"),
                    ("docs/Bom.md", 1, "F1"),
                    ("docs/Latin1.md", 1, "F1"),
                },
            ),
        ),
        (
            "F1-F4 and F19 skip the content-locked Examples/Trifall/: a file without final newline, a CRLF .lua line, "
            "a bare TODO and GLSL and C++ lines of 121 columns pass",
            tree(
                {
                    "Examples/Trifall/Project.oxproj": "{\"Name\": \"Trifall\"}",
                    "Examples/Trifall/Assets/Scripts/Board.lua": "-- TODO make it faster\r\nlocal board = {}\r\n",
                    "Examples/Trifall/Assets/Shaders/Glow.frag": "// " + "x" * 118 + "\n",
                    "Examples/Trifall/Assets/Native/Board.cpp": "// " + "x" * 118 + "\n",
                },
                set(),
            ),
        ),
        (
            "F4: a TODO without a known-issue file, a malformed TODO, FIXME, XXX, HACK and a Closed issue fail; a "
            "valid TODO and markers inside string literals pass",
            tree(
                {
                    "docs/KnownIssues/KI-2.3-1.md": _known_issue("KI-2.3-1"),
                    "docs/KnownIssues/KI-2.3-2.md": _known_issue("KI-2.3-2", "Closed"),
                    f"{engine}/Core/Todo.cpp": pch
                    + "// TODO(Core): KI-2.3-1 Valid with its file\n"
                    "// TODO(Core): KI-2.3-9 No such file\n// TODO: tidy this\n/* FIXME later */\n"
                    "// TODO(Core): KI-2.3-2 Closed issue\n// TODO(Gameplay): KI-2.3-1 Unknown area\n"
                    "const char* text = \"TODO FIXME XXX HACK\";\n",
                    "Scripts/Tool.py": "# XXX remove\ntext = \"a TODO in a string\"\n",
                    "cmake/Module.cmake": "# HACK around a bug\nmessage(STATUS \"TODO in a string\")\n",
                    "Onyx/Shaders/Scene/Lit.frag": "// TODO speed up\nvoid main()\n{\n}\n",
                    "Tests/FeatureTest/Assets/Scripts/Runner.lua": "--[[ FIXME\n]]\nlocal text = \"TODO\"\n",
                },
                {
                    (f"{engine}/Core/Todo.cpp", 3, "F4"),
                    (f"{engine}/Core/Todo.cpp", 4, "F4"),
                    (f"{engine}/Core/Todo.cpp", 5, "F4"),
                    (f"{engine}/Core/Todo.cpp", 6, "F4"),
                    (f"{engine}/Core/Todo.cpp", 7, "F4"),
                    ("Scripts/Tool.py", 1, "F4"),
                    ("cmake/Module.cmake", 1, "F4"),
                    ("Onyx/Shaders/Scene/Lit.frag", 1, "F4"),
                    ("Tests/FeatureTest/Assets/Scripts/Runner.lua", 1, "F4"),
                },
            ),
        ),
        (
            "F5: generated files fail (commands.json, *.spv, compile_commands.json, a cooked .oxmesh and .oxclip, "
            "*.actual.png, build/, .onyx/, Exports/)",
            tree(
                {
                    "Tests/Data/Docs/commands.json": "{}\n",
                    "Onyx/Shaders/Scene/Lit.vert.spv": b"\x03\x02\x23\x07\x00",
                    "compile_commands.json": "[]\n",
                    "Tests/Data/Meshes/Cube.oxmesh": b"OXMS\x00",
                    "Tests/Data/Audio/Click.oxclip": b"OXCL\x00",
                    "Tests/Golden/Images/Renderer/Sphere.actual.png": b"\x89PNG\x00",
                    "Tests/FeatureTest/build/Log.txt": "log\n",
                    "Tests/FeatureTest/.onyx/EditorSession.json": "{}\n",
                    "Examples/Trifall/Exports/Trifall/Game.oxpak": b"PAK\x00",
                },
                {
                    ("Tests/Data/Docs/commands.json", 1, "F5"),
                    ("Tests/Data/Docs/commands.json", 1, "F6"),
                    ("Onyx/Shaders/Scene/Lit.vert.spv", 1, "F5"),
                    ("compile_commands.json", 1, "F5"),
                    ("Tests/Data/Meshes/Cube.oxmesh", 1, "F5"),
                    ("Tests/Data/Audio/Click.oxclip", 1, "F5"),
                    ("Tests/Golden/Images/Renderer/Sphere.actual.png", 1, "F5"),
                    ("Tests/FeatureTest/build/Log.txt", 1, "F5"),
                    ("Tests/FeatureTest/build/Log.txt", 1, "F6"),
                    ("Tests/FeatureTest/.onyx/EditorSession.json", 1, "F5"),
                    ("Examples/Trifall/Exports/Trifall/Game.oxpak", 1, "F5"),
                },
            ),
        ),
        (
            "F6: names under */Source/, */Shaders/ and Tests/ are PascalCase; oxpch.*, Main.cpp, CMakeLists.txt, "
            "Tests.cmake and dot-names pass",
            tree(
                {
                    "Onyx/Source/oxpch.h": "#pragma once\n",
                    "OnyxEditor/Source/Main.cpp": "int main()\n{\n}\n",
                    "Tests/Lint/Files/Tests.cmake": "# Registration\n",
                    "Tests/CMakeLists.txt": "# Tests\n",
                    "Tests/FeatureTest/.gitignore": "/.onyx/\n",
                    "Tests/Unit/Core/my_tests.cpp": pch,
                    "Onyx/Shaders/scene/Lit.frag": "void main()\n{\n}\n",
                },
                {("Tests/Unit/Core/my_tests.cpp", 1, "F6"), ("Onyx/Shaders/scene/Lit.frag", 1, "F6")},
            ),
        ),
        (
            "F7: a header without #pragma once and a precompiled-header .cpp without #include \"oxpch.h\" first "
            "fail; OnyxPlayer, OnyxEditor/Source/Main.cpp and the vendor smoke source need no oxpch.h",
            tree(
                {
                    f"{engine}/Core/Guarded.h": "#ifndef GUARDED_H\n#define GUARDED_H\n#endif\n",
                    f"{engine}/Core/Late.cpp": "#include \"Onyx/Core/Late.h\"\n" + pch,
                    f"{engine}/Core/Commented.cpp": "// A file comment first\n" + pch,
                    "Tests/Unit/Core/LateTests.cpp": "#include <vector>\n",
                    "OnyxPlayer/Source/Main.cpp": "#include \"OnyxPlayer/PlayerApp.h\"\n",
                    "OnyxEditor/Source/Main.cpp": "#include \"OnyxEditor/App/EditorApp.h\"\n",
                    "Tests/Vendor/VendorSmoke.cpp": "#include <sol/sol.hpp>\n",
                    "Vendor/Integration/ImGuiConfig.h": "#pragma once\n",
                },
                {
                    (f"{engine}/Core/Guarded.h", 1, "F7"),
                    (f"{engine}/Core/Late.cpp", 1, "F7"),
                    ("Tests/Unit/Core/LateTests.cpp", 1, "F7"),
                },
            ),
        ),
        (
            "F8: a DescribeType field named unlike its member fails; equal names pass",
            tree(
                {
                    f"{engine}/Scene/ComponentTypes.cpp": pch
                    + "void DescribeType(TypeBuilder<RigidBodyComponent>& type)\n{\n"
                    "\ttype.Field(\"Mass\", &RigidBodyComponent::Mass, \"Mass.\");\n"
                    "\ttype.Field(\"Weight\",\n\t\t&RigidBodyComponent::Mass, \"Mass.\");\n}\n",
                },
                {(f"{engine}/Scene/ComponentTypes.cpp", 5, "F8")},
            ),
        ),
        (
            "F9: wall clocks (qualified or not, through an alias or a using-directive), time(), rand() and "
            "std::random_device fail in Tests/Unit/; Tests/Perf/ is exempt",
            tree(
                {
                    clock_tests: pch
                    + "auto now = std::chrono::steady_clock::now();\nauto t = std::time(nullptr);\n"
                    "int r = rand();\nstd::random_device device;\nTimestep time(0.016f);\n"
                    "using Clock = std::chrono::steady_clock;\nauto a = Clock::now();\n"
                    "using namespace std::chrono;\nauto c = steady_clock::now();\n"
                    "typedef std::chrono::system_clock WallClock;\nusing std::chrono::high_resolution_clock;\n"
                    "std::chrono::duration<float> step = std::chrono::milliseconds(16);\n"
                    "using namespace std::chrono_literals;\n",
                    "Tests/Perf/Physics/StepBenchmark.cpp": pch + "auto now = std::chrono::steady_clock::now();\n",
                },
                {(clock_tests, line, "F9") for line in (2, 3, 4, 5, 7, 9, 10, 11, 12)},
            ),
        ),
        (
            "F10: a bare NOLINT, NOLINT(*) and a NOLINTNEXTLINE without a reason fail; named checks with a reason "
            "pass",
            tree(
                {
                    f"{engine}/RHI/Surface.cpp": pch
                    + "int a = 0; // NOLINT\n"
                    "int b = 0; // NOLINT(*): everything\n"
                    "// NOLINTNEXTLINE(performance-no-int-to-ptr)\n"
                    "int c = 0; // NOLINT(performance-no-int-to-ptr): VkSurfaceKHR travels as uint64_t\n"
                    "// NOLINTBEGIN(bugprone-macro-parentheses): generated tables\n"
                    "// NOLINTEND(bugprone-macro-parentheses)\n",
                },
                {(f"{engine}/RHI/Surface.cpp", line, "F10") for line in (2, 3, 4)},
            ),
        ),
        (
            "F11: an Onyx frame, an entry without a reason line, a missing known issue and an ignorelist entry "
            "outside a section fail; third-party entries after their reason line pass",
            tree(
                {
                    "docs/KnownIssues/KI-2.3-1.md": _known_issue("KI-2.3-1"),
                    "Vendor/JoltPhysics/Jolt/Jolt.h": "// vendored\n",
                    "Tests/Sanitizers/Lsan.supp": "# Header comment of the file.\n\n"
                    "# Jolt's job system keeps a pool; KI-2.3-1\n"
                    "leak:JPH::JobSystemThreadPool::*\nleak:libvulkan_lvp.so\n\n"
                    "# A leak in the scene; KI-2.3-1\nleak:Onyx::Scene::CreateEntity\n\nleak:ma_device_init\n"
                    "# Missing issue; KI-2.3-7\nleak:ma_engine_init\n",
                    "Tests/Sanitizers/Ignorelist.txt": "# Header.\n# Outside; KI-2.3-1\nsrc:*/Vendor/JoltPhysics/*\n\n"
                    "[undefined]\n# Jolt's math; KI-2.3-1\nsrc:*/Vendor/JoltPhysics/*\nfun:*\n\n[memory]\n",
                },
                {
                    ("Tests/Sanitizers/Lsan.supp", 8, "F11"),
                    ("Tests/Sanitizers/Lsan.supp", 10, "F11"),
                    ("Tests/Sanitizers/Lsan.supp", 11, "F11"),
                    ("Tests/Sanitizers/Ignorelist.txt", 3, "F11"),
                    ("Tests/Sanitizers/Ignorelist.txt", 8, "F11"),
                    ("Tests/Sanitizers/Ignorelist.txt", 10, "F11"),
                },
            ),
        ),
        (
            "F12: a camelCase GLSL function and a PascalCase local or parameter fail; PascalCase functions, main and "
            "camelCase locals pass",
            tree(
                {
                    lighting: "struct Light\n{\n\tvec3 Direction;\n};\n"
                    "float computeShadow(vec2 uv);\n"
                    "vec3 EvaluateLight(Light light, vec3 Normal)\n{\n"
                    "\tfloat nDotL = max(dot(Normal, light.Direction), 0.0);\n"
                    "\tvec3 Color = vec3(nDotL), other = vec3(0.0);\n\tfor (int i = 0; i < 4; ++i)\n\t{\n"
                    "\t\tnDotL += 1.0;\n\t}\n\treturn Color;\n}\n",
                    "Onyx/Shaders/Scene/Lit.frag": "#include \"Include/Lighting.glslh\"\n"
                    "layout(location = 0) out vec4 o_Color;\n"
                    "void main()\n{\n\tvec4 albedo = vec4(1.0);\n\to_Color = albedo;\n}\n",
                },
                {(lighting, 5, "F12"), (lighting, 6, "F12"), (lighting, 9, "F12")},
            ),
        ),
        (
            "F13: a malformed OX_TEST_PENDING fails; a marker with a string literal N.k passes",
            tree(
                {
                    "Tests/Unit/Core/LogTests.cpp": pch
                    + "TEST_CASE(\"Log: SetFile appends\" * OX_TEST_PENDING(\"2.4\"))\n{\n}\n"
                    "TEST_CASE(\"Log: rolls over\" * OX_TEST_PENDING(\"2.x\"))\n{\n}\n",
                },
                {("Tests/Unit/Core/LogTests.cpp", 5, "F13")},
            ),
        ),
        (
            "F18: a ';' in a test-case name fails (split over lines, escaped, raw, fixture, template, scenario and "
            "DOCTEST_ forms), and so do a name of other tokens and a #define that wraps or aliases a case macro; a "
            "';' in a comment, a string, a decorator or a SUBCASE passes, and so does a case macro in a directive's "
            "comment, string or header name",
            tree(
                {case_names: case_names_text},
                {(case_names, _line_of(case_names_text, fragment), "F18") for fragment in case_name_violations},
            ),
        ),
        (
            "F14: GpuError, a Json file name and Onyx-qualified names fail while nvrhi::CpuAccessMode, "
            "::GetCurrentProcessId, ImGui names, members and Python snake_case pass",
            tree(
                {
                    f"{engine}/RHI/GpuError.h": "#pragma once\nenum class GpuError\n{\n\tNone\n};\n"
                    "void Map(nvrhi::CpuAccessMode mode, ImGuiIO& io, Desc& desc);\n"
                    "int jsonText = desc.cpuAccess;\n"
                    "auto id = ::GetCurrentProcessId();\nstruct UIText\n{\n\tint IOError;\n};\n",
                    f"{engine}/Core/Qualified.cpp": pch
                    + "auto a = Onyx::GpuError::None;\nauto b = Renderer::JsonStats();\n"
                    "auto c = ::Onyx::Detail::UuidSeed;\nauto d = nvrhi::CpuAccessMode::Read;\n"
                    "auto e = std::chrono::duration<float>::zero();\nauto f = ImGuiIO::Fonts;\n"
                    "template<typename... JsonTypes> void Write();\nauto g = Table<Item>::Json;\n"
                    "auto h = std::map<Key, std::vector<Value>>::JsonNode();\n",
                    "OnyxEditor/Source/OnyxEditor/ImGui/ImGuiRenderer.h": "#pragma once\nclass Panel\n{\n"
                    "\tvirtual void OnImGuiRender() = 0;\n\tvoid SetupImGuiStyle();\n\tbool m_ImGuiReady = false;\n"
                    "\tvoid WriteImGuiJsonDump();\n};\n",
                    "OnyxEditor/Source/OnyxEditor/ImGui/ImGuiJsonDump.h": "#pragma once\n",
                    "OnyxEditor/Shaders/ImGui/Text.frag": "void main()\n{\n}\n",
                    "Tests/GPU/ImGui/RendererTests.cpp": pch,
                    "Scripts/Tool.py": "import json\n\n\nclass GpuInfo:\n    pass\n\n\ndef parse_json(text):\n"
                    "    return json.loads(text)\n",
                    "Tests/FeatureTest/Assets/Scripts/Runner.lua": "local uiText = entity.UiText\n",
                    "Onyx/Shaders/Scene/Lit.frag": "uniform sampler2D u_SrgbTexture;\n"
                    "void main()\n{\n\tvec2 uv = gl_FragCoord.xy;\n}\n",
                    "Vendor/Integration/StbGpuImpl.c": "int GpuThing;\n",
                },
                {
                    (f"{engine}/RHI/GpuError.h", 1, "F14"),
                    (f"{engine}/RHI/GpuError.h", 2, "F14"),
                    (f"{engine}/Core/Qualified.cpp", 2, "F14"),
                    (f"{engine}/Core/Qualified.cpp", 3, "F14"),
                    (f"{engine}/Core/Qualified.cpp", 4, "F14"),
                    (f"{engine}/Core/Qualified.cpp", 8, "F14"),
                    (f"{engine}/Core/Qualified.cpp", 9, "F14"),
                    ("OnyxEditor/Source/OnyxEditor/ImGui/ImGuiRenderer.h", 7, "F14"),
                    ("OnyxEditor/Source/OnyxEditor/ImGui/ImGuiJsonDump.h", 1, "F14"),
                    ("Scripts/Tool.py", 4, "F14"),
                    ("Tests/FeatureTest/Assets/Scripts/Runner.lua", 1, "F14"),
                    ("Onyx/Shaders/Scene/Lit.frag", 1, "F14"),
                },
            ),
        ),
        (
            "F14: a keyword before '::' qualifies nothing, so return ::GetCurrentProcessId() and global-qualified "
            "names after typedef, struct and public pass while return Onyx::GpuError(), return "
            "::Onyx::Detail::UuidSeed and public ::Onyx::GpuBase fail",
            tree(
                {
                    f"{engine}/Platform/Keywords.cpp": pch
                    + "uint32_t ReadProcess()\n{\n\treturn ::GetCurrentProcessId();\n}\n"
                    "Error MakeError()\n{\n\treturn Onyx::GpuError();\n}\n"
                    "uint64_t ReadSeed()\n{\n\treturn ::Onyx::Detail::UuidSeed;\n}\n"
                    "typedef ::GetCurrentProcessIdFunction ProcessFunction;\n"
                    "struct ::GetDpiForWindowInfo windowInfo;\n"
                    "struct Holder : public ::GetCurrentProcessIdBase\n{\n};\n"
                    "struct Checker : public ::Onyx::GpuBase\n{\n};\n",
                },
                {
                    (f"{engine}/Platform/Keywords.cpp", 8, "F14"),
                    (f"{engine}/Platform/Keywords.cpp", 12, "F14"),
                    (f"{engine}/Platform/Keywords.cpp", 19, "F14"),
                },
            ),
        ),
        (
            "F15: CMAKE_LINKER_TYPE, a 3.29+ command, keyword, property, genex and unguarded policy, a newer minimum "
            "and presets schema 10 fail; 3.28 features and a guarded policy pass",
            tree(
                {
                    "CMakeLists.txt": "cmake_minimum_required(VERSION 3.28)\nset(CMAKE_LINKER_TYPE LLD)\n"
                    "cmake_pkg_config(EXTRACT foo)\nif(IS_READABLE \"${file}\")\nendif()\n"
                    "set_target_properties(Onyx PROPERTIES LINKER_TYPE LLD CXX_STANDARD 20)\n"
                    "target_compile_options(Onyx PRIVATE \"$<QUOTE>\" $<CONFIG:Debug>)\n"
                    "cmake_policy(SET CMP0168 NEW)\nif(POLICY CMP0167)\n\tcmake_policy(SET CMP0167 NEW)\nendif()\n"
                    "message(STATUS \"${CMAKE_CXX_COMPILER_LINKER_ID}\")\n"
                    "project(Onyx VERSION 0.1.0 LANGUAGES C CXX)\n"
                    "cmake_policy(SET CMP0226 NEW)\ncmake_policy(SET CMP0999 NEW)\ncmake_policy(SET CMP0155 NEW)\n",
                    "cmake/Newer.cmake": "cmake_minimum_required(VERSION 3.30...4.4)\n",
                    "CMakePresets.json": "{\n\t\"version\": 10,\n\t\"configurePresets\": [\n\t\t{\n"
                    "\t\t\t\"name\": \"base\",\n\t\t\t\"graphviz\": \"graph.dot\"\n\t\t}\n\t]\n}\n",
                },
                {
                    ("CMakeLists.txt", 2, "F15"),
                    ("CMakeLists.txt", 3, "F15"),
                    ("CMakeLists.txt", 4, "F15"),
                    ("CMakeLists.txt", 6, "F15"),
                    ("CMakeLists.txt", 7, "F15"),
                    ("CMakeLists.txt", 8, "F15"),
                    ("CMakeLists.txt", 12, "F15"),
                    ("CMakeLists.txt", 14, "F15"),
                    ("CMakeLists.txt", 15, "F15"),
                    ("cmake/Newer.cmake", 1, "F15"),
                    ("CMakePresets.json", 2, "F15"),
                    ("CMakePresets.json", 6, "F15"),
                },
            ),
        ),
        (
            "F16: FileSystemWin.cpp, a Win32/ folder and LinuxWindow.cpp fail while Window.h, WindowEvents.h, "
            "EditorWindow/, Linux/ and PlatformHooksLinux.cpp pass",
            tree(
                {
                    f"{engine}/Platform/FileSystemWin.cpp": pch,
                    f"{engine}/Platform/Win32/Console.cpp": pch,
                    f"{engine}/Platform/LinuxWindow.cpp": pch,
                    f"{engine}/Platform/Window.h": "#pragma once\n",
                    f"{engine}/Core/Events/WindowEvents.h": "#pragma once\n",
                    "Tests/Golden/EditorWindow/WindowTests.cpp": pch,
                    f"{engine}/Platform/Linux/PlatformHooksLinux.cpp": pch,
                    f"{engine}/RHI/VulkanLoaderMacOS.cpp": pch,
                },
                {
                    (f"{engine}/Platform/FileSystemWin.cpp", 1, "F16"),
                    (f"{engine}/Platform/Win32/Console.cpp", 1, "F16"),
                    (f"{engine}/Platform/LinuxWindow.cpp", 1, "F16"),
                },
            ),
        ),
        (
            "F17: an absolute Sources path, an unknown variable, a home prefix and a non-JSON line fail while UIText "
            "\"R: Restart\", \"~ Paused ~\", ${InputsDir}, relative paths and Expect pointers pass",
            tree(
                {"Tests/Scenarios/Play/Restart.jsonl": _scenario()},
                {("Tests/Scenarios/Play/Restart.jsonl", line, "F17") for line in (2, 6, 8, 9)},
            ),
        ),
        (
            "F19: C, C++ and GLSL lines of 121 columns fail, also through leading and inner tabs and wide characters, "
            "in Vendor/Integration/ too; exactly 120 columns, 120 columns of two-byte characters or with combining "
            "marks, and long Markdown and Python lines pass",
            tree(
                {
                    width_source: width_text,
                    "Onyx/Shaders/Include/Width.glslh": "// " + "x" * 118 + "\n",
                    "Vendor/Integration/WidthImpl.c": "// " + "x" * 118 + "\n",
                    "docs/Wide.md": "x" * 200 + "\n",
                    "Scripts/Wide.py": "# " + "x" * 200 + "\n",
                },
                {(width_source, line, "F19") for line in (3, 5, 7, 10)}
                | {("Onyx/Shaders/Include/Width.glslh", 1, "F19"), ("Vendor/Integration/WidthImpl.c", 1, "F19")},
            ),
        ),
        (
            "Vendor/<Name>/ trees are out of scope; Vendor/CMakeLists.txt and Vendor/Integration/ are checked",
            tree(
                {
                    "Vendor/GLM/glm/glm.hpp": "trailing \r\n",
                    "Vendor/CMakeLists.txt": "set(x 1) \n",
                    "Vendor/Integration/StbImageImpl.c": "#define STB_IMAGE_IMPLEMENTATION\n#include <stb_image.h>",
                },
                {("Vendor/CMakeLists.txt", 1, "F3"), ("Vendor/Integration/StbImageImpl.c", 2, "F3")},
            ),
        ),
    ]
    return cases


def _case_pending_listing(sandbox: _Sandbox) -> None:
    root = sandbox.repository(
        {
            "Tests/Unit/Core/LogTests.cpp": _PCH
            + "\nTEST_CASE(\"Log: SetFile appends and reopens\"\n\t* OX_TEST_PENDING(\"2.4\"))\n{\n}\n\n"
            "TEST_CASE_FIXTURE(LogFixture, \"Log: \\\"quoted\\\" name\" * OX_TEST_PENDING(\"3.1\"))\n{\n}\n",
            "Tests/Support/Testing.h": "#pragma once\n// TEST_CASE(\"X\" * OX_TEST_PENDING(\"9.9\"))\n"
            "#define OX_TEST_PENDING(workPackage) \\\n"
            "\t::doctest::skip([]() noexcept { \\\n"
            "\t\tstatic_assert(::Onyx::Testing::Detail::IsPendingWorkPackage(workPackage), \\\n"
            "\t\t\t\"OX_TEST_PENDING takes a work package such as \\\"2.4\\\"\"); \\\n"
            "\t\treturn true; \\\n"
            "\t}())\n",
            "Onyx/Source/Onyx/Core/Log.cpp": "// OX_TEST_PENDING(\"5.5\") outside Tests/ is not listed\n",
        }
    )
    files = ["Onyx/Source/Onyx/Core/Log.cpp", "Tests/Support/Testing.h", "Tests/Unit/Core/LogTests.cpp"]
    expected = [
        PendingMarker("Tests/Unit/Core/LogTests.cpp", 4, "2.4", "Log: SetFile appends and reopens"),
        PendingMarker("Tests/Unit/Core/LogTests.cpp", 8, "3.1", "Log: \"quoted\" name"),
    ]
    _expect_equal(pending_markers(root, files), expected, "the listed markers")
    sandbox.git(root, "add", "--all")
    completed = sandbox.run_script(root, "pending", "--json")
    _expect_equal(completed.returncode, 0, f"pending --json exit code ({completed.stderr})")
    document = OnyxJSON.loads(completed.stdout, source="pending --json")
    _expect_equal(completed.stdout, OnyxJSON.dumps(document), "pending --json writes the canonical layout")
    _expect_equal(document, _pending_document(expected), "pending --json document")


def _case_command_line(sandbox: _Sandbox) -> None:
    root = sandbox.repository(
        {
            ".gitattributes": _GITATTRIBUTES,
            "Scripts/Acronyms.json": (REPOSITORY_ROOT / ACRONYMS_PATH).read_text(encoding="utf-8"),
            "Scripts/CMakeCompat.json": (REPOSITORY_ROOT / CMAKE_COMPAT_PATH).read_text(encoding="utf-8"),
            "docs/Readme.md": "clean\n",
            "Vendor/GLM/copying.txt": "vendored text without final newline",
        }
    )
    sandbox.git(root, "add", "--all")
    sandbox.git(root, "commit", "--quiet", "--no-verify", "-m", "Base")
    clean = sandbox.run_script(root, "files")
    _expect_equal(clean.returncode, 0, f"a clean tree ({clean.stdout}{clean.stderr})")
    sandbox.write(root, {"docs/Untracked.md": "untracked \n"})
    _expect_equal(sandbox.run_script(root, "files", "--staged").returncode, 0, "--staged ignores an untracked file")
    full = sandbox.run_script(root, "files")
    _expect_equal(full.returncode, 1, "the full run checks untracked files")
    expected_line = "docs/Untracked.md:1: [F3] trailing whitespace (CodeStyle §2)\n"
    _expect(full.stdout.startswith(expected_line), f"diagnostic: {full.stdout!r}")
    sandbox.git(root, "add", "--all")
    _expect_equal(sandbox.run_script(root, "files", "--staged").returncode, 1, "--staged checks a staged file")
    _expect_equal(sandbox.run_script(root, "files", "--changed", "--base", "main").returncode, 1, "--changed")
    _expect_equal(sandbox.run_script(root, "files", "--changed", "--base", "Missing").returncode, 2, "unknown --base")
    readme = os.fspath(root / "docs" / "Readme.md")
    _expect_equal(sandbox.run_script(root, "files", readme).returncode, 0, "a PATH narrows the selection")
    _expect_equal(sandbox.run_script(root, "files", "--base", "main").returncode, 2, "--base without --changed")
    _expect_equal(sandbox.run_script(root).returncode, 2, "no command")
    _expect_equal(sandbox.run_script(root, "downloads", "--preset", "nonexistent").returncode, 2, "an unknown preset")


def _case_downloads(sandbox: _Sandbox) -> None:
    if shutil.which("cmake") is None:
        raise _CaseFailure("cmake is not on PATH")
    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    preset = {"binaryDir": "${sourceDir}/build/${presetName}", "generator": generator, "name": "probe"}
    presets = OnyxJSON.dumps({"configurePresets": [preset], "version": 6})
    clean_root = sandbox.repository(
        {
            "CMakePresets.json": presets,
            "CMakeLists.txt": "cmake_minimum_required(VERSION 3.28)\nproject(Probe NONE)\ninclude(FetchContent)\n"
            "if(FALSE)\n\tfile(DOWNLOAD \"file:///nonexistent\" \"${CMAKE_CURRENT_BINARY_DIR}/never.txt\")\n"
            "\tFetchContent_Declare(never URL \"file:///nonexistent\")\nendif()\n",
        }
    )
    clean = sandbox.run_script(clean_root, "downloads", "--preset", "probe")
    _expect_equal(clean.returncode, 0, f"a configure without downloads ({clean.stdout}{clean.stderr})")
    _expect(not (clean_root / "build").exists(), "the preset's own build directory stays untouched")
    source = "file://${CMAKE_CURRENT_SOURCE_DIR}/Source.txt"
    dirty_root = sandbox.repository(
        {
            "CMakePresets.json": presets,
            "Source.txt": "source\n",
            "CMakeLists.txt": "cmake_minimum_required(VERSION 3.28)\nproject(Probe NONE)\ninclude(FetchContent)\n"
            f"FetchContent_Declare(dependency URL \"{source}\")\n"
            f"set(verb DOWNLOAD)\nfile(${{verb}} \"{source}\" \"${{CMAKE_CURRENT_BINARY_DIR}}/Copy.txt\")\n"
            f"include(ExternalProject)\nExternalProject_Add(external URL \"{source}\" "
            "CONFIGURE_COMMAND \"\" BUILD_COMMAND \"\" INSTALL_COMMAND \"\")\n",
        }
    )
    dirty = sandbox.run_script(dirty_root, "downloads", "--preset", "probe")
    _expect_equal(dirty.returncode, 1, f"a configure with downloads ({dirty.stdout}{dirty.stderr})")
    lines = [line for line in dirty.stdout.splitlines() if "[Downloads]" in line]
    for prefix in (
        "CMakeLists.txt:4: [Downloads] FetchContent_Declare(dependency URL",
        "CMakeLists.txt:6: [Downloads] file(DOWNLOAD",
        "CMakeLists.txt:8: [Downloads] ExternalProject_Add(external URL",
    ):
        _expect(any(line.startswith(prefix) for line in lines), f"no '{prefix}' in {lines}")


def _case_trace_parser() -> None:
    lines = [
        '{"version":{"major":1,"minor":2}}',
        '{"args":["dep","URL","x"],"cmd":"fetchcontent_makeavailable","file":"/r/CMakeLists.txt","frame":1,"line":3}',
        '{"args":["MAKE_DIRECTORY","/d"],"cmd":"file","file":"/r/CMakeLists.txt","frame":1,"line":4}',
        '{"args":["DOWNLOAD","u","f"],"cmd":"File","file":"/r/CMakeLists.txt","frame":1,"line":5}',
        '{"args":["x"],"cmd":"ExternalProject_Add_Step","file":"/r/CMakeLists.txt","frame":1,"line":6}',
        "not json",
    ]
    found = [(item.command, item.line) for item in parse_trace(lines)]
    expected = [("fetchcontent_makeavailable", 3), ("File", 5), ("ExternalProject_Add_Step", 6)]
    _expect_equal(found, expected, "parsed downloads")


def _case_data_files() -> None:
    for relative in (CMAKE_COMPAT_PATH, ACRONYMS_PATH, STANDARD_HEADERS_PATH):
        path = REPOSITORY_ROOT / relative
        data = path.read_bytes()
        canonical = OnyxJSON.dumps(OnyxJSON.loads(data, source=os.fspath(path))).encode("utf-8")
        _expect_equal(canonical, data, f"{relative} layout")
    compat = load_cmake_compat(REPOSITORY_ROOT / CMAKE_COMPAT_PATH)
    _expect_equal(compat.variables.lookup("CMAKE_LINKER_TYPE"), ("CMAKE_LINKER_TYPE", "3.29"), "CMAKE_LINKER_TYPE")
    template = compat.variables.lookup("CMAKE_CXX_COMPILER_LINKER")
    _expect_equal(template, ("CMAKE_<LANG>_COMPILER_LINKER", "3.29"), "a <LANG> template")
    _expect(compat.variables.lookup("CMAKE_CXX_STANDARD") is None, "CMAKE_CXX_STANDARD is older than 3.28")
    _expect(all(_version(version) > compat.maximum for version in compat.policies.values()), "every policy is newer")
    numbers = sorted(int(name.removeprefix("CMP")) for name in compat.policies)
    # CMake 3.28's policy manual ends at CMP0155; the release notes add CMP0156 to CMP0226 up to CMake 4.5.
    _expect_equal((numbers[0], numbers, compat.first_newer_policy), (156, list(range(156, numbers[-1] + 1)), 156),
                  "Policies lists CMP0156 to its newest policy without a gap")
    _expect_equal(compat.policies.get("CMP0226"), "4.5", "CMP0226, the policy CMake 4.5 added")
    for policies, fragment in (({"next": "4.5", "CMP0156": "3.29"}, "no CMP<NNNN> policy name"),
                               ({"CMP0156": "3.29", "CMP0158": "3.30"}, "skips CMP0157")):
        document = OnyxJSON.read_file(REPOSITORY_ROOT / CMAKE_COMPAT_PATH)
        assert isinstance(document, dict)
        document["Policies"] = policies
        sandbox_file = Path(tempfile.mkdtemp(prefix="CMakeCompat-", dir=OnyxGit.scratch_parent())) / "Compat.json"
        try:
            OnyxJSON.write_file(sandbox_file, document)
            try:
                load_cmake_compat(sandbox_file)
            except DataError as error:
                _expect(fragment in str(error), f"the refusal names the problem: {error}")
            else:
                raise _CaseFailure(f"Policies {policies} was accepted")
        finally:
            OnyxGit.remove_tree(sandbox_file.parent)
    _expect(load_acronyms(REPOSITORY_ROOT / ACRONYMS_PATH) >= {"GPU", "JSON", "UUID", "IO"}, "the acronyms")
    headers = Vendor.load_standard_headers(REPOSITORY_ROOT / STANDARD_HEADERS_PATH)
    names = ["version", "string.h", "cstdbool"]
    _expect_equal([headers.get(name) for name in names], names, "the standard headers")


def _case_include_options() -> None:
    gnu = [
        "/usr/bin/ccache", "/usr/bin/c++", "-I", "a", "-Ib", "-isystem", "c", "-isystemd", "-iquote", "e", "-iquotef",
        "-idirafter", "g", "-idirafterh", "-isystem-after", "i", "-cxx-isystem", "j", "--include-directory", "k",
        "--include-directory=l", "--include-directory-after=m", "-I-", "-I=n", "-I$SYSROOT/o", "-include", "p.h",
        "/Iq", "-imsvc", "r", "/external:Is", "-o", "x.o", "-c", "x.cpp",
    ]
    _expect_equal(include_directories(gnu), list("abcdefghijklm"), "the include directories of a GCC command")
    msvc = [
        "C:\\VS\\bin\\Hostx64\\x64\\cl.exe", "/nologo", "/I", "a", "/Ib", "-I", "c", "-Id", "/external:I", "e",
        "/external:If", "-external:I", "g", "-external:Ih", "/external:W0", "-imsvc", "i", "/imsvcj", "-isystem", "x",
        "-iquote", "y", "/Fo:x.obj", "/c", "x.cpp",
    ]
    _expect_equal(include_directories(msvc), list("abcdefghij"), "the include directories of a cl command")
    clang_cl = ["sccache", "C:/LLVM/bin/CLANG-CL.EXE", "/Ia", "-external:I", "b"]
    _expect_equal(include_directories(clang_cl), ["a", "b"], "a clang-cl command behind sccache")
    _expect(not is_msvc_driver(["/usr/bin/clang++", "/Ia"]), "clang++ takes no '/' options")
    _expect(is_msvc_driver(["clang-cl-18", "/Ia"]), "a versioned clang-cl is a cl driver")
    windows = split_command(
        '"C:\\Program Files\\LLVM\\bin\\clang-cl.exe" /I"C:\\a b" -I C:\\x\\ /DX=\\"q\\" "a""b" d\\\\"e f" ""',
        windows=True,
    )
    expected = ["C:\\Program Files\\LLVM\\bin\\clang-cl.exe", "/IC:\\a b", "-I", "C:\\x\\", '/DX="q"', 'a"b',
                "d\\e f", ""]
    _expect_equal(windows, expected, "a command split by the Windows rules")
    posix = split_command("c++ -I'/a b' -DX=\"y z\" -I/c\\ d", windows=False)
    _expect_equal(posix, ["c++", "-I/a b", "-DX=y z", "-I/c d"], "a command split by the POSIX rules")
    try:
        split_command("c++ -I'/a", windows=False)
    except CompileDatabaseError as error:
        _expect("cannot split the command" in str(error), f"the unterminated quote's error: {error}")
    else:
        raise _CaseFailure("an unterminated quote of a POSIX command splits")


def _quoted_command(arguments: Sequence[str]) -> str:
    """A compile database "command" for arguments, quoted by the rules this host splits it with."""
    return subprocess.list2cmdline(arguments) if os.name == "nt" else shlex.join(arguments)


def _case_include_directories(sandbox: _Sandbox) -> None:
    root = sandbox.repository(
        {
            STANDARD_HEADERS_PATH.as_posix(): (REPOSITORY_ROOT / STANDARD_HEADERS_PATH).read_bytes(),
            "Include/Onyx/Core.h": "#pragma once\n",
            "Source/Main.cpp": "int main()\n{\n}\n",
            "Vendor/Glm/VERSION.txt": "Name: GLM\n",
            "Vendor/Glm/glm/glm.hpp": "#pragma once\n",
            "build/probe/Generated/Config.h": "#pragma once\n",
            "build/probe/Includes.rsp": "-I../../Include -isystem ../../Vendor/Glm\n",
        }
    )
    build = root / "build" / "probe"
    # A directory beside the work tree whose entries would fail the check: include-directories must never list it,
    # whether a command names it, a symbolic link of the work tree leads to it or a response file lies in it.
    outside = sandbox.scratch / f"Outside{sandbox.counter:02d}"
    sandbox.write(outside, {"VERSION": "outside\n", "string/README": "outside\n", "Outside.rsp": "-Ioutside\n"})
    links = True
    try:
        os.symlink(outside, root / "Linked", target_is_directory=True)
        os.symlink(Path("Vendor") / "Glm", root / "Alias", target_is_directory=True)
    except OSError:
        links = False  # Windows without the privilege to create symbolic links: those paths stay absent
    main = os.fspath(root / "Source" / "Main.cpp")
    glm = os.fspath(root / "Vendor" / "Glm")
    include = os.fspath(root / "Include")
    database: list[OnyxJSON.JSONValue] = [
        {
            "arguments": [
                "/usr/bin/c++", "-I", include, "-isystem", glm, "-I../../Vendor/Glm/glm", "-isystem", "/usr/include",
                "-I", os.fspath(outside), f"-I{root / 'Linked'}", f"-I{root / 'Alias'}", f"-I{root / 'Missing'}",
                "-IGenerated", "-c", main,
            ],
            "directory": os.fspath(build),
            "file": main,
            "output": "Main.o",
        },
        {
            "command": _quoted_command(["c++", f"-I{include}", "-isystem", glm, "-o", "Main2.o", "-c", main]),
            "directory": os.fspath(build),
            "file": main,
        },
        {
            "arguments": ["cl.exe", "/I", include, f"/external:I{glm}", "-external:I", os.fspath(outside), "/c", main],
            "directory": os.fspath(build),
            "file": main,
        },
        {"arguments": ["c++", "@Includes.rsp", "-c", main], "directory": os.fspath(build), "file": main},
    ]
    OnyxJSON.write_file(build / COMPILE_DATABASE_NAME, database)

    passed = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
    _expect_equal(passed.returncode, 0, f"a VERSION.txt passes ({passed.stdout}{passed.stderr})")
    summary = "no entry of the 4 include directories of 4 compile commands takes a standard header's name"
    _expect(summary in passed.stdout, f"the summary of the passing run: {passed.stdout!r}")

    # The same check in this process, with every file-system call recorded: nothing outside the work tree is touched.
    headers = Vendor.load_standard_headers(root / STANDARD_HEADERS_PATH)
    trees = IncludeTrees(root, build)
    commands = load_compile_database(build / COMPILE_DATABASE_NAME, windows=os.name == "nt")
    report, touched = _recorded(lambda: check_include_directories(commands, trees, headers))
    _expect_equal(report.checked, ["Include", "Vendor/Glm", "Vendor/Glm/glm", "build/probe/Generated"], "checked")
    _expect_equal((report.outside, report.absent), (2, 2 if links else 3), "outside and absent include directories")
    strays = [path for path in touched if not Path(os.path.abspath(path)).is_relative_to(root)]
    _expect(not strays, f"paths touched outside the work tree: {strays}")
    _expect(any(path.endswith("Linked") for path in touched) or not links, "the link itself is read, inside")

    # Windows directory junctions, simulated on any host: os.lstat reports each as a directory whose reparse tag is a
    # name surrogate (Python sets S_IFLNK for symbolic links only), and os.readlink names its target. locate follows a
    # junction like a symbolic link: into the trees, and never into a directory outside them.
    junctions = {os.fspath(root / "Junction"): glm, os.fspath(root / "OutJunction"): os.fspath(outside)}
    located = _with_junctions(junctions, lambda: trees.locate(os.fspath(root / "Junction" / "glm")))
    _expect(located is not None and located[0] == root / "Vendor" / "Glm" / "glm" and stat.S_ISDIR(located[1]),
            f"a junction inside the trees is followed: {located}")
    located, touched = _with_junctions(
        junctions, lambda: _recorded(lambda: trees.locate(os.fspath(root / "OutJunction" / "string")))
    )
    _expect_equal(located, None, "a junction to a directory outside the trees")
    _expect(not [path for path in touched if outside.name in path], f"the junction's target is touched: {touched}")
    _expect_equal([is_link(mode, tag) for mode, tag in (
        (stat.S_IFDIR | 0o755, 0), (stat.S_IFLNK | 0o777, 0), (stat.S_IFDIR | 0o755, _IO_REPARSE_TAG_MOUNT_POINT),
        (stat.S_IFREG | 0o644, _IO_REPARSE_TAG_SYMLINK), (stat.S_IFREG | 0o644, 0x80000013))],
        [False, True, True, True, False], "links: symbolic links and name surrogates, not other reparse points")
    targets = {
        "\\\\?\\C:\\Repo\\Vendor": "C:\\Repo\\Vendor",
        "\\\\?\\UNC\\server\\share\\Repo": "\\\\server\\share\\Repo",
        "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\Repo": (
            "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\Repo"),
        "..\\Vendor": "..\\Vendor",
    }
    _expect_equal({target: link_target(target, windows=True) for target in targets}, targets,
                  "a Windows link target in the trees' spelling")
    _expect_equal(link_target("\\\\?\\C:\\Repo", windows=False), "\\\\?\\C:\\Repo",
                  "a POSIX name keeps its backslashes")

    sandbox.write(root, {"Vendor/Glm/VERSION": "Name: GLM\n",
                         "build/probe/Generated/String/Config.h": "#pragma once\n"})
    failed = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
    _expect_equal(failed.returncode, 1, f"a VERSION fails ({failed.stdout}{failed.stderr})")
    for fragment in (
        "Vendor/Glm/VERSION: [IncludeDirectories] its name is the standard header <version> when letter case is "
        "ignored, so on the case-insensitive file systems of macOS and Windows a compiler can find it before its own "
        "<version>: Vendor/Glm is an include directory of 4 compile commands (the first compiles Source/Main.cpp)",
        "build/probe/Generated/String: [IncludeDirectories] its name is the standard header <string>",
        "CheckFiles: include-directories: 2 entries in 2 of 4 include directories take a standard header's name",
    ):
        _expect(fragment in failed.stdout, f"no {fragment!r} in {failed.stdout!r}")
    _expect(outside.name not in failed.stdout, f"the directory outside is reported: {failed.stdout!r}")

    # A response file outside the trees is refused before it is opened.
    stray_arguments = ["c++", f"@{outside / 'Outside.rsp'}", "-c", main]
    stray_commands = [DatabaseCommand(os.fspath(build), tuple(stray_arguments), main)]
    error, touched = _recorded(
        lambda: _expect_raises(lambda: check_include_directories(stray_commands, trees, headers))
    )
    _expect("is not a file inside the work tree or the build tree" in error, f"the response file's error: {error}")
    _expect(not [path for path in touched if outside.name in path], f"the outside response file is touched: {touched}")
    OnyxJSON.write_file(
        build / COMPILE_DATABASE_NAME, [{"arguments": stray_arguments, "directory": os.fspath(build), "file": main}]
    )
    refused = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
    _expect_equal(refused.returncode, 1, f"a response file outside ({refused.stdout}{refused.stderr})")

    # Only directories outside the trees: the database describes another tree, and the check fails.
    elsewhere = [{"arguments": ["c++", "-I/usr/include", "-I", os.fspath(outside), "-c", main],
                  "directory": os.fspath(build), "file": main}]
    OnyxJSON.write_file(build / COMPILE_DATABASE_NAME, elsewhere)
    unrelated = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
    _expect_equal(unrelated.returncode, 1, f"no include directory inside the trees ({unrelated.stdout})")
    _expect("does not describe a build of this work tree" in unrelated.stdout, f"the reason: {unrelated.stdout!r}")

    malformed: list[tuple[bytes, str]] = [
        (b'{"directory": "/"}\n', "a compile database is an array, not an object"),
        (OnyxJSON.dumps([{"directory": os.fspath(build), "file": main}]).encode(), "needs 'arguments' or 'command'"),
        (OnyxJSON.dumps([{"arguments": ["c++"], "directory": "build", "file": main}]).encode(), "absolute path"),
        (OnyxJSON.dumps([{"arguments": [], "directory": os.fspath(build), "file": main}]).encode(), "non-empty"),
    ]
    if os.name != "nt":
        malformed.append(
            (OnyxJSON.dumps([{"command": "c++ '-I", "directory": os.fspath(build), "file": main}]).encode(),
             "cannot split the command")
        )
    for data, fragment in malformed:
        (build / COMPILE_DATABASE_NAME).write_bytes(data)
        result = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
        _expect_equal(result.returncode, 1, f"the exit code for {data!r}")
        _expect(fragment in result.stderr, f"no {fragment!r} in {result.stderr!r}")
    (build / COMPILE_DATABASE_NAME).unlink()
    missing = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(build))
    _expect_equal(missing.returncode, 1, "a build tree without compile_commands.json")
    _expect("cannot read the file" in missing.stderr, f"the missing database's error: {missing.stderr!r}")
    absent = sandbox.run_script(root, "include-directories", "--build-dir", os.fspath(root / "Absent"))
    _expect_equal(absent.returncode, 2, "a --build-dir that is not a directory")
    _expect_equal(sandbox.run_script(root, "include-directories").returncode, 2, "no --build-dir")


def _expect_raises(action: Callable[[], object]) -> str:
    """The message of the CompileDatabaseError that action raises."""
    try:
        action()
    except CompileDatabaseError as error:
        return str(error)
    raise _CaseFailure("no CompileDatabaseError")


_IO_REPARSE_TAG_MOUNT_POINT: Final = 0xA0000003
"""The reparse tag of a Windows directory junction (winnt.h)."""
_IO_REPARSE_TAG_SYMLINK: Final = 0xA000000C
"""The reparse tag of a Windows symbolic link (winnt.h)."""


@dataclasses.dataclass(frozen=True)
class _JunctionStatus:
    """The os.lstat result that Windows gives a directory junction: a directory with a name-surrogate reparse tag."""

    st_mode: int = stat.S_IFDIR | 0o755
    st_reparse_tag: int = _IO_REPARSE_TAG_MOUNT_POINT


def _with_junctions(targets: Mapping[str, str], action: Callable[[], Any]) -> Any:
    """action's result while os.lstat and os.readlink report a Windows directory junction at each path of targets,
    whose os.readlink answer is the path's value; every other path reaches the real functions."""
    original_lstat, original_readlink = os.lstat, os.readlink

    def junction(path: Any) -> str | None:
        return os.fspath(path) if isinstance(path, (str, os.PathLike)) and os.fspath(path) in targets else None

    def lstat(path: Any, *arguments: Any, **keywords: Any) -> Any:
        return _JunctionStatus() if junction(path) else original_lstat(path, *arguments, **keywords)

    def readlink(path: Any, *arguments: Any, **keywords: Any) -> Any:
        name = junction(path)
        return targets[name] if name else original_readlink(path, *arguments, **keywords)

    os.lstat, os.readlink = lstat, readlink
    try:
        return action()
    finally:
        os.lstat, os.readlink = original_lstat, original_readlink


def _recorded(action: Callable[[], Any]) -> tuple[Any, list[str]]:
    """action's result and every path that it passed to os.lstat, os.stat, os.readlink, os.scandir or open."""
    touched: list[str] = []
    originals = (os.lstat, os.stat, os.readlink, os.scandir, builtins.open)

    def recording(function: Callable[..., Any]) -> Callable[..., Any]:
        def call(path: Any, *arguments: Any, **keywords: Any) -> Any:
            touched.append(os.fsdecode(path) if isinstance(path, (str, bytes, os.PathLike)) else repr(path))
            return function(path, *arguments, **keywords)

        return call

    os.lstat, os.stat, os.readlink, os.scandir, builtins.open = (recording(function) for function in originals)
    try:
        return action(), touched
    finally:
        os.lstat, os.stat, os.readlink, os.scandir, builtins.open = originals


def _case_words(acronyms: frozenset[str]) -> None:
    samples = {
        "GpuError": ["Gpu"], "GPUError": [], "IoError": ["Io"], "IOError": [], "Uuid": ["Uuid"], "UUIDSeed": [],
        "jsonText": [], "parse_json": [], "MAX_JSON_BYTES": [], "Sha256": ["Sha"], "SHA256": [], "FNV1a64": [],
        "UIText": [], "UiText": ["Ui"], "OnyxJSON.py": [], "MacOS": [], "Identifier": [], "Uint32": [],
        "ImGui": [], "ImGuiRenderer.h": [], "OnImGuiRender": [], "SetupImGuiStyle": [], "m_ImGuiReady": [],
        "ImGuizmoGrid": [], "ImGuiJsonDump": ["Json"], "NlohmannJson": [], "NlohmannJsonUuid": ["Uuid"],
        "ImguiGui": ["Gui"], "LuaGpuState": ["Gpu"],
    }
    for name, expected in samples.items():
        _expect_equal(miscased_words(name, acronyms), expected, name)


def _case_line_width(acronyms: frozenset[str], compat: CMakeCompat) -> None:
    samples = {
        "": 0,
        "x" * 120: 120,
        "\t": 4,
        "\t\t": 8,
        "\tx": 5,
        "x\tx": 5,
        "xxx\tx": 5,
        "xxxx\tx": 9,
        "\u00e9": 1,  # e with acute: two bytes, one column
        "\u754c": 2,  # a wide CJK character
        "\uff26": 2,  # a full-width F
        "e\u0301": 1,  # e and a combining acute accent (Mn)
        "\u20dd": 0,  # a combining enclosing circle (Me)
    }
    for line, expected in samples.items():
        _expect_equal(line_width(line), expected, f"the width of {line!r}")
    data = ("\t// " + "x" * 114 + "\n").encode("utf-8")
    check = _FileCheck(CheckContext(REPOSITORY_ROOT, acronyms, compat), "Onyx/Source/Onyx/Core/Width.h", data, {})
    check.check_line_width()
    message = "the line is 121 columns wide, more than 120 (a tab advances to the next multiple of 4; CodeStyle §2)"
    _expect_equal([(item.line, item.rule, item.message) for item in check.violations], [(1, "F19", message)], "F19")


def _run_self_test() -> int:
    try:
        acronyms = load_acronyms(REPOSITORY_ROOT / ACRONYMS_PATH)
        compat = load_cmake_compat(REPOSITORY_ROOT / CMAKE_COMPAT_PATH)
    except DataError as error:
        print(f"FAIL the committed data files load: {error}")
        print("CheckFiles self-test: 0 cases run")
        return 1
    scratch = Path(tempfile.mkdtemp(prefix="CheckFilesSelfTest-", dir=OnyxGit.scratch_parent()))
    sandbox = _Sandbox(scratch)
    cases = _cases(acronyms, compat, sandbox)
    cases.extend(
        [
            (
                "F13: 'pending' lists every marker with its work package and case, --json canonically",
                lambda: _case_pending_listing(sandbox),
            ),
            ("F14: word splitting and the acronym casing rule", lambda: _case_words(acronyms)),
            (
                "F19: line_width counts a tab to the next multiple of 4, a wide character as 2 and a combining mark "
                "as 0, and the diagnostic names the width",
                lambda: _case_line_width(acronyms, compat),
            ),
            (
                "the committed Scripts/CMakeCompat.json, Scripts/Acronyms.json and Scripts/StandardHeaders.json are "
                "canonical and load",
                _case_data_files,
            ),
            (
                "include-directories: the include options of GCC, Clang, cl and clang-cl, joined and separate; "
                "commands split by the POSIX and the Windows rules",
                _case_include_options,
            ),
            (
                "include-directories: a VERSION directly in an include directory fails and VERSION.txt passes; "
                "directories outside the trees, links (Windows junctions included) out of them and response files "
                "outside them are never touched",
                lambda: _case_include_directories(sandbox),
            ),
            (
                "downloads: the json-v1 trace parser finds FetchContent_*, ExternalProject_Add* and file(DOWNLOAD)",
                _case_trace_parser,
            ),
            (
                "downloads: a configure without download commands passes and one with FetchContent, file(DOWNLOAD) "
                "and ExternalProject_Add fails, in a scratch build directory",
                lambda: _case_downloads(sandbox),
            ),
            (
                "command line: exit codes, diagnostic format, files --staged, --changed, PATH",
                lambda: _case_command_line(sandbox),
            ),
        ]
    )
    failures = 0
    try:
        # Every git process of the self-test, also those the checks start (git check-attr), reads no user or system
        # configuration.
        with OnyxGit.applied_environment(sandbox.environment):
            for name, case in cases:
                try:
                    case()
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
    print(f"CheckFiles self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
