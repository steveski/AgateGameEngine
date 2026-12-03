#!/usr/bin/env python3
"""CheckLayering.py: the layering lint of the Onyx C and C++ sources (docs/Architecture.md §4, docs/Design/Testing.md
§9.4).

Every rule is data in Scripts/LayeringRules.json (Type LayeringRules). The lint reads each Onyx C and C++ file
(.c .cc .cpp .cxx .h .hh .hpp .hxx .inl .ipp .m .mm) under a component root of the rules (Onyx/, OnyxEditor/,
OnyxPlayer/, OnyxShaderTools/, OnyxTools/, Tools/OnyxCooker/, Tools/OnyxShaderCompiler/, Tests/) textually, after
stripping comments and the contents of string and character literals (raw strings, digit separators and line
splices included); Vendor/ (the third-party trees and the Onyx glue in Vendor/Integration/, which defines third-party
symbols) is out of scope. A C or C++ file outside Vendor/ that no component covers is itself a violation (L3).

Rules (the component of a file is the component whose root holds it; a module is a directory of ModuleRoot,
Onyx/Source/Onyx/<Module>/, or a file a module lists under Files, such as Onyx/Source/oxpch.h for Core):
  L1   A quoted include must start with a component's include prefix (oxpch.h, Onyx/, OnyxEditor/, OnyxTools/,
       OnyxShaderTools/, OnyxPlayer/, OnyxCooker/, OnyxShaderCompiler/; in Tests/ also the test roots Support/,
       Unit/, ...) or name a generated include (GeneratedIncludes, such as BuildInfo.inc); an Onyx header is never
       included with angle brackets (CodeStyle §3).
  L2   An include from one module of Onyx/ into another must follow the Arch §4 table (MayInclude; Core is allowed
       everywhere), and every Onyx file and Onyx include lies in a module of that table.
  L3   A component includes only itself and its MayInclude components (Tests anything; nothing outside Tests/
       includes test code), and a source file of a component other than Onyx and Tests includes only the third-party
       libraries its ThirdParty lists (OnyxPlayer never ImGui or asio, Arch D2).
  L4   An ExclusiveThirdParty library (EnTT, sol2) is included only by its listed file (Onyx/Scene/EnTT.h,
       Onyx/Script/Internal/ScriptSol.h, Arch D99), tests included; L4Exempt lists the one exception,
       Tests/Vendor/VendorSmoke.cpp.
  L5   An #if, #ifdef, #ifndef, #elif, #elifdef or #elifndef that names a platform macro (PlatformConditionals.Macros)
       appears only in PlatformConditionals.AllowedIn (Platform/, RHI/VulkanLoader*, the editor's
       Automation/Transport/ and Tests/, Arch D88); compiler macros such as _MSC_VER are not platform macros.
  L6   A public header (one outside the PrivateHeaders directories) includes only the third-party libraries of its
       component's HeaderThirdParty plus, in Onyx, its module's PublicThirdParty entry for that header (glm
       anywhere, nlohmann in Core/JSON.h, spdlog and fmt in Core/Log.h, EnTT in Scene/EnTT.h, NVRHI in RHI and
       Renderer; ImGui and ImGuizmo in OnyxEditor headers).
  L7   A private header, <Owner>/Internal/** of a PrivateHeaders entry (Arch D28), is included only from its owner
       directory and the owner's unit tests (Tests/Unit/<Module>/ for an engine module).
  L8   ForbiddenCalls: a listed name followed by "(" or "<" outside AllowedIn (NVRHI calls that can throw outside
       O/RHI/, RHI.md §5.2 and Arch D34; sol2 binding calls outside Script/Internal/ScriptAPIBuilder, Scripting.md
       §12).
  L9   ForbiddenTokens: each Pattern (a Python regular expression over the stripped text) outside AllowedIn, in the
       files AppliesTo selects (every file when absent): the Arch §1 banned C++20 features (all of <format>:
       std::format, std::formatter, std::format_error, ...), std::filesystem outside its paths, vulkan.hpp and vk::
       outside O/RHI/ and Tests/ (Arch D34), setlocale, random APIs outside Platform/SecureRandom*, the identifiers
       near and far, and every Win32 A/W function-like macro name followed by "(" (Arch D62).
  L10  A source file or private header of a module includes only the third-party libraries of the module's
       ThirdParty plus the Onyx component's ThirdParty (glm), Arch §4's third-party column; a library that the
       module's ThirdPartyFiles restricts only in the files its globs match (Platform's vulkan: the GLFW window
       translation unit, Platform/Window*.cpp, Platform/Glfw*.cpp and Platform/Internal/Window/**).
Angle includes that match no ThirdParty prefix are standard or system headers and are not checked. Diagnostics read
"path:line: [Lx] message (citation)", for example
"Onyx/Source/Onyx/Scene/Scene.cpp:4: [L2] Scene includes Onyx/Renderer/RenderScene.h; allowed: Core, Asset, Platform
(Arch §4)".

The candidate files come from git (the tracked files and the untracked ones that .gitignore does not exclude) and are
read from the working tree; symbolic links are skipped.

Options:
  --staged         Check only the files that 'git diff --cached --name-only --diff-filter=ACMR HEAD' lists (every
                   staged file while HEAD does not exist yet), as they are in the working tree.
  --changed        Check only the files changed since the merge base of --base and HEAD (modified, added and renamed
                   files and the untracked files that .gitignore does not exclude), as they are in the working tree.
  --base REF       The base revision of --changed (default: main).
  --root DIR       Check the git work tree whose top level is DIR instead of the one that holds this script; its own
                   Scripts/LayeringRules.json supplies the rules.
  PATH ...         Narrow the selection to these files and directories (relative to the current directory, inside the
                   work tree); a named file that is not an Onyx C or C++ file is reported on stderr and skipped.
  --self-test      Run the offline self-test against the committed Scripts/LayeringRules.json: every rule's seeded
                   violations and allowed forms in temporary trees and git repositories under $TMPDIR when that names
                   a directory inside this repository (CTest sets TestOutput/Tmp), else under build/Tmp/; it removes
                   them afterwards.

Usage:
    python3 Scripts/CheckLayering.py [--staged | --changed [--base REF]] [--root DIR] [PATH ...]
    python3 Scripts/CheckLayering.py --self-test

Exit codes:
    0  no violation (or the self-test passed)
    1  a violation, an invalid Scripts/LayeringRules.json, an unreadable file, or a failed self-test case
    2  usage error: bad arguments, a --base revision that does not exist or shares no history with HEAD, a PATH that
       does not exist or lies outside the work tree, a --root that is not the top level of a git work tree
    4  environment: git is missing, or this script does not lie in a git work tree

API (CheckFiles.py reuses the lexer and the file listing): lex_c_source (LexedSource, Include, Comment, Directive),
glob_to_regex, PathPatterns, repository_files, select_files, SelectionError, load_rules, Rules, check_files,
Violation. Scripts import it as a sibling module: 'import CheckLayering' from Scripts/.
"""

import argparse
import bisect
import dataclasses
import os
import re
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterable, Mapping, Sequence
from pathlib import Path, PurePosixPath
from typing import Final

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/CheckLayering.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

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

RULES_PATH: Final = PurePosixPath("Scripts/LayeringRules.json")
RULES_TYPE: Final = "LayeringRules"
RULES_FORMAT_VERSION: Final = 1
DEFAULT_BASE: Final = "main"

C_FAMILY_SUFFIXES: Final = frozenset(
    {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".m", ".mm"}
)
HEADER_SUFFIXES: Final = frozenset({".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp"})
WILDCARD: Final = "*"

CONDITIONAL_DIRECTIVES: Final = frozenset({"if", "ifdef", "ifndef", "elif", "elifdef", "elifndef"})

_IDENTIFIER: Final = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_RAW_STRING_PREFIXES: Final = frozenset({"R", "LR", "uR", "UR", "u8R"})
_INCLUDE_DIRECTIVE: Final = re.compile(r"#[ \t]*(?:include_next|include|import)\b[ \t]*")
_DIRECTIVE_NAME: Final = re.compile(r"[ \t]*#[ \t]*([A-Za-z_]*)")
_RAW_DELIMITER_FORBIDDEN: Final = frozenset(" ()\\\t\v\f\r\n\"")
_MODULE_NAME_TEMPLATE: Final = "{Name}"


# ----------------------------------------------------------------------------------------------------------------------
# Lexing C, C++ and GLSL


@dataclasses.dataclass(frozen=True)
class Include:
    """One #include, #include_next or #import with a quoted or angle-bracket header name."""

    line: int
    delimiter: str  # '"' or '<'
    path: str


@dataclasses.dataclass(frozen=True)
class Comment:
    """One // or /* */ comment: the line it starts on and its text, delimiters included."""

    line: int
    text: str


@dataclasses.dataclass(frozen=True)
class Directive:
    """One preprocessor directive read from LexedSource.code: its first line, its name ("if", "include", ...) and the
    rest of its logical line, with line splices removed."""

    line: int
    name: str
    text: str


@dataclasses.dataclass(frozen=True)
class LexedSource:
    """A C, C++ or GLSL text split into what the lints read.

    code is the text with every comment and the contents of every string and character literal replaced by spaces
    (the quotes and the header names of #include directives stay); code_with_literals blanks only the comments. Both
    keep every newline, so offsets and line numbers are those of the original text.
    """

    text: str
    code: str
    code_with_literals: str
    comments: tuple[Comment, ...]
    includes: tuple[Include, ...]
    line_starts: tuple[int, ...]

    def line_of(self, offset: int) -> int:
        """The 1-based line of a character offset."""
        return bisect.bisect_right(self.line_starts, offset)

    def directives(self) -> list[Directive]:
        """Every preprocessor directive of code, with continued lines joined."""
        result: list[Directive] = []
        lines = self.code.split("\n")
        index = 0
        while index < len(lines):
            match = _DIRECTIVE_NAME.match(lines[index])
            if match is None or not lines[index].lstrip().startswith("#"):
                index += 1
                continue
            first = index
            parts = [lines[index][match.end():]]
            while parts[-1].rstrip().endswith("\\") and index + 1 < len(lines):
                parts[-1] = parts[-1].rstrip()[:-1]
                index += 1
                parts.append(lines[index])
            result.append(Directive(first + 1, match.group(1), " ".join(part.strip() for part in parts)))
            index += 1
        return result


