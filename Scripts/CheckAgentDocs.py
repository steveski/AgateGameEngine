#!/usr/bin/env python3
"""CheckAgentDocs: the agent-document lint, CTest "Lint: AgentDocs" (docs/Architecture.md §17.1, §17.2, D48, D112;
docs/Design/Testing.md §9.5a).

The structure mode (the default) checks the agent documents of a checkout against Scripts/AgentDocsRules.json (Type
AgentDocsRules: the hard-rule sentences of Arch §17.1, the required headings, the line limits, the skill table of Arch
§17.2 with each skill's owning work package and frontmatter requirements, the project template's own rules, and
PlannedScripts and PlannedCommands, Arch D112). It fails on:
- AGENTS.md missing or longer than Agents.MaximumLines (200), a required "## " section heading missing, a first "## "
  section other than the hard rules, or a hard rule that is not exactly its item of that section's numbered list:
  item k (written 'k.' or 'k)', with its continuation lines and every indented line after it up to the next item,
  after a blank line too: a continuation paragraph, a fenced block or an indented heading of any level, which ends
  the section only where no item is open) must equal hard rule k after every whitespace run of both texts has become
  one space, so line breaks and list indentation do not matter, while a qualifier, an exception appended to its text
  or in an indented paragraph or heading of its own, and a missing, repeated or extra item each fail (text that ends
  an item, a first-column heading or fence or a first-column line after a blank line, belongs to no rule and is
  compared with none, the paragraph after the list as much as such text between two rules, which reviews check);
- CLAUDE.md missing or without the line "@AGENTS.md" outside code blocks;
- a skill directory .claude/skills/<name>/ without SKILL.md; a SKILL.md with Skills.LinesBelow (150) lines or more,
  without YAML frontmatter that starts on its first line, with frontmatter this script cannot read, whose "name" is
  not <name>, whose "description" is empty, or without a key or value that its row of the skill table requires
  ("paths" for onyx-code-style, "disable-model-invocation: true" for onyx-vendor-update);
- a skill of the table missing although its owning work package appears in a 'Work-Package:' trailer on main (a
  checkout without a main branch is an environment error, exit 4);
- once the project template exists (OnyxEditor/Resources/ProjectTemplate/): its AGENTS.md longer than 120 lines or
  without one of the template's own headings (never the engine's hard rules or headings), its CLAUDE.md without the
  line "@AGENTS.md", and any copy of the onyx-make-game skill under it (the build copies the repository skill);
- a Scripts/<Name>.py path in a code span or fenced code block of these documents (AGENTS.md, CLAUDE.md, every
  Markdown file of every skill directory and the template's agent files) that does not exist, unless PlannedScripts
  lists it with a work package that is not on main yet, and a flag written after an existing script's path in the
  same command (up to a '|', '||', '&&' or ';' outside square brackets, or the next script path) that the output of
  'python3 <script> --help' does not contain as a whole word.

The rules document, read strictly (an unknown key is an error): {Agents {Path, MaximumLines, RequiredHeadings[],
HardRulesHeading, HardRules[]}, Claude {Path, RequiredLine}, Skills {Directory, LinesBelow, RequiredKeys[], Table
{<skill>: {WorkPackage, RequiredKeys[] (optional), RequiredValues {<key>: <boolean or string>} (optional)}}}, Template
{Directory, AgentsPath, ClaudePath, MaximumLines, RequiredHeadings[], RequiredLine, ForbiddenSkill}, PlannedScripts
{<Scripts/Name.py>: <N.k>}, PlannedCommands {<domain.verb>: <N.k>}, FormatVersion 1, Type "AgentDocsRules"}. A
WorkPackage, PlannedScripts or PlannedCommands value is an N.k work package (Arch D76); a planned entry counts until
that value appears in a 'Work-Package:' trailer on main. PlannedCommands serves the references mode.

Frontmatter is read as the YAML subset that skills use: top-level "key: value" lines; plain, single-quoted and
double-quoted scalars (a plain scalar continues on more-indented lines); block ("- item") and one-line flow ("[a, b]")
sequences of scalars; literal and folded block scalars ("|", ">"); full-line comments. Anything else is reported, and
so is every construct whose YAML meaning differs from what it looks like: a plain value containing ': ' or ' #',
starting with '@', '`' or '%', and tab indentation. Claude Code reads a skill whose frontmatter does not parse as YAML
with no fields at all, so such a skill would lose its name and description.

The references mode ('references --editor EXE --player EXE', Lint: AgentDocs references, which WP 4.3 registers once
'OnyxEditor docs export' exists; Design/Testing.md §9.5a) runs 'EXE docs export --out <scratch>' into a scratch
directory inside the repository ($TMPDIR when that lies inside it, else build/Tmp/; removed afterwards), reads the
command names of its commands.json (Commands[].Name of the rpc.discover result) and its MCPInstructions.md (the served
MCP instructions, Design/Automation.md §11.3), and runs 'EDITOR --help' and 'PLAYER --help'. Over the code spans and
fenced blocks of the same documents (AGENTS.md, CLAUDE.md, every Markdown file of every skill directory, the template's
AGENTS.md, CLAUDE.md and the Markdown files under its .claude/) and every word of MCPInstructions.md, it fails on:
- an MCP tool name, written mcp__onyx__<domain>_<verb> or as '<domain>_<verb>' of a command domain (the domains of
  commands.json and PlannedCommands), and a '<domain>.<verb>' command name of such a domain, whose command
  '<domain>.<verb>' (the first '_' read as '.') commands.json lacks, unless PlannedCommands lists it with a work
  package not yet on main (a planned command whose work package has merged must exist);
- a flag written after OnyxEditor or OnyxPlayer (a path ending in either name, '.exe' allowed) in the same command, as
  for script flags, that the executable's --help does not contain as a whole word.
An executable that cannot be started or does not finish is exit 4; a failed docs export or --help, or a commands.json
without Commands[].Name, is a finding.

Usage:
    python3 Scripts/CheckAgentDocs.py [structure] [--root DIR]
                                              check the agent documents of DIR (default: this script's repository);
                                              DIR must lie in a git working tree, whose main branch gives the merged
                                              work packages
    python3 Scripts/CheckAgentDocs.py references --editor EXE --player EXE [--root DIR]
                                              check the commands, MCP tool names and executable flags that the agent
                                              documents and the MCP instructions cite (Lint: AgentDocs references)
    python3 Scripts/CheckAgentDocs.py --self-test
                                              run the self-test (offline; its temporary repositories lie under $TMPDIR
                                              when that names a directory inside the repository, else under
                                              build/Tmp/, and never read a user or system git configuration)

Output: one line per violation, '<path>:<line>: [<Rule>] <message>' (the line only where one applies), then a
summary line.

Exit codes:
    0  the documents pass (or the self-test passed)
    1  a violation, an unreadable or invalid Scripts/AgentDocsRules.json, a failed docs export or --help, or a failed
       self-test case
    2  usage error (the references mode without --editor and --player included)
    4  environment: git is missing, DIR lies in no git working tree or has no main branch, or an executable of the
       references mode cannot be started or does not finish
"""

import argparse
import bisect
import os
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap
from collections.abc import Callable, Iterable, Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Final

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/CheckAgentDocs.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

# Running a script must leave no Scripts/__pycache__/ behind (Arch §16.1), also outside CTest.
sys.dont_write_bytecode = True

_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxGit  # noqa: E402
import OnyxJSON  # noqa: E402

_REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent

RULES_PATH: Final = "Scripts/AgentDocsRules.json"
RULES_TYPE: Final = "AgentDocsRules"
RULES_FORMAT_VERSION: Final = 1
MAIN_REF: Final = "main"
SKILL_FILE_NAME: Final = "SKILL.md"
HELP_TIMEOUT_SECONDS: Final = 60

EXIT_CLEAN: Final = 0
EXIT_VIOLATIONS: Final = 1
EXIT_USAGE: Final = 2
EXIT_ENVIRONMENT: Final = 4

_SCRIPT_PATH_PATTERN: Final = re.compile(
    r"(?<![^\s\"'(=\[{])(?:\./)?(Scripts/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*\.py)(?![\w-])(?!\.\w)"
)
_PLANNED_SCRIPT_PATTERN: Final = re.compile(r"Scripts/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*\.py")
_COMMAND_NAME_PATTERN: Final = re.compile(r"[a-z]+\.[a-z][a-z_]*")
_SKILL_NAME_PATTERN: Final = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")
_FRONTMATTER_KEY_PATTERN: Final = re.compile(r"[a-z][a-z0-9_-]*")
_LONG_FLAG_PATTERN: Final = re.compile(r"--[A-Za-z0-9][A-Za-z0-9-]*")
_COMMAND_OPERATORS: Final = frozenset({"|", "||", "&&", ";", "&"})
_TOKEN_PUNCTUATION: Final = "[](){}\"'`,"

_FENCE_PATTERN: Final = re.compile(r"^\s*(`{3,}|~{3,})(.*)$")
_HEADING_PATTERN: Final = re.compile(r"^ {0,3}(#{1,6})(?:[ \t]+(.*?))?(?:[ \t]+#+)?[ \t]*$")
_LIST_ITEM_PATTERN: Final = re.compile(r"^\s*(?:[-*+]|\d{1,9}[.)])(?:\s|$)")
_TABLE_ROW_PATTERN: Final = re.compile(r"^\s*\|")

_FRONTMATTER_KEY_LINE: Final = re.compile(r"([A-Za-z0-9_][A-Za-z0-9_.-]*)[ ]*:(?:[ ]+(.*?))?[ ]*")
_BLOCK_SCALAR_HEADER: Final = re.compile(r"([|>])(?:([+-])([1-9])?|([1-9])([+-])?)?(?:[ ]+#.*)?")
_TRUE_WORDS: Final = frozenset({"true", "yes", "on", "1"})
_FALSE_WORDS: Final = frozenset({"false", "no", "off", "0"})
_DOUBLE_QUOTED_ESCAPES: Final = {
    "0": "\0",
    "a": "\a",
    "b": "\b",
    "t": "\t",
    "\t": "\t",
    "n": "\n",
    "v": "\v",
    "f": "\f",
    "r": "\r",
    "e": "\x1b",
    " ": " ",
    '"': '"',
    "/": "/",
    "\\": "\\",
    "N": "\x85",
    "_": "\xa0",
    "L": "\u2028",
    "P": "\u2029",
}
_HEX_ESCAPE_WIDTHS: Final = {"x": 2, "u": 4, "U": 8}

FrontmatterValue = str | list[str] | None


class EnvironmentProblem(Exception):
    """The checkout cannot be checked: git is missing, or the root lies in no git working tree (exit 4)."""


# ----------------------------------------------------------------------------------------------------------------------
# Findings


@dataclass(frozen=True)
class Finding:
    """One violation: the repository-relative path, the 1-based line (None when no line applies), a rule name and the
    message."""

    path: str
    line: int | None
    rule: str
    message: str

    def __str__(self) -> str:
        location = f"{self.path}:{self.line}" if self.line else self.path
        return f"{location}: [{self.rule}] {self.message}"


# ----------------------------------------------------------------------------------------------------------------------
# Rules (Scripts/AgentDocsRules.json)


@dataclass(frozen=True)
class AgentsRules:
    path: str
    maximum_lines: int
    required_headings: tuple[str, ...]
    hard_rules_heading: str
    hard_rules: tuple[str, ...]


@dataclass(frozen=True)
class ClaudeRules:
    path: str
    required_line: str


@dataclass(frozen=True)
class SkillRow:
    """One row of the skill table of Arch §17.2."""

    name: str
    work_package: str
    required_keys: tuple[str, ...]
    required_values: Mapping[str, bool | str]


@dataclass(frozen=True)
class SkillRules:
    directory: str
    lines_below: int
    required_keys: tuple[str, ...]
    table: tuple[SkillRow, ...]


@dataclass(frozen=True)
class TemplateRules:
    directory: str
    agents_path: str
    claude_path: str
    maximum_lines: int
    required_headings: tuple[str, ...]
    required_line: str
    forbidden_skill: str


@dataclass(frozen=True)
class Rules:
    agents: AgentsRules
    claude: ClaudeRules
    skills: SkillRules
    template: TemplateRules
    planned_scripts: Mapping[str, str]
    planned_commands: Mapping[str, str]


def normalize_whitespace(text: str) -> str:
    """Collapses every run of whitespace into one space and strips both ends (the hard-rule comparison)."""
    return " ".join(text.split())


def _relative_path(reader: OnyxJSON.ObjectReader, key: str) -> str:
    value = reader.get(key, str)
    parts = value.split("/")
    if not value or value.startswith("/") or "\\" in value or any(part in ("", ".", "..") for part in parts):
        raise reader.error(f"{reader.owner}.{key} must be a relative path with '/' separators, not '{value}'", key)
    return value


def _positive_integer(reader: OnyxJSON.ObjectReader, key: str) -> int:
    value = reader.get(key, int)
    if value < 1:
        raise reader.error(f"{reader.owner}.{key} must be a positive integer", key)
    return value


def _text_list(reader: OnyxJSON.ObjectReader, key: str, pattern: re.Pattern[str] | None = None) -> tuple[str, ...]:
    """A non-empty array of distinct non-empty strings, each matching pattern when one is given."""
    items = reader.get(key, list)
    if not items:
        raise reader.error(f"{reader.owner}.{key} must not be empty", key)
    for index, item in enumerate(items):
        if not isinstance(item, str) or not item.strip():
            raise reader.error(f"{reader.owner}.{key} holds non-empty strings only", key, index)
        if pattern is not None and pattern.fullmatch(item) is None:
            raise reader.error(f"{reader.owner}.{key} has the malformed entry '{item}'", key, index)
        if item in items[:index]:
            raise reader.error(f"{reader.owner}.{key} lists '{item}' twice", key, index)
    return tuple(items)


