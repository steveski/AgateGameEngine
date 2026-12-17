#!/usr/bin/env python3
"""Vendor.py: download, extract and verify the third-party trees under Vendor/ (docs/Dependencies.md §7).

Vendor/Vendor.json (Type "VendorManifest", canonical layout through Scripts/OnyxJSON.py) pins every dependency: one
or more Sources, each a URL or a member of another entry's pinned archive (Archive + Member), with the SHA-256 of the
download or of the member; an archive source selects files with Keep and Exclude globs after StripComponents, and a
File source is written under its last path segment or its As name. Each entry also records the TreeSHA256 of
Vendor/<Name>/ and its License: Spdx plus exactly one of these forms, from which sync writes Vendor/<Name>/LICENSE.
  File     The path of a kept file, copied as it is.
  Extract  A range object {File, Begin, End}: the text of the kept file File from the first occurrence of Begin (so
           Begin must be unique in the file) through the next occurrence of End after it, plus a line feed. File,
           Begin and End are required non-empty strings, no other key is allowed, and File is a relative path other
           than LICENSE, the file that sync writes in place of a kept one.
  Text     Inline text, written verbatim.
  Files    A list of items joined in order, each under a line '----- <path> -----', its text ending with a line feed,
           then one blank line. An item is the path of a whole kept file, or a range object {File, Begin, End} that
           means what Extract means, by the same rule and refusals, under a line that names its File. No item may
           repeat another. A whole-file item may name the kept LICENSE, whose upstream text the joined LICENSE then
           carries.

Commands:
  sync [NAME ...]  For every named entry (default: all), take each source from the download cache or download it,
                   check its SHA-256, extract the files that Keep minus Exclude selects into a staging directory, write
                   LICENSE, compute the TreeSHA256, write VERSION.txt last and swap the staging directory into
                   Vendor/<Name>/; the TreeSHA256 is then recorded in Vendor.json. Downloads use HTTPS, the
                   User-Agent "OnyxVendor/1" and only the hosts in ApprovedHosts, redirect targets included: any other
                   host is a hard failure naming the host and the URL. Unselected archive members are skipped unread;
                   a selected symlink, hardlink or device, an absolute path or a '..' component fails the sync, as do
                   a Keep or Exclude pattern that matches no file, a SHA-256 mismatch, a Commit that differs from
                   the commit ID a GitHub archive records, a kept file named VERSION.txt in any letter case or named
                   LICENSE in another letter case ('License'), a kept LICENSE that the License neither is nor lists in
                   Files, a License that names a file that no source keeps, a range whose Begin is not in its file or
                   whose End does not follow Begin, two names that differ only in letter case,
                   a name that Windows cannot hold (< > : " | ? * or a control character, a trailing period or space,
                   a device name such as CON or aux.c) and a file or directory directly in Vendor/<Name>/ whose name
                   is a C or C++ standard library header's when letter case is ignored (Scripts/StandardHeaders.json):
                   on macOS and Windows, which fold case, '#include <version>' opens a VERSION file of any include
                   directory that the compiler searches before its own headers.
  verify [NAME ...]
                   Offline: check that Vendor.json is canonical, recompute the TreeSHA256 of every entry (or of the
                   named ones) as SHA-256 over the sorted lines 'path\\0sha256(bytes)\\n' of every file except
                   VERSION.txt, check that every LICENSE is what sync writes from its License form and the kept files,
                   every range taken from its file again (for a Files list that names the kept LICENSE, every part but
                   that file's replaced text), and that every VERSION.txt is what sync writes, and fail on any file or
                   directory under Vendor/ that no entry lists and on a standard header's name directly in
                   Vendor/<Name>/, as sync does. Vendor/Integration/, Vendor/CMakeLists.txt and Vendor/Vendor.json are
                   ignored.
  update NAME [--source N] [--ref TAG_OR_SHA]
                   Download source N of NAME afresh (1-based; required when NAME has several sources) and print its
                   URL, SHA-256 and the resulting TreeSHA256 for review. --ref moves a GitHub archive or raw-file URL
                   to a tag or a full commit SHA; a tag is resolved with 'git ls-remote' (without the system and user
                   git configuration, so no insteadOf rule redirects it) and its commit printed. An Archive member
                   takes no --ref: it is read from the referenced entry's pinned archive. update never edits
                   Vendor.json or Vendor/.
  --self-test      Offline test of every manifest form and refusal with generated fixture archives and a fake
                   downloader (no sockets), in a temporary directory that it removes afterwards: under $TMPDIR when that
                   names a directory inside the repository (CTest sets TestOutput/Tmp), else under build/Tmp/.
  --root DIR       Work on DIR/Vendor/ instead of the Vendor/ of the repository that holds this script, so a test can
                   verify a copy of some trees; messages then name DIR's Vendor/ directory.

The download cache is .cache/vendor/downloads/ in the main checkout (the parent of 'git rev-parse --git-common-dir'),
shared by every worktree, or the directory $ONYX_VENDOR_CACHE names; files are cached as <SHA-256>-<file name>.

Usage:
    python3 Scripts/Vendor.py [--root DIR] sync [NAME ...]
    python3 Scripts/Vendor.py [--root DIR] verify [NAME ...]
    python3 Scripts/Vendor.py [--root DIR] update NAME [--source N] [--ref TAG_OR_SHA]
    python3 Scripts/Vendor.py --self-test

Exit codes:
    0  success
    1  failure: an invalid manifest, a refused or failed download, a SHA-256 mismatch, unsafe or missing archive
       content, a verification problem, a failed self-test case
    2  usage error: bad arguments, an unknown entry, a missing or out-of-range --source, a --ref the source cannot take
"""

import argparse
import contextlib
import dataclasses
import email.message
import functools
import hashlib
import http.client
import io
import os
import re
import secrets
import shutil
import ssl
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.error
import urllib.parse
import urllib.request
import urllib.response
import zlib
from collections.abc import Callable, Iterable, Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Final, TextIO, TypeAlias

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/Vendor.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

# No bytecode beside the scripts (Arch §16.1): the sibling module imported below is never cached in __pycache__.
sys.dont_write_bytecode = True
_SCRIPTS_DIRECTORY: Final = Path(__file__).resolve().parent
if str(_SCRIPTS_DIRECTORY) not in sys.path:
    # The shared JSON module lives next to this script; this also holds under 'python3 -I'.
    sys.path.insert(0, str(_SCRIPTS_DIRECTORY))

import OnyxJSON  # noqa: E402

_REPOSITORY_ROOT: Final = _SCRIPTS_DIRECTORY.parent

USER_AGENT: Final = "OnyxVendor/1"
MANIFEST_TYPE: Final = "VendorManifest"
MANIFEST_FORMAT_VERSION: Final = 1
KINDS: Final = ("Source", "Binary", "File")
DISTRIBUTIONS: Final = ("Player", "Editor", "Build", "Test")
PLATFORMS: Final = ("Linux", "Windows", "macOS")
LICENSE_NAME: Final = "LICENSE"
VERSION_NAME: Final = "VERSION.txt"
"""The metadata file that sync writes into every tree; never 'VERSION', which macOS and Windows file systems fold to the
standard header <version> (docs/Decisions.md 2026-12-15, 2.amend-5)."""
STANDARD_HEADERS_PATH: Final = _SCRIPTS_DIRECTORY / "StandardHeaders.json"
"""The C and C++ standard library header names (Type StandardHeaders), shared with CheckFiles.py
include-directories."""
STANDARD_HEADERS_TYPE: Final = "StandardHeaders"
VENDOR_DIRECTORY: Final = "Vendor"
MANIFEST_NAME: Final = "Vendor.json"
# Onyx-owned paths under Vendor/ that verify ignores (docs/Dependencies.md §6).
IGNORED_VENDOR_ENTRIES: Final = frozenset({"Integration", "CMakeLists.txt", MANIFEST_NAME})
DOWNLOAD_TIMEOUT_SECONDS: Final = 60
GIT_TIMEOUT_SECONDS: Final = 120
_CHUNK_SIZE: Final = 1 << 20

_NAME_PATTERN: Final = re.compile(r"[A-Z][A-Za-z0-9]*")
_SHA256_PATTERN: Final = re.compile(r"[0-9a-f]{64}")
_COMMIT_PATTERN: Final = re.compile(r"[0-9a-f]{40}")
_HOST_PATTERN: Final = re.compile(r"[a-z0-9](?:[a-z0-9-]*[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]*[a-z0-9])?)+")
_TAG_PATTERN: Final = re.compile(r"[A-Za-z0-9_][A-Za-z0-9._+-]*(?:/[A-Za-z0-9._+-]+)*")
_DRIVE_PATTERN: Final = re.compile(r"[A-Za-z]:")
# Microsoft's file naming rules ("Naming Files, Paths, and Namespaces"): the characters no Windows file name may hold,
# and the device names that are reserved with or without an extension (Windows reads superscript digits as digits).
_WINDOWS_RESERVED_CHARACTERS: Final = frozenset('<>:"|?*')
_WINDOWS_PORT_DIGITS: Final = "123456789\u00b9\u00b2\u00b3"
_WINDOWS_DEVICE_NAMES: Final = frozenset(
    {"CON", "PRN", "AUX", "NUL"} | {f"{port}{digit}" for port in ("COM", "LPT") for digit in _WINDOWS_PORT_DIGITS}
)
_GITHUB_ARCHIVE_URL: Final = re.compile(
    r"https://github\.com/(?P<owner>[A-Za-z0-9_.-]+)/(?P<repository>[A-Za-z0-9_.-]+)/archive/"
    r"(?:refs/tags/(?P<tag>[^?#]+)|(?P<commit>[0-9a-f]{40}))\.tar\.gz"
)
_GITHUB_RAW_URL: Final = re.compile(
    r"https://raw\.githubusercontent\.com/(?P<owner>[A-Za-z0-9_.-]+)/(?P<repository>[A-Za-z0-9_.-]+)/"
    r"(?:refs/(?:tags|heads)/[^/?#]+|[^/?#]+)/(?P<path>[^?#]+)"
)


class VendorError(Exception):
    """A failure: invalid manifest, refused or failed download, hash mismatch, bad archive content (exit code 1)."""


class UsageError(Exception):
    """A usage error: bad arguments or an argument that does not fit the manifest (exit code 2)."""


# ----------------------------------------------------------------------------------------------------------------------
# Manifest model


@dataclass(frozen=True)
class ArchiveSource:
    """A downloaded tar archive (any compression) whose files Keep minus Exclude selects, after StripComponents."""

    index: int  # 1-based position in the entry's Sources
    url: str
    sha256: str | None
    keep: tuple[str, ...]
    exclude: tuple[str, ...]
    strip_components: int

    def describe(self) -> str:
        return self.url


@dataclass(frozen=True)
class FileSource:
    """One file: a download (url) or a member of another entry's pinned archive (archive, member), written as output."""

    index: int
    url: str | None
    archive: str | None
    member: str | None
    sha256: str | None
    output: str

    def describe(self) -> str:
        if self.url is not None:
            return self.url
        return f"{self.archive} archive, member {self.member}"


Source: TypeAlias = ArchiveSource | FileSource


@dataclass(frozen=True)
class LicenseRange:
    """A range of a kept file, License.Extract or a License.Files item of that form: the text from the first occurrence
    of begin through the next occurrence of end after it (_range_text)."""

    file: str
    begin: str
    end: str


LicensePart: TypeAlias = str | LicenseRange
"""A License.Files item: the path of a whole kept file, or a range of one."""


@dataclass(frozen=True)
class LicenseSpec:
    """The entry's license: its SPDX expression and exactly one of file, extract, text and files."""

    spdx: str
    file: str | None = None
    extract: LicenseRange | None = None
    text: str | None = None
    files: tuple[LicensePart, ...] | None = None


@dataclass(frozen=True)
class Dependency:
    """One Vendor.json entry, extracted into Vendor/<name>/."""

    index: int  # position in Dependencies
    name: str
    version: str
    commit: str | None
    kind: str
    distribution: str
    platforms: tuple[str, ...]
    license: LicenseSpec
    sources: tuple[Source, ...]
    tree_sha256: str | None


@dataclass
class Manifest:
    """A parsed Vendor.json; document is the parsed JSON that sync updates and writes back, display its name in
    messages ("Vendor/Vendor.json", or the path of a --root copy)."""

    path: Path
    display: str
    document: dict[str, Any]
    approved_hosts: frozenset[str]
    dependencies: tuple[Dependency, ...]

    def find(self, name: str) -> Dependency:
        for dependency in self.dependencies:
            if dependency.name == name:
                return dependency
        suggestion = OnyxJSON.closest_name(name, [dependency.name for dependency in self.dependencies])
        hint = f"; did you mean '{suggestion}'?" if suggestion else ""
        raise UsageError(f"{self.display} has no entry '{name}'{hint}")

    def archive_source(self, name: str) -> ArchiveSource:
        """The one archive source of the entry name, which Archive/Member sources read (checked at load)."""
        source = next(dependency for dependency in self.dependencies if dependency.name == name).sources[0]
        assert isinstance(source, ArchiveSource)
        return source


# ----------------------------------------------------------------------------------------------------------------------
# Paths and globs


def _path_problem(text: str, *, pattern: bool) -> str | None:
    """Returns why text is not a relative, normalized, '/'-separated path (or Keep/Exclude pattern), or None."""
    if not text:
        return "is empty"
    if text.startswith("/") or _DRIVE_PATTERN.match(text):
        return "is absolute"
    if "\\" in text:
        return "contains a backslash"
    for segment in text.split("/"):
        if segment in ("", ".", ".."):
            return "has an empty, '.' or '..' segment"
        if "[" in segment or "]" in segment:
            return "contains '[' or ']' (not supported)"
        if pattern:
            if "**" in segment and segment != "**":
                return "uses '**' inside a segment ('**' must be a whole segment)"
        elif "*" in segment or "?" in segment:
            return "contains a wildcard"
    return None


def windows_name_problem(path: str) -> str | None:
    """Returns why a vendored file at the relative '/' path could not be checked out on Windows, or None: a segment
    with a reserved character or a control character, one that ends with a period or a space (Windows drops them), or a
    device name (CON, PRN, AUX, NUL, COM1-COM9, LPT1-LPT9, any case, with or without an extension: 'aux.c')."""
    for segment in path.split("/"):
        if any(character in _WINDOWS_RESERVED_CHARACTERS or ord(character) < 0x20 for character in segment):
            return f"its name '{segment}' holds a character that Windows forbids (< > : \" | ? * or a control code)"
        if segment.endswith((".", " ")):
            return f"its name '{segment}' ends with a period or a space, which Windows drops"
        if segment.split(".", 1)[0].rstrip(" ").upper() in _WINDOWS_DEVICE_NAMES:
            return f"its name '{segment}' is a Windows device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9, any extension)"
    return None


def load_standard_headers(path: Path = STANDARD_HEADERS_PATH) -> dict[str, str]:
    """The header names of a StandardHeaders document {CHeaders, CppHeaders, Description, FormatVersion,
    RemovedCppHeaders, Sources, Type}, read strictly, keyed by their case-folded form. Raises VendorError."""
    display = _display_path(path)
    try:
        reader = OnyxJSON.ObjectReader(OnyxJSON.read_file(path), "StandardHeaders", source=display)
        if reader.get("Type", str) != STANDARD_HEADERS_TYPE or reader.get("FormatVersion", int) != 1:
            raise reader.error(f'a StandardHeaders document has Type "{STANDARD_HEADERS_TYPE}" and FormatVersion 1')
        reader.get("Description", str)
        reader.get("Sources", list)
        lists = [reader.get(key, list) for key in ("CHeaders", "CppHeaders", "RemovedCppHeaders")]
        reader.finish()
    except OnyxJSON.JSONError as error:
        raise VendorError(str(error)) from None
    except OSError as error:
        raise VendorError(f"{display}: cannot read the file: {error.strerror or error}") from None
    headers: dict[str, str] = {}
    for names in lists:
        for name in names:
            if not isinstance(name, str) or not re.fullmatch(r"[a-z][a-z0-9_]*(?:\.h)?", name):
                raise VendorError(f"{display}: {name!r} is no standard header name")
            if name in headers:
                raise VendorError(f"{display}: the header '{name}' is listed twice")
            headers[name] = name
    return headers


@functools.cache
def standard_headers() -> dict[str, str]:
    """Scripts/StandardHeaders.json, read once per process. Raises VendorError."""
    return load_standard_headers()


def standard_header_problem(name: str, headers: Mapping[str, str]) -> str | None:
    """Why a file or directory named name directly in an include directory is refused, or None: its case-folded name
    is a standard library header's, so a case-insensitive file system (macOS, Windows) lets a compiler find it before
    the header. The words hold for both kinds: '#include <version>' opens a file VERSION, while Clang and GCC pass over
    a directory and MSVC's handling of one is unverified."""
    header = headers.get(name.casefold())
    if header is None:
        return None
    return (f"its name '{name}' is the standard header <{header}> when letter case is ignored, so on the "
            f"case-insensitive file systems of macOS and Windows a compiler can find it before its own <{header}> "
            "wherever its directory is an include directory")


def compile_pattern(pattern: str) -> re.Pattern[str]:
    """Compiles a Keep/Exclude glob: '*' and '?' match within one segment, a '**' segment matches any number of
    segments (at the end: one or more, so 'include/**' is every file under include/); the whole path must match."""
    segments = pattern.split("/")
    parts = []
    for position, segment in enumerate(segments):
        last = position == len(segments) - 1
        if segment == "**":
            parts.append(".+" if last else "(?:[^/]+/)*")
            continue
        translated = "".join("[^/]*" if c == "*" else "[^/]" if c == "?" else re.escape(c) for c in segment)
        parts.append(translated if last else translated + "/")
    return re.compile("".join(parts))


def _strip_components(name: str, count: int) -> str | None:
    """Returns the member name without its first count components (empty and '.' components dropped), or None when
    nothing remains."""
    parts = [part for part in name.split("/") if part not in ("", ".")]
    if len(parts) <= count:
        return None
    return "/".join(parts[count:])