def _blank(characters: list[str], start: int, end: int) -> None:
    for index in range(start, end):
        if characters[index] != "\n":
            characters[index] = " "


def _line_comment_end(text: str, start: int) -> int:
    """The offset of the newline that ends the // comment at start; a backslash before a newline continues it."""
    position = start
    while True:
        newline = text.find("\n", position)
        if newline < 0:
            return len(text)
        before = newline - 1
        if before > start and text[before] == "\r":
            before -= 1
        if before > start + 1 and text[before] == "\\":
            position = newline + 1
            continue
        return newline


def _quoted_literal_end(text: str, start: int) -> int:
    """The offset after the string or character literal that opens at start; an unterminated literal ends at its
    line's end."""
    quote = text[start]
    position = start + 1
    length = len(text)
    while position < length:
        character = text[position]
        if character == "\\":
            position += 2
            continue
        if character == quote:
            return position + 1
        if character == "\n":
            return position
        position += 1
    return length


def _raw_string_bounds(text: str, quote: int) -> tuple[int, int, int] | None:
    """For a raw string whose opening quote is at quote: (end of the literal, start and end of its contents), or None
    when no valid delimiter follows."""
    open_parenthesis = text.find("(", quote + 1, quote + 18)
    if open_parenthesis < 0:
        return None
    delimiter = text[quote + 1:open_parenthesis]
    if any(character in _RAW_DELIMITER_FORBIDDEN for character in delimiter):
        return None
    terminator = ")" + delimiter + '"'
    close = text.find(terminator, open_parenthesis + 1)
    if close < 0:
        return len(text), open_parenthesis + 1, len(text)
    return close + len(terminator), open_parenthesis + 1, close


def _pp_number_end(text: str, start: int) -> int:
    """The offset after the preprocessing number at start, digit separators (1'000) and exponent signs included."""
    position = start + 1
    length = len(text)
    while position < length:
        character = text[position]
        if character.isalnum() or character in "_.":
            position += 1
        elif character == "'" and position + 1 < length and (text[position + 1].isalnum() or text[position + 1] == "_"):
            position += 2
        elif character in "+-" and text[position - 1] in "eEpP":
            position += 1
        else:
            break
    return position


def lex_c_source(text: str) -> LexedSource:
    """Splits a C, C++ or GLSL text into code without comments and literal contents, comments and includes."""
    length = len(text)
    code = list(text)
    code_with_literals = list(text)
    comments: list[Comment] = []
    includes: list[Include] = []
    index = 0
    line = 1
    at_line_start = True
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            at_line_start = True
            index += 1
            continue
        if character in " \t\r\f\v":
            index += 1
            continue
        if character == "\\" and text.startswith("\n", index + 1):
            line += 1
            index += 2
            continue
        if character == "\\" and text.startswith("\r\n", index + 1):
            line += 1
            index += 3
            continue
        if text.startswith("//", index) or text.startswith("/*", index):
            if text[index + 1] == "/":
                end = _line_comment_end(text, index)
            else:
                close = text.find("*/", index + 2)
                end = length if close < 0 else close + 2
            comments.append(Comment(line, text[index:end]))
            _blank(code, index, end)
            _blank(code_with_literals, index, end)
            line += text.count("\n", index, end)
            index = end
            continue
        if character == "#" and at_line_start:
            at_line_start = False
            match = _INCLUDE_DIRECTIVE.match(text, index)
            if match is not None and match.end() < length and text[match.end()] in "\"<":
                start = match.end()
                closing = '"' if text[start] == '"' else ">"
                line_end = text.find("\n", start)
                close = text.find(closing, start + 1, length if line_end < 0 else line_end)
                if close >= 0:
                    includes.append(Include(line, text[start], text[start + 1:close]))
                    index = close + 1
                    continue
            index += 1
            continue
        at_line_start = False
        if character in "\"'":
            end = _quoted_literal_end(text, index)
            terminated = end - 1 > index and text[end - 1] == character
            _blank(code, index + 1, end - 1 if terminated else end)
            line += text.count("\n", index, end)
            index = end
            continue
        if character.isalpha() or character == "_":
            end = index + 1
            while end < length and (text[end].isalnum() or text[end] == "_"):
                end += 1
            if end < length and text[end] == '"' and text[index:end] in _RAW_STRING_PREFIXES:
                bounds = _raw_string_bounds(text, end)
                if bounds is not None:
                    literal_end, content_start, content_end = bounds
                    _blank(code, content_start, content_end)
                    line += text.count("\n", index, literal_end)
                    index = literal_end
                    continue
            index = end
            continue
        if character.isdigit() or (character == "." and index + 1 < length and text[index + 1].isdigit()):
            index = _pp_number_end(text, index)
            continue
        index += 1
    line_starts = [0]
    position = text.find("\n")
    while position >= 0:
        line_starts.append(position + 1)
        position = text.find("\n", position + 1)
    return LexedSource(
        text=text,
        code="".join(code),
        code_with_literals="".join(code_with_literals),
        comments=tuple(comments),
        includes=tuple(includes),
        line_starts=tuple(line_starts),
    )


# ----------------------------------------------------------------------------------------------------------------------
# Path patterns


def glob_to_regex(pattern: str) -> re.Pattern[str]:
    """Compiles a repository-relative glob: "**" matches any number of path segments (none included), "*" and "?"
    match within one segment."""
    parts: list[str] = []
    index = 0
    while index < len(pattern):
        if pattern.startswith("**/", index):
            parts.append("(?:.*/)?")
            index += 3
        elif pattern.startswith("/**", index) and index + 3 == len(pattern):
            parts.append("(?:/.*)?")
            index += 3
        elif pattern.startswith("**", index):
            parts.append(".*")
            index += 2
        elif pattern[index] == "*":
            parts.append("[^/]*")
            index += 1
        elif pattern[index] == "?":
            parts.append("[^/]")
            index += 1
        else:
            parts.append(re.escape(pattern[index]))
            index += 1
    return re.compile("".join(parts) + r"\Z")


class PathPatterns:
    """A set of globs over repository-relative paths."""

    def __init__(self, patterns: Iterable[str]) -> None:
        self.patterns = tuple(patterns)
        self._compiled = tuple(glob_to_regex(pattern) for pattern in self.patterns)

    def matches(self, path: str) -> bool:
        return any(regex.match(path) for regex in self._compiled)

    def __bool__(self) -> bool:
        return bool(self.patterns)


# ----------------------------------------------------------------------------------------------------------------------
# Rules (Scripts/LayeringRules.json)


class RulesError(ValueError):
    """Scripts/LayeringRules.json is missing, malformed or inconsistent."""


@dataclasses.dataclass(frozen=True)
class Component:
    name: str
    roots: tuple[str, ...]
    include_root: str
    include_prefixes: tuple[str, ...]
    may_include: tuple[str, ...]
    third_party: tuple[str, ...]
    header_third_party: tuple[str, ...]

    def contains(self, path: str) -> bool:
        return any(path.startswith(root + "/") for root in self.roots)

    def allows_component(self, other: str) -> bool:
        return other == self.name or WILDCARD in self.may_include or other in self.may_include

    def allows_library(self, library: str, header: bool) -> bool:
        allowed = self.header_third_party if header else self.third_party
        return WILDCARD in allowed or library in allowed


@dataclasses.dataclass(frozen=True)
class Module:
    name: str
    may_include: tuple[str, ...]
    third_party: tuple[str, ...]
    public_third_party: tuple[tuple[str, re.Pattern[str], tuple[str, ...]], ...]
    files: tuple[str, ...]
    third_party_files: Mapping[str, PathPatterns] = dataclasses.field(default_factory=dict)
    """Libraries of ThirdParty that only the files these globs match may include (Platform's vulkan: the GLFW window
    translation unit, Arch §4); a library without an entry may be included by every source file and private
    header of the module."""

    def public_libraries(self, relative: str) -> tuple[str, ...]:
        """The libraries the public header at relative (a path inside the module directory) may include."""
        libraries: list[str] = []
        for _, regex, allowed in self.public_third_party:
            if regex.match(relative):
                libraries.extend(allowed)
        return tuple(libraries)


@dataclasses.dataclass(frozen=True)
class ForbiddenCall:
    names: tuple[str, ...]
    allowed_in: PathPatterns
    reason: str
    regex: re.Pattern[str]


@dataclasses.dataclass(frozen=True)
class ForbiddenToken:
    pattern: str
    allowed_in: PathPatterns
    applies_to: PathPatterns | None
    reason: str
    regex: re.Pattern[str]


@dataclasses.dataclass(frozen=True)
class PrivateHeaderRule:
    owner: str
    unit_tests: str
    owner_regex: re.Pattern[str]


@dataclasses.dataclass(frozen=True)
class PrivateOwner:
    """The owner of one private header: the directory that holds its Internal/ and the unit-test directory."""

    directory: str
    unit_tests: str