def _work_package_map(
    reader: OnyxJSON.ObjectReader, key: str, pattern: re.Pattern[str], what: str
) -> dict[str, str]:
    """An object mapping names that match pattern to N.k work-package values (Arch D76)."""
    members = reader.get(key, dict)
    for name, value in members.items():
        if pattern.fullmatch(name) is None:
            raise reader.error(f"{reader.owner}.{key}: '{name}' is not {what}", key, name)
        if not isinstance(value, str) or not _is_work_package_index(value):
            raise reader.error(f"{reader.owner}.{key}.{name} must be an N.k work package such as \"4.6\"", key, name)
    return dict(members)


def _is_work_package_index(value: str) -> bool:
    """True for an N.k value of Arch D76 (the squash of a work package)."""
    return OnyxGit.is_work_package(value) and OnyxGit.work_package_kind(value) == "wp"


def _read_agents_rules(value: Any, source: str) -> AgentsRules:
    reader = OnyxJSON.ObjectReader(value, "Agents", pointer="/Agents", source=source)
    path = _relative_path(reader, "Path")
    maximum_lines = _positive_integer(reader, "MaximumLines")
    headings = _text_list(reader, "RequiredHeadings")
    hard_rules_heading = reader.get("HardRulesHeading", str)
    if hard_rules_heading not in headings:
        raise reader.error("Agents.HardRulesHeading must be one of Agents.RequiredHeadings", "HardRulesHeading")
    hard_rules = _text_list(reader, "HardRules")
    normalized = [normalize_whitespace(rule) for rule in hard_rules]
    if len(set(normalized)) != len(normalized):
        raise reader.error("Agents.HardRules holds two sentences that differ only in whitespace", "HardRules")
    reader.finish()
    return AgentsRules(path, maximum_lines, headings, hard_rules_heading, hard_rules)


def _read_claude_rules(value: Any, source: str) -> ClaudeRules:
    reader = OnyxJSON.ObjectReader(value, "Claude", pointer="/Claude", source=source)
    path = _relative_path(reader, "Path")
    required_line = reader.get("RequiredLine", str)
    if not required_line.strip() or required_line != required_line.strip():
        raise reader.error("Claude.RequiredLine must be non-empty text without surrounding spaces", "RequiredLine")
    reader.finish()
    return ClaudeRules(path, required_line)


def _read_skill_row(name: str, value: Any, pointer: str, source: str) -> SkillRow:
    reader = OnyxJSON.ObjectReader(value, f"Skills.Table.{name}", pointer=pointer, source=source)
    work_package = reader.get("WorkPackage", str)
    if not _is_work_package_index(work_package):
        raise reader.error(f"Skills.Table.{name}.WorkPackage must be an N.k work package", "WorkPackage")
    required_keys: tuple[str, ...] = ()
    if reader.has("RequiredKeys"):
        required_keys = _text_list(reader, "RequiredKeys", _FRONTMATTER_KEY_PATTERN)
    required_values: dict[str, bool | str] = {}
    if reader.has("RequiredValues"):
        members = reader.get("RequiredValues", dict)
        if not members:
            raise reader.error(f"Skills.Table.{name}.RequiredValues must not be empty", "RequiredValues")
        for key, expected in members.items():
            if _FRONTMATTER_KEY_PATTERN.fullmatch(key) is None:
                raise reader.error(f"'{key}' is not a frontmatter key", "RequiredValues", key)
            if not isinstance(expected, (bool, str)):
                raise reader.error("a required value is a boolean or a string", "RequiredValues", key)
            required_values[key] = expected
    reader.finish()
    return SkillRow(name, work_package, required_keys, required_values)


def _read_skill_rules(value: Any, source: str) -> SkillRules:
    reader = OnyxJSON.ObjectReader(value, "Skills", pointer="/Skills", source=source)
    directory = _relative_path(reader, "Directory")
    lines_below = _positive_integer(reader, "LinesBelow")
    required_keys = _text_list(reader, "RequiredKeys", _FRONTMATTER_KEY_PATTERN)
    for key in ("description", "name"):
        if key not in required_keys:
            raise reader.error(f"Skills.RequiredKeys must hold '{key}' (Arch §17.1)", "RequiredKeys")
    table_value = reader.get("Table", dict)
    if not table_value:
        raise reader.error("Skills.Table must not be empty", "Table")
    rows: list[SkillRow] = []
    for name, row_value in table_value.items():
        if _SKILL_NAME_PATTERN.fullmatch(name) is None:
            raise reader.error(f"'{name}' is not a skill directory name", "Table", name)
        rows.append(_read_skill_row(name, row_value, reader.child("Table", name), source))
    reader.finish()
    return SkillRules(directory, lines_below, required_keys, tuple(rows))


def _read_template_rules(value: Any, source: str) -> TemplateRules:
    reader = OnyxJSON.ObjectReader(value, "Template", pointer="/Template", source=source)
    directory = _relative_path(reader, "Directory")
    agents_path = _relative_path(reader, "AgentsPath")
    claude_path = _relative_path(reader, "ClaudePath")
    for key, path in (("AgentsPath", agents_path), ("ClaudePath", claude_path)):
        if not path.startswith(f"{directory}/"):
            raise reader.error(f"Template.{key} must lie under Template.Directory", key)
    maximum_lines = _positive_integer(reader, "MaximumLines")
    headings = _text_list(reader, "RequiredHeadings")
    required_line = reader.get("RequiredLine", str)
    if not required_line.strip() or required_line != required_line.strip():
        raise reader.error("Template.RequiredLine must be non-empty text without surrounding spaces", "RequiredLine")
    forbidden_skill = reader.get("ForbiddenSkill", str)
    if _SKILL_NAME_PATTERN.fullmatch(forbidden_skill) is None:
        raise reader.error("Template.ForbiddenSkill must be a skill directory name", "ForbiddenSkill")
    reader.finish()
    return TemplateRules(directory, agents_path, claude_path, maximum_lines, headings, required_line, forbidden_skill)


def read_rules(root: Path) -> Rules:
    """Reads and validates <root>/Scripts/AgentDocsRules.json strictly; raises OnyxJSON.JSONError (unknown keys, wrong
    kinds, malformed entries) or OSError."""
    path = root / RULES_PATH
    reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), RULES_TYPE, source=RULES_PATH)
    if reader.get("Type", str) != RULES_TYPE:
        raise reader.error(f"Type must be '{RULES_TYPE}'", "Type")
    if reader.get("FormatVersion", int) != RULES_FORMAT_VERSION:
        raise reader.error(f"FormatVersion must be {RULES_FORMAT_VERSION}", "FormatVersion")
    rules = Rules(
        agents=_read_agents_rules(reader.get("Agents", dict), RULES_PATH),
        claude=_read_claude_rules(reader.get("Claude", dict), RULES_PATH),
        skills=_read_skill_rules(reader.get("Skills", dict), RULES_PATH),
        template=_read_template_rules(reader.get("Template", dict), RULES_PATH),
        planned_scripts=_work_package_map(
            reader, "PlannedScripts", _PLANNED_SCRIPT_PATTERN, "a Scripts/<Name>.py path"
        ),
        planned_commands=_work_package_map(reader, "PlannedCommands", _COMMAND_NAME_PATTERN, "a domain.verb command"),
    )
    reader.finish()
    return rules


# ----------------------------------------------------------------------------------------------------------------------
# Markdown: fences, headings, code spans


TEXT_LINE: Final = 0
FENCE_LINE: Final = 1
CODE_LINE: Final = 2


@dataclass(frozen=True)
class Document:
    """A Markdown document: its repository-relative path, its lines (without line endings) and each line's kind
    (TEXT_LINE, FENCE_LINE for a fence marker, CODE_LINE inside a fenced code block)."""

    path: str
    lines: tuple[str, ...]
    kinds: tuple[int, ...]


@dataclass(frozen=True)
class Heading:
    level: int
    text: str
    line: int


@dataclass(frozen=True)
class CodeSpan:
    """The text of an inline code span or of one line of a fenced code block, and its 1-based line."""

    line: int
    text: str


def classify_lines(lines: Sequence[str]) -> tuple[int, ...]:
    """The kind of every line: fences open with three or more backticks or tildes (any indentation, so fences inside
    list items count) and close with a run of the same character at least as long and nothing after it; an unclosed
    fence runs to the end."""
    kinds: list[int] = []
    fence: str | None = None
    for line in lines:
        match = _FENCE_PATTERN.match(line)
        if fence is None:
            if match is not None and not (match.group(1)[0] == "`" and "`" in match.group(2)):
                fence = match.group(1)
                kinds.append(FENCE_LINE)
            else:
                kinds.append(TEXT_LINE)
        elif (
            match is not None
            and match.group(1)[0] == fence[0]
            and len(match.group(1)) >= len(fence)
            and not match.group(2).strip()
        ):
            fence = None
            kinds.append(FENCE_LINE)
        else:
            kinds.append(CODE_LINE)
    return tuple(kinds)


def make_document(path: str, text: str) -> Document:
    lines = tuple(text.splitlines())
    return Document(path, lines, classify_lines(lines))


def find_headings(document: Document) -> list[Heading]:
    """Every ATX heading outside fenced code blocks."""
    headings: list[Heading] = []
    for index, line in enumerate(document.lines):
        if document.kinds[index] != TEXT_LINE:
            continue
        match = _HEADING_PATTERN.match(line)
        if match is not None:
            headings.append(Heading(len(match.group(1)), (match.group(2) or "").strip(), index + 1))
    return headings


def section_text(document: Document, headings: Sequence[Heading], heading: Heading) -> str:
    """The lines after heading up to the next heading of the same or a higher level."""
    end = len(document.lines)
    for other in headings:
        if other.line > heading.line and other.level <= heading.level:
            end = other.line - 1
            break
    return "\n".join(document.lines[heading.line : end])


def _inline_code_spans(block: Sequence[tuple[int, str]]) -> list[CodeSpan]:
    """The CommonMark code spans of one block of text lines: a backtick run opens a span that the next run of exactly
    the same length closes (an unmatched run is literal text, and a backslash escapes a backtick outside spans); line
    breaks inside a span become spaces, and one space is stripped from both ends when both are spaces."""
    if not block:
        return []
    text = "\n".join(line for _, line in block)
    offsets: list[int] = []
    position = 0
    for _, line in block:
        offsets.append(position)
        position += len(line) + 1
    spans: list[CodeSpan] = []
    index = 0
    length = len(text)
    while index < length:
        character = text[index]
        if character == "\\" and index + 1 < length and text[index + 1] == "`":
            index += 2
            continue
        if character != "`":
            index += 1
            continue
        run_end = index
        while run_end < length and text[run_end] == "`":
            run_end += 1
        run = run_end - index
        closing = -1
        search = run_end
        while search < length:
            if text[search] != "`":
                search += 1
                continue
            candidate_end = search
            while candidate_end < length and text[candidate_end] == "`":
                candidate_end += 1
            if candidate_end - search == run:
                closing = search
                break
            search = candidate_end
        if closing < 0:
            index = run_end
            continue
        content = text[run_end:closing].replace("\n", " ")
        if len(content) >= 2 and content[0] == " " and content[-1] == " " and content.strip(" "):
            content = content[1:-1]
        spans.append(CodeSpan(block[bisect.bisect_right(offsets, index) - 1][0], content))
        index = closing + run
    return spans


def find_code_spans(document: Document) -> list[CodeSpan]:
    """Every inline code span and every line of every fenced code block. Inline spans never cross a blank line, a
    fence, a heading, a table row or the start of a list item."""
    spans: list[CodeSpan] = []
    block: list[tuple[int, str]] = []

    def flush() -> None:
        spans.extend(_inline_code_spans(block))
        block.clear()

    for index, line in enumerate(document.lines):
        kind = document.kinds[index]
        if kind == CODE_LINE:
            flush()
            spans.append(CodeSpan(index + 1, line))
            continue
        if kind == FENCE_LINE or not line.strip():
            flush()
            continue
        if _HEADING_PATTERN.match(line) is not None or _TABLE_ROW_PATTERN.match(line) is not None:
            flush()
            block.append((index + 1, line))
            flush()
            continue
        if _LIST_ITEM_PATTERN.match(line) is not None:
            flush()
        block.append((index + 1, line))
    flush()
    return spans


@dataclass(frozen=True)
class NumberedItem:
    """An item of an ordered Markdown list: its written number, its 1-based line and its text with every whitespace
    run made one space (continuation lines joined)."""

    number: int
    line: int
    text: str


_NUMBERED_ITEM_PATTERN: Final = re.compile(r" {0,3}([0-9]{1,9})[.)][ \t]+(\S.*)")


def numbered_items(document: Document, heading: Heading) -> list[NumberedItem]:
    """The ordered-list items of the section under heading: an item starts with '<number>.' or '<number>)' outside
    fenced code blocks and runs up to the next item. It holds its continuation lines and every indented line that
    follows, after a blank line too: a continuation paragraph, a fenced code block or an indented heading of any level,
    which Markdown renders inside the item once it is indented to the item's content and which a reader of the raw
    text takes for part of the item at any indentation. A heading or a fence that opens in the first column ends the
    item, and so does any line that starts in the first column after a blank line. The section ends at the next
    heading of its level or a higher one that no item holds: one in the first column, or an indented one where no item
    is open (after a first-column paragraph, say), so an indented '## ' heading below an item joins that item instead
    of ending the section before the item's scan sees it."""
    items: list[NumberedItem] = []
    current: tuple[int, int, list[str]] | None = None
    after_blank = False
    in_fence = False
    fence_in_item = False

    def flush() -> None:
        if current is not None:
            items.append(NumberedItem(current[0], current[1], normalize_whitespace(" ".join(current[2]))))

    for index in range(heading.line, len(document.lines)):
        line = document.lines[index]
        kind = document.kinds[index]
        if in_fence:  # a line of an open fenced code block, its closing fence included
            if fence_in_item and current is not None:
                current[2].append(line)
            in_fence = kind != FENCE_LINE
            continue
        if not line.strip():
            after_blank = True
            continue
        indented = line[0] in " \t"
        title = _HEADING_PATTERN.match(line)
        if title is not None and len(title.group(1)) <= heading.level and (current is None or not indented):
            break  # the next section's heading, which no item holds
        if kind == FENCE_LINE:  # an opening fence
            in_fence = True
            fence_in_item = current is not None and indented
            if fence_in_item and current is not None:
                current[2].append(line)
            else:
                flush()
                current = None
        elif (match := _NUMBERED_ITEM_PATTERN.fullmatch(line.rstrip())) is not None:
            flush()
            current = (int(match.group(1)), index + 1, [match.group(2)])
        elif current is not None and (indented or (not after_blank and title is None)):
            current[2].append(line)
        else:
            flush()
            current = None
        after_blank = False
    flush()
    return items