def _member_problem(member: tarfile.TarInfo) -> str | None:
    """Returns why a selected archive member cannot be vendored, or None for a safe file or directory."""
    name = member.name
    if name.startswith(("/", "\\")) or _DRIVE_PATTERN.match(name):
        return "has an absolute path"
    if "\\" in name:
        return "has a backslash in its path"
    if ".." in name.split("/"):
        return "has a '..' path component"
    if member.issym():
        return f"is a symbolic link (to '{member.linkname}')"
    if member.islnk():
        return f"is a hard link (to '{member.linkname}')"
    if member.isreg() or member.isdir():
        return None
    return "is a device, FIFO or other special file"


def _display_url(url: str) -> str:
    """The URL without its query and fragment (signed redirect URLs are long and change on every request)."""
    parts = urllib.parse.urlsplit(url)
    return urllib.parse.urlunsplit((parts.scheme, parts.netloc, parts.path, "", ""))


def _url_file_name(url: str) -> str:
    return urllib.parse.unquote(urllib.parse.urlsplit(url).path.rsplit("/", 1)[-1])


def check_url(url: str, approved_hosts: frozenset[str], action: str, manifest_display: str) -> None:
    """Fails unless url is an https URL on one of approved_hosts (the ApprovedHosts of the manifest named
    manifest_display); the error names the host and the URL."""
    parts = urllib.parse.urlsplit(url)
    host = (parts.hostname or "").lower()
    if parts.scheme != "https":
        raise VendorError(f"refused {action} {url}: only https URLs are allowed")
    if host not in approved_hosts:
        raise VendorError(f"refused host '{host}' ({action} {url}): it is not in {manifest_display} ApprovedHosts")


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        while chunk := stream.read(_CHUNK_SIZE):
            digest.update(chunk)
    return digest.hexdigest()


# ----------------------------------------------------------------------------------------------------------------------
# Manifest parsing


def _enum(reader: OnyxJSON.ObjectReader, key: str, values: Sequence[str], default: Any = OnyxJSON.REQUIRED) -> str:
    value = reader.get(key, str, default)
    if value not in values:
        suggestion = OnyxJSON.closest_name(value, values)
        hint = f"; did you mean '{suggestion}'?" if suggestion else ""
        raise reader.error(f"{reader.owner}.{key} '{value}' is not one of {', '.join(values)}{hint}", key)
    return value


def _hash(reader: OnyxJSON.ObjectReader, key: str, pattern: re.Pattern[str], what: str, default: Any) -> str | None:
    value = reader.get(key, (str, type(None)), default)
    if value is not None and not pattern.fullmatch(value):
        raise reader.error(f"{reader.owner}.{key} must be null or {what}, not '{value}'", key)
    return value


def _relative_path(reader: OnyxJSON.ObjectReader, value: str, *tokens: str | int) -> str:
    """Checks that value, found at tokens below reader's object (a key, then array indices), is a relative normalized
    path; the message names the field as "<owner>.Files[2]"."""
    what = f"{reader.owner}.{tokens[0]}" + "".join(f"[{token}]" for token in tokens[1:])
    problem = _path_problem(value, pattern=False)
    if problem:
        raise reader.error(f"{what} '{value}' {problem}; it must be a relative path", *tokens)
    return value


def _url(reader: OnyxJSON.ObjectReader) -> str:
    value = reader.get("URL", str)
    parts = urllib.parse.urlsplit(value)
    if parts.scheme != "https" or not parts.hostname or parts.username is not None or parts.fragment:
        raise reader.error(f"{reader.owner}.URL '{value}' must be an https URL with a host", "URL")
    return value


def _patterns(reader: OnyxJSON.ObjectReader, key: str, required: bool) -> tuple[str, ...]:
    values = reader.get(key, list, OnyxJSON.REQUIRED if required else [])
    if required and not values:
        raise reader.error(f"{reader.owner}.{key} must not be empty", key)
    patterns: list[str] = []
    for position, value in enumerate(values):
        if not isinstance(value, str):
            raise reader.error(f"{reader.owner}.{key} must hold strings", key, position)
        problem = _path_problem(value, pattern=True)
        if problem:
            raise reader.error(f"{reader.owner}.{key} pattern '{value}' {problem}", key, position)
        if value in patterns:
            raise reader.error(f"{reader.owner}.{key} lists '{value}' twice", key, position)
        patterns.append(value)
    return tuple(patterns)


def _parse_source(value: Any, number: int, name: str, pointer: str, display: str) -> Source:
    reader = OnyxJSON.ObjectReader(value, f"{name} source {number}", pointer=pointer, source=display)
    sha256 = _hash(reader, "SHA256", _SHA256_PATTERN, "64 lowercase hex digits", OnyxJSON.REQUIRED)
    if reader.has("Keep"):
        for key in ("As", "Archive", "Member"):
            if reader.has(key):
                raise reader.error(f"{reader.owner} is an archive source (it has Keep) and takes no {key}", key)
        url = _url(reader)
        keep = _patterns(reader, "Keep", required=True)
        exclude = _patterns(reader, "Exclude", required=False)
        strip_components = reader.get("StripComponents", int, 0)
        if strip_components < 0:
            raise reader.error(f"{reader.owner}.StripComponents must not be negative", "StripComponents")
        reader.finish()
        return ArchiveSource(number, url, sha256, keep, exclude, strip_components)
    for key in ("Exclude", "StripComponents"):
        if reader.has(key):
            raise reader.error(f"{reader.owner} is a File source (it has no Keep) and takes no {key}", key)
    has_url = reader.has("URL")
    if has_url == (reader.has("Archive") or reader.has("Member")):
        raise reader.error(f"{reader.owner} needs either a URL or an Archive and a Member")
    url = archive = member = None
    if has_url:
        url = _url(reader)
        origin, default_output = "URL", _url_file_name(url)
    else:
        archive = reader.get("Archive", str)
        if not _NAME_PATTERN.fullmatch(archive):
            raise reader.error(f"{reader.owner}.Archive '{archive}' is not an entry name", "Archive")
        member = _relative_path(reader, reader.get("Member", str), "Member")
        origin, default_output = "Member", member.rsplit("/", 1)[-1]
    if reader.has("As"):
        output = _relative_path(reader, reader.get("As", str), "As")
    else:
        problem = _path_problem(default_output, pattern=False)
        if problem:
            raise reader.error(
                f"{reader.owner} needs an As name: the file name '{default_output}' of its {origin} {problem}", origin
            )
        output = default_output
    reader.finish()
    return FileSource(number, url, archive, member, sha256, output)


def _parse_license_range(reader: OnyxJSON.ObjectReader) -> LicenseRange:
    """Reads a range object strictly, by the one rule of License.Extract and of a License.Files item of that form: the
    keys File, Begin and End are required, each a non-empty string, and no other key is allowed; File is a relative
    path other than LICENSE. Each message names reader.owner ("GLFW.License.Files[3]") and the field."""
    path = _relative_path(reader, reader.get("File", str), "File")
    if path == LICENSE_NAME:
        # Sync writes LICENSE over a kept one, so verify could not take the range from the kept file again.
        raise reader.error(
            f"{reader.owner}.File must not be {LICENSE_NAME}: sync writes {LICENSE_NAME} in place of the kept one, so "
            f"no range can be taken from it; name the kept {LICENSE_NAME} whole in a Files list instead",
            "File",
        )
    bounds: list[str] = []
    for key in ("Begin", "End"):
        bound = reader.get(key, str)
        if not bound:
            raise reader.error(f"{reader.owner}.{key} must not be empty", key)
        bounds.append(bound)
    reader.finish()
    return LicenseRange(path, bounds[0], bounds[1])


def _parse_license_files(reader: OnyxJSON.ObjectReader, display: str) -> tuple[LicensePart, ...]:
    """Reads License.Files: a non-empty list whose items are paths of whole kept files or range objects, none
    repeating another."""
    values = reader.get("Files", list)
    if not values:
        raise reader.error(f"{reader.owner}.Files must not be empty", "Files")
    items: list[LicensePart] = []
    for position, value in enumerate(values):
        owner = f"{reader.owner}.Files[{position}]"
        item: LicensePart
        if isinstance(value, str):
            item = _relative_path(reader, value, "Files", position)
        elif isinstance(value, dict):
            pointer = reader.child("Files", position)
            item = _parse_license_range(OnyxJSON.ObjectReader(value, owner, pointer=pointer, source=display))
        else:
            raise reader.error(
                f"{owner} must be the path of a kept file or a range object {{File, Begin, End}}, not "
                f"{OnyxJSON.describe_type(value)}",
                "Files",
                position,
            )
        if item in items:
            raise reader.error(
                f"{owner} repeats {reader.owner}.Files[{items.index(item)}]; list each file and each range once",
                "Files",
                position,
            )
        items.append(item)
    return tuple(items)


def _parse_license(value: Any, name: str, pointer: str, display: str) -> LicenseSpec:
    reader = OnyxJSON.ObjectReader(value, f"{name}.License", pointer=pointer, source=display)
    spdx = reader.get("Spdx", str)
    if not spdx.strip():
        raise reader.error(f"{reader.owner}.Spdx must not be empty", "Spdx")
    forms = [key for key in ("File", "Extract", "Text", "Files") if reader.has(key)]
    if len(forms) != 1:
        found = f", not {' and '.join(forms)}" if forms else ""
        raise reader.error(f"{reader.owner} needs exactly one of File, Extract, Text and Files{found}")
    form = forms[0]
    spec = LicenseSpec(spdx)
    if form == "File":
        spec = LicenseSpec(spdx, file=_relative_path(reader, reader.get("File", str), "File"))
    elif form == "Extract":
        extract = OnyxJSON.ObjectReader(
            reader.get("Extract", dict), f"{name}.License.Extract", pointer=reader.child("Extract"), source=display
        )
        spec = LicenseSpec(spdx, extract=_parse_license_range(extract))
    elif form == "Text":
        text = reader.get("Text", str)
        if not text.strip():
            raise reader.error(f"{reader.owner}.Text must not be empty", "Text")
        spec = LicenseSpec(spdx, text=text)
    else:
        spec = LicenseSpec(spdx, files=_parse_license_files(reader, display))
    reader.finish()
    return spec


def _parse_dependency(value: Any, index: int, display: str) -> Dependency:
    pointer = f"/Dependencies/{index}"
    reader = OnyxJSON.ObjectReader(value, "Dependency", pointer=pointer, source=display)
    name = reader.get("Name", str)
    if not _NAME_PATTERN.fullmatch(name) or name in IGNORED_VENDOR_ENTRIES:
        raise reader.error(f"Dependency Name '{name}' must be a PascalCase directory name (not Integration)", "Name")
    reader.owner = name
    version = reader.get("Version", str)
    if not version.strip():
        raise reader.error(f"{name}.Version must not be empty", "Version")
    commit = _hash(reader, "Commit", _COMMIT_PATTERN, "a full 40-digit lowercase commit SHA", OnyxJSON.REQUIRED)
    kind = _enum(reader, "Kind", KINDS, "Source")
    distribution = _enum(reader, "Distribution", DISTRIBUTIONS)
    platforms_value = reader.get("Platforms", list, list(PLATFORMS))
    if not platforms_value:
        raise reader.error(f"{name}.Platforms must not be empty", "Platforms")
    platforms: list[str] = []
    for position, platform in enumerate(platforms_value):
        if platform not in PLATFORMS or platform in platforms:
            raise reader.error(
                f"{name}.Platforms holds {platform!r}; each of {', '.join(PLATFORMS)} may appear once",
                "Platforms",
                position,
            )
        platforms.append(platform)
    license_spec = _parse_license(reader.get("License", dict), name, reader.child("License"), display)
    sources_value = reader.get("Sources", list)
    if not sources_value:
        raise reader.error(f"{name}.Sources must not be empty", "Sources")
    sources = tuple(
        _parse_source(source, number, name, f"{pointer}/Sources/{number - 1}", display)
        for number, source in enumerate(sources_value, start=1)
    )
    tree_sha256 = _hash(reader, "TreeSHA256", _SHA256_PATTERN, "64 lowercase hex digits", None)
    reader.finish()
    for source in sources:
        if (kind == "File") != isinstance(source, FileSource):
            form = "File sources (no Keep)" if kind == "File" else "archive sources (with Keep)"
            raise reader.error(f"{name} is a {kind} entry, whose sources are {form}", "Sources", source.index - 1)
    outputs = [source.output for source in sources if isinstance(source, FileSource)]
    if len(set(outputs)) != len(outputs):
        raise reader.error(f"{name} writes two File sources to the same path; rename one with As", "Sources")
    return Dependency(
        index, name, version, commit, kind, distribution, tuple(platforms), license_spec, sources, tree_sha256
    )


def _parse_manifest(path: Path, display: str, document: Any) -> Manifest:
    root = OnyxJSON.ObjectReader(document, MANIFEST_TYPE, source=display)
    type_name = root.get("Type", str)
    if type_name != MANIFEST_TYPE:
        raise root.error(f"Type is '{type_name}', expected '{MANIFEST_TYPE}'", "Type")
    format_version = root.get("FormatVersion", int)
    if format_version > MANIFEST_FORMAT_VERSION:
        raise root.error(
            f"FormatVersion {format_version} is newer than {MANIFEST_FORMAT_VERSION}, the newest this script reads",
            "FormatVersion",
        )
    if format_version < 1:
        raise root.error(f"FormatVersion {format_version} is not a valid version", "FormatVersion")
    hosts: list[str] = []
    for position, host in enumerate(root.get("ApprovedHosts", list)):
        if not isinstance(host, str) or not _HOST_PATTERN.fullmatch(host) or host in hosts:
            raise root.error("ApprovedHosts must hold distinct lowercase host names", "ApprovedHosts", position)
        hosts.append(host)
    dependencies_value = root.get("Dependencies", list)
    root.finish()
    dependencies = tuple(_parse_dependency(value, index, display) for index, value in enumerate(dependencies_value))
    seen: dict[str, Dependency] = {}
    for dependency in dependencies:
        first = seen.setdefault(dependency.name.casefold(), dependency)
        if first is not dependency:
            raise root.error(
                f"entry names '{first.name}' and '{dependency.name}' collide (names must differ ignoring case)",
                "Dependencies",
                dependency.index,
                "Name",
            )
    by_name = {dependency.name: dependency for dependency in dependencies}
    for dependency in dependencies:
        for source in dependency.sources:
            if not isinstance(source, FileSource) or source.archive is None:
                continue
            tokens = ("Dependencies", dependency.index, "Sources", source.index - 1, "Archive")
            target = by_name.get(source.archive)
            if target is None or target is dependency:
                raise root.error(
                    f"{dependency.name} source {source.index} reads '{source.archive}', which is not another entry",
                    *tokens,
                )
            if len(target.sources) != 1 or not isinstance(target.sources[0], ArchiveSource):
                raise root.error(
                    f"{dependency.name} source {source.index}: {source.archive} must have exactly one source, an "
                    "archive",
                    *tokens,
                )
    return Manifest(path, display, document, frozenset(hosts), dependencies)


def load_manifest(path: Path, display: str) -> Manifest:
    """Reads and validates Vendor.json; every problem is a VendorError naming the file and the JSON Pointer."""
    try:
        document = OnyxJSON.loads(path.read_bytes(), source=display)
        return _parse_manifest(path, display, document)
    except FileNotFoundError:
        raise VendorError(f"{display} does not exist") from None
    except OnyxJSON.JSONError as error:
        raise VendorError(str(error)) from None


# ----------------------------------------------------------------------------------------------------------------------
# Downloads