@dataclasses.dataclass(frozen=True)
class Rules:
    components: tuple[Component, ...]
    exclusive_third_party: Mapping[str, tuple[str, ...]]
    forbidden_calls: tuple[ForbiddenCall, ...]
    forbidden_tokens: tuple[ForbiddenToken, ...]
    generated_includes: frozenset[str]
    l4_exempt: frozenset[str]
    module_root: str
    modules: Mapping[str, Module]
    platform_allowed_in: PathPatterns
    platform_macros: tuple[re.Pattern[str], ...]
    private_headers: tuple[PrivateHeaderRule, ...]
    third_party: Mapping[str, tuple[str, ...]]
    tests_component: str

    @property
    def module_component(self) -> Component:
        return self.component_of(self.module_root + "/") or self.components[0]

    def component_of(self, path: str) -> Component | None:
        """The component whose root holds path (the longest root wins)."""
        best: Component | None = None
        best_length = -1
        for component in self.components:
            for root in component.roots:
                if path.startswith(root + "/") and len(root) > best_length:
                    best, best_length = component, len(root)
        return best

    def component_of_include(self, include: str, includer: Component) -> Component | None:
        """The component whose include prefix starts include (the longest prefix wins); test roots count only for an
        includer that is test code."""
        best: Component | None = None
        best_length = -1
        for component in self.components:
            if component.name == self.tests_component and includer.name != self.tests_component:
                continue
            for prefix in component.include_prefixes:
                matched = include == prefix if not prefix.endswith("/") else include.startswith(prefix)
                if matched and len(prefix) > best_length:
                    best, best_length = component, len(prefix)
        return best

    def is_test_include(self, include: str) -> bool:
        tests = next(component for component in self.components if component.name == self.tests_component)
        return any(include.startswith(prefix) for prefix in tests.include_prefixes)

    def module_of(self, path: str) -> str | None:
        """The module that holds the repository path, or None."""
        prefix = self.module_root + "/"
        if path.startswith(prefix):
            name = path[len(prefix):].split("/", 1)[0]
            if "/" in path[len(prefix):] and name in self.modules:
                return name
            return None
        for module in self.modules.values():
            if path in module.files:
                return module.name
        return None

    def library_of(self, include: str) -> str | None:
        """The third-party library whose include prefix starts include (the longest prefix wins), or None for a
        standard or system header."""
        best: str | None = None
        best_length = -1
        for library, prefixes in self.third_party.items():
            for prefix in prefixes:
                if include.startswith(prefix) and len(prefix) > best_length:
                    best, best_length = library, len(prefix)
        return best

    def private_owner(self, path: str) -> PrivateOwner | None:
        """The owner of a private header, or None for a path outside every <Owner>/Internal/ directory."""
        for rule in self.private_headers:
            match = rule.owner_regex.match(path)
            if match is not None:
                name = match.group("name")
                return PrivateOwner(
                    rule.owner.replace(_MODULE_NAME_TEMPLATE, name),
                    rule.unit_tests.replace(_MODULE_NAME_TEMPLATE, name),
                )
        return None

    def is_platform_macro(self, identifier: str) -> bool:
        return any(regex.match(identifier) for regex in self.platform_macros)


def _string_list(reader: OnyxJSON.ObjectReader, key: str, *, required: bool = True) -> tuple[str, ...]:
    values = reader.get(key, list) if required else reader.get(key, list, [])
    for index, value in enumerate(values):
        if not isinstance(value, str) or not value:
            raise reader.error(f"{reader.owner}.{key} must hold non-empty strings", key, index)
    return tuple(values)


def _compile_regex(reader: OnyxJSON.ObjectReader, key: str, pattern: str) -> re.Pattern[str]:
    try:
        return re.compile(pattern)
    except re.error as error:
        raise reader.error(f"{reader.owner}.{key} is not a valid regular expression: {error}", key) from None


def _read_component(value: object, pointer: str, source: str) -> Component:
    reader = OnyxJSON.ObjectReader(value, "Component", pointer=pointer, source=source)
    name = reader.get("Name", str)
    roots = _string_list(reader, "Roots")
    include_root = reader.get("IncludeRoot", str)
    component = Component(
        name=name,
        roots=roots,
        include_root=include_root,
        include_prefixes=_string_list(reader, "IncludePrefixes"),
        may_include=_string_list(reader, "MayInclude"),
        third_party=_string_list(reader, "ThirdParty"),
        header_third_party=_string_list(reader, "HeaderThirdParty"),
    )
    reader.finish()
    if not name or not roots or not include_root:
        raise reader.error("Component needs a Name, Roots and an IncludeRoot")
    return component


def _read_module(value: object, pointer: str, source: str) -> Module:
    reader = OnyxJSON.ObjectReader(value, "Module", pointer=pointer, source=source)
    name = reader.get("Name", str)
    public = reader.get("PublicThirdParty", dict)
    entries: list[tuple[str, re.Pattern[str], tuple[str, ...]]] = []
    for pattern in sorted(public):
        libraries = public[pattern]
        if not isinstance(libraries, list) or not all(isinstance(item, str) and item for item in libraries):
            raise reader.error(
                "Module.PublicThirdParty values must be arrays of library names", "PublicThirdParty", pattern
            )
        entries.append((pattern, glob_to_regex(pattern), tuple(libraries)))
    third_party = _string_list(reader, "ThirdParty")
    restricted: dict[str, PathPatterns] = {}
    for library, globs in reader.get("ThirdPartyFiles", dict, {}).items():
        if library not in third_party:
            raise reader.error(f"Module.ThirdPartyFiles names {library}, which the module's ThirdParty lacks",
                               "ThirdPartyFiles", library)
        if not _non_empty_strings(globs):
            raise reader.error("Module.ThirdPartyFiles values must be non-empty arrays of path globs",
                               "ThirdPartyFiles", library)
        restricted[library] = PathPatterns(globs)
    module = Module(
        name=name,
        may_include=_string_list(reader, "MayInclude"),
        third_party=third_party,
        public_third_party=tuple(entries),
        files=_string_list(reader, "Files", required=False),
        third_party_files=restricted,
    )
    reader.finish()
    if not _IDENTIFIER.fullmatch(name):
        raise reader.error("Module.Name must be an identifier", "Name")
    return module


def _read_forbidden_call(value: object, pointer: str, source: str) -> ForbiddenCall:
    reader = OnyxJSON.ObjectReader(value, "ForbiddenCall", pointer=pointer, source=source)
    names = _string_list(reader, "Names")
    allowed_in = PathPatterns(_string_list(reader, "AllowedIn"))
    reason = reader.get("Reason", str)
    reader.finish()
    if not names or not all(_IDENTIFIER.fullmatch(name) for name in names):
        raise reader.error("ForbiddenCall.Names must be identifiers", "Names")
    regex = re.compile(r"\b(" + "|".join(re.escape(name) for name in names) + r")\b[ \t]*[(<]")
    return ForbiddenCall(names, allowed_in, reason, regex)


def _read_forbidden_token(value: object, pointer: str, source: str) -> ForbiddenToken:
    reader = OnyxJSON.ObjectReader(value, "ForbiddenToken", pointer=pointer, source=source)
    pattern = reader.get("Pattern", str)
    allowed_in = PathPatterns(_string_list(reader, "AllowedIn"))
    applies_to = PathPatterns(_string_list(reader, "AppliesTo")) if reader.has("AppliesTo") else None
    reason = reader.get("Reason", str)
    reader.finish()
    return ForbiddenToken(pattern, allowed_in, applies_to, reason, _compile_regex(reader, "Pattern", pattern))


def _read_private_header(value: object, pointer: str, source: str) -> PrivateHeaderRule:
    reader = OnyxJSON.ObjectReader(value, "PrivateHeader", pointer=pointer, source=source)
    owner = reader.get("Owner", str)
    unit_tests = reader.get("UnitTests", str)
    reader.finish()
    if owner.count(_MODULE_NAME_TEMPLATE) != 1 or unit_tests.count(_MODULE_NAME_TEMPLATE) != 1:
        raise reader.error(f"PrivateHeader.Owner and .UnitTests each name {_MODULE_NAME_TEMPLATE} once")
    before, after = owner.split(_MODULE_NAME_TEMPLATE)
    regex = re.compile(re.escape(before) + r"(?P<name>[^/]+)" + re.escape(after) + r"/Internal/")
    return PrivateHeaderRule(owner, unit_tests, regex)


def _non_empty_strings(value: object) -> bool:
    return isinstance(value, list) and bool(value) and all(isinstance(item, str) and item for item in value)


def _macro_regex(pattern: str) -> re.Pattern[str]:
    return re.compile(re.escape(pattern).replace(r"\*", "[A-Za-z0-9_]*") + r"\Z")


def load_rules(path: Path) -> Rules:
    """Reads and validates a LayeringRules document strictly. Raises RulesError naming the file and pointer."""
    source = os.fspath(path)
    try:
        document = OnyxJSON.read_file(path)
        reader = OnyxJSON.ObjectReader(document, "LayeringRules", source=source)
        if reader.get("Type", str) != RULES_TYPE:
            raise reader.error(f"Type must be \"{RULES_TYPE}\"", "Type")
        if reader.get("FormatVersion", int) != RULES_FORMAT_VERSION:
            raise reader.error(f"FormatVersion must be {RULES_FORMAT_VERSION}", "FormatVersion")
        components = tuple(
            _read_component(item, reader.child("Components", index), source)
            for index, item in enumerate(reader.get("Components", list))
        )
        modules_list = [
            _read_module(item, reader.child("Modules", index), source)
            for index, item in enumerate(reader.get("Modules", list))
        ]
        third_party_value = reader.get("ThirdParty", dict)
        third_party: dict[str, tuple[str, ...]] = {}
        for library, prefixes in third_party_value.items():
            if not _non_empty_strings(prefixes):
                raise reader.error(
                    "ThirdParty values must be non-empty arrays of include prefixes", "ThirdParty", library
                )
            third_party[library] = tuple(prefixes)
        exclusive_value = reader.get("ExclusiveThirdParty", dict)
        exclusive: dict[str, tuple[str, ...]] = {}
        for library, files in exclusive_value.items():
            if not _non_empty_strings(files):
                raise reader.error(
                    "ExclusiveThirdParty values must be non-empty arrays of paths", "ExclusiveThirdParty", library
                )
            exclusive[library] = tuple(files)
        forbidden_calls = tuple(
            _read_forbidden_call(item, reader.child("ForbiddenCalls", index), source)
            for index, item in enumerate(reader.get("ForbiddenCalls", list))
        )
        forbidden_tokens = tuple(
            _read_forbidden_token(item, reader.child("ForbiddenTokens", index), source)
            for index, item in enumerate(reader.get("ForbiddenTokens", list))
        )
        generated = frozenset(_string_list(reader, "GeneratedIncludes"))
        exempt = frozenset(_string_list(reader, "L4Exempt"))
        module_root = reader.get("ModuleRoot", str)
        platform = OnyxJSON.ObjectReader(
            reader.get("PlatformConditionals", dict), "PlatformConditionals", pointer="/PlatformConditionals",
            source=source,
        )
        platform_allowed = PathPatterns(_string_list(platform, "AllowedIn"))
        platform_macros = tuple(_macro_regex(macro) for macro in _string_list(platform, "Macros"))
        platform.finish()
        private_headers = tuple(
            _read_private_header(item, reader.child("PrivateHeaders", index), source)
            for index, item in enumerate(reader.get("PrivateHeaders", list))
        )
        reader.finish()
    except OnyxJSON.JSONError as error:
        raise RulesError(str(error)) from None
    except OSError as error:
        raise RulesError(f"{source}: cannot read the rules: {error.strerror or error}") from None
    modules = {module.name: module for module in modules_list}
    _check_consistency(source, components, modules, third_party, exclusive, module_root)
    tests = [component.name for component in components if WILDCARD in component.may_include]
    if len(tests) != 1:
        raise RulesError(f"{source}: exactly one component (Tests) has MayInclude [\"*\"]")
    return Rules(
        components=components,
        exclusive_third_party=exclusive,
        forbidden_calls=forbidden_calls,
        forbidden_tokens=forbidden_tokens,
        generated_includes=generated,
        l4_exempt=exempt,
        module_root=module_root,
        modules=modules,
        platform_allowed_in=platform_allowed,
        platform_macros=platform_macros,
        private_headers=private_headers,
        third_party=third_party,
        tests_component=tests[0],
    )