def has_line(document: Document, wanted: str) -> bool:
    """True when a line outside fenced code blocks, stripped of surrounding whitespace, equals wanted."""
    return any(kind == TEXT_LINE and line.strip() == wanted for line, kind in zip(document.lines, document.kinds))


# ----------------------------------------------------------------------------------------------------------------------
# Frontmatter (the YAML subset of the module documentation)


class FrontmatterError(ValueError):
    """The frontmatter of a skill cannot be read; line is 1-based."""

    def __init__(self, line: int, message: str) -> None:
        super().__init__(message)
        self.line = line
        self.message = message


@dataclass(frozen=True)
class Frontmatter:
    """The top-level keys of a frontmatter block with their values (str, list of str, or None for an empty value) and
    their 1-based lines."""

    values: Mapping[str, FrontmatterValue]
    lines: Mapping[str, int]


def _check_plain_text(text: str, line: int) -> None:
    """Rejects plain scalar text whose YAML reading would differ from its look."""
    if ": " in text or text.endswith(":"):
        raise FrontmatterError(
            line, "a plain value must not contain ': ' or end with ':' (YAML reads a mapping there); quote the value"
        )
    if " #" in text or "\t#" in text:
        raise FrontmatterError(
            line, "a plain value must not contain ' #' (YAML starts a comment there); quote the value"
        )


def _plain_scalar(text: str, line: int) -> str:
    if not text:
        return ""
    first = text[0]
    if first in "@`%":
        raise FrontmatterError(line, f"a plain value cannot start with '{first}' (reserved in YAML); quote the value")
    if first in "&*!":
        raise FrontmatterError(line, "YAML anchors, aliases and tags are not supported in skill frontmatter")
    if first in "{}[]":
        raise FrontmatterError(line, f"a plain value cannot start with '{first}'; quote the value")
    if first in "-?:" and (len(text) == 1 or text[1] in " \t"):
        raise FrontmatterError(line, f"'{first} ' starts a YAML indicator here; quote the value")
    _check_plain_text(text, line)
    return text


def _double_quoted(text: str, line: int) -> tuple[str, str]:
    """Parses the double-quoted scalar at the start of text; returns the value and the text after it."""
    characters: list[str] = []
    index = 1
    while index < len(text):
        character = text[index]
        if character == '"':
            return "".join(characters), text[index + 1 :]
        if character != "\\":
            characters.append(character)
            index += 1
            continue
        if index + 1 >= len(text):
            raise FrontmatterError(line, "a double-quoted value must end on its line")
        escape = text[index + 1]
        if escape in _DOUBLE_QUOTED_ESCAPES:
            characters.append(_DOUBLE_QUOTED_ESCAPES[escape])
            index += 2
            continue
        width = _HEX_ESCAPE_WIDTHS.get(escape)
        digits = text[index + 2 : index + 2 + width] if width else ""
        if not width or len(digits) != width or not all(digit in "0123456789abcdefABCDEF" for digit in digits):
            raise FrontmatterError(line, f"unknown or incomplete escape '\\{escape}' in a double-quoted value")
        code = int(digits, 16)
        if code > 0x10FFFF or 0xD800 <= code <= 0xDFFF:
            raise FrontmatterError(line, f"the escape '\\{escape}{digits}' names no Unicode scalar value")
        characters.append(chr(code))
        index += 2 + width
    raise FrontmatterError(line, "a double-quoted value must end on its line")


def _single_quoted(text: str, line: int) -> tuple[str, str]:
    """Parses the single-quoted scalar at the start of text ('' is a quote); returns the value and the rest."""
    characters: list[str] = []
    index = 1
    while index < len(text):
        character = text[index]
        if character == "'":
            if index + 1 < len(text) and text[index + 1] == "'":
                characters.append("'")
                index += 2
                continue
            return "".join(characters), text[index + 1 :]
        characters.append(character)
        index += 1
    raise FrontmatterError(line, "a single-quoted value must end on its line")


def _after_quoted(rest: str, line: int) -> None:
    if rest.strip() and not (rest[0] in " \t" and rest.lstrip().startswith("#")):
        raise FrontmatterError(line, "unexpected text after a quoted value")


def _scalar(text: str, line: int) -> str:
    """A one-line scalar: double-quoted, single-quoted or plain."""
    if text.startswith('"'):
        value, rest = _double_quoted(text, line)
        _after_quoted(rest, line)
        return value
    if text.startswith("'"):
        value, rest = _single_quoted(text, line)
        _after_quoted(rest, line)
        return value
    return _plain_scalar(text, line)


def _flow_sequence(text: str, line: int) -> list[str]:
    """A one-line flow sequence '[a, "b", c]' of scalars."""
    items: list[str] = []
    index = 1
    expecting_item = True
    while True:
        while index < len(text) and text[index] in " \t":
            index += 1
        if index >= len(text):
            raise FrontmatterError(line, "a flow sequence must end with ']' on its line")
        character = text[index]
        if character == "]":
            _after_quoted(text[index + 1 :], line)
            return items
        if not expecting_item:
            if character != ",":
                raise FrontmatterError(line, "flow sequence items are separated by ','")
            index += 1
            expecting_item = True
            continue
        if character in "\"'":
            value, rest = (_double_quoted if character == '"' else _single_quoted)(text[index:], line)
            index = len(text) - len(rest)
        else:
            end = index
            while end < len(text) and text[end] not in ",]":
                end += 1
            value = text[index:end].strip()
            if any(bracket in value for bracket in "[]{}"):
                raise FrontmatterError(line, "nested flow collections are not supported in skill frontmatter")
            value = _plain_scalar(value, line)
            index = end
        items.append(value)
        expecting_item = False


def _block_sequence(continuation: Sequence[tuple[int, str]]) -> list[str]:
    items: list[str] = []
    indentation: int | None = None
    for number, raw in continuation:
        stripped = raw.lstrip(" ")
        if not stripped or stripped.startswith("#"):
            continue
        if stripped != "-" and not stripped.startswith("- "):
            raise FrontmatterError(number, "expected a '- item' line of the list")
        current = len(raw) - len(stripped)
        if indentation is None:
            indentation = current
        elif current != indentation:
            raise FrontmatterError(number, "the items of a list must share one indentation")
        items.append(_scalar(stripped[1:].strip(), number))
    return items


def _block_scalar(header: str, continuation: Sequence[tuple[int, str]], line: int) -> str:
    match = _BLOCK_SCALAR_HEADER.fullmatch(header)
    if match is None:
        raise FrontmatterError(line, f"malformed block scalar header '{header}'")
    style = match.group(1)
    chomping = match.group(2) or match.group(5) or ""
    explicit = match.group(3) or match.group(4)
    contents = [(number, raw) for number, raw in continuation]
    non_blank = [raw for _, raw in contents if raw.strip()]
    if explicit:
        indentation = int(explicit)
    elif non_blank:
        indentation = len(non_blank[0]) - len(non_blank[0].lstrip(" "))
    else:
        indentation = 1
    lines: list[str] = []
    for number, raw in contents:
        if not raw.strip():
            lines.append("")
            continue
        if len(raw) - len(raw.lstrip(" ")) < indentation:
            raise FrontmatterError(number, "a block scalar line is indented less than its first line")
        lines.append(raw[indentation:])
    if style == "|":
        value = "\n".join(lines)
    else:
        folded: list[str] = []
        for text in lines:
            if not text:
                folded.append("\n")
            elif folded and folded[-1] not in ("\n", ""):
                folded.append(" " + text)
            else:
                folded.append(text)
        value = "".join(folded)
    if chomping == "-":
        return value.rstrip("\n")
    if chomping == "+":
        return value + "\n"
    return value.rstrip("\n") + "\n" if value.strip() else ""


def _multiline_plain(first: str, continuation: Sequence[tuple[int, str]], line: int) -> str:
    """A plain scalar that continues on more-indented lines, folded as YAML folds them (a blank line is a newline)."""
    parts: list[str] = [_plain_scalar(first, line)] if first else []
    pending_newlines = 0
    for number, raw in continuation:
        text = raw.strip()
        if not text:
            pending_newlines += 1
            continue
        if text.startswith("#"):
            raise FrontmatterError(number, "a comment line cannot continue a plain value")
        if text == "-" or text.startswith("- "):
            raise FrontmatterError(number, "a line starting with '- ' cannot continue a plain value")
        _check_plain_text(text, number)
        if parts:
            parts.append("\n" * pending_newlines if pending_newlines else " ")
        parts.append(text)
        pending_newlines = 0
    return "".join(parts)


def _frontmatter_value(text: str, continuation: Sequence[tuple[int, str]], line: int) -> FrontmatterValue:
    meaningful = [(number, raw) for number, raw in continuation if raw.strip() and not raw.strip().startswith("#")]
    if text.startswith(("|", ">")):
        return _block_scalar(text, continuation, line)
    if text.startswith(("'", '"')) or text.startswith("["):
        if meaningful:
            raise FrontmatterError(meaningful[0][0], "a quoted value or flow sequence must end on its line")
        return _scalar(text, line) if not text.startswith("[") else _flow_sequence(text, line)
    if not text or text.startswith("#"):
        if not meaningful:
            return None
        if all(raw.strip() == "-" or raw.strip().startswith("- ") for _, raw in meaningful):
            return _block_sequence(continuation)
        return _multiline_plain("", continuation, line)
    if meaningful:
        return _multiline_plain(text, continuation, line)
    return _plain_scalar(text, line)


def parse_frontmatter(lines: Sequence[str]) -> Frontmatter:
    """Reads the frontmatter at the top of a skill: a '---' first line, top-level keys, a closing '---' (or '...').
    Raises FrontmatterError."""
    if not lines or lines[0].rstrip() != "---":
        raise FrontmatterError(1, "no YAML frontmatter: the first line must be '---'")
    end = next((index for index in range(1, len(lines)) if lines[index].rstrip() in ("---", "...")), None)
    if end is None:
        raise FrontmatterError(1, "the frontmatter has no closing '---' line")
    values: dict[str, FrontmatterValue] = {}
    key_lines: dict[str, int] = {}
    index = 1
    while index < end:
        number = index + 1
        line = lines[index]
        indentation = line[: len(line) - len(line.lstrip(" \t"))]
        if "\t" in indentation:
            raise FrontmatterError(number, "YAML forbids tabs in indentation")
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            index += 1
            continue
        if indentation:
            raise FrontmatterError(number, "an indented line that continues no key")
        match = _FRONTMATTER_KEY_LINE.fullmatch(line.rstrip())
        if match is None:
            raise FrontmatterError(number, "expected a 'key: value' line")
        key = match.group(1)
        if key in values:
            raise FrontmatterError(number, f"the key '{key}' appears twice")
        following = index + 1
        while following < end and (not lines[following].strip() or lines[following][0] in " \t"):
            if "\t" in lines[following][: len(lines[following]) - len(lines[following].lstrip(" \t"))]:
                raise FrontmatterError(following + 1, "YAML forbids tabs in indentation")
            following += 1
        last = following
        while last > index + 1 and not lines[last - 1].strip():
            last -= 1
        continuation = [(position + 1, lines[position]) for position in range(index + 1, last)]
        values[key] = _frontmatter_value(match.group(2) or "", continuation, number)
        key_lines[key] = number
        index = following
    return Frontmatter(values, key_lines)


def is_true_word(value: FrontmatterValue) -> bool:
    return isinstance(value, str) and value.strip().lower() in _TRUE_WORDS


def is_false_word(value: FrontmatterValue) -> bool:
    return isinstance(value, str) and value.strip().lower() in _FALSE_WORDS


def is_filled(value: FrontmatterValue) -> bool:
    """True for non-blank text or a list holding at least one non-blank string."""
    if isinstance(value, str):
        return bool(value.strip())
    if isinstance(value, list):
        return any(item.strip() for item in value)
    return False


# ----------------------------------------------------------------------------------------------------------------------
# Script references and --help


@dataclass(frozen=True)
class ScriptReference:
    """A Scripts/<Name>.py path in a code span and the flags written after it in the same command."""

    path: str
    line: int
    flags: tuple[str, ...]


def _flag_of(part: str) -> str | None:
    """The flag a token part names: '--name' (up to '=') or '-x' (one letter); None for anything else."""
    if part.startswith("--"):
        match = _LONG_FLAG_PATTERN.match(part)
        if match is not None and (match.end() == len(part) or part[match.end()] == "="):
            return match.group(0)
        return None
    if len(part) >= 2 and part[0] == "-" and part[1].isalpha():
        return part[:2]
    return None


def flags_in_command(text: str) -> list[str]:
    """The flags of the command that text continues, in order: tokens up to a '|', '||', '&&', ';' or '&' outside
    square brackets (so a usage synopsis such as '[--staged | --changed]' keeps both), or up to '--'."""
    flags: list[str] = []
    depth = 0
    for token in text.split():
        if depth == 0 and token in _COMMAND_OPERATORS:
            break
        ends_command = depth == 0 and token.endswith(";")
        core = token.rstrip(";") if ends_command else token
        if core == "--":
            break
        for part in core.split("|"):
            flag = _flag_of(part.strip(_TOKEN_PUNCTUATION))
            if flag is not None:
                flags.append(flag)
        depth = max(0, depth + token.count("[") - token.count("]"))
        if ends_command:
            break
    return flags