class _ApprovedRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Follows a redirect only to an https URL on an approved host; anything else is a VendorError."""

    def __init__(self, approved_hosts: frozenset[str], manifest_display: str, log: Callable[[str], None]) -> None:
        super().__init__()
        self._approved_hosts = approved_hosts
        self._manifest_display = manifest_display
        self._log = log

    def redirect_request(
        self,
        req: urllib.request.Request,
        fp: Any,
        code: int,
        msg: str,
        headers: Any,
        newurl: str,
    ) -> urllib.request.Request | None:
        try:
            check_url(
                newurl, self._approved_hosts, f"redirect from {_display_url(req.full_url)} to", self._manifest_display
            )
        except VendorError:
            fp.close()
            raise
        self._log(f"    redirected to {_display_url(newurl)}")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def _default_transports() -> list[urllib.request.BaseHandler]:
    """The network handlers of a real download: proxies from the environment and verified HTTPS, nothing else."""
    return [urllib.request.ProxyHandler(), urllib.request.HTTPSHandler(context=ssl.create_default_context())]


def _cache_file_name(sha256: str, url: str) -> str:
    name = re.sub(r"[^A-Za-z0-9._-]", "_", _url_file_name(url))[:80].strip(".") or "download"
    return f"{sha256}-{name}"


class Downloader:
    """Fetches sources into the content-addressed download cache, only from approved hosts."""

    def __init__(
        self,
        cache: Path,
        approved_hosts: frozenset[str],
        manifest_display: str,
        transports: Sequence[urllib.request.BaseHandler],
        log: Callable[[str], None],
    ) -> None:
        self.cache = cache
        self.approved_hosts = approved_hosts
        self.manifest_display = manifest_display
        self.log = log
        self.opener = urllib.request.OpenerDirector()
        handlers: list[urllib.request.BaseHandler] = [
            *transports,
            _ApprovedRedirectHandler(approved_hosts, manifest_display, log),
            urllib.request.HTTPDefaultErrorHandler(),
            urllib.request.HTTPErrorProcessor(),
            urllib.request.UnknownHandler(),
        ]
        for handler in handlers:
            self.opener.add_handler(handler)

    def obtain(self, url: str, sha256: str, label: str) -> Path:
        """Returns the cached file of url with the given SHA-256, downloading it when the cache lacks it."""
        check_url(url, self.approved_hosts, "download of", self.manifest_display)
        path = self.cache / _cache_file_name(sha256, url)
        if path.is_file():
            actual = _sha256_file(path)
            if actual == sha256:
                self.log(f"{label}: using the cached {path.name}")
                return path
            self.log(f"{label}: the cached {path.name} is damaged (SHA-256 {actual}); downloading it again")
            path.unlink()
        downloaded, _ = self.download(url, sha256, label)
        return downloaded

    def download(self, url: str, expected: str | None, label: str) -> tuple[Path, str]:
        """Downloads url into the cache and returns (path, SHA-256); a known expected hash must match."""
        check_url(url, self.approved_hosts, "download of", self.manifest_display)
        self.cache.mkdir(parents=True, exist_ok=True)
        self.log(f"{label}: downloading {url}")
        request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "*/*"})
        temporary = self.cache / f".download-{secrets.token_hex(8)}.part"
        digest = hashlib.sha256()
        size = 0
        try:
            with self.opener.open(request, timeout=DOWNLOAD_TIMEOUT_SECONDS) as response:
                if response.status != 200:
                    raise VendorError(f"download of {url} failed: HTTP {response.status}")
                length = response.headers.get("Content-Length")
                with open(temporary, "xb") as stream:
                    while chunk := response.read(_CHUNK_SIZE):
                        stream.write(chunk)
                        digest.update(chunk)
                        size += len(chunk)
                    stream.flush()
                    os.fsync(stream.fileno())
                if length is not None and length.isdigit() and int(length) != size:
                    raise VendorError(f"download of {url} is incomplete: {size} of {length} bytes")
            actual = digest.hexdigest()
            if expected is not None and actual != expected:
                raise VendorError(
                    f"{label}: SHA-256 mismatch for {url}: Vendor.json pins {expected}, the download ({size} bytes) "
                    f"is {actual}. Nothing was changed; check upstream before recording any new hash"
                )
            path = self.cache / _cache_file_name(actual, url)
            os.replace(temporary, path)
        except urllib.error.HTTPError as error:
            raise VendorError(f"download of {url} failed: HTTP {error.code} {error.reason}") from None
        except urllib.error.URLError as error:
            raise VendorError(f"download of {url} failed: {error.reason}") from None
        except (OSError, http.client.HTTPException) as error:
            raise VendorError(f"download of {url} failed: {error}") from None
        finally:
            temporary.unlink(missing_ok=True)
        self.log(f"{label}: downloaded {size} bytes, SHA-256 {actual}")
        return path, actual


def locate_download_cache(repository: Path) -> Path:
    """$ONYX_VENDOR_CACHE, else .cache/vendor/downloads/ beside the main checkout's git directory."""
    override = os.environ.get("ONYX_VENDOR_CACHE")
    if override:
        return Path(override).resolve()
    command = ["git", "rev-parse", "--git-common-dir"]
    try:
        result = subprocess.run(command, cwd=repository, capture_output=True, text=True, timeout=GIT_TIMEOUT_SECONDS)
    except (OSError, subprocess.SubprocessError) as error:
        raise VendorError(f"cannot locate the download cache ({error}); set ONYX_VENDOR_CACHE") from None
    if result.returncode != 0:
        raise VendorError(
            f"cannot locate the download cache: 'git rev-parse --git-common-dir' failed in {repository}: "
            f"{result.stderr.strip()}; set ONYX_VENDOR_CACHE"
        )
    common = Path(result.stdout.strip())
    if not common.is_absolute():
        common = repository / common
    return common.resolve().parent / ".cache" / "vendor" / "downloads"


def git_environment(base: Mapping[str, str]) -> dict[str, str]:
    """The environment of a git network command: base without any git configuration from outside the repository (the
    system and user files, and the GIT_CONFIG* variables that inject settings), so no url.<base>.insteadOf, proxy or
    other setting there can send the request to a host that ApprovedHosts did not check; and without a terminal
    prompt."""
    environment = {name: value for name, value in base.items() if not name.startswith("GIT_CONFIG")}
    environment.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_TERMINAL_PROMPT="0")
    return environment


def resolve_tag_with_git(repository_url: str, tag: str) -> str:
    """Returns the commit a tag of a GitHub repository names (the peeled commit of an annotated tag)."""
    command = [
        "git",
        "-c",
        "http.followRedirects=false",
        "ls-remote",
        repository_url,
        f"refs/tags/{tag}",
        f"refs/tags/{tag}^{{}}",
    ]
    environment = git_environment(os.environ)
    try:
        result = subprocess.run(
            command, capture_output=True, text=True, env=environment, timeout=GIT_TIMEOUT_SECONDS, check=False
        )
    except (OSError, subprocess.SubprocessError) as error:
        raise VendorError(f"git ls-remote {repository_url} failed: {error}") from None
    if result.returncode != 0:
        raise VendorError(f"git ls-remote {repository_url} failed: {result.stderr.strip()}")
    references = {}
    for line in result.stdout.splitlines():
        commit, _, reference = line.partition("\t")
        references[reference] = commit
    commit = references.get(f"refs/tags/{tag}^{{}}") or references.get(f"refs/tags/{tag}")
    if commit is None or not _COMMIT_PATTERN.fullmatch(commit):
        raise VendorError(f"{repository_url} has no tag '{tag}'")
    return commit


@dataclass
class Workspace:
    """Where the commands work: the repository root (holding Vendor/), the output stream, the download cache and
    the network; display names the Vendor directory in messages. The self-test points it at a fixture tree with a
    fake transport and tag resolver."""

    root: Path
    out: TextIO
    cache: Path | None = None
    transports: Callable[[], list[urllib.request.BaseHandler]] = _default_transports
    resolve_tag: Callable[[str, str], str] = resolve_tag_with_git
    display: str = VENDOR_DIRECTORY

    @property
    def vendor(self) -> Path:
        return self.root / VENDOR_DIRECTORY

    @property
    def manifest_path(self) -> Path:
        return self.vendor / MANIFEST_NAME

    @property
    def manifest_display(self) -> str:
        return f"{self.display}/{MANIFEST_NAME}"

    def log(self, message: str) -> None:
        print(message, file=self.out, flush=True)

    def load_manifest(self) -> Manifest:
        return load_manifest(self.manifest_path, self.manifest_display)

    def cache_directory(self) -> Path:
        if self.cache is None:
            self.cache = locate_download_cache(self.root)
        return self.cache

    def downloader(self, manifest: Manifest) -> Downloader:
        return Downloader(
            self.cache_directory(), manifest.approved_hosts, manifest.display, self.transports(), self.log
        )


# ----------------------------------------------------------------------------------------------------------------------
# Building a tree


class _Outputs:
    """The files written into one entry's directory, checked for duplicates, case-only collisions, names that a
    Windows checkout cannot hold and a root entry that would shadow a standard library header."""

    def __init__(self, label: str, headers: Mapping[str, str]) -> None:
        self.label = label
        self.headers = headers
        self.origins: dict[str, str] = {}
        self._folded: dict[str, str] = {}

    def __contains__(self, path: str) -> bool:
        return path in self.origins

    def claim(self, path: str, origin: str) -> None:
        if path in self.origins:
            raise VendorError(f"{self.label}: '{path}' comes from both {self.origins[path]} and {origin}")
        problem = windows_name_problem(path)
        if problem:
            raise VendorError(f"{self.label}: '{path}' from {origin} cannot be checked out on Windows: {problem}")
        root_entry = path.split("/", 1)[0]
        problem = standard_header_problem(root_entry, self.headers)
        if problem:
            raise VendorError(
                f"{self.label}: '{path}' from {origin} puts '{root_entry}' directly in Vendor/{self.label}/, and "
                f"{problem}; exclude it in Vendor.json"
            )
        other = self._folded.setdefault(path.casefold(), path)
        if other != path:
            raise VendorError(
                f"{self.label}: '{other}' and '{path}' differ only in letter case, so they collide on Windows and "
                "macOS"
            )
        self.origins[path] = origin


def _open_archive(path: Path, url: str, label: str) -> tarfile.TarFile:
    try:
        return tarfile.open(path, mode="r:*")
    except (tarfile.TarError, OSError, EOFError, zlib.error) as error:
        raise VendorError(f"{label}: {url} is not a readable tar archive: {error}") from None


def _extract_archive(
    archive_path: Path,
    source: ArchiveSource,
    staging: Path,
    outputs: _Outputs,
    label: str,
    commit: str | None,
) -> None:
    """Extracts the members Keep minus Exclude selects; unselected members are skipped without being read."""
    keep = [(pattern, compile_pattern(pattern)) for pattern in source.keep]
    exclude = [(pattern, compile_pattern(pattern)) for pattern in source.exclude]
    keep_hits = dict.fromkeys(source.keep, 0)
    exclude_hits = dict.fromkeys(source.exclude, 0)
    archive = _open_archive(archive_path, source.url, label)
    try:
        with archive:
            for member in archive:
                relative = _strip_components(member.name, source.strip_components)
                if relative is None:
                    continue
                kept_by = [pattern for pattern, regex in keep if regex.fullmatch(relative)]
                if not kept_by:
                    continue
                excluded_by = [pattern for pattern, regex in exclude if regex.fullmatch(relative)]
                if excluded_by:
                    if not member.isdir():
                        for pattern in excluded_by:
                            exclude_hits[pattern] += 1
                    continue
                problem = _member_problem(member)
                if problem:
                    raise VendorError(
                        f"{label}: the selected archive member '{member.name}' of {source.url} {problem}; "
                        "a vendored tree holds regular files only"
                    )
                if member.isdir():
                    continue
                for pattern in kept_by:
                    keep_hits[pattern] += 1
                outputs.claim(relative, source.url)
                archive.extract(member.replace(name=relative, deep=False), path=staging, filter="data")
            archive_commit = archive.pax_headers.get("comment")
    except (tarfile.TarError, OSError, EOFError, zlib.error) as error:
        raise VendorError(f"{label}: extracting {source.url} failed: {error}") from None
    if commit is not None and archive_commit is not None and _COMMIT_PATTERN.fullmatch(archive_commit):
        if archive_commit != commit:
            raise VendorError(f"{label}: Commit is {commit}, but {source.url} was made from commit {archive_commit}")
    unmatched = [pattern for pattern, hits in keep_hits.items() if hits == 0]
    if unmatched:
        raise VendorError(
            f"{label}: Keep pattern {', '.join(repr(p) for p in unmatched)} matches no file of {source.url} "
            "(did the upstream layout change?)"
        )
    unused = [pattern for pattern, hits in exclude_hits.items() if hits == 0]
    if unused:
        raise VendorError(
            f"{label}: Exclude pattern {', '.join(repr(p) for p in unused)} excludes no kept file of {source.url} "
            "(did the upstream layout change?)"
        )


def _read_member(archive_path: Path, archive_source: ArchiveSource, member_path: str, label: str) -> bytes:
    """Returns the bytes of one regular-file member (its path taken after the archive's StripComponents)."""
    found: bytes | None = None
    archive = _open_archive(archive_path, archive_source.url, label)
    try:
        with archive:
            for member in archive:
                if _strip_components(member.name, archive_source.strip_components) != member_path:
                    continue
                problem = _member_problem(member)
                if problem is None and not member.isreg():
                    problem = "is not a regular file"
                if problem:
                    raise VendorError(f"{label}: member '{member.name}' of {archive_source.url} {problem}")
                if found is not None:
                    raise VendorError(f"{label}: {archive_source.url} holds '{member_path}' twice")
                stream = archive.extractfile(member)
                assert stream is not None
                found = stream.read()
    except (tarfile.TarError, OSError, EOFError, zlib.error) as error:
        raise VendorError(f"{label}: reading {archive_source.url} failed: {error}") from None
    if found is None:
        raise VendorError(f"{label}: {archive_source.url} has no member '{member_path}'")
    return found