def _check_consistency(
    source: str,
    components: Sequence[Component],
    modules: Mapping[str, Module],
    third_party: Mapping[str, tuple[str, ...]],
    exclusive: Mapping[str, tuple[str, ...]],
    module_root: str,
) -> None:
    """Cross-reference checks: every named component, module and library exists."""
    names = [component.name for component in components]
    if len(set(names)) != len(names):
        raise RulesError(f"{source}: component names repeat")
    libraries = set(third_party) | {WILDCARD}
    for component in components:
        for other in component.may_include:
            if other != WILDCARD and other not in names:
                raise RulesError(f"{source}: component {component.name} may include the unknown component {other}")
        for library in (*component.third_party, *component.header_third_party):
            if library not in libraries:
                raise RulesError(f"{source}: component {component.name} names the unknown library {library}")
    for module in modules.values():
        for other in module.may_include:
            if other not in modules:
                raise RulesError(f"{source}: module {module.name} may include the unknown module {other}")
        public = [library for _, _, allowed in module.public_third_party for library in allowed]
        for library in (*module.third_party, *public):
            if library not in libraries:
                raise RulesError(f"{source}: module {module.name} names the unknown library {library}")
    for library in exclusive:
        if library not in third_party:
            raise RulesError(f"{source}: ExclusiveThirdParty names the unknown library {library}")
    if not any(component.contains(module_root + "/") for component in components):
        raise RulesError(f"{source}: no component holds ModuleRoot {module_root}")


# ----------------------------------------------------------------------------------------------------------------------
# Checking


@dataclasses.dataclass(frozen=True, order=True)
class Violation:
    """One diagnostic: path:line: [rule] message."""

    path: str
    line: int
    rule: str
    message: str

    def __str__(self) -> str:
        return f"{self.path}:{self.line}: [{self.rule}] {self.message}"


def _rule_order(rule: str) -> int:
    return int(rule[1:]) if rule[1:].isdigit() else 0


class _FileChecker:
    """Applies every rule to one file."""

    def __init__(self, rules: Rules, path: str, text: str) -> None:
        self.rules = rules
        self.path = path
        self.lexed = lex_c_source(text)
        self.component = rules.component_of(path)
        self.module = rules.module_of(path) if self.component is rules.module_component else None
        self.header = PurePosixPath(path).suffix in HEADER_SUFFIXES
        self.private = rules.private_owner(path) is not None
        self.violations: list[Violation] = []

    def report(self, line: int, rule: str, message: str) -> None:
        self.violations.append(Violation(self.path, line, rule, message))

    def check(self) -> list[Violation]:
        if self.component is None:
            self.report(1, "L3", "this C or C++ file lies in no component of Scripts/LayeringRules.json (Arch §2, §4)")
            return self.violations
        if self.component is self.rules.module_component and self.module is None:
            self.report(
                1,
                "L2",
                f"this file lies in no module of the Arch §4 table ({self.rules.module_root}/<Module>/) (Arch §4)",
            )
        for include in self.lexed.includes:
            self._check_include(include)
        self._check_conditionals()
        self._check_calls()
        self._check_tokens()
        return self.violations

    # Includes ---------------------------------------------------------------------------------------------------------

    def _check_include(self, include: Include) -> None:
        assert self.component is not None
        if include.delimiter == '"':
            if include.path in self.rules.generated_includes:
                return
            target = self.rules.component_of_include(include.path, self.component)
            if target is None:
                if self.rules.is_test_include(include.path):
                    self._report_test_include(include)
                    return
                self.report(
                    include.line,
                    "L1",
                    f"\"{include.path}\" is not rooted at an Onyx include root ({self._roots_text()}) (CodeStyle §3)",
                )
                return
            self._check_onyx_include(include, target)
            return
        target = self.rules.component_of_include(include.path, self.component)
        if target is not None:
            self.report(
                include.line, "L1", f"<{include.path}> is an Onyx header: include it with quotes (CodeStyle §3)"
            )
            self._check_onyx_include(include, target)
            return
        library = self.rules.library_of(include.path)
        if library is not None:
            self._check_third_party(include, library)

    def _roots_text(self) -> str:
        assert self.component is not None
        prefixes: list[str] = []
        for component in self.rules.components:
            if component.name != self.rules.tests_component or self.component.name == self.rules.tests_component:
                prefixes.extend(component.include_prefixes)
        return ", ".join(prefixes)

    def _check_onyx_include(self, include: Include, target: Component) -> None:
        assert self.component is not None
        if not self.component.allows_component(target.name):
            if target.name == self.rules.tests_component:
                self._report_test_include(include)
                return
            allowed = ", ".join([self.component.name, *self.component.may_include])
            self.report(
                include.line,
                "L3",
                f"{self.component.name} includes {include.path} ({target.name}); allowed: {allowed} (Arch §4)",
            )
            return
        repository_path = f"{target.include_root}/{include.path}"
        if self.component is self.rules.module_component and target is self.component:
            target_module = self.rules.module_of(repository_path)
            if target_module is None:
                self.report(include.line, "L2", f"{include.path} lies in no module of the Arch §4 table (Arch §4)")
                return
            if self.module is not None and not self._module_allows(self.module, target_module):
                allowed = ", ".join(["Core", *self.rules.modules[self.module].may_include])
                self.report(include.line, "L2", f"{self.module} includes {include.path}; allowed: {allowed} (Arch §4)")
                return
        owner = self.rules.private_owner(repository_path)
        if owner is not None and not (
            self.path.startswith(owner.directory + "/") or self.path.startswith(owner.unit_tests + "/")
        ):
            self.report(
                include.line,
                "L7",
                f"{include.path} is private to {owner.directory}/; only that directory and {owner.unit_tests}/ include "
                f"it (Arch D28)",
            )

    def _report_test_include(self, include: Include) -> None:
        assert self.component is not None
        self.report(include.line, "L3", f"{self.component.name} includes test code \"{include.path}\" (Arch §4)")

    def _module_allows(self, module: str, target: str) -> bool:
        return target in (module, "Core") or target in self.rules.modules[module].may_include

    def _check_third_party(self, include: Include, library: str) -> None:
        assert self.component is not None
        exclusive = self.rules.exclusive_third_party.get(library)
        if exclusive is not None and self.path not in exclusive and self.path not in self.rules.l4_exempt:
            self.report(
                include.line,
                "L4",
                f"<{include.path}> ({library}) is included only by {', '.join(exclusive)} (Arch §4, D99)",
            )
            return
        if self.component.name == self.rules.tests_component:
            return
        public_header = self.header and not self.private
        if self.component is self.rules.module_component:
            if self.module is None:
                return
            module = self.rules.modules[self.module]
            if public_header:
                allowed = (*self.component.header_third_party, *module.public_libraries(self._module_relative_path()))
                if library not in allowed:
                    self.report(
                        include.line,
                        "L6",
                        f"public engine header includes <{include.path}> ({library}); this header may include "
                        f"{_libraries_text(allowed)} (Arch §4)",
                    )
                return
            allowed = (*self.component.third_party, *module.third_party)
            if library not in allowed:
                self.report(
                    include.line,
                    "L10",
                    f"{self.module} includes <{include.path}> ({library}); Arch §4 lists "
                    f"{_libraries_text(allowed)} for {self.module} (Arch §4)",
                )
                return
            files = module.third_party_files.get(library)
            if files is not None and not files.matches(self.path):
                self.report(
                    include.line,
                    "L10",
                    f"{self.module} includes <{include.path}> ({library}) only in {', '.join(files.patterns)} "
                    "(Arch §4)",
                )
            return
        if public_header:
            if not self.component.allows_library(library, header=True):
                self.report(
                    include.line,
                    "L6",
                    f"public {self.component.name} header includes <{include.path}> ({library}); this header may "
                    f"include {_libraries_text(self.component.header_third_party)} (Arch §4)",
                )
            return
        if not self.component.allows_library(library, header=False):
            self.report(
                include.line,
                "L3",
                f"{self.component.name} includes <{include.path}> ({library}); its third-party libraries are "
                f"{_libraries_text(self.component.third_party)} (Arch §3.1, §4)",
            )

    def _module_relative_path(self) -> str:
        prefix = f"{self.rules.module_root}/{self.module}/"
        if self.path.startswith(prefix):
            return self.path[len(prefix):]
        return PurePosixPath(self.path).name

    # Conditionals, calls and tokens -----------------------------------------------------------------------------------

    def _check_conditionals(self) -> None:
        if self.rules.platform_allowed_in.matches(self.path):
            return
        for directive in self.lexed.directives():
            if directive.name not in CONDITIONAL_DIRECTIVES:
                continue
            identifiers = set(_IDENTIFIER.findall(directive.text))
            macros = sorted(name for name in identifiers if self.rules.is_platform_macro(name))
            if macros:
                self.report(
                    directive.line,
                    "L5",
                    f"#{directive.name} on the platform macro {', '.join(macros)} outside "
                    f"{', '.join(self.rules.platform_allowed_in.patterns)} (Arch §4, D88)",
                )

    def _check_calls(self) -> None:
        for call in self.rules.forbidden_calls:
            if call.allowed_in.matches(self.path):
                continue
            for match in call.regex.finditer(self.lexed.code):
                self.report(self.lexed.line_of(match.start()), "L8", f"{match.group(1)}(): {call.reason}")

    def _check_tokens(self) -> None:
        for token in self.rules.forbidden_tokens:
            if token.applies_to is not None and not token.applies_to.matches(self.path):
                continue
            if token.allowed_in.matches(self.path):
                continue
            for match in token.regex.finditer(self.lexed.code):
                text = " ".join(match.group(0).split())
                line = self.lexed.line_of(match.start() + _leading_space(match.group(0)))
                self.report(line, "L9", f"{text}: {token.reason}")