def script_references(span: CodeSpan) -> list[ScriptReference]:
    """Every Scripts/<Name>.py path of a code span with the flags that follow it before the next path."""
    matches = list(_SCRIPT_PATH_PATTERN.finditer(span.text))
    references: list[ScriptReference] = []
    for position, match in enumerate(matches):
        end = matches[position + 1].start() if position + 1 < len(matches) else len(span.text)
        flags = tuple(flags_in_command(span.text[match.end() : end]))
        references.append(ScriptReference(match.group(1), span.line, flags))
    return references


def help_lists_flag(help_text: str, flag: str) -> bool:
    """True when flag appears in help_text as a whole word (not as part of a longer flag or word)."""
    return re.search(rf"(?<![\w-]){re.escape(flag)}(?![\w-])", help_text) is not None


class HelpCache:
    """Runs 'python3 <script> --help' once per script, from the checked root, without writing bytecode."""

    def __init__(self, root: Path) -> None:
        self._root = root
        self._results: dict[str, tuple[bool, str]] = {}

    def get(self, script: str) -> tuple[bool, str]:
        """(True, the output) when --help exited 0, else (False, a description of the failure)."""
        if script not in self._results:
            self._results[script] = self._run(script)
        return self._results[script]

    def _run(self, script: str) -> tuple[bool, str]:
        environment = dict(os.environ)
        environment["PYTHONDONTWRITEBYTECODE"] = "1"
        try:
            completed = subprocess.run(
                [sys.executable, str(self._root / script), "--help"],
                cwd=self._root,
                env=environment,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                encoding="utf-8",
                errors="replace",
                timeout=HELP_TIMEOUT_SECONDS,
                check=False,
            )
        except subprocess.TimeoutExpired:
            return False, f"did not finish within {HELP_TIMEOUT_SECONDS} s"
        except OSError as error:
            return False, f"could not start: {error}"
        if completed.returncode != 0:
            detail = (completed.stderr or completed.stdout).strip().splitlines()
            return False, f"exited with {completed.returncode}" + (f": {detail[-1]}" if detail else "")
        return True, completed.stdout + completed.stderr


# ----------------------------------------------------------------------------------------------------------------------
# Checks


class Checker:
    """The structure checks over one checkout; findings accumulate in order."""

    def __init__(self, root: Path, rules: Rules, merged: set[str]) -> None:
        self.root = root
        self.rules = rules
        self.merged = merged
        self.findings: list[Finding] = []
        self.documents: list[Document] = []
        self._help = HelpCache(root)

    def report(self, path: str, line: int | None, rule: str, message: str) -> None:
        self.findings.append(Finding(path, line, rule, message))

    def read_document(self, path: str) -> Document | None:
        """The document at the repository-relative path, or None when it is missing or not UTF-8 (reported)."""
        file = self.root / path
        if not file.is_file():
            return None
        try:
            text = file.read_bytes().decode("utf-8")
        except UnicodeDecodeError as error:
            self.report(path, None, "Encoding", f"is not valid UTF-8 (byte offset {error.start})")
            return None
        except OSError as error:
            self.report(path, None, "Read", f"cannot be read: {error.strerror or error}")
            return None
        return make_document(path, text)

    def check_line_limit(self, document: Document, maximum: int, rule: str, reason: str) -> None:
        if len(document.lines) > maximum:
            self.report(
                document.path,
                maximum + 1,
                rule,
                f"has {len(document.lines)} lines; at most {maximum} are allowed ({reason})",
            )

    def check_headings(self, document: Document, required: Iterable[str], rule: str, reason: str) -> list[Heading]:
        headings = find_headings(document)
        sections = {heading.text for heading in headings if heading.level == 2}
        for wanted in required:
            if wanted not in sections:
                self.report(document.path, None, rule, f"has no '## {wanted}' section heading ({reason})")
        return headings

    def check_agents(self) -> None:
        rules = self.rules.agents
        document = self.read_document(rules.path)
        if document is None:
            if not (self.root / rules.path).exists():
                self.report(rules.path, None, "AgentsMissing", "does not exist (Arch §17.1)")
            return
        self.documents.append(document)
        self.check_line_limit(document, rules.maximum_lines, "AgentsLines", "Arch §17.1")
        headings = self.check_headings(document, rules.required_headings, "AgentsHeading", "Arch §17.1")
        sections = [heading for heading in headings if heading.level == 2]
        hard_rules = next((heading for heading in sections if heading.text == rules.hard_rules_heading), None)
        if sections and sections[0].text != rules.hard_rules_heading:
            self.report(
                document.path,
                sections[0].line,
                "AgentsHeading",
                f"the first '## ' section is '{sections[0].text}'; the hard rules come first, under "
                f"'## {rules.hard_rules_heading}' (Arch §17.1)",
            )
        if hard_rules is None:
            items: dict[int, list[NumberedItem]] = {}
            where = "the document"
        else:
            items = {}
            for item in numbered_items(document, hard_rules):
                items.setdefault(item.number, []).append(item)
            where = f"the '## {rules.hard_rules_heading}' section"
        for number, sentence in enumerate(rules.hard_rules, 1):
            found = items.get(number, [])
            if len(found) == 1 and found[0].text == normalize_whitespace(sentence):
                continue
            excerpt = textwrap.shorten(sentence, width=72, placeholder=" ...")
            self.report(
                document.path,
                found[0].line if found else (hard_rules.line if hard_rules else None),
                "HardRule",
                f"hard rule {number} is missing from {where} or differs from Scripts/AgentDocsRules.json "
                f"(item {number} of the numbered list, verbatim, Arch §17.1): \"{excerpt}\"",
            )
        for number in sorted(items):
            if not 1 <= number <= len(rules.hard_rules):
                self.report(
                    document.path,
                    items[number][0].line,
                    "HardRule",
                    f"{where} lists an item {number} beyond the {len(rules.hard_rules)} hard rules of "
                    "Scripts/AgentDocsRules.json; the list holds exactly the user's rules (Arch §17.1)",
                )

    def check_claude(self) -> None:
        rules = self.rules.claude
        document = self.read_document(rules.path)
        if document is None:
            if not (self.root / rules.path).exists():
                self.report(rules.path, None, "ClaudeMissing", "does not exist (Arch §17.1)")
            return
        self.documents.append(document)
        if not has_line(document, rules.required_line):
            self.report(
                document.path,
                None,
                "ClaudeImport",
                f"has no line '{rules.required_line}' outside code blocks, so it does not import AGENTS.md "
                "(Arch §17.1)",
            )

    def check_skill(self, directory: Path, row: SkillRow | None) -> None:
        name = directory.name
        relative_directory = f"{self.rules.skills.directory}/{name}"
        path = f"{relative_directory}/{SKILL_FILE_NAME}"
        document = self.read_document(path)
        if document is None:
            if not (directory / SKILL_FILE_NAME).exists():
                self.report(relative_directory, None, "SkillFile", f"is a skill directory without {SKILL_FILE_NAME}")
            return
        self.documents.append(document)
        limit = self.rules.skills.lines_below
        if len(document.lines) >= limit:
            self.report(path, limit, "SkillLines", f"has {len(document.lines)} lines; a skill has fewer than {limit} "
                        "(Arch §17.2)")
        try:
            frontmatter = parse_frontmatter(document.lines)
        except FrontmatterError as error:
            self.report(path, error.line, "SkillFrontmatter", error.message)
            return
        values = frontmatter.values
        required_keys = list(self.rules.skills.required_keys) + list(row.required_keys if row else ())
        for key in required_keys:
            value = values.get(key)
            line = frontmatter.lines.get(key)
            if key in ("name", "description") and isinstance(value, list):
                self.report(path, line, "SkillFrontmatter", f"'{key}' must be text, not a list")
            elif not is_filled(value):
                if key == "description" and key in values:
                    self.report(path, line, "SkillDescription", "has an empty description (Arch §17.1)")
                else:
                    reason = "Arch §17.2" if row and key in row.required_keys else "Arch §17.1"
                    self.report(path, line, "SkillKey", f"needs a non-empty '{key}' frontmatter key ({reason})")
            elif key == "name" and isinstance(value, str) and value.strip() != name:
                self.report(path, line, "SkillName",
                            f"has the frontmatter name '{value.strip()}', which differs from its directory '{name}'")
        for key, expected in (row.required_values.items() if row else ()):
            value = values.get(key)
            if isinstance(expected, bool):
                satisfied = is_true_word(value) if expected else is_false_word(value)
                wanted = "true" if expected else "false"
            else:
                satisfied = isinstance(value, str) and value == expected
                wanted = expected
            if not satisfied:
                self.report(path, frontmatter.lines.get(key) or 1, "SkillKey",
                            f"needs the frontmatter line '{key}: {wanted}' (Arch §17.2)")

    def check_skills(self) -> None:
        skills = self.rules.skills
        table = {row.name: row for row in skills.table}
        directory = self.root / skills.directory
        present: set[str] = set()
        if directory.is_dir():
            for entry in sorted(directory.iterdir(), key=lambda item: item.name):
                if not entry.is_dir():
                    continue
                present.add(entry.name)
                self.check_skill(entry, table.get(entry.name))
                self.documents.extend(self.supporting_documents(entry))
        for row in skills.table:
            if row.name not in present and row.work_package in self.merged:
                self.report(
                    f"{skills.directory}/{row.name}/{SKILL_FILE_NAME}",
                    None,
                    "SkillMissing",
                    f"does not exist, although its owning work package {row.work_package} appears in a "
                    f"'Work-Package:' trailer on {MAIN_REF} (Arch §17.2)",
                )

    def supporting_documents(self, skill_directory: Path) -> list[Document]:
        """The Markdown files of a skill directory other than SKILL.md, for the script references."""
        documents: list[Document] = []
        for file in sorted(skill_directory.rglob("*.md")):
            if file.is_file() and file != skill_directory / SKILL_FILE_NAME:
                document = self.read_document(file.relative_to(self.root).as_posix())
                if document is not None:
                    documents.append(document)
        return documents

    def check_template(self) -> None:
        template = self.rules.template
        directory = self.root / template.directory
        if not directory.is_dir():
            return
        agents = self.read_document(template.agents_path)
        if agents is not None:
            self.documents.append(agents)
            self.check_line_limit(agents, template.maximum_lines, "TemplateLines", "Arch §17.1")
            self.check_headings(agents, template.required_headings, "TemplateHeading", "the template's own headings, "
                                "Arch §17.1")
        claude = self.read_document(template.claude_path)
        if claude is not None:
            self.documents.append(claude)
            if not has_line(claude, template.required_line):
                self.report(claude.path, None, "TemplateClaudeImport",
                            f"has no line '{template.required_line}' outside code blocks (Arch §17.1)")
        self.check_template_skill_copies(directory)

    def check_template_skill_copies(self, directory: Path) -> None:
        forbidden = self.rules.template.forbidden_skill
        repository_skill = self.root / self.rules.skills.directory / forbidden / SKILL_FILE_NAME
        repository_bytes = repository_skill.read_bytes() if repository_skill.is_file() else None
        reason = f"the build copies the repository skill {forbidden} into scaffolded projects (Arch §12.2, §17.1)"
        for current, directory_names, file_names in os.walk(directory):
            directory_names.sort()
            for name in list(directory_names):
                if name == forbidden:
                    relative = (Path(current) / name).relative_to(self.root).as_posix()
                    self.report(relative, None, "TemplateSkillCopy", f"is a copy of {forbidden}; {reason}")
                    directory_names.remove(name)
            for name in sorted(file_names):
                file = Path(current) / name
                relative = file.relative_to(self.root).as_posix()
                if name == forbidden or self.is_copy_of_skill(file, forbidden, repository_bytes):
                    self.report(relative, None, "TemplateSkillCopy", f"is a copy of {forbidden}; {reason}")

    @staticmethod
    def is_copy_of_skill(file: Path, forbidden: str, repository_bytes: bytes | None) -> bool:
        try:
            data = file.read_bytes()
        except OSError:
            return False
        if repository_bytes is not None and data == repository_bytes:
            return True
        if file.name != SKILL_FILE_NAME:
            return False
        try:
            frontmatter = parse_frontmatter(data.decode("utf-8").splitlines())
        except (FrontmatterError, UnicodeDecodeError):
            return False
        name = frontmatter.values.get("name")
        return isinstance(name, str) and name.strip() == forbidden

    def check_script_references(self) -> None:
        planned = self.rules.planned_scripts
        for document in self.documents:
            for span in find_code_spans(document):
                for reference in script_references(span):
                    self.check_reference(document, reference, planned)

    def check_reference(self, document: Document, reference: ScriptReference, planned: Mapping[str, str]) -> None:
        if not (self.root / reference.path).is_file():
            work_package = planned.get(reference.path)
            if work_package is None:
                self.report(document.path, reference.line, "ScriptMissing",
                            f"cites {reference.path}, which does not exist and is not in PlannedScripts (Arch D112)")
            elif work_package in self.merged:
                self.report(document.path, reference.line, "ScriptMissing",
                            f"cites {reference.path}, which does not exist although its work package {work_package} "
                            f"appears in a 'Work-Package:' trailer on {MAIN_REF} (Arch D112)")
            return
        if not reference.flags:
            return
        succeeded, help_text = self._help.get(reference.path)
        if not succeeded:
            self.report(document.path, reference.line, "ScriptHelp",
                        f"cites flags of {reference.path}, whose --help {help_text}")
            return
        for flag in reference.flags:
            if not help_lists_flag(help_text, flag):
                self.report(document.path, reference.line, "ScriptFlag",
                            f"cites '{flag}' of {reference.path}, which its --help does not list")

    def run(self) -> list[Finding]:
        self.check_agents()
        self.check_claude()
        self.check_skills()
        self.check_template()
        self.check_script_references()
        return self.findings

    def collect_documents(self) -> list[Document]:
        """The documents that the references mode reads, without the structure checks: AGENTS.md, CLAUDE.md, every
        Markdown file of every skill directory, and the project template's AGENTS.md, CLAUDE.md and the Markdown files
        under its .claude/ (an unreadable one is a finding)."""
        documents: list[Document] = []
        for relative in (self.rules.agents.path, self.rules.claude.path):
            document = self.read_document(relative)
            if document is not None:
                documents.append(document)
        skills = self.root / self.rules.skills.directory
        if skills.is_dir():
            for entry in sorted(skills.iterdir(), key=lambda item: item.name):
                if entry.is_dir():
                    for file in sorted(entry.rglob("*.md")):
                        relative = file.relative_to(self.root).as_posix()
                        document = self.read_document(relative) if file.is_file() else None
                        if document is not None:
                            documents.append(document)
        template = self.rules.template
        if (self.root / template.directory).is_dir():
            for relative in (template.agents_path, template.claude_path):
                document = self.read_document(relative)
                if document is not None:
                    documents.append(document)
            settings = self.root / template.directory / ".claude"
            if settings.is_dir():
                for file in sorted(settings.rglob("*.md")):
                    document = self.read_document(file.relative_to(self.root).as_posix()) if file.is_file() else None
                    if document is not None:
                        documents.append(document)
        return documents