def _write_file(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _license_header(path: str) -> bytes:
    """The line that precedes the text of path in a joined LICENSE."""
    return f"----- {path} -----\n".encode("utf-8")


def _join_license_files(parts: Iterable[tuple[str, bytes]]) -> bytes:
    """The joined LICENSE of a License.Files list: each (path, text) as its header line, the text ending with a line
    feed, and one blank line."""
    joined = []
    for path, data in parts:
        if not data.endswith(b"\n"):
            data += b"\n"
        joined.append(_license_header(path) + data + b"\n")
    return b"".join(joined)


def _range_text(data: bytes, license_range: LicenseRange, field: str) -> bytes:
    """The text of a range in data, the bytes of its kept file: from the first occurrence of Begin through the next
    occurrence of End after it, plus a line feed. The one range rule of License.Extract and of a License.Files item;
    field names the range in messages ("License.Extract", "License.Files[3]"). Raises VendorError."""
    begin = license_range.begin.encode("utf-8")
    end = license_range.end.encode("utf-8")
    start = data.find(begin)
    if start < 0:
        raise VendorError(f"{field}.Begin {license_range.begin!r} is not in {license_range.file}")
    stop = data.find(end, start + len(begin))
    if stop < 0:
        raise VendorError(f"{field}.End {license_range.end!r} does not follow Begin in {license_range.file}")
    return data[start : stop + len(end)] + b"\n"


_KeptFileReader: TypeAlias = Callable[[str, str], bytes]
"""read(path, field): the bytes of the kept file path; raises VendorError naming the License field that names path when
no source keeps it."""


def _not_kept(path: str, field: str) -> VendorError:
    """The error for a License field that names a file that no source of the entry keeps."""
    return VendorError(f"{field} '{path}' is not one of the kept files")


def _license_part(item: LicensePart, position: int, read: _KeptFileReader) -> tuple[str, bytes]:
    """License.Files item number position (0-based) as (the path its header line names, its text): a whole kept file
    or a range of one. Raises VendorError."""
    field = f"License.Files[{position}]"
    if isinstance(item, LicenseRange):
        return item.file, _range_text(read(item.file, f"{field}.File"), item, field)
    return item, read(item, field)


def _license_text(spec: LicenseSpec, read: _KeptFileReader) -> bytes | None:
    """The LICENSE that sync writes for spec from the kept files, or None when the kept LICENSE is the license itself
    ("File": "LICENSE"). A Files list that names the kept LICENSE needs read to return its upstream text, which only
    sync still has. Raises VendorError."""
    if spec.file is not None:
        data = read(spec.file, "License.File")
        return None if spec.file == LICENSE_NAME else data
    if spec.extract is not None:
        return _range_text(read(spec.extract.file, "License.Extract.File"), spec.extract, "License.Extract")
    if spec.text is not None:
        return spec.text.encode("utf-8")
    assert spec.files is not None
    return _join_license_files(_license_part(item, position, read) for position, item in enumerate(spec.files))


def _kept_license_problem(spec: LicenseSpec) -> str | None:
    """Why a kept file named LICENSE cannot stay with this License form, or None: it may be the license itself
    ("File": "LICENSE") or one part of a Files list, whose joined text then replaces it."""
    if spec.file == LICENSE_NAME or LICENSE_NAME in (spec.files or ()):
        return None
    return (
        f'a kept file is named {LICENSE_NAME}; make it the license with "File": "{LICENSE_NAME}" or name it in a '
        '"Files" list'
    )


def _license_bytes(spec: LicenseSpec, staging: Path, outputs: _Outputs, label: str) -> bytes | None:
    """The LICENSE content of an entry, or None when the kept file LICENSE is the license itself. A Files list that
    names the kept LICENSE reads its upstream text here, before build_tree writes the joined LICENSE over it."""

    def kept(path: str, field: str) -> bytes:
        if path not in outputs:
            raise _not_kept(path, field)
        return (staging / path).read_bytes()

    try:
        if LICENSE_NAME in outputs:
            problem = _kept_license_problem(spec)
            if problem:
                raise VendorError(problem)
        return _license_text(spec, kept)
    except VendorError as error:
        raise VendorError(f"{label}: {error}") from None


def _list_files(directory: Path, display: str) -> list[str]:
    """Every file under directory as a relative '/' path, sorted by UTF-8 bytes; links and special files fail."""
    files: list[str] = []
    for current, directories, names in os.walk(directory):
        base = Path(current)
        for name in directories:
            if (base / name).is_symlink():
                relative = (base / name).relative_to(directory).as_posix()
                raise VendorError(f"{display}/{relative} is a symbolic link; a vendored tree holds regular files only")
        for name in names:
            path = base / name
            relative = path.relative_to(directory).as_posix()
            try:
                relative.encode("utf-8")
            except UnicodeEncodeError:
                raise VendorError(f"{display}/{relative!r}: the file name is not valid UTF-8") from None
            mode = path.lstat().st_mode
            if stat.S_ISLNK(mode):
                raise VendorError(f"{display}/{relative} is a symbolic link; a vendored tree holds regular files only")
            if not stat.S_ISREG(mode):
                raise VendorError(f"{display}/{relative} is not a regular file")
            files.append(relative)
    files.sort(key=lambda relative: relative.encode("utf-8"))
    return files


def compute_tree_sha256(directory: Path, files: Iterable[str]) -> str:
    """SHA-256 over the lines 'path\\0sha256(bytes)\\n' of files (sorted by UTF-8 bytes), without the root
    VERSION.txt."""
    digest = hashlib.sha256()
    for relative in sorted(files, key=lambda relative: relative.encode("utf-8")):
        if relative == VERSION_NAME:
            continue
        digest.update(relative.encode("utf-8") + b"\0" + _sha256_file(directory / relative).encode("ascii") + b"\n")
    return digest.hexdigest()


def version_text(dependency: Dependency, sources: Sequence[Source], tree_sha256: str | None) -> str:
    """The VERSION.txt file: Name, Version, Commit, each source with its SHA-256, and the TreeSHA256."""
    lines = [f"Name: {dependency.name}", f"Version: {dependency.version}", f"Commit: {dependency.commit or 'none'}"]
    for source in sources:
        lines.append(f"Source: {source.describe()}")
        lines.append(f"SHA256: {source.sha256}")
    lines.append(f"TreeSHA256: {tree_sha256}")
    return "\n".join(lines) + "\n"


def build_tree(
    manifest: Manifest,
    dependency: Dependency,
    sources: Sequence[Source],
    commit: str | None,
    downloader: Downloader,
    staging: Path,
) -> tuple[str, int]:
    """Fills the empty directory staging with the entry's files from sources, LICENSE and finally VERSION.txt; returns
    the TreeSHA256 and the number of files. A GitHub archive that records its commit ID must have been made from
    commit."""
    label = dependency.name
    outputs = _Outputs(label, standard_headers())
    for source in sources:
        if source.sha256 is None:
            raise VendorError(
                f"{label}: source {source.index} has no SHA256 yet; run 'python3 Scripts/Vendor.py update {label} "
                f"--source {source.index}' and record the printed hash"
            )
        if isinstance(source, ArchiveSource):
            archive = downloader.obtain(source.url, source.sha256, label)
            _extract_archive(archive, source, staging, outputs, label, commit)
            continue
        if source.url is not None:
            downloaded = downloader.obtain(source.url, source.sha256, label)
            outputs.claim(source.output, source.url)
            (staging / source.output).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(downloaded, staging / source.output)
            continue
        assert source.archive is not None and source.member is not None
        archive_source = manifest.archive_source(source.archive)
        if archive_source.sha256 is None:
            raise VendorError(f"{label}: the {source.archive} archive has no SHA256 yet")
        archive = downloader.obtain(archive_source.url, archive_source.sha256, source.archive)
        data = _read_member(archive, archive_source, source.member, label)
        actual = _sha256_bytes(data)
        if actual != source.sha256:
            raise VendorError(
                f"{label}: SHA-256 mismatch for {source.describe()}: Vendor.json pins {source.sha256}, the member is "
                f"{actual}"
            )
        outputs.claim(source.output, source.describe())
        _write_file(staging / source.output, data)
    # Compared case-insensitively: macOS and Windows file systems would merge a kept 'version.TXT' with VERSION.txt, and
    # a kept 'License' with the LICENSE written below (a kept LICENSE itself is _license_bytes's to judge).
    metadata = [path for path in outputs.origins if path.casefold() == VERSION_NAME.casefold()]
    metadata += [
        path for path in outputs.origins if path != LICENSE_NAME and path.casefold() == LICENSE_NAME.casefold()
    ]
    if metadata:
        written = VERSION_NAME if metadata[0].casefold() == VERSION_NAME.casefold() else LICENSE_NAME
        raise VendorError(
            f"{label}: a kept file is named '{metadata[0]}', which is {written} when letter case is ignored "
            "(macOS and Windows), the file that Vendor.py writes itself; exclude it in Vendor.json"
        )
    license_data = _license_bytes(dependency.license, staging, outputs, label)
    if license_data is not None:
        _write_file(staging / LICENSE_NAME, license_data)
    files = _list_files(staging, label)
    tree_sha256 = compute_tree_sha256(staging, files)
    _write_file(staging / VERSION_NAME, version_text(dependency, sources, tree_sha256).encode("utf-8"))
    return tree_sha256, len(files) + 1


def _swap_directory(staging: Path, target: Path, log: Callable[[str], None]) -> None:
    """Moves staging to target; an existing target is renamed aside first and removed only after the swap."""
    if not target.exists() and not target.is_symlink():
        os.replace(staging, target)
        return
    retired = target.with_name(f".{target.name}.old-{secrets.token_hex(4)}")
    os.replace(target, retired)
    try:
        os.replace(staging, target)
    except BaseException:
        os.replace(retired, target)
        raise
    try:
        if retired.is_symlink() or not retired.is_dir():
            retired.unlink()
        else:
            shutil.rmtree(retired)
    except OSError as error:
        # The new tree is in place; only the old copy is left, and verify reports it until it is deleted.
        log(f"warning: could not remove the replaced tree {retired} ({error}); delete it by hand")


# ----------------------------------------------------------------------------------------------------------------------
# Commands


def _write_manifest(manifest: Manifest) -> bool:
    data = OnyxJSON.dumps(manifest.document).encode("utf-8")
    if manifest.path.read_bytes() == data:
        return False
    OnyxJSON.write_bytes_atomic(manifest.path, data)
    return True


def sync(workspace: Workspace, names: Sequence[str]) -> None:
    """The sync command (see the module documentation)."""
    manifest = workspace.load_manifest()
    selected = [manifest.find(name) for name in dict.fromkeys(names)] if names else list(manifest.dependencies)
    downloader = workspace.downloader(manifest)
    for dependency in selected:
        staging = workspace.vendor / f".{dependency.name}.staging-{secrets.token_hex(4)}"
        staging.mkdir()
        try:
            tree_sha256, file_count = build_tree(
                manifest, dependency, dependency.sources, dependency.commit, downloader, staging
            )
            _swap_directory(staging, workspace.vendor / dependency.name, workspace.log)
        finally:
            if staging.exists():
                shutil.rmtree(staging, ignore_errors=True)
        if dependency.tree_sha256 not in (None, tree_sha256):
            workspace.log(f"{dependency.name}: TreeSHA256 changed from {dependency.tree_sha256}")
        manifest.document["Dependencies"][dependency.index]["TreeSHA256"] = tree_sha256
        if _write_manifest(manifest):
            workspace.log(f"{dependency.name}: recorded the TreeSHA256 in {manifest.display}")
        workspace.log(
            f"{dependency.name}: synced {workspace.display}/{dependency.name}/ ({file_count} files, TreeSHA256 "
            f"{tree_sha256})"
        )
    _write_manifest(manifest)


def _selected(dependency: Dependency, path: str, patterns: dict[str, re.Pattern[str]]) -> bool:
    """True when a source of dependency writes path: a File source's output, or a file an archive source keeps."""
    for source in dependency.sources:
        if isinstance(source, FileSource):
            if path == source.output:
                return True
            continue
        relative_match = any(patterns[pattern].fullmatch(path) for pattern in source.keep)
        if relative_match and not any(patterns[pattern].fullmatch(path) for pattern in source.exclude):
            return True
    return False


def _license_mismatch(dependency: Dependency, directory: Path, kept: set[str]) -> str | None:
    """verify's offline LICENSE check: why Vendor/<Name>/LICENSE is not what sync writes from the entry's License and
    the kept files, or None. A Files list that names the kept LICENSE replaced that file's upstream text, so only the
    other parts and the frame around the replaced text are compared."""
    spec = dependency.license
    actual = (directory / LICENSE_NAME).read_bytes()

    def read(path: str, field: str) -> bytes:
        if path not in kept:
            raise _not_kept(path, field)
        return (directory / path).read_bytes()

    try:
        if LICENSE_NAME in kept:
            problem = _kept_license_problem(spec)
            if problem:
                return problem
        if spec.files is None or LICENSE_NAME not in spec.files:
            expected = _license_text(spec, read)
            if expected is None or actual == expected:
                return None
            return "it differs from the text that the License and the kept files give"
        position = spec.files.index(LICENSE_NAME)
        read(LICENSE_NAME, f"License.Files[{position}]")
        parts = [_license_part(item, index, read) for index, item in enumerate(spec.files) if index != position]
        before = _join_license_files(parts[:position])
        after = _join_license_files(parts[position:])
    except VendorError as error:
        return str(error)
    prefix = before + _license_header(LICENSE_NAME)
    replaced = actual[len(prefix) : len(actual) - len(after)]
    framed = len(actual) >= len(prefix) + len(after) + 2 and replaced.endswith(b"\n\n")
    if framed and actual.startswith(prefix) and actual.endswith(after):
        return None
    items = ", ".join(repr(item) if isinstance(item, str) else f"a range of {item.file!r}" for item in spec.files)
    return f"its parts do not match the License's Files ({items}) and the kept files"


def _verify_dependency(workspace: Workspace, dependency: Dependency) -> list[str]:
    name = dependency.name
    display = f"{workspace.display}/{name}"
    directory = workspace.vendor / name
    restore = f"run 'python3 Scripts/Vendor.py sync {name}'"
    if directory.is_symlink() or not directory.is_dir():
        return [f"{display}/ is missing; {restore}"]
    try:
        files = _list_files(directory, display)
    except VendorError as error:
        return [str(error)]
    problems = []
    patterns = {
        pattern: compile_pattern(pattern)
        for source in dependency.sources
        if isinstance(source, ArchiveSource)
        for pattern in source.keep + source.exclude
    }
    kept = {path for path in files if path != VERSION_NAME and _selected(dependency, path, patterns)}
    for path in files:
        if path not in kept and path not in (LICENSE_NAME, VERSION_NAME):
            problems.append(f"{display}/{path} is an unlisted file: no source of {name} selects it")
    # Every entry directly in the tree, empty directories included: on macOS and Windows a compiler can find each one
    # before the standard header of the same name wherever the tree's root is an include directory.
    for entry in sorted(path.name for path in directory.iterdir()):
        problem = standard_header_problem(entry, standard_headers())
        if problem:
            problems.append(f"{display}/{entry}: {problem}; exclude it in {workspace.manifest_display}, then {restore}")
    if LICENSE_NAME not in files:
        problems.append(f"{display}/{LICENSE_NAME} is missing; {restore}")
    else:
        mismatch = _license_mismatch(dependency, directory, kept)
        if mismatch:
            problems.append(f"{display}/{LICENSE_NAME} does not match the License of {name}: {mismatch}; {restore}")
    if dependency.tree_sha256 is None:
        problems.append(f"{name} has no TreeSHA256 in {workspace.manifest_display}; {restore}")
    else:
        actual = compute_tree_sha256(directory, files)
        if actual != dependency.tree_sha256:
            problems.append(
                f"{display}/: TreeSHA256 is {actual}, {workspace.manifest_display} records {dependency.tree_sha256}: "
                f"a file was modified, added or removed; {restore}"
            )
    if VERSION_NAME not in files:
        problems.append(f"{display}/{VERSION_NAME} is missing; {restore}")
    elif (directory / VERSION_NAME).read_bytes() != version_text(
        dependency, dependency.sources, dependency.tree_sha256
    ).encode("utf-8"):
        problems.append(f"{display}/{VERSION_NAME} does not match {workspace.manifest_display}; {restore}")
    if not problems:
        workspace.log(f"{name}: {len(files)} files, TreeSHA256 {dependency.tree_sha256}: ok")
    return problems


def verify(workspace: Workspace, names: Sequence[str] = ()) -> None:
    """The verify command (see the module documentation): every entry, or only the named ones (a copy of some trees,
    as the 'verify detects a modified file' test makes). Offline: it never touches the download cache."""
    manifest = workspace.load_manifest()
    selected = [manifest.find(name) for name in dict.fromkeys(names)] if names else list(manifest.dependencies)
    problems: list[str] = []
    if manifest.path.read_bytes() != OnyxJSON.dumps(manifest.document).encode("utf-8"):
        problems.append(
            f"{manifest.display} is not in the canonical layout; rewrite it with "
            f"'python3 Scripts/OnyxJSON.py --format {manifest.display}'"
        )
    entry_names = {dependency.name for dependency in manifest.dependencies}
    for path in sorted(workspace.vendor.iterdir(), key=lambda path: path.name):
        if path.name in IGNORED_VENDOR_ENTRIES:
            continue
        if path.name in entry_names and path.is_dir() and not path.is_symlink():
            continue
        problems.append(f"{workspace.display}/{path.name} is unlisted: no entry of {MANIFEST_NAME} is named so")
    for dependency in selected:
        problems.extend(_verify_dependency(workspace, dependency))
    for problem in problems:
        workspace.log(f"problem: {problem}")
    if problems:
        raise VendorError(f"verify found {len(problems)} problem{'s' if len(problems) > 1 else ''}")
    if names:
        checked = ", ".join(dependency.name for dependency in selected)
        workspace.log(
            f"verify: {checked} match{'es' if len(selected) == 1 else ''} {manifest.display} "
            f"({len(selected)} of {len(manifest.dependencies)} entries checked)"
        )
    else:
        workspace.log(f"verify: all {len(selected)} entries match {manifest.display}")


@dataclass(frozen=True)
class _GitHubLocation:
    owner: str
    repository: str
    path: str | None  # the file path of a raw-file URL; None for an archive URL

    @property
    def repository_url(self) -> str:
        return f"https://github.com/{self.owner}/{self.repository}"

    def url(self, tag: str | None, commit: str) -> str:
        if self.path is not None:
            return f"https://raw.githubusercontent.com/{self.owner}/{self.repository}/{commit}/{self.path}"
        if tag is not None:
            return f"{self.repository_url}/archive/refs/tags/{urllib.parse.quote(tag, safe='/._+-')}.tar.gz"
        return f"{self.repository_url}/archive/{commit}.tar.gz"


def _github_location(url: str) -> _GitHubLocation | None:
    if match := _GITHUB_ARCHIVE_URL.fullmatch(url):
        return _GitHubLocation(match["owner"], match["repository"], None)
    if match := _GITHUB_RAW_URL.fullmatch(url):
        return _GitHubLocation(match["owner"], match["repository"], match["path"])
    return None


def update(workspace: Workspace, name: str, source_number: int | None, ref: str | None) -> None:
    """The update command (see the module documentation)."""
    manifest = workspace.load_manifest()
    dependency = manifest.find(name)
    count = len(dependency.sources)
    if source_number is None:
        if count > 1:
            raise UsageError(f"{name} has {count} sources: choose one with --source 1 to {count}")
        source_number = 1
    if not 1 <= source_number <= count:
        raise UsageError(f"--source {source_number} is out of range: {name} has {count} source(s)")
    source = dependency.sources[source_number - 1]
    commit: str | None = None
    if ref is not None:
        if source.url is None:
            raise UsageError(
                f"source {source_number} of {name} is a member of the {source.archive} archive and takes no --ref: "
                f"update the {source.archive} pin, then run 'update {name} --source {source_number}'"
            )
        location = _github_location(source.url)
        if location is None:
            raise UsageError(
                f"--ref needs a GitHub archive or raw-file URL, and source {source_number} of {name} is "
                f"{source.url}: edit its URL in {manifest.display}, then run update without --ref"
            )
        tag: str | None = None
        if re.fullmatch(r"[0-9a-fA-F]{40}", ref):
            commit = ref.lower()
        elif _TAG_PATTERN.fullmatch(ref) and ".." not in ref and not ref.endswith((".lock", "/")):
            check_url(location.repository_url, manifest.approved_hosts, "git ls-remote of", manifest.display)
            commit = workspace.resolve_tag(location.repository_url, ref)
            tag = ref
        else:
            raise UsageError(f"--ref '{ref}' is neither a tag name nor a full 40-digit commit SHA")
        source = dataclasses.replace(source, url=location.url(tag, commit), sha256=None)
    downloader = workspace.downloader(manifest)
    if isinstance(source, FileSource) and source.url is None:
        assert source.archive is not None and source.member is not None
        archive_source = manifest.archive_source(source.archive)
        if archive_source.sha256 is None:
            raise VendorError(f"{name}: the {source.archive} archive has no SHA256 yet")
        archive = downloader.obtain(archive_source.url, archive_source.sha256, source.archive)
        sha256 = _sha256_bytes(_read_member(archive, archive_source, source.member, name))
    else:
        assert source.url is not None
        _, sha256 = downloader.download(source.url, None, name)
    pinned = dependency.sources[source_number - 1]
    source = dataclasses.replace(source, sha256=sha256)
    sources = [source if candidate.index == source_number else candidate for candidate in dependency.sources]
    staging = Path(tempfile.mkdtemp(prefix=".update-", dir=workspace.cache_directory()))
    tree_problem: str | None = None
    tree_sha256: str | None = None
    try:
        tree_sha256, _ = build_tree(manifest, dependency, sources, commit or dependency.commit, downloader, staging)
    except VendorError as error:
        tree_problem = str(error)
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    workspace.log(f"{name} source {source_number} of {count}:")
    workspace.log(f"  Source:     {source.describe()}")
    if commit is not None:
        workspace.log(f"  Commit:     {commit}")
    sha256_note = " (unchanged)" if sha256 == pinned.sha256 else f" (Vendor.json: {pinned.sha256})"
    workspace.log(f"  SHA256:     {sha256}{sha256_note}")
    if tree_sha256 is not None:
        recorded = dependency.tree_sha256
        tree_note = " (unchanged)" if tree_sha256 == recorded else f" (Vendor.json: {recorded})"
        workspace.log(f"  TreeSHA256: {tree_sha256}{tree_note}")
        same_pin = commit in (None, dependency.commit)
        if same_pin and sha256 != pinned.sha256 and tree_sha256 == dependency.tree_sha256:
            workspace.log(
                "The download changed but the tree did not: upstream recompressed it. Accept the new SHA256 in a "
                "separate commit (Work-Package: env-<YYYY-MM-DD>)."
            )
    workspace.log(
        f"{manifest.display} is unchanged: review the upstream changes, record these values, then run "
        f"'python3 Scripts/Vendor.py sync {name}'."
    )
    if tree_problem is not None:
        raise VendorError(f"the TreeSHA256 was not computed: {tree_problem}")


# ----------------------------------------------------------------------------------------------------------------------
# Self-test


class _FakeTransport(urllib.request.BaseHandler):
    """Serves https requests from a table, without sockets, recording every URL and User-Agent it is asked for."""

    def __init__(self) -> None:
        self.routes: dict[str, tuple[int, bytes]] = {}
        self.declared_lengths: dict[str, int] = {}  # a Content-Length that differs from the body's length
        self.requests: list[str] = []
        self.user_agents: set[str | None] = set()

    def serve(self, url: str, body: bytes) -> None:
        self.routes[url] = (200, body)

    def serve_truncated(self, url: str, body: bytes, declared_length: int) -> None:
        """Serves body under a Content-Length of declared_length, as a connection that broke off would."""
        self.routes[url] = (200, body)
        self.declared_lengths[url] = declared_length

    def redirect(self, url: str, location: str) -> None:
        self.routes[url] = (302, location.encode("ascii"))

    def https_open(self, request: urllib.request.Request) -> urllib.response.addinfourl:
        url = request.full_url
        self.requests.append(url)
        self.user_agents.add(request.get_header("User-agent"))
        status, payload = self.routes.get(url, (404, b"not found"))
        headers = email.message.Message()
        body = payload
        if status == 302:
            headers["Location"] = payload.decode("ascii")
            body = b""
        headers["Content-Length"] = str(self.declared_lengths.get(url, len(body)))
        response = urllib.response.addinfourl(io.BytesIO(body), headers, url, status)
        response.msg = http.client.responses[status]
        return response


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


def _expect_error(action: Callable[[], object], error_type: type[Exception], *fragments: str) -> str:
    try:
        action()
    except error_type as error:
        for fragment in fragments:
            if fragment not in str(error):
                raise _CaseFailure(f"error {str(error)!r} does not mention {fragment!r}") from None
        return str(error)
    raise _CaseFailure(f"no {error_type.__name__} (expected one mentioning {', '.join(map(repr, fragments))})")


def _tar(members: Sequence[tuple[str, str, bytes | str]], compressed: bool, commit: str | None = None) -> bytes:
    """Builds a tar archive in memory; members are (kind, name, data or link target)."""
    buffer = io.BytesIO()
    pax_headers = {"comment": commit} if commit else None
    with tarfile.open(
        fileobj=buffer, mode="w:gz" if compressed else "w", format=tarfile.PAX_FORMAT, pax_headers=pax_headers
    ) as archive:
        for kind, name, payload in members:
            info = tarfile.TarInfo(name)
            info.mtime = 1767225600
            info.mode = 0o755 if kind == "dir" else 0o644
            if kind == "file":
                assert isinstance(payload, bytes)
                info.size = len(payload)
                archive.addfile(info, io.BytesIO(payload))
                continue
            info.type = {
                "dir": tarfile.DIRTYPE,
                "symlink": tarfile.SYMTYPE,
                "hardlink": tarfile.LNKTYPE,
                "fifo": tarfile.FIFOTYPE,
            }[kind]
            if kind in ("symlink", "hardlink"):
                assert isinstance(payload, str)
                info.linkname = payload
            archive.addfile(info)
    return buffer.getvalue()


_ALPHA_COMMIT: Final = "1" * 40
_ALPHA2_COMMIT: Final = "2" * 40
_FONT_COMMIT_1: Final = "3" * 40
_FONT_COMMIT_2: Final = "4" * 40
_ALPHA_URL: Final = "https://github.com/onyx-test/alpha/archive/refs/tags/v1.0.tar.gz"
_ALPHA2_URL: Final = "https://github.com/onyx-test/alpha/archive/refs/tags/v2.0.tar.gz"
_FONT_URL: Final = "https://raw.githubusercontent.com/onyx-test/fonts/{commit}/ofl/cousine/OFL.txt"
_FIXTURE_HOSTS: Final = ["codeload.github.com", "downloads.example.com", "github.com", "raw.githubusercontent.com"]
_ALPHA_LICENSE: Final = b"Alpha License\n\nPermission is granted to test.\n"
_ALPHA_HEADER: Final = (
    b"/*\n * Copyright (c) 2026 Alpha Authors\n *\n * Permission is hereby granted, free of charge.\n"
    b" * THE SOFTWARE IS PROVIDED AS IS, ... OTHER DEALINGS IN THE SOFTWARE.\n */\nint Alpha(void);\n"
)
_OFL_1: Final = b"Copyright 2013 The Cousine Project Authors\nSIL OPEN FONT LICENSE Version 1.1"
_OFL_2: Final = b"Copyright 2013 The Cousine Project Authors\nSIL OPEN FONT LICENSE Version 1.1 (revised)\n"
_GAMMA_TEXT: Final = "Gamma data: no rights reserved.\nhttps://downloads.example.com/data/\n"
_SIGMA_URL: Final = "https://downloads.example.com/sigma/sigma-1.0.tar.gz"
_SIGMA_LICENSE: Final = b"Sigma License\n\nSigma bundles fmt; see its license below.\n"
_SIGMA_FMT_LICENSE: Final = b"Copyright (c) 2012 - present, fmt authors\nPermission is granted."
# Heta, an archaic Greek letter (the classical ones are taken), has GLFW's layout: a license file and protocol files
# whose <copyright> blocks the joined LICENSE carries as ranges.
_HETA_URL: Final = "https://downloads.example.com/heta/heta-1.0.tar.gz"
_HETA_LICENSE: Final = b"Heta License\n\nPermission is granted to use this fixture.\n"
_HETA_PROTOCOL: Final = (
    '<?xml version="1.0" encoding="UTF-8"?>\n<protocol name="{name}">\n  <copyright>\n'
    "    Copyright 2026 {owner} Authors\n\n    Permission is hereby granted, free of charge.\n  </copyright>\n"
    '  <interface name="{name}_manager" version="1"/>\n</protocol>\n'
)
_HETA_ONE: Final = _HETA_PROTOCOL.format(name="one", owner="One").encode("utf-8")
_HETA_TWO: Final = _HETA_PROTOCOL.format(name="two", owner="Two").encode("utf-8")
_HETA_JOINED: Final = (
    b"----- LICENSE.md -----\nHeta License\n\nPermission is granted to use this fixture.\n\n"
    b"----- protocols/one.xml -----\n<copyright>\n    Copyright 2026 One Authors\n\n"
    b"    Permission is hereby granted, free of charge.\n  </copyright>\n\n"
    b"----- protocols/two.xml -----\n<copyright>\n    Copyright 2026 Two Authors\n\n"
    b"    Permission is hereby granted, free of charge.\n  </copyright>\n\n"
)
"""Vendor/Heta/LICENSE as sync must write it, spelled out rather than computed by the code under test."""
# San, another archaic Greek letter, has Cereal's form: a File entry whose one download is the upstream LICENSE that its
# License.Files names, so the joined LICENSE that sync writes takes the place of the download.
_SAN_COMMIT: Final = "5" * 40
_SAN_URL: Final = f"https://raw.githubusercontent.com/onyx-test/san/{_SAN_COMMIT}/LICENSE"
_SAN_LICENSE: Final = b"Copyright (c) 2026, San Authors\nAll rights reserved.\n\nRedistribution and use are permitted.\n"
_SAN_JOINED: Final = (
    b"----- LICENSE -----\nCopyright (c) 2026, San Authors\nAll rights reserved.\n\n"
    b"Redistribution and use are permitted.\n\n"
)
"""Vendor/San/LICENSE as sync must write it, spelled out rather than computed by the code under test."""


def _alpha_archive(top: str, commit: str, extra: bytes = b"") -> bytes:
    return _tar(
        [
            ("dir", f"{top}/", b""),
            ("file", f"{top}/include/alpha.h", b"#pragma once\nint Alpha(void);\n" + extra),
            ("file", f"{top}/include/detail/impl.h", b"#pragma once\n"),
            ("file", f"{top}/src/alpha.c", b"int Alpha(void) { return 1; }\n"),
            ("file", f"{top}/src/main.c", b"int main(void) { return 0; }\n"),
            ("file", f"{top}/src/tool/extra.c", b"int Extra(void) { return 2; }\n"),
            ("file", f"{top}/LICENSE.txt", _ALPHA_LICENSE),
            ("file", f"{top}/header.h", _ALPHA_HEADER),
            ("file", f"{top}/README.md", b"# Alpha\n"),
            ("symlink", f"{top}/docs/link.md", "../README.md"),
            ("symlink", f"{top}/include-link", "include"),
        ],
        compressed=True,
        commit=commit,
    )


def _source(
    url: str, data: bytes, keep: list[str], exclude: list[str] | None = None, strip: int = 1
) -> dict[str, Any]:
    """An archive source entry of a fixture manifest, pinned to the SHA-256 of data."""
    return {
        "Exclude": exclude or [],
        "Keep": keep,
        "SHA256": _sha256_bytes(data),
        "StripComponents": strip,
        "URL": url,
    }


def _entry(
    name: str, kind: str, license: dict[str, Any], sources: list[dict[str, Any]], **fields: Any
) -> dict[str, Any]:
    """A fixture manifest entry with every field; fields override the defaults."""
    entry = {
        "Commit": None,
        "Distribution": "Player",
        "Kind": kind,
        "License": license,
        "Name": name,
        "Platforms": list(PLATFORMS),
        "Sources": sources,
        "TreeSHA256": None,
        "Version": "1.0",
    }
    entry.update(fields)
    return entry


class _Fixture:
    """Upstream archives and downloads served by a fake transport, and two fixture repositories: Good (every form
    that must work) and Bad (one failing entry per refusal of sync)."""

    def __init__(self, scratch: Path) -> None:
        self.scratch = scratch
        self.transport = _FakeTransport()
        self.tags: dict[tuple[str, str], str] = {("https://github.com/onyx-test/alpha", "v2.0"): _ALPHA2_COMMIT}
        self.alpha = _alpha_archive("alpha-1.0", _ALPHA_COMMIT)
        self.alpha2 = _alpha_archive("alpha-2.0", _ALPHA2_COMMIT, extra=b"int AlphaTwo(void);\n")
        self.beta = _tar(
            [
                ("dir", "Beta/", b""),
                ("file", "Beta/lib/libbeta.dylib", b"\xcf\xfa\xed\xfe" + bytes(range(256))),
                ("symlink", "Beta/lib/libbeta.1.dylib", "libbeta.dylib"),
                ("file", "Beta/include/beta.h", b"#pragma once\n"),
                ("file", "Beta/LICENSE", b"Beta License\n"),
            ],
            compressed=False,
        )
        self.sigma = _tar(
            [
                ("dir", "sigma-1.0/", b""),
                ("file", "sigma-1.0/LICENSE", _SIGMA_LICENSE),
                ("file", "sigma-1.0/include/sigma.h", b"#pragma once\nint Sigma(void);\n"),
                ("file", "sigma-1.0/include/bundled/fmt.license.rst", _SIGMA_FMT_LICENSE),
                ("file", "sigma-1.0/README.md", b"# Sigma\n"),
            ],
            compressed=True,
        )
        self.heta = _tar(
            [
                ("dir", "heta-1.0/", b""),
                ("file", "heta-1.0/LICENSE.md", _HETA_LICENSE),
                ("file", "heta-1.0/protocols/one.xml", _HETA_ONE),
                ("file", "heta-1.0/protocols/two.xml", _HETA_TWO),
                ("file", "heta-1.0/src/heta.c", b"int Heta(void) { return 8; }\n"),
                ("file", "heta-1.0/README.md", b"# Heta\n"),
            ],
            compressed=True,
        )
        self.first = b"\x00first binary download\xff"
        self.second = b"second download\n"
        self.transport.redirect(_ALPHA_URL, "https://codeload.github.com/onyx-test/alpha/tar.gz/refs/tags/v1.0")
        self.transport.serve("https://codeload.github.com/onyx-test/alpha/tar.gz/refs/tags/v1.0", self.alpha)
        self.transport.redirect(_ALPHA2_URL, "https://codeload.github.com/onyx-test/alpha/tar.gz/refs/tags/v2.0")
        self.transport.serve("https://codeload.github.com/onyx-test/alpha/tar.gz/refs/tags/v2.0", self.alpha2)
        self.transport.serve("https://downloads.example.com/beta/Beta-macos.tar", self.beta)
        self.transport.serve(_SIGMA_URL, self.sigma)
        self.transport.serve(_HETA_URL, self.heta)
        self.transport.serve("https://downloads.example.com/data/first.bin", self.first)
        self.transport.serve("https://downloads.example.com/data/second%20file.bin", self.second)
        self.transport.serve(_FONT_URL.format(commit=_FONT_COMMIT_1), _OFL_1)
        self.transport.serve(_FONT_URL.format(commit=_FONT_COMMIT_2), _OFL_2)
        self.good = self._repository("Good", self._good_entries())
        self.bad = self._repository("Bad", self._bad_entries())

    def _repository(self, name: str, entries: list[dict[str, Any]]) -> Workspace:
        root = self.scratch / name
        (root / VENDOR_DIRECTORY / "Integration").mkdir(parents=True)
        (root / VENDOR_DIRECTORY / "CMakeLists.txt").write_text("# Onyx-owned\n", encoding="utf-8")
        document = {
            "ApprovedHosts": _FIXTURE_HOSTS,
            "Dependencies": entries,
            "FormatVersion": MANIFEST_FORMAT_VERSION,
            "Type": MANIFEST_TYPE,
        }
        OnyxJSON.write_file(root / VENDOR_DIRECTORY / MANIFEST_NAME, document)
        return Workspace(
            root=root,
            out=io.StringIO(),
            cache=self.scratch / "Cache",
            transports=lambda: [self.transport],
            resolve_tag=self._resolve_tag,
        )

    def _resolve_tag(self, repository_url: str, tag: str) -> str:
        if (repository_url, tag) not in self.tags:
            raise VendorError(f"{repository_url} has no tag '{tag}'")
        return self.tags[(repository_url, tag)]

    def _good_entries(self) -> list[dict[str, Any]]:
        return [
            _entry(
                "Alpha",
                "Source",
                {"File": "LICENSE.txt", "Spdx": "MIT"},
                [_source(_ALPHA_URL, self.alpha, ["include/**", "src/*.c", "LICENSE.txt"], ["src/main.c"])],
                Commit=_ALPHA_COMMIT,
            ),
            _entry(
                "Beta",
                "Binary",
                {"File": "Beta/LICENSE", "Spdx": "Apache-2.0"},
                [
                    _source(
                        "https://downloads.example.com/beta/Beta-macos.tar",
                        self.beta,
                        ["Beta/lib/libbeta.dylib", "Beta/LICENSE"],
                        strip=0,
                    )
                ],
                Platforms=["macOS"],
            ),
            _entry(
                "Gamma",
                "File",
                {"Spdx": "CC0-1.0", "Text": _GAMMA_TEXT},
                [
                    {"SHA256": _sha256_bytes(self.first), "URL": "https://downloads.example.com/data/first.bin"},
                    {
                        "As": "Second.bin",
                        "SHA256": _sha256_bytes(self.second),
                        "URL": "https://downloads.example.com/data/second%20file.bin",
                    },
                ],
                Distribution="Test",
            ),
            _entry(
                "Delta",
                "File",
                {"Files": ["AlphaLicense.txt", "OFL.txt"], "Spdx": "MIT AND OFL-1.1"},
                [
                    {
                        "Archive": "Alpha",
                        "As": "AlphaLicense.txt",
                        "Member": "LICENSE.txt",
                        "SHA256": _sha256_bytes(_ALPHA_LICENSE),
                    },
                    {"SHA256": _sha256_bytes(_OFL_1), "URL": _FONT_URL.format(commit=_FONT_COMMIT_1)},
                ],
            ),
            _entry(
                "Epsilon",
                "Source",
                {
                    "Extract": {
                        "Begin": "Copyright (c) 2026",
                        "End": "OTHER DEALINGS IN THE SOFTWARE.",
                        "File": "header.h",
                    },
                    "Spdx": "MIT",
                },
                [_source(_ALPHA_URL, self.alpha, ["header.h"])],
                Commit=_ALPHA_COMMIT,
                Distribution="Editor",
            ),
            _entry(
                "Sigma",
                "Source",
                {"Files": ["LICENSE", "include/bundled/fmt.license.rst"], "Spdx": "MIT"},
                [_source(_SIGMA_URL, self.sigma, ["include/**", "LICENSE"])],
            ),
            _entry(
                "Heta",
                "Source",
                {
                    "Files": [
                        "LICENSE.md",
                        {"Begin": "<copyright>", "End": "</copyright>", "File": "protocols/one.xml"},
                        {"Begin": "<copyright>", "End": "</copyright>", "File": "protocols/two.xml"},
                    ],
                    "Spdx": "Zlib AND MIT",
                },
                [_source(_HETA_URL, self.heta, ["LICENSE.md", "protocols/*.xml", "src/*.c"])],
            ),
        ]

    def _bad_archive(self, name: str, members: Sequence[tuple[str, str, bytes | str]]) -> tuple[str, bytes]:
        top = name.lower()
        data = _tar([("dir", f"{top}/", b""), ("file", f"{top}/include/real.h", b"int real;\n"), *members], True)
        url = f"https://downloads.example.com/bad/{top}.tar.gz"
        self.transport.serve(url, data)
        return url, data

    def _bad_entries(self) -> list[dict[str, Any]]:
        license_file = {"File": "include/real.h", "Spdx": "MIT"}
        entries = []

        def add(name: str, members: Sequence[tuple[str, str, bytes | str]], **source_fields: Any) -> None:
            url, data = self._bad_archive(name, members)
            source = _source(url, data, ["include/**"])
            source.update(source_fields)
            entries.append(_entry(name, "Source", license_file, [source]))

        entries.append(
            _entry("Zeta", "Source", license_file, [_source("https://mirror.example.net/zeta.tar.gz", b"z", ["a"])])
        )
        self.transport.redirect("https://downloads.example.com/eta.tar.gz", "https://mirror.example.net/eta.tar.gz")
        self.transport.serve("https://mirror.example.net/eta.tar.gz", self.alpha)
        entries.append(
            _entry("Eta", "Source", license_file, [_source("https://downloads.example.com/eta.tar.gz", b"e", ["a"])])
        )
        add("Theta", [("symlink", "theta/include/link.h", "real.h")])
        add("Iota", [], Keep=["include/**", "missing/**"])
        add("Kappa", [], SHA256="0" * 64)
        add("Lambda", [("hardlink", "lambda/include/hard.h", "lambda/include/real.h")])
        add("Mu", [("file", "mu/include/../../escape.h", b"int escape;\n")])
        add("Nu", [("file", "/nu/include/absolute.h", b"int absolute;\n")])
        add("Xi", [("fifo", "xi/include/pipe", b"")])
        add("Pi", [], Exclude=["include/absent.h"])
        omicron = _tar([("file", "omicron/include/real.h", b"int real;\n")], True, commit=_ALPHA_COMMIT)
        omicron_url = "https://downloads.example.com/bad/omicron.tar.gz"
        self.transport.serve(omicron_url, omicron)
        entries.append(
            _entry(
                "Omicron",
                "Source",
                license_file,
                [_source(omicron_url, omicron, ["include/**"])],
                Commit=_ALPHA2_COMMIT,
            )
        )
        entries.append(
            _entry(
                "Rho",
                "File",
                {"Spdx": "MIT", "Text": "Rho\n"},
                [{"Archive": "Theta", "Member": "include/real.h", "SHA256": "f" * 64}],
            )
        )
        add("Tau", [("file", "tau/include/Tau.h", b"int Tau;\n"), ("file", "tau/include/tau.h", b"int tau;\n")])
        add("Upsilon", [("file", "upsilon/version.TXT", b"9.9\n")], Keep=["include/**", "version.TXT"])
        # Archaic Greek letters, since the 24 classical ones are taken: a root file and a root directory whose names
        # fold to standard headers.
        add("Digamma", [("file", "digamma/Version", b"1.0\n")], Keep=["include/**", "Version"])
        add("Koppa", [("file", "koppa/String/text.h", b"int text;\n")], Keep=["include/**", "String/**"])
        # A kept root file that macOS and Windows would merge with the LICENSE that sync writes.
        add("Sampi", [("file", "sampi/License", b"Sampi License\n")], Keep=["include/**", "License"])
        phi_url, phi = self._bad_archive("Phi", [("file", "phi/LICENSE", b"Phi License\n")])
        entries.append(
            _entry(
                "Phi", "Source", {"Spdx": "MIT", "Text": "Phi\n"}, [_source(phi_url, phi, ["include/**", "LICENSE"])]
            )
        )
        add("Chi", [("file", "chi/include/aux.h", b"int aux;\n")])
        entries.append(
            _entry(
                "Psi",
                "Source",
                license_file,
                [_source("https://downloads.example.com/bad/psi.tar.gz", b"never served", ["include/**"])],
            )
        )
        omega_url, omega = self._bad_archive("Omega", [])
        self.transport.serve_truncated(omega_url, omega[: len(omega) // 2], len(omega))
        entries.append(_entry("Omega", "Source", license_file, [_source(omega_url, omega, ["include/**"])]))
        return entries


def _tree(workspace: Workspace, name: str) -> dict[str, bytes]:
    directory = workspace.vendor / name
    return {path: (directory / path).read_bytes() for path in _list_files(directory, name)}


def _manifest_tree_hash(workspace: Workspace, name: str) -> str | None:
    return workspace.load_manifest().find(name).tree_sha256


def _json_copy(value: Any) -> Any:
    """A deep copy of a JSON value."""
    return OnyxJSON.loads(OnyxJSON.dumps_compact(value))


def _case_sync_source(fixture: _Fixture) -> None:
    workspace = fixture.good
    sync(workspace, ["Alpha"])
    tree = _tree(workspace, "Alpha")
    _expect_equal(
        sorted(tree),
        ["LICENSE", "LICENSE.txt", "VERSION.txt", "include/alpha.h", "include/detail/impl.h", "src/alpha.c"],
        "Vendor/Alpha files",
    )
    _expect_equal(tree["LICENSE"], _ALPHA_LICENSE, "LICENSE copied from License.File")
    tree_sha256 = _manifest_tree_hash(workspace, "Alpha")
    lines = b"".join(
        path.encode() + b"\0" + _sha256_bytes(tree[path]).encode() + b"\n"
        for path in sorted(tree)
        if path != VERSION_NAME
    )
    _expect_equal(tree_sha256, _sha256_bytes(lines), "TreeSHA256 recorded in Vendor.json")
    expected_version = (
        f"Name: Alpha\nVersion: 1.0\nCommit: {_ALPHA_COMMIT}\nSource: {_ALPHA_URL}\n"
        f"SHA256: {_sha256_bytes(fixture.alpha)}\nTreeSHA256: {tree_sha256}\n"
    )
    _expect_equal(tree[VERSION_NAME].decode(), expected_version, VERSION_NAME)
    _expect_equal(fixture.transport.user_agents, {USER_AGENT}, "User-Agent")
    log = workspace.out.getvalue()
    _expect("redirected to https://codeload.github.com/" in log, "the redirect to codeload.github.com is logged")
    leftovers = [path.name for path in workspace.vendor.iterdir() if path.name.startswith(".")]
    _expect_equal(leftovers, [], "staging leftovers")


def _case_unselected_symlink(fixture: _Fixture) -> None:
    with tarfile.open(fileobj=io.BytesIO(fixture.alpha)) as archive:
        names = [member.name for member in archive if member.issym()]
    _expect_equal(names, ["alpha-1.0/docs/link.md", "alpha-1.0/include-link"], "fixture symlinks")
    _expect(not (fixture.good.vendor / "Alpha" / "docs").exists(), "the unselected symlink was not extracted")


def _case_sync_binary(fixture: _Fixture) -> None:
    sync(fixture.good, ["Beta"])
    tree = _tree(fixture.good, "Beta")
    expected_files = ["Beta/LICENSE", "Beta/lib/libbeta.dylib", "LICENSE", "VERSION.txt"]
    _expect_equal(sorted(tree), expected_files, "Vendor/Beta files")
    _expect_equal(tree["Beta/lib/libbeta.dylib"], b"\xcf\xfa\xed\xfe" + bytes(range(256)), "binary content")
    _expect_equal(tree["LICENSE"], b"Beta License\n", "LICENSE")
    _expect("Commit: none\n" in tree[VERSION_NAME].decode(), "VERSION.txt of an entry without a commit")


def _case_platforms(fixture: _Fixture) -> None:
    _expect_equal(fixture.good.load_manifest().find("Beta").platforms, ("macOS",), "Beta platforms")
    _expect((fixture.good.vendor / "Beta" / VERSION_NAME).is_file(), "a macOS-only entry is vendored on every host")
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    document["Dependencies"][1]["Platforms"] = ["Linux", "Solaris"]
    path = fixture.scratch / "Platforms.json"
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "P.json"), VendorError, "/Dependencies/1/Platforms/1", "Solaris")


def _case_sync_file_downloads(fixture: _Fixture) -> None:
    sync(fixture.good, ["Gamma"])
    tree = _tree(fixture.good, "Gamma")
    _expect_equal(sorted(tree), ["LICENSE", "Second.bin", "VERSION.txt", "first.bin"], "Vendor/Gamma files")
    _expect_equal((tree["first.bin"], tree["Second.bin"]), (fixture.first, fixture.second), "downloaded files")
    _expect_equal(tree["LICENSE"], _GAMMA_TEXT.encode(), "License.Text written verbatim")
    version = tree[VERSION_NAME].decode()
    _expect(version.count("Source: https://downloads.example.com/data/") == 2, "VERSION.txt lists both sources")


def _case_sync_archive_member(fixture: _Fixture) -> None:
    before = len(fixture.transport.requests)
    sync(fixture.good, ["Delta"])
    requested = fixture.transport.requests[before:]
    _expect_equal(requested, [_FONT_URL.format(commit=_FONT_COMMIT_1)], "requests (Alpha's archive is cached)")
    tree = _tree(fixture.good, "Delta")
    _expect_equal(sorted(tree), ["AlphaLicense.txt", "LICENSE", "OFL.txt", "VERSION.txt"], "Vendor/Delta files")
    _expect_equal(tree["AlphaLicense.txt"], _ALPHA_LICENSE, "member written under its As name")
    expected = b"----- AlphaLicense.txt -----\n" + _ALPHA_LICENSE + b"\n----- OFL.txt -----\n" + _OFL_1 + b"\n\n"
    _expect_equal(tree["LICENSE"], expected, "License.Files joined in order with header lines")
    member_lines = f"Source: Alpha archive, member LICENSE.txt\nSHA256: {_sha256_bytes(_ALPHA_LICENSE)}\n"
    _expect(member_lines in tree[VERSION_NAME].decode(), "VERSION.txt names the archive member and its own hash")


def _case_sync_extract(fixture: _Fixture) -> None:
    sync(fixture.good, ["Epsilon"])
    tree = _tree(fixture.good, "Epsilon")
    _expect_equal(sorted(tree), ["LICENSE", "VERSION.txt", "header.h"], "Vendor/Epsilon files")
    expected = (
        b"Copyright (c) 2026 Alpha Authors\n *\n * Permission is hereby granted, free of charge.\n"
        b" * THE SOFTWARE IS PROVIDED AS IS, ... OTHER DEALINGS IN THE SOFTWARE.\n"
    )
    _expect_equal(tree["LICENSE"], expected, "License.Extract range")


def _case_sync_files_with_kept_license(fixture: _Fixture) -> None:
    sync(fixture.good, ["Sigma"])
    tree = _tree(fixture.good, "Sigma")
    expected_files = ["LICENSE", "VERSION.txt", "include/bundled/fmt.license.rst", "include/sigma.h"]
    _expect_equal(sorted(tree), expected_files, "Vendor/Sigma files (README.md is not kept)")
    expected = (
        b"----- LICENSE -----\n" + _SIGMA_LICENSE + b"\n"
        b"----- include/bundled/fmt.license.rst -----\n" + _SIGMA_FMT_LICENSE + b"\n\n"
    )
    _expect_equal(tree["LICENSE"], expected, "the joined LICENSE carries the kept upstream LICENSE first")
    _expect_equal(tree["include/bundled/fmt.license.rst"], _SIGMA_FMT_LICENSE, "the bundled license stays as kept")


def _case_sync_file_download_named_license(fixture: _Fixture) -> None:
    # A repository of its own in the scratch directory, so the Good repository's entries and counts stay as they are;
    # the fake transport serves the one download.
    source = {"SHA256": _sha256_bytes(_SAN_LICENSE), "URL": _SAN_URL}
    license_spec = {"Files": [LICENSE_NAME], "Spdx": "BSD-3-Clause"}
    entry = _entry(
        "San", "File", license_spec, [source], Commit=_SAN_COMMIT, Platforms=["macOS"], Version=_SAN_COMMIT[:7]
    )
    fixture.transport.serve(_SAN_URL, _SAN_LICENSE)
    workspace = fixture._repository("San", [entry])
    before = len(fixture.transport.requests)
    sync(workspace, ["San"])
    _expect_equal(fixture.transport.requests[before:], [_SAN_URL], "requests (the one download)")
    tree = _tree(workspace, "San")
    _expect_equal(sorted(tree), [LICENSE_NAME, VERSION_NAME], "Vendor/San files")
    _expect_equal(tree[LICENSE_NAME], _SAN_JOINED, "the joined LICENSE, the downloaded text under its header line")
    workspace.out = io.StringIO()
    verify(workspace)
    _expect("verify: all 1 entries match" in workspace.out.getvalue(), "verify summary")


def _entry_index(document: dict[str, Any], name: str) -> int:
    """The position of the entry name in a manifest document's Dependencies."""
    return next(index for index, entry in enumerate(document["Dependencies"]) if entry["Name"] == name)


def _expect_verify_problem(workspace: Workspace, name: str, count: int, problem: str) -> None:
    """Expects verify of the entry name to fail with count problems, one of them the line 'problem: <problem>'."""
    workspace.out = io.StringIO()
    _expect_error(lambda: verify(workspace, [name]), VendorError, f"verify found {count} problem")
    log = workspace.out.getvalue()
    _expect(f"problem: {problem}" in log, f"verify reports {problem!r}; it printed {log!r}")


def _case_sync_files_with_ranges(fixture: _Fixture) -> None:
    workspace = fixture.good
    sync(workspace, ["Heta"])
    tree = _tree(workspace, "Heta")
    expected_files = ["LICENSE", "LICENSE.md", "VERSION.txt", "protocols/one.xml", "protocols/two.xml", "src/heta.c"]
    _expect_equal(sorted(tree), expected_files, "Vendor/Heta files (README.md is not kept)")
    _expect_equal(tree["LICENSE"], _HETA_JOINED, "LICENSE.md, then each range under a line that names its file")
    _expect_equal((tree["protocols/one.xml"], tree["protocols/two.xml"]), (_HETA_ONE, _HETA_TWO), "the kept files")
    verify(workspace, ["Heta"])
    differs = (
        "Vendor/Heta/LICENSE does not match the License of Heta: it differs from the text that the License and the "
        "kept files give"
    )
    # One byte of the second range's text changed: verify takes the range from the kept file again and compares.
    path = workspace.vendor / "Heta" / LICENSE_NAME
    position = _HETA_JOINED.index(b"Two Authors") + 1
    path.write_bytes(_HETA_JOINED[:position] + bytes([_HETA_JOINED[position] ^ 1]) + _HETA_JOINED[position + 1 :])
    try:
        _expect_verify_problem(workspace, "Heta", 2, differs)
        _expect("problem: Vendor/Heta/: TreeSHA256 is" in workspace.out.getvalue(), "the TreeSHA256 problem")
    finally:
        path.write_bytes(_HETA_JOINED)
    verify(workspace, ["Heta"])
    # The order of the items is part of the License: the same two ranges swapped give another text.
    manifest_bytes = workspace.manifest_path.read_bytes()
    document = OnyxJSON.read_file(workspace.manifest_path)
    files = document["Dependencies"][_entry_index(document, "Heta")]["License"]["Files"]
    files[1], files[2] = files[2], files[1]
    OnyxJSON.write_file(workspace.manifest_path, document)
    try:
        _expect_verify_problem(workspace, "Heta", 1, differs)
    finally:
        workspace.manifest_path.write_bytes(manifest_bytes)
    verify(workspace, ["Heta"])


def _case_sync_files_with_kept_license_and_range(fixture: _Fixture) -> None:
    workspace = fixture.good
    manifest_bytes = workspace.manifest_path.read_bytes()
    document = OnyxJSON.read_file(workspace.manifest_path)
    sigma_range = {"Begin": "#pragma once", "End": "(void);", "File": "include/sigma.h"}
    document["Dependencies"][_entry_index(document, "Sigma")]["License"]["Files"] = ["LICENSE", sigma_range]
    OnyxJSON.write_file(workspace.manifest_path, document)
    try:
        sync(workspace, ["Sigma"])
        path = workspace.vendor / "Sigma" / LICENSE_NAME
        expected = (
            b"----- LICENSE -----\n" + _SIGMA_LICENSE + b"\n"
            b"----- include/sigma.h -----\n#pragma once\nint Sigma(void);\n\n"
        )
        _expect_equal(path.read_bytes(), expected, "the kept upstream LICENSE, then the range of include/sigma.h")
        verify(workspace, ["Sigma"])
        # The upstream LICENSE text is gone from the tree, so verify checks the frame around it and the range after it.
        position = expected.index(b"int Sigma")
        path.write_bytes(expected[:position] + bytes([expected[position] ^ 1]) + expected[position + 1 :])
        _expect_verify_problem(
            workspace,
            "Sigma",
            2,
            "Vendor/Sigma/LICENSE does not match the License of Sigma: its parts do not match the License's Files "
            "('LICENSE', a range of 'include/sigma.h') and the kept files",
        )
    finally:
        workspace.manifest_path.write_bytes(manifest_bytes)
        sync(workspace, ["Sigma"])
    verify(workspace, ["Sigma"])


def _expect_manifest_refused(
    fixture: _Fixture, name: str, edit: Callable[[dict[str, Any]], object], fragment: str
) -> None:
    """Expects load_manifest to refuse a copy of the Good manifest whose entry name has its License changed by edit,
    with a message that contains fragment ('Invalid.json: <JSON Pointer>: <message>')."""
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    edit(document["Dependencies"][_entry_index(document, name)]["License"])
    path = fixture.scratch / "Invalid.json"
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, fragment)