def _leading_space(text: str) -> int:
    return len(text) - len(text.lstrip())


def _libraries_text(libraries: Iterable[str]) -> str:
    unique = sorted(set(libraries))
    return ", ".join(unique) if unique else "no third-party library"


def check_text(rules: Rules, path: str, text: str) -> list[Violation]:
    """Applies every rule to one repository-relative path with the given text."""
    violations = set(_FileChecker(rules, path, text).check())
    return sorted(violations, key=lambda item: (item.path, item.line, _rule_order(item.rule), item.message))


def check_files(root: Path, rules: Rules, paths: Iterable[str]) -> list[Violation]:
    """Reads each repository-relative path under root (UTF-8; undecodable bytes are replaced, CheckFiles F1 reports
    them) and applies every rule. An unreadable file is a violation (rule IO)."""
    violations: list[Violation] = []
    for path in paths:
        try:
            text = (root / path).read_bytes().decode("utf-8", errors="replace")
        except OSError as error:
            violations.append(Violation(path, 1, "IO", f"cannot read the file: {error.strerror or error}"))
            continue
        violations.extend(check_text(rules, path, text))
    return violations


def is_candidate(path: str) -> bool:
    """True for an Onyx C or C++ file: a C-family suffix outside Vendor/."""
    return PurePosixPath(path).suffix in C_FAMILY_SUFFIXES and not path.startswith("Vendor/")


# ----------------------------------------------------------------------------------------------------------------------
# File selection


class SelectionError(Exception):
    """The files to check cannot be selected. usage is True for a caller error (exit 2), False for the environment
    (exit 4)."""

    def __init__(self, message: str, *, usage: bool) -> None:
        super().__init__(message)
        self.usage = usage


def repository_files(root: Path) -> list[str]:
    """Every file of the work tree at root that git tracks or would add (untracked and not ignored), as
    repository-relative POSIX paths that exist in the working tree and are not symbolic links."""
    output = OnyxGit.run_git(["ls-files", "-z", "--cached", "--others", "--exclude-standard"], root)
    files = sorted({name for name in output.split("\0") if name})
    return [name for name in files if (root / name).is_file() and not (root / name).is_symlink()]


def _resolve_path_arguments(root: Path, paths: Sequence[str]) -> list[str]:
    """The PATH arguments as repository-relative POSIX paths ("" for the root itself)."""
    resolved: list[str] = []
    for argument in paths:
        absolute = Path(os.path.abspath(argument))
        if not absolute.exists():
            raise SelectionError(f"{argument}: no such file or directory", usage=True)
        try:
            relative = absolute.relative_to(root)
        except ValueError:
            raise SelectionError(f"{argument}: lies outside the work tree {root}", usage=True) from None
        resolved.append(relative.as_posix() if relative.parts else "")
    return resolved


def _under(path: str, prefix: str) -> bool:
    """True when path is prefix or lies below it ("" is the work tree's top level)."""
    return not prefix or path == prefix or path.startswith(prefix + "/")


def select_files(
    root: Path,
    *,
    staged: bool,
    changed: bool,
    base: str,
    paths: Sequence[str],
    predicate: Callable[[str], bool],
    report_skipped: Callable[[str], None] | None = None,
) -> list[str]:
    """The repository-relative files that predicate accepts among the selected ones: every candidate file of the work
    tree, the staged files (staged) or the files changed since the merge base of base and HEAD (changed), narrowed to
    PATH arguments when given. Raises SelectionError."""
    try:
        if staged:
            selected = OnyxGit.staged_files(root)
        elif changed:
            try:
                selected = OnyxGit.changed_files(root, base)
            except OnyxGit.GitError as error:
                if OnyxGit.resolve_commit(root, base) is None or "common ancestor" in str(error):
                    raise SelectionError(f"--base {base}: {error}", usage=True) from None
                raise
        else:
            selected = repository_files(root)
    except OnyxGit.GitError as error:
        raise SelectionError(str(error), usage=False) from None
    existing = [name for name in selected if (root / name).is_file() and not (root / name).is_symlink()]
    if paths:
        prefixes = _resolve_path_arguments(root, paths)
        narrowed = [name for name in existing if any(_under(name, prefix) for prefix in prefixes)]
        if report_skipped is not None:
            for prefix in prefixes:
                if (root / prefix).is_file() and prefix in existing and not predicate(prefix):
                    report_skipped(prefix)
        existing = narrowed
    return [name for name in existing if predicate(name)]


def work_tree_root(argument: str | None) -> Path:
    """The top level of the work tree to check: --root (which must be a top level) or this script's repository.
    Raises SelectionError."""
    try:
        OnyxGit.git_version()
    except OnyxGit.GitError as error:
        raise SelectionError(str(error), usage=False) from None
    if argument is None:
        try:
            return OnyxGit.repository_root(REPOSITORY_ROOT)
        except OnyxGit.GitError:
            raise SelectionError(f"{REPOSITORY_ROOT} is not inside a git work tree", usage=False) from None
    candidate = Path(os.path.abspath(argument))
    if not candidate.is_dir():
        raise SelectionError(f"--root {argument}: not a directory", usage=True)
    try:
        top_level = OnyxGit.repository_root(candidate)
    except OnyxGit.GitError:
        raise SelectionError(f"--root {argument}: not a git work tree", usage=True) from None
    if top_level.resolve() != candidate.resolve():
        raise SelectionError(f"--root {argument}: not the top level of its git work tree ({top_level})", usage=True)
    return candidate


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="CheckLayering.py",
        usage="%(prog)s [--staged | --changed [--base REF]] [--root DIR] [PATH ...]\n       %(prog)s --self-test",
        description=documentation.partition("\nOptions:")[0].rstrip(),
        epilog="Options:" + documentation.partition("\nOptions:")[2].partition("\nAPI")[0].rstrip(),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--staged", action="store_true", help="check the staged files (git diff --cached HEAD)")
    selection.add_argument(
        "--changed", action="store_true", help="check the files changed since the merge base of --base"
    )
    parser.add_argument("--base", metavar="REF", help=f"the base revision of --changed (default: {DEFAULT_BASE})")
    parser.add_argument("--root", metavar="DIR", help="the top level of the git work tree to check")
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    parser.add_argument("paths", nargs="*", metavar="PATH", help="files and directories that narrow the selection")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.staged or arguments.changed or arguments.base or arguments.root or arguments.paths:
            parser.error("--self-test takes no other option")
        return _run_self_test()
    if arguments.base is not None and not arguments.changed:
        parser.error("--base needs --changed")
    try:
        root = work_tree_root(arguments.root)
    except SelectionError as error:
        print(f"CheckLayering: {error}", file=sys.stderr)
        return 2 if error.usage else 4
    try:
        rules = load_rules(root / RULES_PATH)
    except RulesError as error:
        print(f"CheckLayering: {error}", file=sys.stderr)
        return 1
    try:
        files = select_files(
            root,
            staged=arguments.staged,
            changed=arguments.changed,
            base=arguments.base or DEFAULT_BASE,
            paths=arguments.paths,
            predicate=is_candidate,
            report_skipped=lambda path: print(
                f"CheckLayering: {path}: not an Onyx C or C++ file, skipped", file=sys.stderr
            ),
        )
    except SelectionError as error:
        print(f"CheckLayering: {error}", file=sys.stderr)
        return 2 if error.usage else 4
    violations = check_files(root, rules, files)
    for violation in violations:
        print(violation)
    noun = "file" if len(files) == 1 else "files"
    if violations:
        failed = len({item.path for item in violations})
        print(f"CheckLayering: {len(violations)} violation(s) in {failed} of {len(files)} {noun}")
        return 1
    print(f"CheckLayering: {len(files)} {noun} clean")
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


def _write_tree(root: Path, files: Mapping[str, str]) -> None:
    for relative, content in files.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content.encode("utf-8"))


def _check_case(rules: Rules, scratch: Path, files: Mapping[str, str], expected: Expected) -> None:
    """Writes files into a fresh directory, checks them with the committed rules and compares (path, line, rule)."""
    root = Path(tempfile.mkdtemp(prefix="Case-", dir=scratch))
    _write_tree(root, files)
    violations = check_files(root, rules, sorted(files))
    actual = {(item.path, item.line, item.rule) for item in violations}
    if actual != expected:
        details = "; ".join(str(item) for item in violations if (item.path, item.line, item.rule) not in expected)
        missing = sorted(expected - actual)
        raise _CaseFailure(f"unexpected {sorted(actual - expected)} ({details}), missing {missing}")
    for item in violations:
        _expect(item.message.endswith(")"), f"diagnostic without a citation: {item}")