def merged_work_packages(root: Path) -> set[str]:
    """The 'Work-Package:' trailer values on main; EnvironmentProblem without git, outside a git working tree, or when
    the checkout has no main branch (an empty set would make every skill look unowned and every planned script and
    command unmerged)."""
    try:
        OnyxGit.repository_root(root)
        if OnyxGit.resolve_commit(root, MAIN_REF) is None:
            raise EnvironmentProblem(
                f"{root} has no {MAIN_REF} branch, so the work packages merged on {MAIN_REF} (its 'Work-Package:' "
                f"trailers) cannot be read; check out a clone with {MAIN_REF}"
            )
        return OnyxGit.merged_work_packages(root, MAIN_REF)
    except OnyxGit.GitError as error:
        raise EnvironmentProblem(f"cannot read the work packages merged on {MAIN_REF} in {root}: {error}") from None


def check_structure(root: Path) -> list[Finding]:
    """Runs every structure check on the checkout at root and returns the findings; an unreadable or invalid rules
    file is one finding. Raises EnvironmentProblem."""
    try:
        rules = read_rules(root)
    except OnyxJSON.JSONError as error:
        return [Finding(RULES_PATH, error.line, "Rules", error.message if error.pointer is None
                        else f"{error.pointer}: {error.message}")]
    except OSError as error:
        return [Finding(RULES_PATH, None, "Rules", f"cannot be read: {error.strerror or error}")]
    return Checker(root, rules, merged_work_packages(root)).run()