def _expect_sync_refused(fixture: _Fixture, name: str, edit: Callable[[dict[str, Any]], object], detail: str) -> None:
    """Changes the License of the Good entry name with edit, which the manifest reader accepts, and expects sync to
    refuse it with '<name>: <detail>', changing neither the tree nor the manifest, and verify to report detail for the
    tree that sync wrote before; then restores the manifest."""
    workspace = fixture.good
    manifest_bytes = workspace.manifest_path.read_bytes()
    tree = _tree(workspace, name)
    document = OnyxJSON.read_file(workspace.manifest_path)
    edit(document["Dependencies"][_entry_index(document, name)]["License"])
    OnyxJSON.write_file(workspace.manifest_path, document)
    edited = workspace.manifest_path.read_bytes()
    try:
        refusal = _expect_error(lambda: sync(workspace, [name]), VendorError, detail)
        _expect_equal(refusal, f"{name}: {detail}", "the refusal of sync")
        _expect_equal(_tree(workspace, name), tree, f"Vendor/{name}/ after the refused sync")
        _expect_equal(workspace.manifest_path.read_bytes(), edited, "Vendor.json after the refused sync")
        _expect_verify_problem(
            workspace, name, 1, f"Vendor/{name}/LICENSE does not match the License of {name}: {detail}; run 'python3 "
        )
    finally:
        workspace.manifest_path.write_bytes(manifest_bytes)
    verify(workspace, [name])