_ENGINE: Final = "Onyx/Source/Onyx"
_PCH: Final = '#include "oxpch.h"\n'


def _include(path: str) -> str:
    """One quoted #include line."""
    return f'#include "{path}"\n'


def _cases(rules: Rules, scratch: Path) -> list[tuple[str, Callable[[], None]]]:
    def tree(files: Mapping[str, str], expected: Expected) -> Callable[[], None]:
        return lambda: _check_case(rules, scratch, files, expected)

    engine = _ENGINE
    pch = _PCH
    cascade = _include("Onyx/Renderer/Internal/Shadows/CascadeMath.h")
    cases: list[tuple[str, Callable[[], None]]] = [
        (
            "L2: a back-edge (Platform includes Renderer) fails; Core, a MayInclude module and oxpch.h pass",
            tree(
                {
                    f"{engine}/Platform/Window.cpp": pch
                    + _include("Onyx/Platform/Window.h")
                    + _include("Onyx/Renderer/SceneRenderer.h")
                    + _include("Onyx/Core/Log.h"),
                    f"{engine}/Scene/Scene.cpp": pch
                    + _include("Onyx/Asset/AssetManager.h")
                    + _include("Onyx/Platform/FileSystem.h")
                    + _include("Onyx/Renderer/RenderScene.h"),
                    f"{engine}/Runtime/Application.cpp": pch
                    + _include("Onyx/Renderer/SceneRenderer.h")
                    + _include("Onyx/Script/ScriptEngine.h"),
                },
                {(f"{engine}/Platform/Window.cpp", 3, "L2"), (f"{engine}/Scene/Scene.cpp", 4, "L2")},
            ),
        ),
        (
            "L2: an unknown module and a file outside every module fail",
            tree(
                {
                    f"{engine}/Gameplay/Rules.cpp": pch,
                    f"{engine}/Core/Hash.cpp": pch + _include("Onyx/Gameplay/Rules.h"),
                    "Onyx/Source/Stray.cpp": pch,
                },
                {
                    (f"{engine}/Gameplay/Rules.cpp", 1, "L2"),
                    (f"{engine}/Core/Hash.cpp", 2, "L2"),
                    ("Onyx/Source/Stray.cpp", 1, "L2"),
                },
            ),
        ),
        (
            "L5: a platform #if outside Platform/ and Tests/ fails; Platform/, Tests/ and compiler macros pass",
            tree(
                {
                    f"{engine}/Scene/Scene.cpp": pch
                    + "#ifdef _WIN32\n#endif\n"
                    + "#if defined(_MSC_VER) || defined(__clang__)\n#endif\n"
                    + "#if OX_DEBUG && \\\n    defined(__APPLE__)\n#endif\n",
                    f"{engine}/Asset/Importer.cpp": "#if OX_PLATFORM_WINDOWS\n#elif TARGET_OS_IPHONE\n#endif\n",
                    f"{engine}/Platform/Console.cpp": pch + "#ifdef _WIN32\n#endif\n",
                    f"{engine}/RHI/VulkanLoader.cpp": pch + "#if defined(__APPLE__)\n#endif\n",
                    "Tests/Unit/Platform/ConsoleTests.cpp": pch + "#ifdef __linux__\n#endif\n",
                },
                {
                    (f"{engine}/Scene/Scene.cpp", 2, "L5"),
                    (f"{engine}/Scene/Scene.cpp", 6, "L5"),
                    (f"{engine}/Asset/Importer.cpp", 1, "L5"),
                    (f"{engine}/Asset/Importer.cpp", 2, "L5"),
                },
            ),
        ),
        (
            "L6: a third-party include in a public engine header fails; glm, Core/JSON.h, Core/Log.h, Scene/EnTT.h, "
            "RHI and Renderer headers and private headers pass",
            tree(
                {
                    f"{engine}/Scene/Scene.h": "#pragma once\n#include <Jolt/Jolt.h>\n#include <glm/vec3.hpp>\n"
                    "#include <vector>\n",
                    f"{engine}/Scene/EnTT.h": "#pragma once\n#include <entt/entt.hpp>\n",
                    f"{engine}/Core/JSON.h": "#pragma once\n#include <nlohmann/json.hpp>\n",
                    f"{engine}/Core/Log.h": "#pragma once\n#include <spdlog/logger.h>\n#include <spdlog/fmt/fmt.h>\n",
                    f"{engine}/Core/Buffer.h": "#pragma once\n#include <nlohmann/json.hpp>\n",
                    f"{engine}/RHI/GraphicsDevice.h": "#pragma once\n#include <nvrhi/nvrhi.h>\n"
                    "#include <vulkan/vulkan.h>\n",
                    f"{engine}/Renderer/SceneRenderer.h": "#pragma once\n#include <nvrhi/nvrhi.h>\n",
                    f"{engine}/Physics/Internal/JoltTypes.h": "#pragma once\n#include <Jolt/Jolt.h>\n",
                },
                {
                    (f"{engine}/Scene/Scene.h", 2, "L6"),
                    (f"{engine}/Core/Buffer.h", 2, "L6"),
                    (f"{engine}/RHI/GraphicsDevice.h", 3, "L6"),
                },
            ),
        ),
        (
            "L6: an asio include in an OnyxEditor/Source/ header fails while imgui.h there passes; an OnyxTools "
            "header may not include cgltf",
            tree(
                {
                    "OnyxEditor/Source/OnyxEditor/Automation/Transport/TCPTransport.h": "#pragma once\n"
                    "#include <asio.hpp>\n",
                    "OnyxEditor/Source/OnyxEditor/App/EditorActions.h": "#pragma once\n#include <imgui.h>\n"
                    "#include <ImGuizmo.h>\n#include <nvrhi/nvrhi.h>\n",
                    "OnyxEditor/Source/OnyxEditor/Automation/Transport/TCPTransport.cpp": pch + "#include <asio.hpp>\n",
                    "OnyxTools/Source/OnyxTools/Import/GltfImporter.h": "#pragma once\n#include <cgltf.h>\n",
                    "OnyxTools/Source/OnyxTools/Import/Internal/Gltf/GltfTypes.h": "#pragma once\n#include <cgltf.h>\n",
                },
                {
                    ("OnyxEditor/Source/OnyxEditor/Automation/Transport/TCPTransport.h", 2, "L6"),
                    ("OnyxTools/Source/OnyxTools/Import/GltfImporter.h", 2, "L6"),
                },
            ),
        ),
        (
            "L7: a private header used outside its module fails; its own module and its unit tests pass",
            tree(
                {
                    f"{engine}/Runtime/SceneRuntime.cpp": pch + cascade,
                    f"{engine}/Renderer/ShadowPass.cpp": pch + cascade,
                    "Tests/Unit/Renderer/CascadeMathTests.cpp": pch + cascade,
                    "Tests/Unit/Scene/SceneTests.cpp": pch + cascade,
                    "OnyxEditor/Source/OnyxEditor/Panels/Viewport.cpp": pch
                    + _include("OnyxTools/Import/Internal/Gltf/GltfTypes.h"),
                },
                {
                    (f"{engine}/Runtime/SceneRuntime.cpp", 2, "L7"),
                    ("Tests/Unit/Scene/SceneTests.cpp", 2, "L7"),
                    ("OnyxEditor/Source/OnyxEditor/Panels/Viewport.cpp", 2, "L7"),
                },
            ),
        ),
        (
            "L8: a throwing NVRHI call outside O/RHI/ fails; inside O/RHI/ and in tests it passes; a sol2 binding "
            "call outside ScriptAPIBuilder fails",
            tree(
                {
                    f"{engine}/Renderer/SceneRenderer.cpp": pch + "void Render(nvrhi::IDevice* device)\n{\n"
                    "\tdevice->executeCommandList(commandList);\n\tdevice->runGarbageCollection ();\n"
                    "\tm_Device.WaitForIdle();\n}\n",
                    f"{engine}/RHI/GraphicsDevice.cpp": pch + "void F() { m_Device->waitForIdle(); }\n",
                    "Tests/GPU/RHI/DeviceTests.cpp": pch + "void F() { device->createBuffer(desc); }\n",
                    f"{engine}/Script/Bindings/Physics.cpp": pch + "void F(sol::state& lua) { "
                    "lua.new_usertype<Foo>(\"Foo\"); lua.set_function(\"f\", &F); }\n",
                    f"{engine}/Script/Internal/ScriptAPIBuilder.cpp": pch + "void F(sol::state& lua) { "
                    "lua.new_usertype<Foo>(\"Foo\"); }\n",
                },
                {
                    (f"{engine}/Renderer/SceneRenderer.cpp", 4, "L8"),
                    (f"{engine}/Renderer/SceneRenderer.cpp", 5, "L8"),
                    (f"{engine}/Script/Bindings/Physics.cpp", 2, "L8"),
                },
            ),
        ),
        (
            "L9: banned C++20 features (std::format and the rest of <format>, std::jthread, coroutines, modules, "
            "<execution>, time zones, <stacktrace>) fail; fmt, std::chars_format and names that start with module or "
            "import pass",
            tree(
                {
                    f"{engine}/Core/Log.cpp": pch + "#include <format>\nauto a = std::format(\"{}\", 1);\n"
                    "std::jthread t;\nco_await x;\nexport module Onyx;\nimport std;\n#include <execution>\n"
                    "std::chrono::zoned_time z;\n#include <stacktrace>\nauto b = fmt::format(\"{}\", 2);\n"
                    "moduleCount = 3;\nimporter.Run();\n"
                    "template<> struct std::formatter<Onyx::UUID> : std::formatter<std::string_view> {};\n"
                    "void Throw() { throw std::format_error(\"x\"); }\nstd::format_context* g_Context = nullptr;\n"
                    "auto c = std::chars_format::fixed;\n",
                },
                {(f"{engine}/Core/Log.cpp", line, "L9") for line in (*range(2, 11), 14, 15, 16)},
            ),
        ),
        (
            "L9: an identifier named like a Win32 A/W macro and followed by ( fails; the explicit W function and "
            "other names pass",
            tree(
                {
                    f"{engine}/Platform/Process.h": "#pragma once\n"
                    "Result<std::string> GetEnvironmentVariable(std::string_view name);\n"
                    "Result<std::string> ReadEnvironmentVariable(std::string_view name);\n",
                    f"{engine}/Platform/Windows/ProcessWindows.cpp": pch
                    + "DWORD size = ::GetEnvironmentVariableW(name, buffer, 0);\n"
                    "void Yield ();\nauto pointer = &Image::LoadImage;\n",
                },
                {(f"{engine}/Platform/Process.h", 2, "L9"), (f"{engine}/Platform/Windows/ProcessWindows.cpp", 3, "L9")},
            ),
        ),
        (
            "L9: a parameter named near or far fails; nearClip, farClip and the words in comments and strings pass",
            tree(
                {
                    f"{engine}/Renderer/Camera.h": "#pragma once\nvoid SetClip(float near, float far);\n"
                    "void SetClipPlanes(float nearClip, float farClip); // near and far planes\n"
                    "const char* g_Text = \"near far\";\n",
                },
                {(f"{engine}/Renderer/Camera.h", 2, "L9")},
            ),
        ),
        (
            "L9: std::filesystem outside its paths fails; Platform/FileSystem*, OnyxShaderTools/ and "
            "Tools/OnyxShaderCompiler/ pass",
            tree(
                {
                    f"{engine}/Asset/AssetRegistry.cpp": pch + "#include <filesystem>\nstd::filesystem::path p;\n",
                    "Tests/Unit/Asset/RegistryTests.cpp": pch + "namespace fs = std::filesystem;\n",
                    f"{engine}/Platform/FileSystem.cpp": pch + "#include <filesystem>\nstd::filesystem::path p;\n",
                    f"{engine}/Platform/Windows/FileSystemWindows.cpp": pch + "std::filesystem::path p;\n",
                    "OnyxShaderTools/Source/OnyxShaderTools/ShaderCompiler.h": "#pragma once\n#include <filesystem>\n",
                    "Tools/OnyxShaderCompiler/Source/Main.cpp": "#include <filesystem>\n",
                },
                {
                    (f"{engine}/Asset/AssetRegistry.cpp", 2, "L9"),
                    (f"{engine}/Asset/AssetRegistry.cpp", 3, "L9"),
                    ("Tests/Unit/Asset/RegistryTests.cpp", 2, "L9"),
                },
            ),
        ),
        (
            "L9: setlocale, std::random_device, rand( and std::*_distribution fail outside Platform/SecureRandom*; "
            "member functions named rand pass",
            tree(
                {
                    f"{engine}/Scene/Spawner.cpp": pch + "std::setlocale(LC_ALL, \"C\");\nstd::random_device device;\n"
                    "int a = rand();\nstd::uniform_int_distribution<int> d;\nint b = m_Random.rand();\n",
                    f"{engine}/Platform/SecureRandom.cpp": pch + "std::random_device device;\n",
                },
                {(f"{engine}/Scene/Spawner.cpp", line, "L9") for line in (2, 3, 4, 5)},
            ),
        ),
        (
            "L9: std::source_location in a public header and std::to_chars outside Core/ fail; in a .cpp and in "
            "Core/ they pass",
            tree(
                {
                    f"{engine}/Core/Assert.h": "#pragma once\n#include <source_location>\n",
                    f"{engine}/Core/Assert.cpp": pch + "#include <source_location>\n"
                    "auto l = std::source_location::current();\n",
                    f"{engine}/Core/JSONWriter.cpp": pch + "#include <charconv>\n"
                    "auto r = std::to_chars(begin, end, 1);\n",
                    f"{engine}/Scene/Serializer.cpp": pch + "auto r = std::from_chars(begin, end, value);\n",
                },
                {(f"{engine}/Core/Assert.h", 2, "L9"), (f"{engine}/Scene/Serializer.cpp", 2, "L9")},
            ),
        ),
        (
            "L4: <sol/sol.hpp> in Tests/Vendor/VendorSmoke.cpp and Script/Internal/ScriptSol.h passes and in any "
            "other test fails; <entt/...> outside Scene/EnTT.h fails",
            tree(
                {
                    "Tests/Vendor/VendorSmoke.cpp": "#include <sol/sol.hpp>\n#include <entt/entt.hpp>\n"
                    "#include <asio.hpp>\n",
                    f"{engine}/Script/Internal/ScriptSol.h": "#pragma once\n#include <sol/sol.hpp>\n",
                    "Tests/Unit/Script/SandboxTests.cpp": pch + "#include <sol/sol.hpp>\n",
                    f"{engine}/Scene/Registry.cpp": pch + "#include <entt/entity/registry.hpp>\n",
                },
                {("Tests/Unit/Script/SandboxTests.cpp", 2, "L4"), (f"{engine}/Scene/Registry.cpp", 2, "L4")},
            ),
        ),
        (
            "L1: a quoted include outside the Onyx roots fails; test roots in tests, generated includes and system "
            "headers pass; an Onyx header in angle brackets fails",
            tree(
                {
                    f"{engine}/Core/BuildInfo.cpp": pch + _include("BuildInfo.inc") + _include("Helpers.h")
                    + "#include <Onyx/Core/Log.h>\n#include <unistd.h>\n",
                    "Tests/Unit/Core/HashTests.cpp": pch + _include("Support/Testing.h")
                    + _include("Unit/Core/Vectors.h"),
                    "OnyxPlayer/Source/Main.cpp": _include("imgui.h"),
                },
                {
                    (f"{engine}/Core/BuildInfo.cpp", 3, "L1"),
                    (f"{engine}/Core/BuildInfo.cpp", 4, "L1"),
                    ("OnyxPlayer/Source/Main.cpp", 1, "L1"),
                },
            ),
        ),
        (
            "L3: component edges: OnyxPlayer -> OnyxEditor, Onyx -> OnyxTools, Onyx -> test code and OnyxPlayer -> "
            "ImGui fail; OnyxEditor -> Onyx, OnyxTools, ImGui and the tools' edges pass",
            tree(
                {
                    "OnyxPlayer/Source/Main.cpp": _include("OnyxPlayer/PlayerApp.h")
                    + _include("OnyxEditor/App/EditorApp.h")
                    + "#include <imgui.h>\n"
                    + _include("Onyx/Runtime/Application.h"),
                    f"{engine}/Asset/Cooker.cpp": pch + _include("OnyxTools/Cook/Cooker.h")
                    + _include("Support/Testing.h"),
                    "OnyxEditor/Source/OnyxEditor/App/EditorApp.cpp": pch + _include("OnyxTools/Import/Importer.h")
                    + _include("Onyx/Scene/Scene.h")
                    + "#include <imgui.h>\n",
                    "Tools/OnyxCooker/Source/Main.cpp": _include("OnyxTools/Cook/Cooker.h")
                    + _include("OnyxCooker/Options.h"),
                    "Tools/OnyxShaderCompiler/Source/Main.cpp": _include("OnyxShaderTools/ShaderCompiler.h")
                    + _include("Onyx/Core/Log.h"),
                    "OnyxShaderTools/Source/OnyxShaderTools/ShaderCompiler.cpp": (
                        "#include <glslang/Public/ShaderLang.h>\n" + pch
                    ),
                    "Tools/Stray/Main.cpp": "int main() { return 0; }\n",
                },
                {
                    ("OnyxPlayer/Source/Main.cpp", 2, "L3"),
                    ("OnyxPlayer/Source/Main.cpp", 3, "L3"),
                    (f"{engine}/Asset/Cooker.cpp", 2, "L3"),
                    (f"{engine}/Asset/Cooker.cpp", 3, "L3"),
                    ("Tools/OnyxShaderCompiler/Source/Main.cpp", 2, "L3"),
                    ("OnyxShaderTools/Source/OnyxShaderTools/ShaderCompiler.cpp", 2, "L3"),
                    ("Tools/Stray/Main.cpp", 1, "L3"),
                },
            ),
        ),
        (
            "L10: a third-party include in a module's .cpp that Arch §4 does not list fails; the listed ones pass; "
            "Platform includes vulkan.h only in its GLFW window TU, and vulkan.hpp and vk:: appear only in O/RHI/ and "
            "Tests/ (L9, Arch D34)",
            tree(
                {
                    f"{engine}/Scene/Prefab.cpp": pch + "#include <miniaudio.h>\n#include <nlohmann/json.hpp>\n",
                    f"{engine}/Audio/AudioEngine.cpp": pch + "#include <miniaudio.h>\n#include <glm/glm.hpp>\n",
                    f"{engine}/Platform/Window.cpp": pch + "#include <vulkan/vulkan.h>\n#include <GLFW/glfw3.h>\n",
                    f"{engine}/Platform/Internal/Window/GlfwSurface.h": "#pragma once\n#include <vulkan/vulkan.h>\n",
                    f"{engine}/Platform/FileSystemProbe.cpp": pch + "#include <vulkan/vulkan.h>\n",
                    f"{engine}/Platform/GlfwDevice.cpp": pch + "#include <vulkan/vulkan.hpp>\n"
                    "void F() { vk::Device d; d.waitIdle(); }\n",
                    f"{engine}/Renderer/TextAtlas.cpp": pch + "#include <stb_truetype.h>\n#include <stb_image.h>\n",
                    f"{engine}/Renderer/Frame.cpp": pch + "void Submit(vk::Queue queue);\n",
                    f"{engine}/RHI/DeviceWait.cpp": pch + "#include <vulkan/vulkan.hpp>\n"
                    "void F() { vk::Device d; d.waitIdle(); }\n",
                    "Tests/Unit/RHI/VulkanTests.cpp": pch + "#include <vulkan/vulkan_raii.hpp>\n"
                    "vk::Instance instance;\n",
                    f"{engine}/Physics/Internal/JoltLayers.h": "#pragma once\n#include <miniaudio.h>\n",
                },
                {
                    (f"{engine}/Scene/Prefab.cpp", 2, "L10"),
                    (f"{engine}/Scene/Prefab.cpp", 3, "L10"),
                    (f"{engine}/Platform/FileSystemProbe.cpp", 2, "L10"),
                    (f"{engine}/Platform/GlfwDevice.cpp", 2, "L9"),
                    (f"{engine}/Platform/GlfwDevice.cpp", 3, "L9"),
                    (f"{engine}/Renderer/TextAtlas.cpp", 3, "L10"),
                    (f"{engine}/Renderer/Frame.cpp", 2, "L9"),
                    (f"{engine}/Physics/Internal/JoltLayers.h", 2, "L10"),
                },
            ),
        ),
        (
            "lexing: comments, string, character and raw string literals, digit separators and line splices hide "
            "nothing and invent nothing",
            tree(
                {
                    f"{engine}/Core/Lexing.cpp": pch + "// std::format and near in a comment; \\\n far continued\n"
                    "/* GetEnvironmentVariable( and\n   #ifdef _WIN32 */\n"
                    "const char* a = \"std::filesystem near(\\\" far\";\n"
                    "const char* b = R\"delim(std::format \"near\" )\" far)delim\";\n"
                    "const char c = '\"';\nconst int d = 1'000'000;\nconst char* e = u8\"rand()\";\n"
                    "float far2 = 0.0f; float g = near;\n",
                },
                {(f"{engine}/Core/Lexing.cpp", 11, "L9")},
            ),
        ),
    ]
    return cases