def run_structure(root: Path) -> int:
    """The structure mode: prints the findings and a summary; returns the exit code."""
    if not root.is_dir():
        print(f"CheckAgentDocs: {root} is not a directory", file=sys.stderr)
        return EXIT_USAGE
    try:
        findings = check_structure(root)
    except EnvironmentProblem as error:
        print(f"CheckAgentDocs: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT
    for finding in findings:
        print(finding)
    if findings:
        print(f"CheckAgentDocs: {len(findings)} violation{'s' if len(findings) != 1 else ''} (Lint: AgentDocs)")
        return EXIT_VIOLATIONS
    print("CheckAgentDocs: the agent documents pass (Lint: AgentDocs)")
    return EXIT_CLEAN


# ----------------------------------------------------------------------------------------------------------------------
# References mode (Lint: AgentDocs references, registered by WP 4.3)


EXPORT_TIMEOUT_SECONDS: Final = 300
COMMANDS_FILE: Final = "commands.json"
INSTRUCTIONS_FILE: Final = "MCPInstructions.md"
EXECUTABLE_NAMES: Final = ("OnyxEditor", "OnyxPlayer")

_MCP_TOOL_PATTERN: Final = re.compile(r"(?<![\w-])mcp__onyx__([a-z][a-z0-9_]*)")
_TOOL_NAME_PATTERN: Final = re.compile(r"(?<![\w./-])([a-z]+)_([a-z0-9]+(?:_[a-z0-9]+)*)(?![\w-])(?!\.\w)")
"""An MCP tool name: '<domain>_<verb>', not part of a path, a flag or a file name ('scene_batch', not 'a/b_c.py')."""
_COMMAND_REFERENCE_PATTERN: Final = re.compile(r"(?<![\w./-])([a-z]+)\.([a-z][a-z0-9_]*)(?![\w(-])(?!\.\w)")
"""A command name: '<domain>.<verb>', not part of a path, a call or a longer dotted name ('play.step', not
'onyx.d.lua'); a sentence's full stop may follow it."""
_EXECUTABLE_PATTERN: Final = re.compile(
    r"(?<![\w.-])(?:[\w.-]*[/\\])*(OnyxEditor|OnyxPlayer)(?:\.exe)?(?![\w./\\-])"
)


class ExecutableRunner:
    """Runs the Onyx executables of the references mode; the self-test passes a fake with the same run()."""

    def run(self, command: Sequence[str], cwd: Path, timeout: float) -> tuple[int, str]:
        """(exit code, standard output and error) of command; OSError when it cannot start, TimeoutExpired when it
        does not finish in time."""
        completed = subprocess.run(
            list(command),
            cwd=cwd,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
        return completed.returncode, completed.stdout + completed.stderr


@dataclass(frozen=True)
class ReferenceSources:
    """What the executables say about themselves: the command names of commands.json, the served MCP instructions
    and each executable's --help text."""

    commands: frozenset[str]
    instructions: Document
    helps: Mapping[str, str]


def _run_executable(runner: ExecutableRunner, command: Sequence[str], cwd: Path, timeout: float) -> tuple[int, str]:
    try:
        return runner.run(command, cwd, timeout)
    except subprocess.TimeoutExpired:
        raise EnvironmentProblem(f"'{' '.join(command)}' did not finish within {timeout:g} s") from None
    except OSError as error:
        raise EnvironmentProblem(f"'{command[0]}' cannot be started: {error.strerror or error}") from None


def read_commands_file(path: Path) -> frozenset[str]:
    """The command names of the commands.json that 'OnyxEditor docs export' writes (the rpc.discover result,
    Design/Automation.md §8: an object whose Commands are objects with a Name). Only Commands[].Name is read, since WP
    4.3 owns the rest of the document; ValueError for anything that is not such a document."""
    try:
        document = OnyxJSON.read_file(path)
    except FileNotFoundError:
        raise ValueError(f"'docs export' wrote no {path.name}") from None
    except (OSError, OnyxJSON.JSONError) as error:
        raise ValueError(f"{path.name} cannot be read: {error}") from None
    commands = document.get("Commands") if isinstance(document, dict) else None
    if not isinstance(commands, list) or not commands:
        raise ValueError(f"{path.name} holds no Commands array of commands")
    names: set[str] = set()
    for index, command in enumerate(commands):
        name = command.get("Name") if isinstance(command, dict) else None
        if not isinstance(name, str) or _COMMAND_NAME_PATTERN.fullmatch(name) is None:
            raise ValueError(f"{path.name}: Commands[{index}] has no domain.verb Name")
        names.add(name)
    return frozenset(names)


def gather_reference_sources(root: Path, editor: str, player: str, runner: ExecutableRunner) -> ReferenceSources:
    """Runs 'EDITOR docs export --out <scratch>' into a scratch directory inside the repository (OnyxGit's
    scratch_parent: $TMPDIR when that lies inside it, as under CTest, else build/Tmp/), reads its commands.json and
    MCPInstructions.md, and runs 'EDITOR --help' and 'PLAYER --help'. EnvironmentProblem when an executable cannot
    run, ValueError (a finding) when its answers are unusable."""
    scratch = Path(tempfile.mkdtemp(prefix="CheckAgentDocsReferences-", dir=OnyxGit.scratch_parent()))
    try:
        output = scratch / "Docs"
        status, text = _run_executable(runner, [editor, "docs", "export", "--out", str(output)], root,
                                       EXPORT_TIMEOUT_SECONDS)
        if status != 0:
            detail = text.strip().splitlines()[-1] if text.strip() else "no output"
            raise ValueError(f"'{editor} docs export' exited {status}: {detail}")
        commands = read_commands_file(output / COMMANDS_FILE)
        try:
            instructions = make_document(INSTRUCTIONS_FILE, (output / INSTRUCTIONS_FILE).read_bytes().decode("utf-8"))
        except FileNotFoundError:
            raise ValueError(f"'docs export' wrote no {INSTRUCTIONS_FILE}") from None
        except (OSError, UnicodeDecodeError) as error:
            raise ValueError(f"{INSTRUCTIONS_FILE} cannot be read: {error}") from None
        helps: dict[str, str] = {}
        for name, executable in (("OnyxEditor", editor), ("OnyxPlayer", player)):
            status, text = _run_executable(runner, [executable, "--help"], root, HELP_TIMEOUT_SECONDS)
            if status != 0:
                raise ValueError(f"'{executable} --help' exited {status}, so the {name} flags cannot be checked")
            helps[name] = text
        return ReferenceSources(commands, instructions, helps)
    finally:
        OnyxGit.remove_tree(scratch)


class ReferenceChecker:
    """The references checks over the agent documents and the served MCP instructions (Design/Testing.md §9.5a)."""

    def __init__(self, rules: Rules, merged: set[str], sources: ReferenceSources) -> None:
        self.rules = rules
        self.merged = merged
        self.sources = sources
        self.domains = frozenset(name.split(".", 1)[0] for name in (*sources.commands, *rules.planned_commands))
        self.findings: list[Finding] = []
        self._reported: set[tuple[str, int, str]] = set()

    def report(self, path: str, line: int, rule: str, subject: str, message: str) -> None:
        if (path, line, subject) not in self._reported:
            self._reported.add((path, line, subject))
            self.findings.append(Finding(path, line, rule, message))

    def check_command(self, path: str, line: int, written: str, command: str) -> None:
        """A command name or the MCP tool name written for it: it must be in commands.json, or in PlannedCommands with a
        work package not yet on main (Arch D112)."""
        if command in self.sources.commands:
            return
        work_package = self.rules.planned_commands.get(command)
        if work_package is not None and work_package not in self.merged:
            return
        if work_package is not None:
            self.report(path, line, "ReferenceCommand", written,
                        f"names {written}, but the command {command} is missing from {COMMANDS_FILE} although its "
                        f"work package {work_package} appears in a 'Work-Package:' trailer on {MAIN_REF} (Arch D112)")
            return
        suggestion = OnyxJSON.closest_name(command, self.sources.commands)
        hint = f"; did you mean {suggestion}?" if suggestion else ""
        self.report(path, line, "ReferenceCommand", written,
                    f"names {written}, but {COMMANDS_FILE} has no command {command} and PlannedCommands does not list "
                    f"it (a renamed or removed command, Arch D112){hint}")

    def check_names(self, path: str, line: int, text: str) -> None:
        """The MCP tool names (mcp__onyx__<name>, or [a-z]+_[a-z_]+ of a command domain, '_' read as '.') and the
        domain.verb names of a command domain in text."""
        for match in _MCP_TOOL_PATTERN.finditer(text):
            name = match.group(1)
            domain, _, verb = name.partition("_")
            self.check_command(path, line, match.group(0), f"{domain}.{verb}")
        masked = _MCP_TOOL_PATTERN.sub(lambda match: " " * len(match.group(0)), text)
        for match in _TOOL_NAME_PATTERN.finditer(masked):
            if match.group(1) in self.domains:
                self.check_command(path, line, match.group(0), f"{match.group(1)}.{match.group(2)}")
        for match in _COMMAND_REFERENCE_PATTERN.finditer(masked):
            if match.group(1) in self.domains:
                self.check_command(path, line, match.group(0), match.group(0))

    def check_flags(self, path: str, line: int, text: str) -> None:
        """Every flag written after OnyxEditor or OnyxPlayer in the same command must appear in that executable's
        --help as a whole word."""
        matches = list(_EXECUTABLE_PATTERN.finditer(text))
        for position, match in enumerate(matches):
            end = matches[position + 1].start() if position + 1 < len(matches) else len(text)
            following = text[match.end():end]
            script = _SCRIPT_PATH_PATTERN.search(following)
            if script is not None:
                following = following[:script.start()]
            name = match.group(1)
            help_text = self.sources.helps[name]
            for flag in flags_in_command(following):
                if not help_lists_flag(help_text, flag):
                    self.report(path, line, "ReferenceFlag", f"{name} {flag}",
                                f"cites '{flag}' of {name}, which '{name} --help' does not list")

    def check_document(self, document: Document) -> None:
        for span in find_code_spans(document):
            self.check_names(document.path, span.line, span.text)
            self.check_flags(document.path, span.line, span.text)

    def check_instructions(self) -> None:
        """Every word of the served instructions, as plain text (Design/Automation.md §11.3)."""
        instructions = self.sources.instructions
        for number, line in enumerate(instructions.lines, 1):
            self.check_names(f"{INSTRUCTIONS_FILE} (OnyxEditor docs export)", number, line)


def check_references(root: Path, editor: str, player: str, runner: ExecutableRunner | None = None) -> list[Finding]:
    """The references mode over the checkout at root with the given executables; an unreadable or invalid rules file,
    an unusable docs export or --help is a finding. Raises EnvironmentProblem (git, the checkout, an executable that
    cannot run)."""
    try:
        rules = read_rules(root)
    except OnyxJSON.JSONError as error:
        return [Finding(RULES_PATH, error.line, "Rules", error.message if error.pointer is None
                        else f"{error.pointer}: {error.message}")]
    except OSError as error:
        return [Finding(RULES_PATH, None, "Rules", f"cannot be read: {error.strerror or error}")]
    merged = merged_work_packages(root)
    try:
        sources = gather_reference_sources(root, editor, player, runner or ExecutableRunner())
    except ValueError as error:
        return [Finding(editor, None, "References", str(error))]
    reader = Checker(root, rules, merged)
    documents = reader.collect_documents()
    checker = ReferenceChecker(rules, merged, sources)
    checker.findings.extend(reader.findings)
    for document in documents:
        checker.check_document(document)
    checker.check_instructions()
    return checker.findings


def run_references(root: Path, editor: str, player: str) -> int:
    """The references mode: prints the findings and a summary; returns the exit code."""
    if not root.is_dir():
        print(f"CheckAgentDocs: {root} is not a directory", file=sys.stderr)
        return EXIT_USAGE
    try:
        findings = check_references(root, editor, player)
    except EnvironmentProblem as error:
        print(f"CheckAgentDocs: {error}", file=sys.stderr)
        return EXIT_ENVIRONMENT
    for finding in findings:
        print(finding)
    if findings:
        print(f"CheckAgentDocs: {len(findings)} violation{'s' if len(findings) != 1 else ''} (Lint: AgentDocs "
              "references)")
        return EXIT_VIOLATIONS
    print("CheckAgentDocs: every command, MCP tool and executable flag the agent documents cite exists (Lint: "
          "AgentDocs references)")
    return EXIT_CLEAN


# ----------------------------------------------------------------------------------------------------------------------
# Self-test


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _rules_of(findings: Sequence[Finding]) -> list[str]:
    return [finding.rule for finding in findings]


def _expect_clean(findings: Sequence[Finding], what: str) -> None:
    _expect(not findings, f"{what}: expected no finding, got " + "; ".join(str(finding) for finding in findings))


def _expect_findings(findings: Sequence[Finding], rule: str, fragment: str, what: str, count: int = 1) -> None:
    matching = [finding for finding in findings if finding.rule == rule and fragment in str(finding)]
    _expect(
        len(matching) == count and len(findings) == count,
        f"{what}: expected {count} [{rule}] finding(s) containing '{fragment}' and nothing else, got "
        + ("; ".join(str(finding) for finding in findings) or "none"),
    )


_FIXTURE_TOOL = '''import sys

if __name__ == "__main__":
    if sys.argv[1:] == ["--help"]:
        print("usage: Tool.py [--alpha] [--beta N] [-j N] [--changed [--base REF]] [--staged]")
        sys.exit(0)
    sys.exit(2)
'''

_FIXTURE_BROKEN = '''import sys

if __name__ == "__main__":
    print("Broken.py: this tool cannot print its usage", file=sys.stderr)
    sys.exit(3)
'''


_FIXTURE_COMMANDS: Final = frozenset({"docs.get", "editor.get_status", "project.create", "scene.batch"})
_FIXTURE_INSTRUCTIONS: Final = (
    "Onyx game editor. Start with editor_get_status. No project: project_create {Path, Name}. Read docs_get "
    "{Topic: \"Workflow\"} once.\n"
)
_FIXTURE_HELPS: Final = {
    "OnyxEditor": "OnyxEditor [--project P] [common]\nOnyxEditor run --commands F.jsonl [--keep-going] "
    "[--update-expectations] [--project P] [common]\nOnyxEditor docs export --out DIR\nOnyxEditor --version [--json] "
    "| --help\ncommon: --gpu auto|cpu|none   --validation   --log-file F   --log-level L\n",
    "OnyxPlayer": "OnyxPlayer [--project DIR] [--fullscreen] [--log-level L]\nOnyxPlayer --version [--json] | --help\n",
}


class _FakeExecutables(ExecutableRunner):
    """Plays OnyxEditor and OnyxPlayer for the references mode: 'docs export --out DIR' writes a commands.json of the
    given command names and an MCPInstructions.md; '--help' prints the fixture grammar."""

    def __init__(self, commands: frozenset[str] = _FIXTURE_COMMANDS, instructions: str = _FIXTURE_INSTRUCTIONS,
                 export_exit: int = 0, commands_text: str | None = None) -> None:
        self.commands = commands
        self.instructions = instructions
        self.export_exit = export_exit
        self.commands_text = commands_text
        self.calls: list[list[str]] = []

    def run(self, command: Sequence[str], cwd: Path, timeout: float) -> tuple[int, str]:
        self.calls.append(list(command))
        name = Path(command[0]).name.removesuffix(".exe")
        if name not in _FIXTURE_HELPS:
            raise FileNotFoundError(2, "No such file or directory")
        if list(command[1:3]) == ["docs", "export"] and command[3] == "--out":
            if self.export_exit:
                return self.export_exit, "docs export: the registry could not be frozen\n"
            output = Path(command[4])
            output.mkdir(parents=True)
            document = {"Commands": [{"Name": name, "Title": name} for name in sorted(self.commands)], "Protocol": 1}
            text = self.commands_text if self.commands_text is not None else OnyxJSON.dumps(document)
            (output / COMMANDS_FILE).write_text(text, encoding="utf-8", newline="\n")
            (output / INSTRUCTIONS_FILE).write_text(self.instructions, encoding="utf-8", newline="\n")
            return 0, ""
        if list(command[1:]) == ["--help"]:
            return 0, _FIXTURE_HELPS[name]
        return 2, f"{name}: unknown arguments {list(command[1:])}\n"


class _Fixtures:
    """Builds the self-test's baseline checkout, a git repository whose main carries 'Work-Package: 2.0', and copies
    of it for each case."""

    def __init__(self, scratch: Path, rules: Rules, rules_bytes: bytes) -> None:
        self.scratch = scratch
        self.rules = rules
        self.rules_bytes = rules_bytes
        self.baseline = scratch / "Baseline"
        self._count = 0

    def agents_text(self, filler: int = 0) -> str:
        agents = self.rules.agents
        lines = ["# Fixture agent guide", "", f"## {agents.hard_rules_heading}", ""]
        for number, sentence in enumerate(agents.hard_rules, 1):
            lines.extend(
                textwrap.wrap(f"{number}. {sentence}", width=80, subsequent_indent="   ", break_long_words=False,
                              break_on_hyphens=False)
            )
        for heading in agents.required_headings:
            if heading != agents.hard_rules_heading:
                lines.extend(["", f"## {heading}", "", f"The {heading.lower()} of the fixture."])
        lines.extend(["", "Run `python3 Scripts/Tool.py --alpha --beta 2` before a handoff."])
        lines.extend(f"Filler line {index}." for index in range(1, filler + 1))
        return "\n".join(lines) + "\n"

    def agents_lines(self) -> int:
        return len(self.agents_text().splitlines())

    @staticmethod
    def skill_text(name: str, extra: str = "", body: str = "Body.\n", description: str = "") -> str:
        description = description or f"The {name} procedure of the fixture. Use when the fixture needs it."
        return f"---\nname: {name}\ndescription: {description}\n{extra}---\n\n# {name}\n\n{body}"

    def write_skill(self, root: Path, name: str, text: str) -> None:
        directory = root / self.rules.skills.directory / name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / SKILL_FILE_NAME).write_text(text, encoding="utf-8", newline="\n")

    def create_baseline(self) -> None:
        root = self.baseline
        (root / "Scripts").mkdir(parents=True)
        (root / RULES_PATH).write_bytes(self.rules_bytes)
        (root / "Scripts" / "Tool.py").write_text(_FIXTURE_TOOL, encoding="utf-8", newline="\n")
        (root / "Scripts" / "Broken.py").write_text(_FIXTURE_BROKEN, encoding="utf-8", newline="\n")
        (root / self.rules.agents.path).write_text(self.agents_text(), encoding="utf-8", newline="\n")
        (root / self.rules.claude.path).write_text("@AGENTS.md\n\n## Claude Code notes\n\nNone.\n", encoding="utf-8",
                                                   newline="\n")
        for row in self.rules.skills.table:
            if row.work_package == "2.0":
                self.write_skill(root, row.name, self.skill_text(row.name))
        self.write_skill(root, "onyx-code-style", self.skill_text("onyx-code-style", 'paths:\n  - "**/*.cpp"\n'))
        self.git(root, "init", "--quiet")
        self.git(root, "add", "--all")
        self.commit(root, "Build: Add the fixture", "2.0")

    @staticmethod
    def git(root: Path, *args: str) -> str:
        return OnyxGit.run_git([*OnyxGit.SELF_TEST_GIT_OPTIONS, *args], root)

    def commit(self, root: Path, subject: str, work_package: str) -> None:
        phase = OnyxGit.phase_of(work_package)
        message = f"{subject}\n\nWhy and what.\n\nPhase: {phase}\nWork-Package: {work_package}\n"
        self.git(root, "commit", "--quiet", "--allow-empty", "--no-verify", "-m", message)

    def copy(self) -> Path:
        self._count += 1
        root = self.scratch / f"Case{self._count:02d}"
        shutil.copytree(self.baseline, root, symlinks=True)
        return root


def _replace(path: Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if old not in text:
        raise _CaseFailure(f"fixture text '{old}' not found in {path.name}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8", newline="\n")


def _append(path: Path, text: str) -> None:
    with path.open("a", encoding="utf-8", newline="\n") as stream:
        stream.write(text)


def _run_cli(arguments: Sequence[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(Path(__file__).resolve()), *arguments],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=300,
        check=False,
    )


def _self_test_cases(fixtures: _Fixtures) -> list[tuple[str, Callable[[], None]]]:
    rules = fixtures.rules
    agents_path = rules.agents.path
    template = rules.template

    def baseline() -> None:
        _expect_clean(check_structure(fixtures.copy()), "the baseline fixture")

    def missing_hard_rule(number: int) -> Callable[[], None]:
        def case() -> None:
            root = fixtures.copy()
            sentence = rules.agents.hard_rules[number - 1]
            text = (root / agents_path).read_text(encoding="utf-8")
            numbered = normalize_whitespace(f"{number}. {sentence}")
            lines = text.splitlines()
            start = next(index for index, line in enumerate(lines) if line.startswith(f"{number}. "))
            end = start + 1
            while end < len(lines) and lines[end].startswith("   "):
                end += 1
            _expect(normalize_whitespace(" ".join(lines[start:end])) == numbered, "fixture rule layout")
            (root / agents_path).write_text("\n".join(lines[:start] + lines[end:]) + "\n", encoding="utf-8",
                                            newline="\n")
            _expect_findings(check_structure(root), "HardRule", f"hard rule {number} is missing", f"rule {number}")

        return case

    def reflowed_rule() -> None:
        root = fixtures.copy()
        sentence = rules.agents.hard_rules[1]
        words = sentence.split(" ")
        reflowed = "\n     ".join(" ".join(words[index : index + 3]) for index in range(0, len(words), 3))
        text = (root / agents_path).read_text(encoding="utf-8")
        lines = text.splitlines()
        start = next(index for index, line in enumerate(lines) if line.startswith("2. "))
        end = start + 1
        while end < len(lines) and lines[end].startswith("   "):
            end += 1
        (root / agents_path).write_text("\n".join(lines[:start] + [f"2.  {reflowed}"] + lines[end:]) + "\n",
                                        encoding="utf-8", newline="\n")
        _expect_clean(check_structure(root), "rule 2 reflowed over other line breaks and indentation")
        _expect(sentence.count("dependencies,") == 1, "fixture wording of rule 2")
        _replace(root / agents_path, "dependencies,", "deps,")
        _expect_findings(check_structure(root), "HardRule", "hard rule 2 is missing", "rule 2 with a changed word")

    def rule_outside_section() -> None:
        root = fixtures.copy()
        text = (root / agents_path).read_text(encoding="utf-8")
        lines = text.splitlines()
        start = next(index for index, line in enumerate(lines) if line.startswith("9. "))
        end = start + 1
        while end < len(lines) and lines[end].startswith("   "):
            end += 1
        moved = lines[start:end]
        remaining = lines[:start] + lines[end:]
        (root / agents_path).write_text("\n".join(remaining + [""] + moved) + "\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "HardRule", "hard rule 9 is missing from the '## Hard rules' section",
                         "rule 9 moved to the last section")

    def line_limit() -> None:
        root = fixtures.copy()
        maximum = rules.agents.maximum_lines
        filler = maximum - fixtures.agents_lines()
        _expect(filler > 0, "the fixture AGENTS.md is shorter than the limit")
        (root / agents_path).write_text(fixtures.agents_text(filler), encoding="utf-8", newline="\n")
        _expect_clean(check_structure(root), f"a {maximum}-line AGENTS.md")
        (root / agents_path).write_text(fixtures.agents_text(filler + 1), encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "AgentsLines", f"has {maximum + 1} lines", f"a {maximum + 1}-line file")

    def missing_heading() -> None:
        root = fixtures.copy()
        last = rules.agents.required_headings[-1]
        _replace(root / agents_path, f"## {last}\n", f"## {last} and more\n")
        _expect_findings(check_structure(root), "AgentsHeading", f"has no '## {last}' section heading",
                         "a renamed heading")

    def hard_rules_not_first() -> None:
        root = fixtures.copy()
        _replace(root / agents_path, f"## {rules.agents.hard_rules_heading}\n",
                 f"## Preface\n\nRead this first.\n\n## {rules.agents.hard_rules_heading}\n")
        _expect_findings(check_structure(root), "AgentsHeading", "the first '## ' section is 'Preface'",
                         "a section before the hard rules")

    def missing_agents() -> None:
        root = fixtures.copy()
        (root / agents_path).unlink()
        _expect_findings(check_structure(root), "AgentsMissing", "does not exist", "no AGENTS.md")

    def claude_import() -> None:
        root = fixtures.copy()
        claude = root / rules.claude.path
        claude.write_text("# Notes\n\nRead AGENTS.md first.\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "ClaudeImport", "has no line '@AGENTS.md'", "no import line")
        claude.write_text("```text\n@AGENTS.md\n```\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "ClaudeImport", "has no line '@AGENTS.md'", "an import in a code block")
        claude.unlink()
        _expect_findings(check_structure(root), "ClaudeMissing", "does not exist", "no CLAUDE.md")

    def skill_line_limit() -> None:
        root = fixtures.copy()
        limit = rules.skills.lines_below
        head = fixtures.skill_text("onyx-review", body="")
        filler_lines = limit - 1 - len(head.splitlines())
        fixtures.write_skill(root, "onyx-review", head + "".join(f"Line {index}.\n" for index in range(filler_lines)))
        _expect_clean(check_structure(root), f"a {limit - 1}-line skill")
        _append(root / rules.skills.directory / "onyx-review" / SKILL_FILE_NAME, "One more line.\n")
        _expect_findings(check_structure(root), "SkillLines", f"has {limit} lines", f"a {limit}-line skill")

    def skill_name() -> None:
        root = fixtures.copy()
        fixtures.write_skill(root, "onyx-review", fixtures.skill_text("onyx-reviewer"))
        _expect_findings(
            check_structure(root), "SkillName", "differs from its directory 'onyx-review'", "a renamed skill"
        )

    def skill_description() -> None:
        root = fixtures.copy()
        fixtures.write_skill(root, "onyx-review", "---\nname: onyx-review\ndescription:\n---\n\nBody.\n")
        _expect_findings(check_structure(root), "SkillDescription", "has an empty description", "an empty description")
        fixtures.write_skill(root, "onyx-review", "---\nname: onyx-review\ndescription: '   '\n---\n\nBody.\n")
        _expect_findings(check_structure(root), "SkillDescription", "has an empty description", "a blank description")
        fixtures.write_skill(root, "onyx-review", "---\nname: onyx-review\n---\n\nBody.\n")
        _expect_findings(check_structure(root), "SkillKey", "needs a non-empty 'description'", "no description")

    def skill_frontmatter() -> None:
        root = fixtures.copy()
        fixtures.write_skill(root, "onyx-review", "# onyx-review\n\nNo frontmatter.\n")
        _expect_findings(check_structure(root), "SkillFrontmatter", "the first line must be '---'", "no frontmatter")
        unreadable = {
            "description: Use when: a review is due\n": "must not contain ': '",
            "description: Fix issue #12 first\n": "must not contain ' #'",
            "description: `quoted` text\n": "cannot start with '`'",
            "description: ok\n\tpaths: x\n": "tabs in indentation",
            "description: \"unterminated\n": "must end on its line",
            "description: one\ndescription: two\n": "appears twice",
        }
        for lines, fragment in unreadable.items():
            fixtures.write_skill(root, "onyx-review", f"---\nname: onyx-review\n{lines}---\n\nBody.\n")
            _expect_findings(check_structure(root), "SkillFrontmatter", fragment, f"frontmatter {lines!r}")

    def code_style_paths() -> None:
        root = fixtures.copy()
        fixtures.write_skill(root, "onyx-code-style", fixtures.skill_text("onyx-code-style"))
        _expect_findings(
            check_structure(root), "SkillKey", "needs a non-empty 'paths'", "onyx-code-style without paths"
        )
        fixtures.write_skill(root, "onyx-code-style", fixtures.skill_text("onyx-code-style", "paths: []\n"))
        _expect_findings(check_structure(root), "SkillKey", "needs a non-empty 'paths'", "an empty paths list")
        comma_separated = fixtures.skill_text("onyx-code-style", 'paths: "**/*.h, **/*.cpp"\n')
        fixtures.write_skill(root, "onyx-code-style", comma_separated)
        _expect_clean(check_structure(root), "paths as a comma-separated string")

    def vendor_update_invocation() -> None:
        root = fixtures.copy()
        fixtures.write_skill(root, "onyx-vendor-update", fixtures.skill_text("onyx-vendor-update"))
        _expect_findings(check_structure(root), "SkillKey", "'disable-model-invocation: true'", "no invocation key")
        fixtures.write_skill(root, "onyx-vendor-update",
                             fixtures.skill_text("onyx-vendor-update", "disable-model-invocation: false\n"))
        _expect_findings(check_structure(root), "SkillKey", "'disable-model-invocation: true'", "the value false")
        fixtures.write_skill(root, "onyx-vendor-update",
                             fixtures.skill_text("onyx-vendor-update", "disable-model-invocation: true\n"))
        _expect_clean(check_structure(root), "disable-model-invocation: true")

    def skill_after_trailer() -> None:
        root = fixtures.copy()
        _expect_clean(check_structure(root), "onyx-vendor-update missing before WP 2.1 merged")
        fixtures.commit(root, "Vendor: Add every other pin", "2.1")
        _expect_findings(check_structure(root), "SkillMissing", "its owning work package 2.1 appears",
                         "onyx-vendor-update missing after WP 2.1's trailer")

    def skill_without_file() -> None:
        root = fixtures.copy()
        (root / rules.skills.directory / "onyx-stray").mkdir()
        _expect_findings(check_structure(root), "SkillFile", "without SKILL.md", "a skill directory without SKILL.md")

    def template_passes() -> None:
        root = fixtures.copy()
        agents = ["# Game project guide", ""]
        for heading in template.required_headings:
            agents.extend([f"## {heading}", "", f"The {heading.lower()} of the game.", ""])
        (root / template.directory).mkdir(parents=True)
        (root / template.agents_path).write_text("\n".join(agents), encoding="utf-8", newline="\n")
        (root / template.claude_path).write_text(f"{template.required_line}\n\nNotes.\n", encoding="utf-8",
                                                 newline="\n")
        _expect_clean(check_structure(root), "a template AGENTS.md without the engine's hard rules")
        _append(root / template.agents_path, "".join(f"Line {index}.\n" for index in range(template.maximum_lines)))
        _expect_findings(check_structure(root), "TemplateLines", f"at most {template.maximum_lines}",
                         "a template AGENTS.md over the limit")
        lines = "\n".join(agents).replace(f"## {template.required_headings[0]}\n", "## Something else\n")
        (root / template.agents_path).write_text(lines, encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "TemplateHeading", f"'## {template.required_headings[0]}'",
                         "a template AGENTS.md without its own heading")
        (root / template.agents_path).write_text("\n".join(agents), encoding="utf-8", newline="\n")
        (root / template.claude_path).write_text("Notes without the import.\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "TemplateClaudeImport", f"'{template.required_line}'",
                         "a template CLAUDE.md without the import")

    def template_skill_copy() -> None:
        root = fixtures.copy()
        forbidden = template.forbidden_skill
        copy = root / template.directory / ".claude" / "skills" / forbidden
        copy.mkdir(parents=True)
        (copy / SKILL_FILE_NAME).write_text(fixtures.skill_text(forbidden), encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "TemplateSkillCopy", f"skills/{forbidden}: [TemplateSkillCopy]",
                         "a skill directory copy in the template")
        shutil.rmtree(copy)
        renamed = root / template.directory / ".claude" / "skills" / "game-maker"
        renamed.mkdir(parents=True)
        (renamed / SKILL_FILE_NAME).write_text(fixtures.skill_text(forbidden), encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "TemplateSkillCopy", "game-maker/SKILL.md", "a renamed copy")

    def missing_script() -> None:
        root = fixtures.copy()
        _append(root / agents_path, "\nCheck with `python3 Scripts/Missing.py --all`.\n")
        _expect_findings(check_structure(root), "ScriptMissing", "cites Scripts/Missing.py, which does not exist",
                         "a cited Scripts/Missing.py")

    def planned_script() -> None:
        root = fixtures.copy()
        planned = sorted(rules.planned_scripts.items())[0]
        _append(root / agents_path, f"\nLater: `python3 {planned[0]} run Phase4 --unknown-flag`.\n")
        _expect_clean(check_structure(root), f"{planned[0]} planned for WP {planned[1]}, which has not merged")
        fixtures.commit(root, "Tests: Add the planned script's work package", planned[1])
        _expect_findings(check_structure(root), "ScriptMissing", f"its work package {planned[1]} appears",
                         f"{planned[0]} after WP {planned[1]} merged")

    def unknown_flag() -> None:
        root = fixtures.copy()
        commands = (
            "`python3 Scripts/Tool.py --alpha --beta=3 -j 2 [--changed [--base REF] | --staged]`\n"
            "`python3 Scripts/Tool.py --alpha | grep --gamma` and `python3 Scripts/Tool.py -- --gamma`\n"
            "`cd build && python3 Scripts/Tool.py --beta 1; ls --gamma`\n"
        )
        _append(root / agents_path, "\n" + commands)
        _expect_clean(check_structure(root), "flags the --help lists, and flags of other commands")
        _append(root / agents_path, "\n`python3 Scripts/Tool.py --alpha --gamma -k`\n")
        findings = check_structure(root)
        flags = sorted(finding.message.split("'")[1] for finding in findings if finding.rule == "ScriptFlag")
        _expect(flags == ["--gamma", "-k"] and len(findings) == 2,
                "expected --gamma and -k unknown, got " + "; ".join(str(finding) for finding in findings))

    def fenced_and_prose() -> None:
        root = fixtures.copy()
        _append(root / agents_path, "\nPlain prose naming Scripts/Prose.py is not a citation.\n")
        _expect_clean(check_structure(root), "a script path in prose")
        _append(root / agents_path, "\n```bash\npython3 Scripts/Fenced.py --help\n```\n")
        _expect_findings(check_structure(root), "ScriptMissing", "Scripts/Fenced.py", "a script path in a fence")

    def broken_help() -> None:
        root = fixtures.copy()
        _append(root / agents_path, "\n`python3 Scripts/Broken.py --verbose`\n")
        _expect_findings(check_structure(root), "ScriptHelp", "whose --help exited with 3", "a failing --help")

    def supporting_file() -> None:
        root = fixtures.copy()
        reference = root / rules.skills.directory / "onyx-review" / "Reference.md"
        reference.write_text("# Reference\n\n`python3 Scripts/Tool.py --delta`\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "ScriptFlag", "'--delta'", "a flag in a skill's supporting file")

    def invalid_rules() -> None:
        root = fixtures.copy()
        document = OnyxJSON.read_file(root / RULES_PATH)
        _expect(isinstance(document, dict), "the rules document is an object")
        assert isinstance(document, dict)
        document["Unexpected"] = True
        OnyxJSON.write_file(root / RULES_PATH, document)
        _expect_findings(check_structure(root), "Rules", "no field 'Unexpected'", "an unknown key in the rules")

    def frontmatter_forms() -> None:
        text = (
            "---\n"
            "# a comment\n"
            "name: 'it''s'\n"
            'description: "tab\\there \\u00e9"\n'
            "paths:\n"
            "  - \"**/*.cpp\"\n"
            "  - Onyx/**/*.h\n"
            "flow: [a, 'b c', \"d\"]\n"
            "literal: |\n"
            "  first\n"
            "  second\n"
            "folded: >-\n"
            "  one\n"
            "  two\n"
            "plain: first part\n"
            "  second part\n"
            "empty:\n"
            "---\n"
        )
        frontmatter = parse_frontmatter(text.splitlines())
        expected: dict[str, FrontmatterValue] = {
            "name": "it's",
            "description": "tab\there \u00e9",
            "paths": ["**/*.cpp", "Onyx/**/*.h"],
            "flow": ["a", "b c", "d"],
            "literal": "first\nsecond\n",
            "folded": "one two",
            "plain": "first part second part",
            "empty": None,
        }
        _expect(dict(frontmatter.values) == expected, f"parsed {dict(frontmatter.values)!r}")
        _expect(frontmatter.lines["paths"] == 5, "the line of 'paths'")

    def command_line() -> None:
        root = fixtures.copy()
        clean = _run_cli(["--root", str(root)])
        _expect(clean.returncode == EXIT_CLEAN, f"a clean root exits {clean.returncode}: {clean.stdout}{clean.stderr}")
        _append(root / agents_path, "\n`python3 Scripts/Missing.py`\n")
        dirty = _run_cli(["structure", "--root", str(root)])
        line = len((root / agents_path).read_text(encoding="utf-8").splitlines())
        _expect(dirty.returncode == EXIT_VIOLATIONS, f"a violation exits {dirty.returncode}")
        _expect(f"AGENTS.md:{line}: [ScriptMissing]" in dirty.stdout, f"output names file and line: {dirty.stdout}")
        missing = root / "build" / "Missing" / "OnyxEditor"
        references = _run_cli(["references", "--root", str(root), "--editor", str(missing), "--player", str(missing)])
        _expect(references.returncode == EXIT_ENVIRONMENT and "cannot be started" in references.stderr,
                f"references with a missing executable exits {references.returncode}: {references.stderr}")
        incomplete = _run_cli(["references", "--editor", "OnyxEditor"])
        _expect(incomplete.returncode == EXIT_USAGE and "--player" in incomplete.stderr,
                f"references without --player exits {incomplete.returncode}: {incomplete.stderr}")
        usage = _run_cli(["--editor", "OnyxEditor"])
        _expect(usage.returncode == EXIT_USAGE, f"--editor without references exits {usage.returncode}")

    def outside_git() -> None:
        root = fixtures.copy()
        OnyxGit.remove_tree(root / ".git")
        outside = _run_cli(["--root", str(root)])
        _expect(outside.returncode == EXIT_ENVIRONMENT and "git" in outside.stderr,
                f"a root outside git exits {outside.returncode}: {outside.stderr}")

    def qualified_rule() -> None:
        root = fixtures.copy()
        sentence = rules.agents.hard_rules[3]
        prefix = "Unless the orchestrator allows otherwise, "
        _replace(root / agents_path, f"4. {sentence}", f"4. {prefix}{sentence[0].lower()}{sentence[1:]}")
        _expect_findings(check_structure(root), "HardRule", "hard rule 4 is missing", "rule 4 with a qualifier")
        root = fixtures.copy()
        last = rules.agents.hard_rules[-1]
        number = len(rules.agents.hard_rules)
        text = (root / agents_path).read_text(encoding="utf-8")
        lines = text.splitlines()
        start = next(index for index, line in enumerate(lines) if line.startswith(f"{number}. "))
        end = start + 1
        while end < len(lines) and lines[end].startswith("   "):
            end += 1
        _expect(normalize_whitespace(" ".join(lines[start:end])) == normalize_whitespace(f"{number}. {last}"),
                "fixture layout of the last rule")
        lines[end - 1] += " Exception: urgent fixes may skip the tests."
        (root / agents_path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "HardRule", f"hard rule {number} is missing",
                         f"rule {number} with an appended exception")

    def continuation_rule() -> None:
        def with_block(number: int, block: list[str]) -> Path:
            root = fixtures.copy()
            lines = (root / agents_path).read_text(encoding="utf-8").splitlines()
            end = next(index for index, line in enumerate(lines) if line.startswith(f"{number}. ")) + 1
            while end < len(lines) and lines[end].startswith("   "):
                end += 1
            lines[end:end] = block
            (root / agents_path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
            return root

        last = len(rules.agents.hard_rules)
        exception = "Exception: urgent fixes may skip it."
        for number, block, what in (
            (4, ["", f"   {exception}"], "a continuation paragraph indented to its content"),
            (last, ["", f"    {exception}"], "a continuation paragraph indented to its content"),
            (last, ["", f"  {exception}"], "a paragraph indented less than its content"),
            (4, ["", f"\t{exception}"], "a tab-indented paragraph"),
            (4, ["", "   ```text", f"   {exception}", "   ```"], "an indented fenced block"),
            (4, ["", f"   ### {exception}"], "an indented heading"),
            # An indented heading of the section's level or a higher one joins the item too, so it neither ends the
            # section before the last rule's scan sees it nor hides the rules after it.
            (4, ["", f"   ## {exception}"], "an indented '## ' heading"),
            (last, ["", f"   ## {exception}"], "an indented '## ' heading"),
            (last, [f"   ## {exception}"], "an indented '## ' heading without a blank line"),
            (last, ["", f" # {exception}"], "an indented '# ' heading"),
            (last, [f" # {exception}"], "an indented '# ' heading without a blank line"),
        ):
            _expect_findings(check_structure(with_block(number, block)), "HardRule", f"hard rule {number} is missing",
                             f"rule {number} followed by {what}")
        after_list = ["", "These rules are the user's; no document overrides them.", "  An indented line of it."]
        _expect_clean(check_structure(with_block(last, after_list)), "a paragraph in the first column after the list")
        # Where no item is open, an indented heading ends the section as Markdown renders it: its list is no rule.
        notes = [*after_list, "", "  ## Notes", "", "1. A note that is no hard rule."]
        _expect_clean(check_structure(with_block(last, notes)), "an indented '## ' heading after that paragraph")

    def extra_item() -> None:
        root = fixtures.copy()
        number = len(rules.agents.hard_rules)
        text = (root / agents_path).read_text(encoding="utf-8")
        lines = text.splitlines()
        start = next(index for index, line in enumerate(lines) if line.startswith(f"{number}. "))
        end = start + 1
        while end < len(lines) and lines[end].startswith("   "):
            end += 1
        lines.insert(end, f"{number + 1}. Agents may skip reviews on Fridays.")
        (root / agents_path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        beyond = f"lists an item {number + 1} beyond the {number} hard rules"
        _expect_findings(check_structure(root), "HardRule", beyond, "an extra item after the hard rules")
        root = fixtures.copy()
        first = rules.agents.hard_rules[0]
        _append(root / agents_path, "")
        lines = (root / agents_path).read_text(encoding="utf-8").splitlines()
        heading = next(index for index, line in enumerate(lines) if line == f"## {rules.agents.hard_rules_heading}")
        lines.insert(heading + 2, f"1. {first}")
        (root / agents_path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        _expect_findings(check_structure(root), "HardRule", "hard rule 1 is missing", "a repeated item 1")

    def no_main_branch() -> None:
        root = fixtures.copy()
        fixtures.git(root, "branch", "--quiet", "-m", "main", "trunk")
        try:
            check_structure(root)
        except EnvironmentProblem as error:
            _expect("has no main branch" in str(error), f"the refusal names the missing branch: {error}")
        else:
            raise _CaseFailure("a checkout without main was checked as if nothing had merged")
        result = _run_cli(["--root", str(root)])
        _expect(result.returncode == EXIT_ENVIRONMENT and "no main branch" in result.stderr,
                f"the command line exits 4: {result.returncode} {result.stderr}")

    editor = "build/linux-clang-debug/bin/OnyxEditor"
    player = "build/linux-clang-debug/bin/OnyxPlayer"
    planned_command, planned_package = next(
        (name, package) for name, package in sorted(rules.planned_commands.items()) if name not in _FIXTURE_COMMANDS
    )
    planned_tool = planned_command.replace(".", "_", 1)

    def references_pass() -> None:
        root = fixtures.copy()
        _append(root / agents_path,
                f"\nStart with `editor_get_status`, then `mcp__onyx__scene_batch`, `project.create` and the planned "
                f"`{planned_tool}` and `{planned_command}`.\n"
                f"\n```bash\n{editor} run --gpu none --project P --commands F.jsonl --keep-going\n"
                f"{editor} --version --json && {player} --version --json\n```\n"
                "\nNone of `detect_leaks=1`, `build.ninja`, `onyx.d.lua`, `Tests/Scenarios/play_step.jsonl` or "
                "`OnyxEditor/Resources/ProjectTemplate/AGENTS.md` names a command or a flag.\n")
        runner = _FakeExecutables()
        _expect_clean(check_references(root, editor, player, runner), "commands, tools and flags that exist")
        _expect([call[1:3] for call in runner.calls] == [["docs", "export"], ["--help"], ["--help"]],
                f"the executables run: {runner.calls}")
        output = Path(runner.calls[0][4])
        _expect(not output.exists() and output.is_relative_to(OnyxGit.scratch_parent()),
                f"the export lies in the scratch directory, removed afterwards: {output}")

    def references_renamed_tool() -> None:
        root = fixtures.copy()
        _append(root / agents_path, "\nStart with `editor_get_state`.\n")
        findings = check_references(root, editor, player, _FakeExecutables(
            instructions=_FIXTURE_INSTRUCTIONS.replace("editor_get_status", "editor_status")))
        messages = sorted(str(finding) for finding in findings)
        _expect(len(findings) == 2 and all(finding.rule == "ReferenceCommand" for finding in findings)
                and "editor.get_state" in messages[0] and "did you mean editor.get_status?" in messages[0]
                and messages[1].startswith(f"{INSTRUCTIONS_FILE} (OnyxEditor docs export):1:")
                and "editor.status" in messages[1],
                f"a renamed tool in AGENTS.md and in the MCP instructions: {messages}")
        root = fixtures.copy()
        _append(root / agents_path, "\nAttach with `mcp__onyx__scene_batches`.\n")
        _expect_findings(check_references(root, editor, player, _FakeExecutables()), "ReferenceCommand",
                         "scene.batches", "a renamed tool written mcp__onyx__<name>")

    def references_planned_command() -> None:
        root = fixtures.copy()
        _append(root / agents_path, f"\nLater: `{planned_tool}`.\n")
        _expect_clean(check_references(root, editor, player, _FakeExecutables()),
                      f"{planned_command}, planned for WP {planned_package}, which has not merged")
        fixtures.commit(root, "Editor: Add the planned command's work package", planned_package)
        _expect_findings(check_references(root, editor, player, _FakeExecutables()), "ReferenceCommand",
                         f"its work package {planned_package} appears", f"{planned_command} after its WP merged")
        _expect_clean(check_references(root, editor, player, _FakeExecutables(
            commands=_FIXTURE_COMMANDS | {planned_command})), "the command once commands.json has it")

    def references_unknown_flag() -> None:
        root = fixtures.copy()
        _append(root / agents_path, f"\n`{editor} run --gpu-mode none` and `OnyxPlayer.exe --windowed`\n")
        findings = check_references(root, editor, player, _FakeExecutables())
        flags = sorted(finding.message.split("'")[1] for finding in findings if finding.rule == "ReferenceFlag")
        _expect(flags == ["--gpu-mode", "--windowed"] and len(findings) == 2,
                "expected --gpu-mode and --windowed unknown, got " + "; ".join(str(finding) for finding in findings))

    def references_failures() -> None:
        root = fixtures.copy()
        _expect_findings(check_references(root, editor, player, _FakeExecutables(export_exit=3)), "References",
                         "docs export' exited 3", "a failing docs export")
        _expect_findings(check_references(root, editor, player, _FakeExecutables(commands_text='{"Commands": 7}\n')),
                         "References", "holds no Commands array", "a commands.json without commands")
        try:
            check_references(root, "build/missing/OnyxEditorMissing", player, _FakeExecutables())
        except EnvironmentProblem as error:
            _expect("cannot be started" in str(error), f"the message names the executable: {error}")
        else:
            raise _CaseFailure("a missing executable was no environment problem")

    cases: list[tuple[str, Callable[[], None]]] = [("the baseline fixture passes", baseline)]
    for number in range(1, len(rules.agents.hard_rules) + 1):
        cases.append((f"AGENTS.md without hard rule {number} fails", missing_hard_rule(number)))
    cases.extend(
        [
            ("a hard rule reflowed over other line breaks passes; changed words fail", reflowed_rule),
            ("a hard rule with a qualifier or an appended exception fails", qualified_rule),
            ("an exception in a paragraph, fenced block or heading of any level indented under a hard rule fails, "
             "after a blank line too; a paragraph after the list and a heading after that paragraph pass",
             continuation_rule),
            ("an item beyond the hard rules or a repeated item fails", extra_item),
            ("a checkout without a main branch is an environment error (exit 4)", no_main_branch),
            ("references: commands, MCP tools (both forms) and executable flags that exist pass; other words do not "
             "count", references_pass),
            ("references: a renamed MCP tool fails against a fixture commands.json, in a document and in the MCP "
             "instructions", references_renamed_tool),
            ("references: a planned command passes until its WP merges, then fails unless commands.json has it",
             references_planned_command),
            ("references: an OnyxEditor or OnyxPlayer flag that --help lacks fails", references_unknown_flag),
            ("references: a failed docs export or an unreadable commands.json fails; a missing executable exits 4",
             references_failures),
            ("a hard rule outside the hard rules section fails", rule_outside_section),
            (f"a {rules.agents.maximum_lines + 1}-line AGENTS.md fails, {rules.agents.maximum_lines} lines pass",
             line_limit),
            ("AGENTS.md without a required heading fails", missing_heading),
            ("AGENTS.md whose first section is not the hard rules fails", hard_rules_not_first),
            ("a missing AGENTS.md fails", missing_agents),
            ("CLAUDE.md without the line @AGENTS.md (or only in a code block) or missing fails", claude_import),
            (f"a {rules.skills.lines_below}-line skill fails, {rules.skills.lines_below - 1} lines pass",
             skill_line_limit),
            ("a frontmatter name that differs from its directory fails", skill_name),
            ("an empty or missing description fails", skill_description),
            ("a skill without frontmatter or with unreadable frontmatter fails", skill_frontmatter),
            ("onyx-code-style without paths fails; a paths string passes", code_style_paths),
            ("onyx-vendor-update without disable-model-invocation: true fails", vendor_update_invocation),
            ("a table skill missing after its WP's trailer on main fails, before it passes", skill_after_trailer),
            ("a skill directory without SKILL.md fails", skill_without_file),
            ("a template AGENTS.md without the engine's hard rules passes; the template's own rules fail",
             template_passes),
            ("an onyx-make-game copy under the project template fails", template_skill_copy),
            ("a cited Scripts/Missing.py fails", missing_script),
            ("a planned script passes until its WP merges, then fails", planned_script),
            ("a flag its --help lacks fails; listed flags and other commands' flags pass", unknown_flag),
            ("a script path in a fenced block counts; one in prose does not", fenced_and_prose),
            ("a script whose --help fails is reported", broken_help),
            ("a skill's supporting Markdown file is checked", supporting_file),
            ("an unknown key in AgentDocsRules.json fails", invalid_rules),
            ("frontmatter: quoted, flow, block, literal, folded and multi-line plain values", frontmatter_forms),
            ("command line: exit 0 clean, 1 with file and line, 2 for misuse, 4 for a missing executable",
             command_line),
            ("a root outside a git working tree exits 4", outside_git),
        ]
    )
    return cases


def run_self_test() -> int:
    try:
        rules = read_rules(_REPOSITORY_ROOT)
        rules_bytes = (_REPOSITORY_ROOT / RULES_PATH).read_bytes()
    except (OnyxJSON.JSONError, OSError) as error:
        print(f"FAIL the repository's {RULES_PATH} is readable: {error}")
        print("CheckAgentDocs self-test: 0 of 1 cases passed")
        return EXIT_VIOLATIONS
    scratch = Path(tempfile.mkdtemp(prefix="CheckAgentDocsSelfTest-", dir=OnyxGit.scratch_parent()))
    home = scratch / "Home"
    home.mkdir()
    environment = OnyxGit.isolated_git_environment(home)
    # The scratch directory lies inside this repository: git must never walk up from a fixture into it.
    environment["GIT_CEILING_DIRECTORIES"] = str(scratch)
    failures = 0
    cases: list[tuple[str, Callable[[], None]]] = []
    try:
        with OnyxGit.applied_environment(environment):
            fixtures = _Fixtures(scratch, rules, rules_bytes)
            fixtures.create_baseline()
            cases = _self_test_cases(fixtures)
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
    print(f"CheckAgentDocs self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return EXIT_VIOLATIONS if failures or not cases else EXIT_CLEAN


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="CheckAgentDocs.py",
        usage="%(prog)s [structure] [--root DIR]\n       %(prog)s references --editor EXE --player EXE [--root DIR]\n"
        "       %(prog)s --self-test",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Usage:" + documentation.partition("\nUsage:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "mode",
        nargs="?",
        choices=("structure", "references"),
        default="structure",
        help="structure (the default): Lint: AgentDocs; references: Lint: AgentDocs references, which WP 4.3 "
        "registers",
    )
    parser.add_argument("--root", metavar="DIR", help="check the checkout at DIR instead of this script's repository")
    parser.add_argument("--editor", metavar="EXE", help="references mode: the OnyxEditor executable")
    parser.add_argument("--player", metavar="EXE", help="references mode: the OnyxPlayer executable")
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.root or arguments.editor or arguments.player or arguments.mode != "structure":
            parser.error("--self-test takes no other argument")
        return run_self_test()
    root = Path(arguments.root).resolve() if arguments.root else _REPOSITORY_ROOT
    if arguments.mode == "references":
        if not arguments.editor or not arguments.player:
            parser.error("the references mode needs --editor EXE and --player EXE")
        return run_references(root, arguments.editor, arguments.player)
    if arguments.editor or arguments.player:
        parser.error("--editor and --player belong to the references mode")
    return run_structure(root)


if __name__ == "__main__":
    sys.exit(main())