def _case_range_unknown_key(fixture: _Fixture) -> None:
    _expect_manifest_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"Note": "MIT"}),
        "Invalid.json: /Dependencies/4/License/Extract/Note: Epsilon.License.Extract has no field 'Note'",
    )
    _expect_manifest_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][1].update({"Bgin": "<copyright>"}),
        "Invalid.json: /Dependencies/6/License/Files/1/Bgin: Heta.License.Files[1] has no field 'Bgin'; did you mean "
        "'Begin'?",
    )


def _case_range_missing_key(fixture: _Fixture) -> None:
    for key in ("File", "Begin", "End"):
        _expect_manifest_refused(
            fixture,
            "Epsilon",
            lambda license, key=key: license["Extract"].pop(key),
            f"Invalid.json: /Dependencies/4/License/Extract: Epsilon.License.Extract needs '{key}'",
        )
        _expect_manifest_refused(
            fixture,
            "Heta",
            lambda license, key=key: license["Files"][2].pop(key),
            f"Invalid.json: /Dependencies/6/License/Files/2: Heta.License.Files[2] needs '{key}'",
        )


def _case_range_not_a_string(fixture: _Fixture) -> None:
    ranges = {
        "Epsilon": ("/Dependencies/4/License/Extract", "Epsilon.License.Extract", lambda license: license["Extract"]),
        "Heta": ("/Dependencies/6/License/Files/1", "Heta.License.Files[1]", lambda license: license["Files"][1]),
    }
    for name, (pointer, owner, select) in ranges.items():
        for key in ("File", "Begin", "End"):
            empty = "'' is empty; it must be a relative path" if key == "File" else "must not be empty"
            cases = (("", empty), (7, "must be a string, not an integer"), (None, "must be a string, not null"))
            for value, problem in cases:
                _expect_manifest_refused(
                    fixture,
                    name,
                    lambda license, select=select, key=key, value=value: select(license).update({key: value}),
                    f"Invalid.json: {pointer}/{key}: {owner}.{key} {problem}",
                )


def _case_range_file_not_kept(fixture: _Fixture) -> None:
    # Both archives hold a README.md that neither entry keeps.
    _expect_sync_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"File": "README.md"}),
        "License.Extract.File 'README.md' is not one of the kept files",
    )
    _expect_sync_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][1].update({"File": "README.md"}),
        "License.Files[1].File 'README.md' is not one of the kept files",
    )