def _case_rules_file() -> None:
    path = REPOSITORY_ROOT / RULES_PATH
    data = path.read_bytes()
    canonical = OnyxJSON.dumps(OnyxJSON.loads(data, source=os.fspath(path))).encode("utf-8")
    _expect_equal(canonical, data, "canonical layout")
    rules = load_rules(path)
    _expect_equal(sorted(rules.l4_exempt), ["Tests/Vendor/VendorSmoke.cpp"], "L4Exempt")
    _expect("Core" in rules.modules and "Runtime" in rules.modules, "the Arch §4 modules")


def _case_invalid_rules(scratch: Path) -> None:
    good = OnyxJSON.read_file(REPOSITORY_ROOT / RULES_PATH)
    assert isinstance(good, dict)
    modules = good["Modules"]
    assert isinstance(modules, list)
    extra_module = {"MayInclude": ["Nowhere"], "Name": "Extra", "PublicThirdParty": {}, "ThirdParty": []}
    bad_token = {"AllowedIn": [], "Pattern": "(", "Reason": "x (y)"}
    restricted_module = {"MayInclude": [], "Name": "Extra", "PublicThirdParty": {}, "ThirdParty": [],
                         "ThirdPartyFiles": {"vulkan": ["Onyx/Source/Onyx/Extra/Window*.cpp"]}}
    variants: list[tuple[str, dict[str, OnyxJSON.JSONValue]]] = [
        ("has no field 'Unknown'", {**good, "Unknown": 1}),
        ("unknown module", {**good, "Modules": [*modules, extra_module]}),
        ("not a valid regular expression", {**good, "ForbiddenTokens": [bad_token]}),
        ("ThirdPartyFiles names vulkan, which the module's ThirdParty lacks",
         {**good, "Modules": [*modules, restricted_module]}),
    ]
    for fragment, document in variants:
        path = scratch / "Rules.json"
        OnyxJSON.write_file(path, document)
        try:
            load_rules(path)
        except RulesError as error:
            _expect(fragment in str(error), f"expected '{fragment}' in '{error}'")
        else:
            raise _CaseFailure(f"rules with '{fragment}' were accepted")