def _case_range_begin_missing(fixture: _Fixture) -> None:
    _expect_sync_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"Begin": "Copyright (c) 2027"}),
        "License.Extract.Begin 'Copyright (c) 2027' is not in header.h",
    )
    _expect_sync_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][2].update({"Begin": "<copyrite>"}),
        "License.Files[2].Begin '<copyrite>' is not in protocols/two.xml",
    )


def _case_range_end_before_begin(fixture: _Fixture) -> None:
    # Each End occurs only before Begin, or nowhere: the search for End starts after Begin.
    _expect_sync_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"End": "/*"}),
        "License.Extract.End '/*' does not follow Begin in header.h",
    )
    _expect_sync_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"End": "OTHER DEALINGS IN THE SOFTWARE!"}),
        "License.Extract.End 'OTHER DEALINGS IN THE SOFTWARE!' does not follow Begin in header.h",
    )
    _expect_sync_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][1].update({"End": '<protocol name="one">'}),
        "License.Files[1].End '<protocol name=\"one\">' does not follow Begin in protocols/one.xml",
    )
    _expect_sync_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][2].update({"End": "</copyrite>"}),
        "License.Files[2].End '</copyrite>' does not follow Begin in protocols/two.xml",
    )


def _case_range_license_file(fixture: _Fixture) -> None:
    # Sync writes LICENSE over the kept one, so verify could never take a range from it again; Sigma's form, the kept
    # LICENSE named whole, would otherwise let a range of it pass sync.
    refusal = "File must not be LICENSE: sync writes LICENSE in place of the kept one, so no range can be taken from it"
    _expect_manifest_refused(
        fixture,
        "Epsilon",
        lambda license: license["Extract"].update({"File": "LICENSE"}),
        f"Invalid.json: /Dependencies/4/License/Extract/File: Epsilon.License.Extract.{refusal}",
    )
    _expect_manifest_refused(
        fixture,
        "Heta",
        lambda license: license["Files"][1].update({"File": "LICENSE"}),
        f"Invalid.json: /Dependencies/6/License/Files/1/File: Heta.License.Files[1].{refusal}",
    )
    _expect_manifest_refused(
        fixture,
        "Sigma",
        lambda license: license["Files"].append({"Begin": "Sigma", "End": "below.", "File": "LICENSE"}),
        f"Invalid.json: /Dependencies/5/License/Files/2/File: Sigma.License.Files[2].{refusal}",
    )


def _case_files_items(fixture: _Fixture) -> None:
    for value, kind in ((7, "an integer"), (None, "null"), (["LICENSE.md"], "an array")):
        _expect_manifest_refused(
            fixture,
            "Heta",
            lambda license, value=value: license["Files"].append(value),
            "Invalid.json: /Dependencies/6/License/Files/3: Heta.License.Files[3] must be the path of a kept file or "
            f"a range object {{File, Begin, End}}, not {kind}",
        )

    def climb_out(license: dict[str, Any]) -> None:
        license["Files"][0] = "../LICENSE.md"

    _expect_manifest_refused(
        fixture,
        "Heta",
        climb_out,
        "Invalid.json: /Dependencies/6/License/Files/0: Heta.License.Files[0] '../LICENSE.md' has an empty, '.' or "
        "'..' segment; it must be a relative path",
    )
    _expect_manifest_refused(
        fixture,
        "Heta",
        lambda license: license["Files"].append("LICENSE.md"),
        "Invalid.json: /Dependencies/6/License/Files/3: Heta.License.Files[3] repeats Heta.License.Files[0]; list "
        "each file and each range once",
    )
    _expect_manifest_refused(
        fixture,
        "Heta",
        lambda license: license["Files"].append(dict(license["Files"][2])),
        "Invalid.json: /Dependencies/6/License/Files/3: Heta.License.Files[3] repeats Heta.License.Files[2]",
    )
    # Two different ranges of one file are two items.
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    files = document["Dependencies"][_entry_index(document, "Heta")]["License"]["Files"]
    files.append({"Begin": "<interface", "End": "/>", "File": "protocols/one.xml"})
    path = fixture.scratch / "Valid.json"
    OnyxJSON.write_file(path, document)
    expected = (
        "LICENSE.md",
        LicenseRange("protocols/one.xml", "<copyright>", "</copyright>"),
        LicenseRange("protocols/two.xml", "<copyright>", "</copyright>"),
        LicenseRange("protocols/one.xml", "<interface", "/>"),
    )
    _expect_equal(load_manifest(path, "Valid.json").find("Heta").license.files, expected, "Heta's License.Files")


def _case_verify_passes(fixture: _Fixture) -> None:
    verify(fixture.good)
    _expect("verify: all 7 entries match" in fixture.good.out.getvalue(), "verify summary")


def _case_verify_modified(fixture: _Fixture) -> None:
    path = fixture.good.vendor / "Alpha" / "src" / "alpha.c"
    original = path.read_bytes()
    path.write_bytes(bytes([original[0] ^ 1]) + original[1:])
    _expect_error(lambda: verify(fixture.good), VendorError, "1 problem")
    _expect("Vendor/Alpha/: TreeSHA256 is" in fixture.good.out.getvalue(), "the TreeSHA256 problem is reported")
    before = len(fixture.transport.requests)
    sync(fixture.good, ["Alpha"])
    _expect_equal(fixture.transport.requests[before:], [], "the restoring sync uses only the cache")
    _expect_equal(path.read_bytes(), original, "the restored file")
    verify(fixture.good)


def _case_verify_unlisted(fixture: _Fixture) -> None:
    extra = fixture.good.vendor / "Gamma" / "Extra.txt"
    stray = fixture.good.vendor / "Stray"
    extra.write_bytes(b"extra\n")
    stray.mkdir()
    fixture.good.out = io.StringIO()
    _expect_error(lambda: verify(fixture.good), VendorError, "3 problems")
    log = fixture.good.out.getvalue()
    _expect("Vendor/Gamma/Extra.txt is an unlisted file" in log, "the unlisted file is reported")
    _expect("Vendor/Stray is unlisted" in log, "the unlisted directory is reported")
    _expect("Vendor/Gamma/: TreeSHA256 is" in log, "the changed tree hash is reported")
    extra.unlink()
    stray.rmdir()
    verify(fixture.good)


def _case_verify_problems(fixture: _Fixture) -> None:
    workspace = fixture.good
    manifest_bytes = workspace.manifest_path.read_bytes()

    def problems(*fragments: str) -> str:
        workspace.out = io.StringIO()
        _expect_error(lambda: verify(workspace), VendorError, "verify found")
        log = workspace.out.getvalue()
        for fragment in fragments:
            _expect(fragment in log, f"verify reports {fragment!r}; it printed {log!r}")
        return log

    document = OnyxJSON.read_file(workspace.manifest_path)
    workspace.manifest_path.write_bytes(OnyxJSON.dumps_compact(document).encode("utf-8") + b"\n")
    problems("problem: Vendor/Vendor.json is not in the canonical layout")
    workspace.manifest_path.write_bytes(manifest_bytes)

    version = workspace.vendor / "Gamma" / VERSION_NAME
    version.write_bytes(version.read_bytes() + b"Note: edited by hand\n")
    problems("problem: Vendor/Gamma/VERSION.txt does not match Vendor/Vendor.json")
    (workspace.vendor / "Gamma" / LICENSE_NAME).unlink()
    log = problems("problem: Vendor/Gamma/LICENSE is missing", "Vendor/Gamma/: TreeSHA256 is")
    _expect("sync Gamma" in log, "the problems name the restoring command")
    before = len(fixture.transport.requests)
    sync(workspace, ["Gamma"])
    _expect_equal(fixture.transport.requests[before:], [], "the restoring sync uses only the cache")
    verify(workspace)

    # A root file and an empty root directory whose names fold to standard headers, as an old tree's VERSION does.
    seeded_file = workspace.vendor / "Gamma" / "Version"
    seeded_directory = workspace.vendor / "Gamma" / "Math.H"
    seeded_file.write_bytes(b"1.0\n")
    seeded_directory.mkdir()
    problems(
        "problem: Vendor/Gamma/Version: its name 'Version' is the standard header <version> when letter case is "
        "ignored, so on the case-insensitive file systems of macOS and Windows a compiler can find it before its own "
        "<version> wherever its directory is an include directory",
        "problem: Vendor/Gamma/Math.H: its name 'Math.H' is the standard header <math.h>",
        "exclude it in Vendor/Vendor.json, then run 'python3 Scripts/Vendor.py sync Gamma'",
        "problem: Vendor/Gamma/Version is an unlisted file",
    )
    seeded_file.unlink()
    seeded_directory.rmdir()
    verify(workspace)

    edited = _json_copy(document)
    edited["Dependencies"][2]["License"]["Text"] = "Gamma data: some rights reserved.\n"
    edited["Dependencies"][4]["License"]["Extract"]["Begin"] = "Copyright (c) 2027"
    OnyxJSON.write_file(workspace.manifest_path, edited)
    problems(
        "problem: Vendor/Gamma/LICENSE does not match the License of Gamma",
        "problem: Vendor/Epsilon/LICENSE does not match the License of Epsilon: License.Extract.Begin "
        "'Copyright (c) 2027' is not in header.h",
    )
    edited = _json_copy(document)
    edited["Dependencies"][5]["License"]["Files"] = ["include/bundled/fmt.license.rst", "LICENSE"]
    OnyxJSON.write_file(workspace.manifest_path, edited)
    problems("problem: Vendor/Sigma/LICENSE does not match the License of Sigma")
    edited["Dependencies"][5]["License"] = {"Spdx": "MIT", "Text": "Sigma\n"}
    OnyxJSON.write_file(workspace.manifest_path, edited)
    problems("Vendor/Sigma/LICENSE does not match the License of Sigma: a kept file is named LICENSE")
    workspace.manifest_path.write_bytes(manifest_bytes)
    verify(workspace)


def _case_update_multi_source(fixture: _Fixture) -> None:
    workspace = fixture.good
    manifest_before = workspace.manifest_path.read_bytes()
    tree_before = _tree(workspace, "Delta")
    _expect_error(lambda: update(workspace, "Delta", None, None), UsageError, "choose one with --source 1 to 2")
    _expect_error(lambda: update(workspace, "Delta", 3, None), UsageError, "--source 3 is out of range")
    _expect_error(lambda: update(workspace, "Delta", 1, "v1"), UsageError, "takes no --ref")
    workspace.out = io.StringIO()
    update(workspace, "Delta", 2, _FONT_COMMIT_2)
    report = workspace.out.getvalue()
    _expect(f"Source:     {_FONT_URL.format(commit=_FONT_COMMIT_2)}\n" in report, "the new raw-file URL")
    _expect(f"SHA256:     {_sha256_bytes(_OFL_2)} (Vendor.json: {_sha256_bytes(_OFL_1)})" in report, "the new SHA256")
    expected_license = b"----- AlphaLicense.txt -----\n" + _ALPHA_LICENSE + b"\n----- OFL.txt -----\n" + _OFL_2 + b"\n"
    files = {"AlphaLicense.txt": _ALPHA_LICENSE, "LICENSE": expected_license, "OFL.txt": _OFL_2}
    lines = b"".join(path.encode() + b"\0" + _sha256_bytes(files[path]).encode() + b"\n" for path in sorted(files))
    _expect(f"TreeSHA256: {_sha256_bytes(lines)} (Vendor.json:" in report, "the new TreeSHA256")
    _expect_equal(workspace.manifest_path.read_bytes(), manifest_before, "Vendor.json unchanged")
    _expect_equal(_tree(workspace, "Delta"), tree_before, "Vendor/Delta unchanged")


def _case_update_ref(fixture: _Fixture) -> None:
    workspace = fixture.good
    manifest_before = workspace.manifest_path.read_bytes()
    workspace.out = io.StringIO()
    update(workspace, "Alpha", None, "v2.0")
    report = workspace.out.getvalue()
    _expect(f"Source:     {_ALPHA2_URL}\n" in report, "the URL of the new tag")
    _expect(f"Commit:     {_ALPHA2_COMMIT}\n" in report, "the resolved commit")
    _expect(f"SHA256:     {_sha256_bytes(fixture.alpha2)} " in report, "the new archive hash")
    _expect("TreeSHA256: " in report and "(unchanged)" not in report, "a changed TreeSHA256")
    _expect_equal(workspace.manifest_path.read_bytes(), manifest_before, "Vendor.json unchanged")
    _expect_error(lambda: update(workspace, "Alpha", None, "v9.9"), VendorError, "has no tag 'v9.9'")
    _expect_error(lambda: update(workspace, "Gamma", 1, "v1"), UsageError, "needs a GitHub archive or raw-file URL")
    _expect_error(lambda: update(workspace, "Alpha", None, "bad..ref"), UsageError, "neither a tag name")
    _expect_error(lambda: update(workspace, "Alpah", None, None), UsageError, "did you mean 'Alpha'?")


def _case_refused_host(fixture: _Fixture) -> None:
    url = "https://mirror.example.net/zeta.tar.gz"
    _expect_error(lambda: sync(fixture.bad, ["Zeta"]), VendorError, "refused host 'mirror.example.net'", url)
    _expect(url not in fixture.transport.requests, "the refused host was never contacted")


def _case_refused_redirect(fixture: _Fixture) -> None:
    target = "https://mirror.example.net/eta.tar.gz"
    _expect_error(lambda: sync(fixture.bad, ["Eta"]), VendorError, "refused host 'mirror.example.net'", target)
    _expect("https://downloads.example.com/eta.tar.gz" in fixture.transport.requests, "the approved URL was asked")
    _expect(target not in fixture.transport.requests, "the redirect target was never contacted")


def _case_selected_symlink(fixture: _Fixture) -> None:
    _expect_error(lambda: sync(fixture.bad, ["Theta"]), VendorError, "theta/include/link.h", "is a symbolic link")
    _expect(not (fixture.bad.vendor / "Theta").exists(), "nothing was vendored")


def _case_selected_unsafe(fixture: _Fixture) -> None:
    _expect_error(lambda: sync(fixture.bad, ["Lambda"]), VendorError, "lambda/include/hard.h", "is a hard link")
    _expect_error(lambda: sync(fixture.bad, ["Mu"]), VendorError, "has a '..' path component")
    _expect_error(lambda: sync(fixture.bad, ["Nu"]), VendorError, "/nu/include/absolute.h", "has an absolute path")
    _expect_error(lambda: sync(fixture.bad, ["Xi"]), VendorError, "is a device, FIFO or other special file")


def _case_keep_matches_nothing(fixture: _Fixture) -> None:
    _expect_error(lambda: sync(fixture.bad, ["Iota"]), VendorError, "Keep pattern 'missing/**' matches no file")
    _expect_error(lambda: sync(fixture.bad, ["Pi"]), VendorError, "Exclude pattern 'include/absent.h' excludes no")


def _case_sha256_mismatch(fixture: _Fixture) -> None:
    _expect_error(lambda: sync(fixture.bad, ["Kappa"]), VendorError, "SHA-256 mismatch", "0" * 64)
    _expect(not (fixture.bad.vendor / "Kappa").exists(), "nothing was vendored")
    _expect(not list((fixture.scratch / "Cache").glob("*kappa*")), "the mismatching download was not cached")
    _expect_error(lambda: sync(fixture.bad, ["Rho"]), VendorError, "SHA-256 mismatch for Theta archive, member")


def _case_commit_mismatch(fixture: _Fixture) -> None:
    _expect_error(lambda: sync(fixture.bad, ["Omicron"]), VendorError, f"was made from commit {_ALPHA_COMMIT}")


def _case_sync_refusals(fixture: _Fixture) -> None:
    refusals = {
        "Tau": ("'include/Tau.h' and 'include/tau.h' differ only in letter case",),
        "Upsilon": ("a kept file is named 'version.TXT', which is VERSION.txt when letter case is ignored",),
        "Phi": ('a kept file is named LICENSE; make it the license with "File": "LICENSE" or name it in a "Files"',),
        "Chi": ("'include/aux.h'", "cannot be checked out on Windows", "is a Windows device name"),
        "Digamma": ("'Version' from", "puts 'Version' directly in Vendor/Digamma/", "the standard header <version>"),
        "Koppa": ("'String/text.h' from", "puts 'String' directly in Vendor/Koppa/", "the standard header <string>"),
        "Sampi": ("a kept file is named 'License', which is LICENSE when letter case is ignored",),
    }
    for name, fragments in refusals.items():
        _expect_error(lambda: sync(fixture.bad, [name]), VendorError, f"{name}: ", *fragments)
        _expect(not (fixture.bad.vendor / name).exists(), f"nothing was vendored for {name}")
    leftovers = [path.name for path in fixture.bad.vendor.iterdir() if path.name.startswith(".")]
    _expect_equal(leftovers, [], "staging leftovers")


def _case_windows_names(_: _Fixture) -> None:
    refused = {
        "include/aux.h": "device name",
        "docs/CON": "device name",
        "nul.tar.gz": "device name",
        "a/Com1.txt": "device name",
        "lpt\u00b9.h": "device name",
        "include/a:b.h": "a character that Windows forbids",
        'say"hi".txt': "a character that Windows forbids",
        "tab\there": "a character that Windows forbids",
        "dir./file.h": "ends with a period or a space",
        "file.h ": "ends with a period or a space",
    }
    for path, fragment in refused.items():
        problem = windows_name_problem(path)
        _expect(problem is not None and fragment in problem, f"{path!r} is refused for {fragment!r}: {problem!r}")
    for path in ("include/auxiliary.h", "console.c", "com0.h", "lpt10.h", ".gitignore", "a b/c.d.e"):
        _expect_equal(windows_name_problem(path), None, f"Windows accepts {path!r}")