class _Repository:
    """A temporary git repository whose git processes read no user or system configuration."""

    def __init__(self, path: Path, environment: Mapping[str, str | None]) -> None:
        self.path = path
        self.environment = environment
        path.mkdir()
        self.git("init", "--quiet")

    def git(self, *args: str) -> str:
        return OnyxGit.run_git([*OnyxGit.SELF_TEST_GIT_OPTIONS, *args], self.path, env=self.environment)

    def write(self, files: Mapping[str, str]) -> None:
        _write_tree(self.path, files)

    def run_script(self, *args: str) -> subprocess.CompletedProcess[str]:
        environment = dict(os.environ)
        for key, value in self.environment.items():
            if value is None:
                environment.pop(key, None)
            else:
                environment[key] = value
        return subprocess.run(
            [sys.executable, os.fspath(Path(__file__).resolve()), "--root", os.fspath(self.path), *args],
            cwd=self.path,
            env=environment,
            capture_output=True,
            text=True,
            check=False,
        )


def _case_command_line(scratch: Path) -> None:
    home = scratch / "Home"
    home.mkdir(exist_ok=True)
    repository = _Repository(scratch / "Repository", OnyxGit.isolated_git_environment(home))
    rules_text = (REPOSITORY_ROOT / RULES_PATH).read_text(encoding="utf-8")
    repository.write(
        {
            "Scripts/LayeringRules.json": rules_text,
            f"{_ENGINE}/Core/Hash.cpp": '#include "oxpch.h"\n#include "Onyx/Core/Hash.h"\n',
            f"{_ENGINE}/Core/Hash.h": "#pragma once\n#include <cstdint>\n",
            "Vendor/Integration/Impl.cpp": '#include "Generated.inc"\nfloat near;\n',
            "docs/Notes.md": "#include \"Nowhere.h\"\n",
        }
    )
    repository.git("add", "--all")
    repository.git("commit", "--quiet", "--no-verify", "-m", "Base")
    clean = repository.run_script()
    _expect_equal(clean.returncode, 0, f"exit code of a clean tree ({clean.stdout}{clean.stderr})")
    _expect("2 files clean" in clean.stdout, f"summary of a clean tree: {clean.stdout!r}")
    repository.write({f"{_ENGINE}/Platform/Window.cpp": '#include "oxpch.h"\n#include "Onyx/Scene/Scene.h"\n'})
    unstaged = repository.run_script("--staged")
    _expect_equal(unstaged.returncode, 0, "--staged ignores an untracked file")
    full = repository.run_script()
    _expect_equal(full.returncode, 1, "an untracked violation fails the full run")
    expected_line = (
        f"{_ENGINE}/Platform/Window.cpp:2: [L2] Platform includes Onyx/Scene/Scene.h; allowed: Core (Arch §4)"
    )
    _expect(expected_line in full.stdout.splitlines(), f"diagnostic format: {full.stdout!r}")
    repository.git("add", "--all")
    staged = repository.run_script("--staged")
    _expect_equal(staged.returncode, 1, "--staged checks a staged violation")
    _expect(staged.stdout.startswith(expected_line), f"--staged output: {staged.stdout!r}")
    narrowed = repository.run_script(os.fspath(repository.path / _ENGINE / "Core"))
    _expect_equal(narrowed.returncode, 0, "a PATH narrows the selection")
    changed = repository.run_script("--changed", "--base", "main")
    _expect_equal(changed.returncode, 1, "--changed checks the change against main")
    _expect_equal(changed.stdout.count("[L2]"), 1, "--changed reports only the changed file")
    missing_base = repository.run_script("--changed", "--base", "NoSuchBranch")
    _expect_equal(missing_base.returncode, 2, "an unknown --base is a usage error")
    missing_path = repository.run_script("Missing/Path")
    _expect_equal(missing_path.returncode, 2, "a missing PATH is a usage error")
    not_root = repository.run_script("--root", os.fspath(repository.path / "Onyx"))
    _expect_equal(not_root.returncode, 2, "a --root below the top level is a usage error")


def _case_scratch_parent(scratch: Path) -> None:
    fallback = REPOSITORY_ROOT / "build" / "Tmp"
    _expect_equal(OnyxGit.scratch_parent({}), fallback, "the scratch parent without TMPDIR")
    outside = os.path.normpath(REPOSITORY_ROOT.parent / "OutsideTheRepository")
    _expect_equal(OnyxGit.scratch_parent({"TMPDIR": outside}), fallback, "a TMPDIR outside the repository")
    if scratch.resolve().is_relative_to(REPOSITORY_ROOT.resolve()):
        inside = OnyxGit.scratch_parent({"TMPDIR": os.fspath(scratch)})
        _expect_equal(inside, scratch.resolve(), "a TMPDIR inside the repository")


def _run_self_test() -> int:
    try:
        rules = load_rules(REPOSITORY_ROOT / RULES_PATH)
    except RulesError as error:
        print(f"FAIL the committed rules load: {error}")
        print("CheckLayering self-test: 0 cases run")
        return 1
    scratch = Path(tempfile.mkdtemp(prefix="CheckLayeringSelfTest-", dir=OnyxGit.scratch_parent()))
    cases = _cases(rules, scratch)
    cases.append(("the committed Scripts/LayeringRules.json is canonical and complete", _case_rules_file))
    cases.append(("an invalid rules document is rejected with its pointer", lambda: _case_invalid_rules(scratch)))
    cases.append(
        (
            "command line: exit codes, diagnostic format, --staged, --changed, PATH, --root",
            lambda: _case_command_line(scratch),
        )
    )
    cases.append(("--self-test scratch: TMPDIR only inside the repository", lambda: _case_scratch_parent(scratch)))
    failures = 0
    try:
        home = scratch / "Home"
        home.mkdir()
        # Every git process of the self-test, also those the cases start indirectly, reads no user or system
        # configuration.
        with OnyxGit.applied_environment(OnyxGit.isolated_git_environment(home)):
            failures = _run_cases(cases)
    finally:
        OnyxGit.remove_tree(scratch)
    print(f"CheckLayering self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return 1 if failures else 0


def _run_cases(cases: Sequence[tuple[str, Callable[[], None]]]) -> int:
    """Runs every case, printing one PASS or FAIL line each; returns the number of failures."""
    failures = 0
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
    return failures


if __name__ == "__main__":
    sys.exit(main())