def _case_standard_headers(fixture: _Fixture) -> None:
    headers = load_standard_headers()
    shadowing = {
        "VERSION": "version",
        "Version": "version",
        "String": "string",
        "MATH.H": "math.h",
        "stdckdint.h": "stdckdint.h",
        "CStdBool": "cstdbool",
        "strstream": "strstream",
        "Inplace_Vector": "inplace_vector",
    }
    for name, header in shadowing.items():
        problem = standard_header_problem(name, headers)
        _expect(problem is not None and f"<{header}>" in problem, f"{name!r} shadows <{header}>: {problem!r}")
    for name in (VERSION_NAME, "version.h", "include", "Strings", "LICENSE", "stdio", "src", "Build", "Jolt"):
        _expect_equal(standard_header_problem(name, headers), None, f"{name!r} shadows no standard header")
    data = STANDARD_HEADERS_PATH.read_bytes()
    _expect_equal(OnyxJSON.dumps(OnyxJSON.loads(data)).encode("utf-8"), data, "the layout of StandardHeaders.json")
    document = OnyxJSON.loads(data)
    path = fixture.scratch / "StandardHeaders.json"
    mutations: list[tuple[Callable[[dict[str, Any]], None], str]] = [
        (lambda edited: edited["CHeaders"].append("stdio.h"), "the header 'stdio.h' is listed twice"),
        (lambda edited: edited["CppHeaders"].append("Vector"), "'Vector' is no standard header name"),
        (lambda edited: edited.update({"Extra": []}), "has no field 'Extra'"),
        (lambda edited: edited.update({"Type": "Headers"}), 'Type "StandardHeaders"'),
    ]
    for mutate, fragment in mutations:
        edited = _json_copy(document)
        mutate(edited)
        OnyxJSON.write_file(path, edited)
        _expect_error(lambda: load_standard_headers(path), VendorError, fragment)


def _case_download_failures(fixture: _Fixture) -> None:
    cache = fixture.scratch / "Cache"
    _expect_error(
        lambda: sync(fixture.bad, ["Psi"]), VendorError, "https://downloads.example.com/bad/psi.tar.gz", "HTTP 404"
    )
    omega_url = "https://downloads.example.com/bad/omega.tar.gz"
    received, declared = len(fixture.transport.routes[omega_url][1]), fixture.transport.declared_lengths[omega_url]
    _expect_error(
        lambda: sync(fixture.bad, ["Omega"]), VendorError, f"{omega_url} is incomplete: {received} of {declared} bytes"
    )
    _expect_equal(sorted(path.name for path in cache.glob(".download-*")), [], "no partial download is left")
    failed = list(cache.glob("*-psi.tar.gz")) + list(cache.glob("*-omega.tar.gz"))
    _expect_equal(failed, [], "the failed downloads in the cache")

    workspace = fixture.good
    alpha = workspace.load_manifest().find("Alpha").sources[0]
    assert alpha.sha256 is not None
    cached = cache / _cache_file_name(alpha.sha256, alpha.url)
    _expect(cached.is_file(), "Alpha's archive is cached")
    cached.write_bytes(b"damaged by a broken disk")
    workspace.out = io.StringIO()
    before = len(fixture.transport.requests)
    sync(workspace, ["Alpha"])
    _expect(f"the cached {cached.name} is damaged" in workspace.out.getvalue(), "the damaged cache file is reported")
    _expect(_ALPHA_URL in fixture.transport.requests[before:], "the damaged archive is downloaded again")
    _expect_equal(_sha256_file(cached), alpha.sha256, "the cache holds the pinned archive again")
    verify(workspace)


def _case_offline_cache(fixture: _Fixture) -> None:
    routes = dict(fixture.transport.routes)
    fixture.transport.routes.clear()
    try:
        before = len(fixture.transport.requests)
        sync(fixture.good, [])
        _expect_equal(fixture.transport.requests[before:], [], "requests while every source is cached")
    finally:
        fixture.transport.routes.update(routes)
    verify(fixture.good)


def _case_manifest_validation(fixture: _Fixture) -> None:
    path = fixture.scratch / "Invalid.json"
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    document["Dependencies"][0]["Platfroms"] = document["Dependencies"][0].pop("Platforms")
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, "/Dependencies/0/Platfroms", "'Platforms'")
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    document["Dependencies"][2]["Sources"][0]["Keep"] = ["a"]
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, "Gamma is a File entry")
    document = _json_copy(OnyxJSON.read_file(fixture.good.manifest_path))
    document["Dependencies"][0]["Sources"][0]["Keep"] = ["include/**/../x"]
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, "/Sources/0/Keep/0", "'..'")
    document["Dependencies"][0]["Sources"][0]["Keep"] = ["include/**"]
    document["Dependencies"][3]["Sources"][0]["Archive"] = "Gamma"
    OnyxJSON.write_file(path, document)
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, "Gamma must have exactly one source")
    path.write_bytes(fixture.good.manifest_path.read_bytes().replace(b'"Alpha"', b'"Alpha", "Name": "Alpha"', 1))
    _expect_error(lambda: load_manifest(path, "Invalid.json"), VendorError, "repeated key 'Name'")
    # A License holds exactly one form, the Files list with ranges included.
    one_form = "Heta.License needs exactly one of File, Extract, Text and Files"
    _expect_manifest_refused(
        fixture,
        "Heta",
        lambda license: license.update({"Extract": license["Files"][1]}),
        f"Invalid.json: /Dependencies/6/License: {one_form}, not Extract and Files",
    )
    _expect_manifest_refused(fixture, "Heta", lambda license: license.pop("Files"), f"/License: {one_form}")


def _case_command_line(fixture: _Fixture) -> None:
    copy = fixture.scratch / "Copy"
    (copy / VENDOR_DIRECTORY).mkdir(parents=True)
    shutil.copyfile(fixture.good.manifest_path, copy / VENDOR_DIRECTORY / MANIFEST_NAME)
    shutil.copytree(fixture.good.vendor / "Gamma", copy / VENDOR_DIRECTORY / "Gamma")

    output = io.StringIO()

    def run(*arguments: str) -> int:
        output.seek(0)
        output.truncate()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            try:
                return main(["--root", str(copy), *arguments])
            except SystemExit as exit_request:
                return int(exit_request.code or 0)

    _expect_equal(run("verify", "Gamma"), 0, "exit code of verify Gamma on the copy")
    path = copy / VENDOR_DIRECTORY / "Gamma" / "first.bin"
    data = path.read_bytes()
    path.write_bytes(bytes([data[0] ^ 1]) + data[1:])
    _expect_equal(run("verify", "Gamma"), 1, "exit code of verify after one flipped byte")
    copy_display = _display_path(copy.resolve() / VENDOR_DIRECTORY)
    _expect(f"problem: {copy_display}/Gamma/: TreeSHA256 is" in output.getvalue(), "messages name the --root copy")
    _expect_equal(run("verify"), 1, "exit code of verify with the other trees missing")
    _expect(f"problem: {copy_display}/Alpha/ is missing" in output.getvalue(), "a missing tree is reported")
    _expect_equal(run("verify", "Gama"), 2, "exit code for an unknown entry")
    _expect_equal(run("update", "Gamma", "--source", "9"), 2, "exit code for an out-of-range --source")
    _expect_equal(run("frobnicate"), 2, "exit code for an unknown command")


def _case_patterns(_: _Fixture) -> None:
    cases = {
        "include/**": (["include/a.h", "include/x/y.h"], ["include", "src/include/a.h"]),
        "src/*.c": (["src/a.c"], ["src/x/a.c", "src/a.h"]),
        "**/b.h": (["b.h", "a/b.h", "a/c/b.h"], ["ab.h"]),
        "a/**/b": (["a/b", "a/x/y/b"], ["a/xb"]),
        "imgui*.cpp": (["imgui.cpp", "imgui_draw.cpp"], ["backends/imgui.cpp"]),
        "file?.txt": (["file1.txt"], ["file.txt", "file12.txt"]),
    }
    for pattern, (matching, other) in cases.items():
        regex = compile_pattern(pattern)
        for path in matching:
            _expect(regex.fullmatch(path) is not None, f"{pattern!r} must match {path!r}")
        for path in other:
            _expect(regex.fullmatch(path) is None, f"{pattern!r} must not match {path!r}")


def _case_git_environment(_: _Fixture) -> None:
    base = {
        "HOME": "/home/onyx",
        "PATH": "/usr/bin",
        "GIT_CONFIG_PARAMETERS": "'url.https://mirror.example.net/.insteadof'='https://github.com/'",
        "GIT_CONFIG_COUNT": "1",
        "GIT_CONFIG_KEY_0": "http.proxy",
        "GIT_CONFIG_VALUE_0": "http://proxy.example.net:3128",
        "GIT_CONFIG_GLOBAL": "/home/onyx/.gitconfig",
        "GIT_CONFIG_SYSTEM": "/etc/gitconfig",
    }
    expected = {
        "HOME": "/home/onyx",
        "PATH": "/usr/bin",
        "GIT_CONFIG_NOSYSTEM": "1",
        "GIT_CONFIG_GLOBAL": os.devnull,
        "GIT_TERMINAL_PROMPT": "0",
    }
    _expect_equal(git_environment(base), expected, "the environment of git ls-remote")


def _case_scratch_parent(fixture: _Fixture) -> None:
    fallback = _REPOSITORY_ROOT / "build" / "Tmp"
    _expect_equal(scratch_parent({}), fallback, "the scratch parent without TMPDIR")
    _expect_equal(scratch_parent({"TMPDIR": "build/Tmp"}), fallback, "a relative TMPDIR is not used")
    outside = os.path.normpath(_REPOSITORY_ROOT.parent / "OutsideTheRepository")
    _expect_equal(scratch_parent({"TMPDIR": outside}), fallback, "a TMPDIR outside the repository is not used")
    inside = fixture.scratch.resolve()
    if inside.is_relative_to(_REPOSITORY_ROOT):
        _expect_equal(scratch_parent({"TMPDIR": str(inside)}), inside, "a TMPDIR inside the repository is used")
    missing = str(inside / "Missing")
    _expect_equal(scratch_parent({"TMPDIR": missing}), fallback, "a TMPDIR that does not exist is not used")


# The cases in run order: later cases build on the trees and the download cache that earlier ones leave behind.
_SELF_TEST_CASES: Final[tuple[tuple[str, Callable[[_Fixture], None]], ...]] = (
    ("Keep/Exclude globs", _case_patterns),
    ("sync: a Source .tar.gz with Keep, Exclude and StripComponents; License File", _case_sync_source),
    ("sync: an archive with an unselected symlink passes", _case_unselected_symlink),
    ("sync: a Binary entry from a plain .tar", _case_sync_binary),
    ("Platforms: a macOS-only entry is vendored on every host; unknown platforms fail", _case_platforms),
    ("sync: a File entry with two downloads (As rename); License Text", _case_sync_file_downloads),
    ("sync: an Archive member (own SHA256, As name) from the cache; License Files", _case_sync_archive_member),
    ("sync: License Extract range", _case_sync_extract),
    ("sync: License Files naming the kept upstream LICENSE (Spdlog's form)", _case_sync_files_with_kept_license),
    (
        "sync: a File entry whose one download is the LICENSE that License.Files names (Cereal's form); verify passes",
        _case_sync_file_download_named_license,
    ),
    (
        "sync: License Files joining a whole file and Extract ranges of two files (GLFW's form); verify takes the "
        "ranges again and rejects one changed byte and another item order",
        _case_sync_files_with_ranges,
    ),
    (
        "sync: License Files naming the kept LICENSE whole, then a range; verify checks the frame and the range",
        _case_sync_files_with_kept_license_and_range,
    ),
    ("License ranges (Extract or a Files item, one rule): an unknown key is refused", _case_range_unknown_key),
    ("License ranges: a missing File, Begin or End is refused", _case_range_missing_key),
    ("License ranges: a File, Begin or End that is not a non-empty string is refused", _case_range_not_a_string),
    ("License ranges: a File that the entry does not keep fails sync and verify", _case_range_file_not_kept),
    ("License ranges: a Begin that does not occur fails sync and verify", _case_range_begin_missing),
    ("License ranges: an End that does not follow Begin fails sync and verify", _case_range_end_before_begin),
    ("License ranges: a File named LICENSE is refused", _case_range_license_file),
    (
        "License Files: an item that is neither a path nor a range object, a path that leaves the tree or an item that "
        "repeats another is refused",
        _case_files_items,
    ),
    ("verify: passes on the synced trees", _case_verify_passes),
    ("verify: detects a modified vendored file; sync restores it offline", _case_verify_modified),
    ("verify: detects an unlisted extra file and directory", _case_verify_unlisted),
    (
        "verify: a non-canonical manifest, an edited VERSION.txt, a missing LICENSE, a root name that folds to a "
        "standard header, another License",
        _case_verify_problems,
    ),
    ("update --source in a multi-source entry (raw-file URL, --ref commit)", _case_update_multi_source),
    ("update --ref resolves a tag of a GitHub archive URL", _case_update_ref),
    ("refused host: a direct download", _case_refused_host),
    ("refused host: a redirect target", _case_refused_redirect),
    ("a selected symlink fails the sync", _case_selected_symlink),
    ("a selected hardlink, '..' path, absolute path or FIFO fails the sync", _case_selected_unsafe),
    ("a Keep (or Exclude) pattern matching nothing fails the sync", _case_keep_matches_nothing),
    ("a SHA-256 mismatch (download or member) fails and changes nothing", _case_sha256_mismatch),
    ("a Commit that differs from the archive's commit ID fails", _case_commit_mismatch),
    (
        "a case-only collision, a kept version.TXT, a kept LICENSE or License, a Windows device name or a root file or "
        "directory named like a standard header fails",
        _case_sync_refusals,
    ),
    ("Windows names: reserved characters, a trailing period or space, device names", _case_windows_names),
    ("standard headers: case-folded names shadow them; StandardHeaders.json is canonical and read strictly",
     _case_standard_headers),
    ("downloads: an HTTP 404, a body shorter than Content-Length, a damaged cache file", _case_download_failures),
    ("sync of every entry is offline once the cache holds the sources", _case_offline_cache),
    ("manifest validation: unknown keys, forms, paths, references", _case_manifest_validation),
    ("command line: --root DIR verify NAME on a copy; messages name the copy; exit codes 0, 1, 2", _case_command_line),
    ("git ls-remote runs without the system and user git configuration", _case_git_environment),
    ("--self-test scratch: TMPDIR only when it names a directory inside the repository", _case_scratch_parent),
)


def scratch_parent(environment: Mapping[str, str]) -> Path:
    """Where the self-test makes its temporary directory: TMPDIR when it names an existing directory inside the
    repository (CTest sets <build>/TestOutput/Tmp, Design/Testing.md §2.3), else build/Tmp/, so the self-test never
    writes outside the repository whatever TMPDIR the caller exported."""
    configured = environment.get("TMPDIR", "")
    lexical = Path(os.path.normpath(configured)) if configured else None
    if lexical is not None and lexical.is_absolute() and lexical.is_relative_to(_REPOSITORY_ROOT) and lexical.is_dir():
        resolved = lexical.resolve()
        if resolved.is_relative_to(_REPOSITORY_ROOT):
            return resolved
    fallback = _REPOSITORY_ROOT / "build" / "Tmp"
    fallback.mkdir(parents=True, exist_ok=True)
    return fallback


def _run_self_test() -> int:
    scratch = Path(tempfile.mkdtemp(prefix="VendorSelfTest-", dir=scratch_parent(os.environ)))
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
        shutil.rmtree(scratch, ignore_errors=True)
    print(f"Vendor self-test: {len(_SELF_TEST_CASES) - failures} of {len(_SELF_TEST_CASES)} cases passed")
    return 1 if failures else 0


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _display_path(path: Path) -> str:
    """path as messages name it: relative to the working directory when it lies below it, else absolute."""
    try:
        return path.relative_to(Path.cwd().resolve()).as_posix()
    except ValueError:
        return path.as_posix()


def _parser() -> argparse.ArgumentParser:
    summary, _, details = (__doc__ or "").partition("\n\n")
    parser = argparse.ArgumentParser(
        prog="Vendor.py",
        usage="%(prog)s [--root DIR] sync [NAME ...]\n"
        "       %(prog)s [--root DIR] verify [NAME ...]\n"
        "       %(prog)s [--root DIR] update NAME [--source N] [--ref TAG_OR_SHA]\n"
        "       %(prog)s --self-test",
        description=summary + "\n\n" + details.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + details.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--self-test", action="store_true", help="run the offline self-test and exit")
    parser.add_argument(
        "--root",
        metavar="DIR",
        type=Path,
        help="work on DIR/Vendor/ (a test copy) instead of the Vendor/ of the repository holding this script",
    )
    commands = parser.add_subparsers(dest="command", metavar="COMMAND", prog="Vendor.py")
    sync_parser = commands.add_parser("sync", help="vendor the named entries (default: all)")
    sync_parser.add_argument("names", nargs="*", metavar="NAME", help="entry names of Vendor/Vendor.json")
    verify_parser = commands.add_parser("verify", help="check the vendored trees offline (default: all)")
    verify_parser.add_argument("names", nargs="*", metavar="NAME", help="entry names of Vendor/Vendor.json")
    update_parser = commands.add_parser("update", help="print the hashes of a source's new download")
    update_parser.add_argument("name", metavar="NAME", help="entry name of Vendor/Vendor.json")
    update_parser.add_argument("--source", type=int, metavar="N", help="1-based source number (required with several)")
    update_parser.add_argument("--ref", metavar="TAG_OR_SHA", help="move a GitHub archive or raw-file URL to this ref")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        if arguments.command is not None or arguments.root is not None:
            parser.error("--self-test takes no command and no --root")
        return _run_self_test()
    if arguments.command is None:
        parser.error("a command is required: sync, verify or update (or --self-test)")
    root = arguments.root.resolve() if arguments.root is not None else _REPOSITORY_ROOT
    display = VENDOR_DIRECTORY if arguments.root is None else _display_path(root / VENDOR_DIRECTORY)
    workspace = Workspace(root=root, out=sys.stdout, display=display)
    try:
        if arguments.command == "sync":
            sync(workspace, arguments.names)
        elif arguments.command == "verify":
            verify(workspace, arguments.names)
        else:
            update(workspace, arguments.name, arguments.source, arguments.ref)
    except UsageError as error:
        parser.print_usage(sys.stderr)
        print(f"Vendor.py: error: {error}", file=sys.stderr)
        return 2
    except VendorError as error:
        print(f"Vendor.py: error: {error}", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"Vendor.py: error: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("Vendor.py: interrupted", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
