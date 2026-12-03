#!/usr/bin/env python3
"""OnyxJSON: the canonical JSON writer and strict JSON reader shared by every Onyx script.

Every document a script writes goes through this module, so Python tools write the same bytes as the engine's C++
JSONWriter (docs/Architecture.md §8.2, docs/Design/Core.md §2.5):

- Objects: keys in ascending UTF-8 byte order; "{}" when empty, otherwise one '"Key": value' member per line.
- Arrays: "[]" when empty; one line such as '[1, 0.5, "a"]' when every element is a scalar (null, boolean, number,
  string), however long that line gets (a scalar array is never wrapped); otherwise one element per line.
- Layout: one tab per nesting level; members and multi-line elements end with "," except the last; LF line endings
  and exactly one LF after the root value.
- Integers: decimal, verbatim (-12, 18446744073709551615).
- Floats: a value that is exactly a float32 is written with the shortest digits that round-trip the float32 (the
  digits of fmt "{}" of a float: 0.1 for 0.1f), any other value with the shortest digits that round-trip the double
  (fmt "{}" of a double). Both take fixed notation for decimal exponents -4..15 and exponent notation otherwise
  (1.5e-05, 1e+16), as fmt writes a double, so a float32 from 1e7 to 1e16 in magnitude, an integer, is its digits
  followed by zeros (10000000 for 1e7f and 123456790 for 123456792f, where fmt writes the float as 1e+07 and
  1.2345679e+08), and loads() followed by dumps() gives the same text for every number. Neither form keeps a trailing
  ".0" (1.0 is written as 1). -0 is written as 0. The one float32 magnitude whose shortest form fails decimal ->
  double -> float32 (bits 0x15AE43FD) is written with 9 significant digits (7.03853069e-26). NaN and infinities are
  errors.
- Strings: UTF-8 verbatim; escapes \\" \\\\ \\b \\f \\n \\r \\t, the other U+0000..U+001F as \\u00xx (lowercase
  hex); "/", U+007F and non-ASCII characters unescaped. A lone surrogate is an error.

dumps_compact() applies the same rules on one line without any whitespace and without a final LF.

Reading is strict: invalid UTF-8, syntax errors, a key repeated in one object, NaN, Infinity, a number that
overflows a double, a lone surrogate and nesting deeper than 64 levels (the root container is level 1) are errors.
JSONError names the source, the line and column of a syntax error, and the JSON Pointer (RFC 6901) of a bad value.
One leading UTF-8 byte order mark is skipped. ObjectReader reads one object strictly: typed members, and an unknown
key is an error with its pointer and the closest known key as a suggestion.

Writes are atomic: a temporary dot-file in the target's directory, flushed and synced, then renamed over the target
(os.replace), keeping an existing target's permission bits.

API: dumps, dumps_compact, format_number, loads, read_file, write_file, write_bytes_atomic, write_text_atomic,
append_pointer, closest_name, describe_type, ObjectReader (with its REQUIRED default), JSONError, JSONValue,
MAX_DEPTH. Scripts import it as a sibling module: 'import OnyxJSON' from Scripts/.

Usage:
    python3 Scripts/OnyxJSON.py --self-test          run the self-test (offline; scratch files under $TMPDIR when that
                                                     names a directory inside the repository, else under build/Tmp/)
    python3 Scripts/OnyxJSON.py --check FILE...      report every FILE that is not in the canonical layout
    python3 Scripts/OnyxJSON.py --format FILE...     rewrite every FILE in the canonical layout

Exit codes:
    0  success: the self-test passed, or every FILE is (now) canonical
    1  failure: a self-test case failed, or a FILE is not canonical (--check) or cannot be read or parsed
    2  usage error
"""

import argparse
import json
import math
import os
import random
import re
import secrets
import shutil
import stat
import struct
import sys
import tempfile
from collections.abc import Callable, Iterable, Mapping, Sequence
from fractions import Fraction
from pathlib import Path
from typing import Any, Final, TypeAlias

if sys.version_info < (3, 12):
    sys.exit(f"Scripts/OnyxJSON.py needs Python 3.12 or newer, not {sys.version.split()[0]}")

JSONValue: TypeAlias = (
    "None | bool | int | float | str | list[JSONValue] | tuple[JSONValue, ...] | dict[str, JSONValue]"
)

MAX_DEPTH: Final = 64
"""Deepest container nesting loads() accepts by default; the root container is level 1 (Core's MaxDepth)."""

_SCRIPT_PATH: Final = Path(__file__).resolve()
_REPOSITORY_ROOT: Final = _SCRIPT_PATH.parent.parent

# Float32 layout and the notation of both number forms: fixed for decimal exponents from _FIXED_LOWER to
# _FIXED_UPPER - 1, else exponent notation, the thresholds of fmt's "{}" for a double (its exp_upper is
# min(16, digits10 + 1)). fmt's "{}" of a float would switch at 1e7 already (digits10 = 6), and a float32 text such
# as 1.2345679e+08 reads back as a double that is no float32 value and whose shortest form differs (123456790); with
# fixed notation up to 1e16, every text reads back as an integer or a double that is written as the same text.
_FLOAT32_FRACTION_BITS: Final = 23
_FLOAT32_EXPONENT_BIAS: Final = 127
_FLOAT32_MAX_DIGITS: Final = 9
_FIXED_LOWER: Final = -4
_FIXED_UPPER: Final = 16
# The float32 magnitude whose shortest decimal form does not survive decimal -> double -> float32 (Arch §8.2).
_DOUBLE_ROUNDING_FLOAT32_BITS: Final = 0x15AE43FD
_DOUBLE_ROUNDING_DIGITS: Final = 9
_LOG10_OF_2: Final = math.log10(2.0)

_ESCAPES: Final = {'"': '\\"', "\\": "\\\\", "\b": "\\b", "\f": "\\f", "\n": "\\n", "\r": "\\r", "\t": "\\t"}
_ESCAPE_PATTERN: Final = re.compile(r'["\\\x00-\x1f]')
_ASCII_LOWER: Final = str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz")


class JSONError(ValueError):
    """A JSON text or value violates the strict reading or the canonical writing rules.

    source names the document (a path or "<string>"); line and column (1-based) locate a syntax error; pointer is the
    JSON Pointer of the offending value or key ("" for the root), or None when unknown.
    """

    def __init__(
        self,
        message: str,
        *,
        source: str = "",
        pointer: str | None = None,
        line: int | None = None,
        column: int | None = None,
    ) -> None:
        self.message = message
        self.source = source
        self.pointer = pointer
        self.line = line
        self.column = column
        super().__init__(str(self))

    def __str__(self) -> str:
        location = self.source or "<json>"
        if self.line is not None:
            location += f":{self.line}:{self.column}"
        if self.pointer:
            return f"{location}: {self.pointer}: {self.message}"
        return f"{location}: {self.message}"


# ----------------------------------------------------------------------------------------------------------------------
# JSON Pointer, type names, suggestions


def append_pointer(pointer: str, token: str | int) -> str:
    """Returns pointer extended by one reference token, escaped as RFC 6901 requires ("~" -> "~0", "/" -> "~1")."""
    text = str(token).replace("~", "~0").replace("/", "~1")
    return f"{pointer}/{text}"


def describe_type(value: object) -> str:
    """Returns the JSON type of value as used in error messages: "null", "a boolean", "an integer", ..."""
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "a boolean"
    if isinstance(value, int):
        return "an integer"
    if isinstance(value, float):
        return "a number"
    if isinstance(value, str):
        return "a string"
    if isinstance(value, (list, tuple)):
        return "an array"
    if isinstance(value, dict):
        return "an object"
    return f"a Python {type(value).__name__}"


def _osa_distance(left: str, right: str) -> int:
    """Optimal string alignment distance: insertions, deletions, substitutions and adjacent transpositions."""
    before_previous: list[int] | None = None  # the row of left[:i - 2]
    previous = list(range(len(right) + 1))  # the row of left[:i - 1]
    for i in range(1, len(left) + 1):
        row = [i] + [0] * len(right)
        for j in range(1, len(right) + 1):
            cost = 0 if left[i - 1] == right[j - 1] else 1
            row[j] = min(previous[j] + 1, row[j - 1] + 1, previous[j - 1] + cost)
            transposed = i > 1 and j > 1 and left[i - 1] == right[j - 2] and left[i - 2] == right[j - 1]
            if transposed and before_previous is not None:
                row[j] = min(row[j], before_previous[j - 2] + 1)
        before_previous, previous = previous, row
    return previous[len(right)]


def closest_name(name: str, candidates: Iterable[str]) -> str | None:
    """Returns the candidate at the smallest OSA distance <= 2 from name (ASCII case ignored); ties go to the earlier
    candidate. This is the suggestion rule of Core's FindClosestName."""
    lowered = name.translate(_ASCII_LOWER)
    best: str | None = None
    best_distance = 3
    for candidate in candidates:
        distance = _osa_distance(lowered, candidate.translate(_ASCII_LOWER))
        if distance < best_distance:
            best, best_distance = candidate, distance
    return best


# ----------------------------------------------------------------------------------------------------------------------
# Numbers


def _compare_with_power_of_ten(mantissa: int, exponent2: int, exponent10: int) -> int:
    """Returns the sign of mantissa * 2**exponent2 - 10**exponent10, exactly."""
    left = mantissa << exponent2 if exponent2 >= 0 else mantissa
    right = 1 << -exponent2 if exponent2 < 0 else 1
    if exponent10 >= 0:
        right *= 10**exponent10
    else:
        left *= 10**-exponent10
    return (left > right) - (left < right)


def _decimal_exponent(mantissa: int, exponent2: int) -> int:
    """Returns floor(log10(mantissa * 2**exponent2)) for mantissa > 0, exactly."""
    estimate = math.floor(math.log10(mantissa) + exponent2 * _LOG10_OF_2)
    while _compare_with_power_of_ten(mantissa, exponent2, estimate) < 0:
        estimate -= 1
    while _compare_with_power_of_ten(mantissa, exponent2, estimate + 1) >= 0:
        estimate += 1
    return estimate


def _strip_trailing_zeros(digits: int, exponent10: int) -> tuple[int, int]:
    while digits % 10 == 0:
        digits //= 10
        exponent10 += 1
    return digits, exponent10


def _shortest_decimal(significand: int, exponent2: int, asymmetric: bool, max_digits: int) -> tuple[int, int]:
    """Returns (digits, exponent10), the shortest decimal digits * 10**exponent10 that reads back as the binary
    floating-point value significand * 2**exponent2 (significand > 0) under round-to-nearest-even.

    The values that read back as it form the interval between the midpoints to its neighbours, which includes its
    bounds when the significand is even; asymmetric marks a power of two whose lower neighbour is half as far away.
    Among the shortest candidates the closest to the value wins, a tie going to the even last digit. This is the
    output of the Dragonbox algorithm that fmt uses for "{}".
    """
    center = 4 * significand
    low = center - (1 if asymmetric else 2)
    high = center + 2
    scale = exponent2 - 2  # center, low and high are in units of 2**scale
    inclusive = significand % 2 == 0
    first_decade = _decimal_exponent(low, scale)
    last_decade = _decimal_exponent(high, scale)
    for digit_count in range(1, max_digits + 1):
        candidates: list[tuple[int, int, int, int]] = []  # (k, exponent10, multiplier, divisor) per decade
        for decade in range(first_decade, last_decade + 1):
            # The candidates of this decade with at most digit_count significant digits are k * 10**exponent10 with
            # 10**(digit_count - 1) <= k < 10**digit_count. k * 10**exponent10 compares with bound * 2**scale as
            # k * multiplier with bound * divisor, all integers.
            exponent10 = decade + 1 - digit_count
            multiplier = (10**exponent10 if exponent10 >= 0 else 1) << (-scale if scale < 0 else 0)
            divisor = (1 << scale if scale >= 0 else 1) * (10**-exponent10 if exponent10 < 0 else 1)
            quotient, remainder = divmod(low * divisor, multiplier)
            smallest = quotient + 1 if remainder or not inclusive else quotient
            quotient, remainder = divmod(high * divisor, multiplier)
            largest = quotient - 1 if remainder == 0 and not inclusive else quotient
            smallest = max(smallest, 10 ** (digit_count - 1))
            largest = min(largest, 10**digit_count - 1)
            if smallest > largest:
                continue
            quotient, remainder = divmod(center * divisor, multiplier)
            if 2 * remainder > multiplier or (2 * remainder == multiplier and quotient % 2 == 1):
                quotient += 1
            candidates.append((min(max(quotient, smallest), largest), exponent10, multiplier, divisor))
        if not candidates:
            continue
        if len(candidates) > 1:
            # Candidates in two decades (the interval spans a power of ten): the closer one wins.
            def distance(candidate: tuple[int, int, int, int]) -> tuple[Fraction, int]:
                k, exponent10, multiplier, divisor = candidate
                common = (1 << -scale if scale < 0 else 1) * (10**-exponent10 if exponent10 < 0 else 1)
                return Fraction(abs(k * multiplier - center * divisor), common), k % 2

            candidates.sort(key=distance)
        return _strip_trailing_zeros(candidates[0][0], candidates[0][1])
    raise AssertionError(f"no decimal of at most {max_digits} digits found for {significand} * 2**{exponent2}")


def _float32_bits(value: float) -> int | None:
    """Returns the bit pattern of value as a float32 when value is exactly a float32, else None."""
    try:
        packed = struct.pack("<f", value)
    except OverflowError:
        return None
    if struct.unpack("<f", packed)[0] != value:
        return None
    return struct.unpack("<I", packed)[0]


def _shortest_float32(bits: int) -> tuple[int, int]:
    """Shortest round-trip decimal (digits, exponent10) of the positive finite float32 with the given bits."""
    biased_exponent = bits >> _FLOAT32_FRACTION_BITS
    fraction = bits & ((1 << _FLOAT32_FRACTION_BITS) - 1)
    if biased_exponent == 0:
        significand = fraction
        exponent2 = 1 - _FLOAT32_EXPONENT_BIAS - _FLOAT32_FRACTION_BITS
    else:
        significand = fraction | (1 << _FLOAT32_FRACTION_BITS)
        exponent2 = biased_exponent - _FLOAT32_EXPONENT_BIAS - _FLOAT32_FRACTION_BITS
    asymmetric = fraction == 0 and biased_exponent > 1
    return _shortest_decimal(significand, exponent2, asymmetric, _FLOAT32_MAX_DIGITS)


def _decimal_from_text(text: str) -> tuple[int, int]:
    """Parses a positive decimal such as "1412.6", "1e+16" or "7.03853069e-26" into (digits, exponent10)."""
    mantissa, _, exponent_text = text.partition("e")
    exponent10 = int(exponent_text) if exponent_text else 0
    whole, _, fraction = mantissa.partition(".")
    exponent10 -= len(fraction)
    return _strip_trailing_zeros(int(whole + fraction), exponent10)


def _format_decimal(digits: int, exponent10: int) -> str:
    """Formats the positive decimal digits * 10**exponent10 as fmt's "{}" formats a double: fixed notation for decimal
    exponents from -4 to 15, otherwise d.ddde+XX with at least two exponent digits."""
    text = str(digits)
    scientific = exponent10 + len(text) - 1
    if scientific < _FIXED_LOWER or scientific >= _FIXED_UPPER:
        mantissa = text[0] + ("." + text[1:] if len(text) > 1 else "")
        return f"{mantissa}e{'-' if scientific < 0 else '+'}{abs(scientific):02d}"
    if exponent10 >= 0:
        return text + "0" * exponent10
    if scientific >= 0:
        point = len(text) + exponent10
        return text[:point] + "." + text[point:]
    return "0." + "0" * (-scientific - 1) + text


def _format_float(value: float, pointer: str) -> str:
    if not math.isfinite(value):
        raise JSONError(f"{value} is not a finite number", pointer=pointer)
    if value == 0.0:
        return "0"
    sign = "-" if value < 0.0 else ""
    magnitude = -value if value < 0.0 else value
    bits = _float32_bits(magnitude)
    if bits is None:
        # Not a float32: Python's repr() is the shortest round-trip form of the double.
        digits, exponent10 = _decimal_from_text(repr(magnitude))
        return sign + _format_decimal(digits, exponent10)
    if bits == _DOUBLE_ROUNDING_FLOAT32_BITS:
        digits, exponent10 = _decimal_from_text(f"{magnitude:.{_DOUBLE_ROUNDING_DIGITS - 1}e}")
    else:
        digits, exponent10 = _shortest_float32(bits)
    # The float32 digits in the notation of a double: from 1e7 to 1e16 every float32 is an integer, written as its
    # digits followed by zeros (123456790 for 123456792f), which read back as a number with the same canonical text.
    return sign + _format_decimal(digits, exponent10)


def format_number(value: int | float, pointer: str = "") -> str:
    """Returns the canonical text of a JSON number; raises JSONError (with pointer) for NaN and infinities."""
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise JSONError(f"expected a number, not {describe_type(value)}", pointer=pointer)
    if isinstance(value, int):
        return str(value)
    return _format_float(value, pointer)


# ----------------------------------------------------------------------------------------------------------------------
# Writing


def _replace_escape(match: re.Match[str]) -> str:
    character = match.group()
    return _ESCAPES.get(character) or f"\\u{ord(character):04x}"


def _quote(text: str, pointer: str) -> str:
    try:
        text.encode("utf-8")
    except UnicodeEncodeError:
        raise JSONError("string contains a lone surrogate (not valid Unicode)", pointer=pointer) from None
    return '"' + _ESCAPE_PATTERN.sub(_replace_escape, text) + '"'


def _is_scalar(value: object) -> bool:
    return value is None or isinstance(value, (bool, int, float, str))


def _scalar_text(value: object, pointer: str) -> str:
    if value is None:
        return "null"
    if value is True:
        return "true"
    if value is False:
        return "false"
    if isinstance(value, str):
        return _quote(value, pointer)
    if isinstance(value, (int, float)):
        return format_number(value, pointer)
    raise JSONError(f"{describe_type(value)} is not a JSON value", pointer=pointer)


def _sorted_members(value: dict[Any, Any], pointer: str) -> list[tuple[str, str, Any, str]]:
    """Returns (key, quoted key, member, member pointer) in ascending UTF-8 byte order of the keys."""
    members = []
    for key, member in value.items():
        if not isinstance(key, str):
            raise JSONError(f"object key {key!r} is {describe_type(key)}, not a string", pointer=pointer)
        child = append_pointer(pointer, key)
        members.append((key, _quote(key, child), member, child))
    # Keys are valid Unicode here, and code point order equals UTF-8 byte order.
    members.sort(key=lambda entry: entry[0])
    return members


def _write_canonical(value: Any, depth: int, pointer: str, out: list[str]) -> None:
    if isinstance(value, dict):
        if not value:
            out.append("{}")
            return
        members = _sorted_members(value, pointer)
        indent = "\t" * (depth + 1)
        out.append("{\n")
        for index, (_, quoted, member, child) in enumerate(members):
            out.append(f"{indent}{quoted}: ")
            _write_canonical(member, depth + 1, child, out)
            out.append(",\n" if index + 1 < len(members) else "\n")
        out.append("\t" * depth + "}")
    elif isinstance(value, (list, tuple)):
        if not value:
            out.append("[]")
        elif all(_is_scalar(element) for element in value):
            texts = (_scalar_text(element, append_pointer(pointer, index)) for index, element in enumerate(value))
            out.append("[" + ", ".join(texts) + "]")
        else:
            indent = "\t" * (depth + 1)
            out.append("[\n")
            for index, element in enumerate(value):
                out.append(indent)
                _write_canonical(element, depth + 1, append_pointer(pointer, index), out)
                out.append(",\n" if index + 1 < len(value) else "\n")
            out.append("\t" * depth + "]")
    else:
        out.append(_scalar_text(value, pointer))


def _write_compact(value: Any, pointer: str, out: list[str]) -> None:
    if isinstance(value, dict):
        out.append("{")
        for index, (_, quoted, member, child) in enumerate(_sorted_members(value, pointer)):
            if index:
                out.append(",")
            out.append(quoted + ":")
            _write_compact(member, child, out)
        out.append("}")
    elif isinstance(value, (list, tuple)):
        out.append("[")
        for index, element in enumerate(value):
            if index:
                out.append(",")
            _write_compact(element, append_pointer(pointer, index), out)
        out.append("]")
    else:
        out.append(_scalar_text(value, pointer))


def dumps(value: JSONValue) -> str:
    """Returns the canonical multi-line text of value, ending with one LF. Raises JSONError (with the JSON Pointer of
    the value) for NaN, infinities, lone surrogates, non-string keys and values that are not JSON."""
    out: list[str] = []
    _write_canonical(value, 0, "", out)
    out.append("\n")
    return "".join(out)


def dumps_compact(value: JSONValue) -> str:
    """Returns the canonical one-line text of value: no whitespace, no final LF (NDJSON lines, hashes)."""
    out: list[str] = []
    _write_compact(value, "", out)
    return "".join(out)


# ----------------------------------------------------------------------------------------------------------------------
# Reading


class _Members(list[tuple[str, Any]]):
    """The members of one parsed object in document order, before the duplicate-key check."""

    __slots__ = ()


class _NonFinite:
    """A NaN, Infinity or -Infinity literal, which Python's json module would otherwise accept."""

    __slots__ = ("literal",)

    def __init__(self, literal: str) -> None:
        self.literal = literal


def _check_unicode(text: str, pointer: str, source: str) -> None:
    try:
        text.encode("utf-8")
    except UnicodeEncodeError:
        raise JSONError("string contains a lone surrogate", source=source, pointer=pointer) from None


def _validate(value: Any, pointer: str, depth: int, source: str, max_depth: int) -> JSONValue:
    if isinstance(value, (_Members, list)):
        if depth + 1 > max_depth:
            raise JSONError(f"nesting deeper than {max_depth} levels", source=source, pointer=pointer)
        if isinstance(value, _Members):
            result: dict[str, JSONValue] = {}
            for key, member in value:
                child = append_pointer(pointer, key)
                _check_unicode(key, child, source)
                if key in result:
                    raise JSONError(f"repeated key '{key}'", source=source, pointer=child)
                result[key] = _validate(member, child, depth + 1, source, max_depth)
            return result
        return [
            _validate(element, append_pointer(pointer, index), depth + 1, source, max_depth)
            for index, element in enumerate(value)
        ]
    if isinstance(value, _NonFinite):
        raise JSONError(f"{value.literal} is not a finite number", source=source, pointer=pointer)
    if isinstance(value, float) and not math.isfinite(value):
        raise JSONError("number is out of the range of a double", source=source, pointer=pointer)
    if isinstance(value, str):
        _check_unicode(value, pointer, source)
    return value


def loads(text: str | bytes, source: str = "<string>", max_depth: int = MAX_DEPTH) -> JSONValue:
    """Parses one JSON text strictly (see the module documentation) and returns plain Python values: dict (in document
    order), list, str, int, float, bool and None. bytes must be UTF-8. Raises JSONError naming source."""
    if isinstance(text, (bytes, bytearray, memoryview)):
        try:
            text = bytes(text).decode("utf-8")
        except UnicodeDecodeError as error:
            raise JSONError(f"invalid UTF-8 at byte offset {error.start}", source=source) from None
    if text.startswith("\ufeff"):
        text = text[1:]
    try:
        parsed = json.loads(text, object_pairs_hook=_Members, parse_constant=_NonFinite)
    except json.JSONDecodeError as error:
        raise JSONError(error.msg, source=source, line=error.lineno, column=error.colno) from None
    except RecursionError:
        raise JSONError(f"nesting deeper than {max_depth} levels", source=source) from None
    except ValueError as error:  # an integer with more digits than int() converts
        raise JSONError(str(error), source=source) from None
    return _validate(parsed, "", 0, source, max_depth)


def read_file(path: str | os.PathLike[str], max_depth: int = MAX_DEPTH) -> JSONValue:
    """Reads and strictly parses the JSON file at path; errors name the path as given."""
    return loads(Path(path).read_bytes(), source=os.fspath(path), max_depth=max_depth)


class _Required:
    """Marker for ObjectReader.get(): the key has no default."""

    def __repr__(self) -> str:
        return "REQUIRED"


REQUIRED: Final = _Required()
"""Default of ObjectReader.get(): a missing key is an error."""

JSONKind: TypeAlias = (
    type[None] | type[bool] | type[int] | type[float] | type[str] | type[list[Any]] | type[dict[str, Any]]
)

_KIND_NAMES: Final[dict[Any, str]] = {
    type(None): "null",
    bool: "a boolean",
    int: "an integer",
    float: "a number",
    str: "a string",
    list: "an array",
    dict: "an object",
}


class ObjectReader:
    """Strict reading of one JSON object, as Core's JSONObjectReader does for C++ documents.

    get() returns one member checked against the expected JSON kinds (None-type, bool, int, float = any number, str,
    list, dict; an integral float is accepted as an int and converted); finish() fails on the first member (in key
    order) that no get() asked for, with its JSON Pointer and the closest asked-for key as a suggestion.
    """

    def __init__(self, value: Any, owner: str, *, pointer: str = "", source: str = "") -> None:
        self.owner = owner
        self.pointer = pointer
        self.source = source
        if not isinstance(value, dict):
            raise self.error(f"{owner} must be an object, not {describe_type(value)}")
        self._members: dict[str, Any] = value
        self._asked: list[str] = []

    def child(self, *tokens: str | int) -> str:
        """Returns the JSON Pointer of the value that tokens (keys and array indices) lead to from this object."""
        pointer = self.pointer
        for token in tokens:
            pointer = append_pointer(pointer, token)
        return pointer

    def error(self, message: str, *tokens: str | int) -> JSONError:
        """Returns a JSONError at this object, or at the value that tokens (keys and array indices) lead to."""
        return JSONError(message, source=self.source, pointer=self.child(*tokens))

    def has(self, key: str) -> bool:
        return key in self._members

    def get(self, key: str, kinds: JSONKind | tuple[JSONKind, ...], default: Any = REQUIRED) -> Any:
        """Returns the member key if it has one of kinds; a missing key returns default or, without one, fails."""
        self._asked.append(key)
        if key not in self._members:
            if default is REQUIRED:
                raise self.error(f"{self.owner} needs '{key}'")
            return default
        value = self._members[key]
        accepted = kinds if isinstance(kinds, tuple) else (kinds,)
        for kind in accepted:
            if kind is type(None) and value is None:
                return value
            if kind is bool and isinstance(value, bool):
                return value
            if isinstance(value, bool):
                continue
            if kind is int and isinstance(value, int):
                return value
            if kind is int and isinstance(value, float) and value.is_integer():
                return int(value)
            if kind is float and isinstance(value, (int, float)):
                return value
            if kind in (str, list, dict) and isinstance(value, kind):
                return value
        expected = " or ".join(_KIND_NAMES[kind] for kind in accepted)
        raise self.error(f"{self.owner}.{key} must be {expected}, not {describe_type(value)}", key)

    def finish(self) -> None:
        """Fails on the first member, in key order, that get() was not asked for."""
        for key in sorted(self._members):
            if key not in self._asked:
                suggestion = closest_name(key, self._asked)
                hint = f"; did you mean '{suggestion}'?" if suggestion else ""
                raise self.error(f"{self.owner} has no field '{key}'{hint}", key)


# ----------------------------------------------------------------------------------------------------------------------
# Atomic writes


def write_bytes_atomic(path: str | os.PathLike[str], data: bytes) -> None:
    """Writes data to path atomically: a temporary dot-file in the same directory is written, flushed and synced, then
    renamed over path, so readers see the old or the new content and never a partial file. An existing path keeps its
    permission bits; a new file gets the default ones (0666 minus the umask)."""
    target = Path(path)
    mode: int | None = None
    try:
        mode = stat.S_IMODE(target.stat().st_mode)
    except FileNotFoundError:
        pass
    temporary = target.with_name(f".{target.name}.{secrets.token_hex(8)}.tmp")
    descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0), 0o666)
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        if mode is not None:
            os.chmod(temporary, mode)
        os.replace(temporary, target)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def write_text_atomic(path: str | os.PathLike[str], text: str) -> None:
    """Writes text as UTF-8 to path atomically; line endings are written exactly as given (Onyx writes LF)."""
    write_bytes_atomic(path, text.encode("utf-8"))


def write_file(path: str | os.PathLike[str], value: JSONValue) -> None:
    """Writes value to path in the canonical layout, atomically. The text is built first, so an invalid value raises
    JSONError and leaves path untouched."""
    write_text_atomic(path, dumps(value))


# ----------------------------------------------------------------------------------------------------------------------
# Self-test

# Expected canonical text of float32 bit patterns: the docs/Design/Core.md §2.5 examples, then values with the digits
# that the fmt 12.1.0 bundled with the pinned spdlog (Vendor/Spdlog/include/spdlog/fmt/bundled) prints: subnormals,
# the normal range limits, two ties broken to the even digit (2097152.25 and 2097152.75), the neighbours of the
# double-rounding magnitude, which keep their shortest form, and fixed notation from 1e7 up to the switch to exponent
# notation at 1e16, where fmt writes a float in exponent notation from 1e7 on: 1e7 and its neighbours, 2^24 and the
# float32 below it, 123456792 and its negative, 1e8, 1e10 and the next float32, 1e15, and the float32 values below,
# nearest to and above 1e16.
_FLOAT32_VECTORS: Final[tuple[tuple[int, str], ...]] = (
    (0x3DCCCCCD, "0.1"),
    (0x3F800000, "1"),
    (0x47C35000, "100000"),
    (0x4B189680, "10000000"),
    (0x4CEB79A3, "123456790"),
    (0x5A0E1BCA, "1e+16"),
    (0x377BA882, "1.5e-05"),
    (0x3EAAAAAB, "0.33333334"),
    (0x15AE43FD, "7.03853069e-26"),
    (0x95AE43FD, "-7.03853069e-26"),
    (0x00000001, "1e-45"),
    (0x00000002, "3e-45"),
    (0x00000007, "1e-44"),
    (0x007FFFFF, "1.1754942e-38"),
    (0x00800000, "1.1754944e-38"),
    (0x7F7FFFFF, "3.4028235e+38"),
    (0xFF7FFFFF, "-3.4028235e+38"),
    (0x4A000001, "2097152.2"),
    (0x4A000003, "2097152.8"),
    (0x4B800000, "16777216"),
    (0x4B7FFFFF, "16777215"),
    (0x3F800001, "1.0000001"),
    (0x3F7FFFFF, "0.99999994"),
    (0x3E4CCCCD, "0.2"),
    (0x38D1B717, "0.0001"),
    (0x38D1B716, "9.999999e-05"),
    (0x501502F9, "10000000000"),
    (0x2EDBE6FF, "1e-10"),
    (0x15AE43FC, "7.03853e-26"),
    (0x15AE43FE, "7.0385313e-26"),
    (0x42F6E979, "123.456"),
    (0xC2F6E979, "-123.456"),
    (0x4CBEBC20, "100000000"),
    (0x461C4000, "10000"),
    (0x4B18967F, "9999999"),
    (0x4B189681, "10000001"),
    (0xCCEB79A3, "-123456790"),
    (0x501502FA, "10000001000"),
    (0x58635FA9, "1000000000000000"),
    (0x5A0E1BC9, "9999999000000000"),
    (0x5A0E1BCB, "1.0000001e+16"),
)

# Expected output for doubles that are not float32 values (Core.md §2.5 examples first); the last two are the texts of
# 123456792f and of the float32 below 1e16 read as doubles, which keep those texts.
_DOUBLE_VECTORS: Final[tuple[tuple[float, str], ...]] = (
    (0.1 + 0.2, "0.30000000000000004"),
    (1e16, "1e+16"),
    (0.1, "0.1"),
    (1e15 + 0.5, "1000000000000000.5"),
    (1412.6, "1412.6"),
    (-2.5e-300, "-2.5e-300"),
    (5e-324, "5e-324"),
    (1.7976931348623157e308, "1.7976931348623157e+308"),
    (16777217.0, "16777217"),
    (123456789012.0, "123456789012"),
    (0.00012345678901, "0.00012345678901"),
    (1.2345678901e-5, "1.2345678901e-05"),
    (123456790.0, "123456790"),
    (9999999000000000.0, "9999999000000000"),
)


class _CaseFailure(Exception):
    pass


def _expect(condition: bool, message: str) -> None:
    if not condition:
        raise _CaseFailure(message)


def _expect_equal(actual: object, expected: object, what: str) -> None:
    if actual != expected:
        raise _CaseFailure(f"{what}: expected {expected!r}, got {actual!r}")


def _expect_json_error(action: Callable[[], object], pointer: str | None, fragment: str) -> None:
    try:
        action()
    except JSONError as error:
        if pointer is not None and error.pointer != pointer:
            raise _CaseFailure(f"error {str(error)!r} has pointer {error.pointer!r}, expected {pointer!r}") from None
        if fragment not in str(error):
            raise _CaseFailure(f"error {str(error)!r} does not mention {fragment!r}") from None
        return
    raise _CaseFailure(f"no JSONError (expected one mentioning {fragment!r})")


def _float32_from_bits(bits: int) -> float:
    return struct.unpack("<f", struct.pack("<I", bits))[0]


def _round_to_float32(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _case_core_example() -> None:
    value = {"C": "x\ty", "B": [{}], "A": [1, 0.5]}
    _expect_equal(dumps(value), '{\n\t"A": [1, 0.5],\n\t"B": [\n\t\t{}\n\t],\n\t"C": "x\\ty"\n}\n', "dumps")
    _expect_equal(dumps_compact(value), '{"A":[1,0.5],"B":[{}],"C":"x\\ty"}', "dumps_compact")


def _case_layout() -> None:
    hosts = [f"host{index:02d}.example.org" for index in range(12)]
    value = {
        "Empty": {"Array": [], "Object": {}},
        "Long": hosts,
        "Mixed": [1, [2, 3], {"K": None}, [], [[]]],
        "Nested": {"Inner": {"Flag": True, "Off": False}},
    }
    expected = (
        "{\n"
        '\t"Empty": {\n\t\t"Array": [],\n\t\t"Object": {}\n\t},\n'
        '\t"Long": [' + ", ".join(f'"{host}"' for host in hosts) + "],\n"
        '\t"Mixed": [\n\t\t1,\n\t\t[2, 3],\n\t\t{\n\t\t\t"K": null\n\t\t},\n\t\t[],\n\t\t[\n\t\t\t[]\n\t\t]\n\t],\n'
        '\t"Nested": {\n\t\t"Inner": {\n\t\t\t"Flag": true,\n\t\t\t"Off": false\n\t\t}\n\t}\n'
        "}\n"
    )
    _expect_equal(dumps(value), expected, "dumps")
    _expect_equal(dumps([]), "[]\n", "empty root array")
    _expect_equal(dumps({}), "{}\n", "empty root object")
    _expect_equal(dumps("text"), '"text"\n', "scalar root")
    _expect_equal(dumps((1, 2)), "[1, 2]\n", "tuple")
    _expect_equal(dumps_compact({"B": [1, {"C": []}], "A": {}}), '{"A":{},"B":[1,{"C":[]}]}', "compact nesting")


def _case_key_order() -> None:
    value = {"é": 5, "a": 4, "_": 3, "Z": 2, "B": 1, "": 0, "\U0001f600": 7, "\uffff": 6}
    keys = [key for key in json.loads(dumps(value))]
    _expect_equal(keys, ["", "B", "Z", "_", "a", "é", "\uffff", "\U0001f600"], "key order")
    _expect_equal(keys, sorted(value, key=lambda key: key.encode("utf-8")), "UTF-8 byte order")


def _case_float32_vectors() -> None:
    for bits, expected in _FLOAT32_VECTORS:
        _expect_equal(format_number(_float32_from_bits(bits)), expected, f"float32 0x{bits:08X}")


def _case_double_vectors() -> None:
    for value, expected in _DOUBLE_VECTORS:
        _expect(_float32_bits(abs(value)) is None, f"{value!r} must not be a float32 value")
        _expect_equal(format_number(value), expected, f"double {value!r}")


def _case_special_numbers() -> None:
    _expect_equal(format_number(-0.0), "0", "-0.0")
    _expect_equal(format_number(0.0), "0", "0.0")
    _expect_equal(format_number(-1.5), "-1.5", "-1.5")
    _expect_equal(format_number(611.0), "611", "611.0")
    _expect_equal(format_number(-12), "-12", "int")
    _expect_equal(format_number(18446744073709551615), "18446744073709551615", "uint64 max")
    _expect_equal(format_number(-(10**30)), "-" + "1" + "0" * 30, "big int")
    _expect_equal(dumps([True, False, None, 0, -0.0]), "[true, false, null, 0, 0]\n", "scalars")
    _expect_json_error(lambda: dumps({"A": [1.0, math.nan]}), "/A/1", "not a finite number")
    _expect_json_error(lambda: dumps({"B": math.inf}), "/B", "not a finite number")
    _expect_json_error(lambda: dumps_compact([-math.inf]), "/0", "not a finite number")
    _expect_json_error(lambda: dumps({"S": {1, 2}}), "/S", "not a JSON value")
    _expect_json_error(lambda: dumps({1: "x"}), "", "not a string")


def _case_strings() -> None:
    text = '"\\/\b\f\n\r\t\x00\x01\x1f\x7f é\u2028\U0001f600'
    expected = '"\\"\\\\/\\b\\f\\n\\r\\t\\u0000\\u0001\\u001f\x7f é\u2028\U0001f600"'
    _expect_equal(dumps(text), expected + "\n", "escapes")
    _expect_equal(dumps_compact({"k\n": "v"}), '{"k\\n":"v"}', "escaped key")
    _expect_equal(json.loads(dumps(text)), text, "escapes read back")
    _expect_json_error(lambda: dumps({"A": ["ok", "\ud800"]}), "/A/1", "lone surrogate")
    _expect_json_error(lambda: dumps({"\udc00": 1}), "/\udc00", "lone surrogate")


def _case_pointer_escaping() -> None:
    _expect_equal(append_pointer("", "a/b~c"), "/a~1b~0c", "token escaping")
    _expect_equal(append_pointer("/x", 3), "/x/3", "index token")
    _expect_json_error(lambda: dumps({"a/b": {"~": math.nan}}), "/a~1b/~0", "not a finite number")


def _case_shortest_matches_repr() -> None:
    generator = random.Random(1234)
    for _ in range(20000):
        value = struct.unpack("<d", generator.getrandbits(64).to_bytes(8, "little"))[0]
        if not math.isfinite(value) or value == 0.0:
            continue
        value = abs(value)
        bits = struct.unpack("<Q", struct.pack("<d", value))[0]
        biased = bits >> 52
        fraction = bits & ((1 << 52) - 1)
        significand = fraction | (1 << 52) if biased else fraction
        exponent2 = (biased if biased else 1) - 1075
        digits, exponent10 = _shortest_decimal(significand, exponent2, fraction == 0 and biased > 1, 17)
        _expect_equal((digits, exponent10), _decimal_from_text(repr(value)), f"shortest digits of {value!r}")


def _case_float32_round_trip() -> None:
    generator = random.Random(1235)
    patterns = [generator.getrandbits(31) for _ in range(30000)]
    patterns += [1, 2, 3, 0x007FFFFF, 0x00800000, 0x00800001, 0x7F7FFFFF, 0x7F7FFFFE, 0x15AE43FC, 0x15AE43FD]
    patterns += [0x15AE43FE] + [exponent << 23 for exponent in range(1, 255)]
    for bits in patterns:
        if (bits >> 23) == 0xFF:
            continue
        value = _float32_from_bits(bits)
        text = format_number(value)
        _expect_equal(_float32_bits(_round_to_float32(float(text))), bits, f"decimal -> double -> float32 of {text}")
        digits, _ = _decimal_from_text(text)
        _expect(len(str(digits)) <= _FLOAT32_MAX_DIGITS, f"{text} has more than 9 significant digits")


def _case_rewrite_keeps_text() -> None:
    # Core.md §4 invariant 2: the text of a number, read and written again, stays the same, and a float32 text reads
    # back as the same float32 (-0 as 0). Random patterns of both signs, values from 1e7 to 1e16, where a float32 text
    # is an integer, and the five float32 values around each power of ten from 1e7 to 1e16.
    generator = random.Random(1236)
    patterns = [generator.getrandbits(32) for _ in range(20000)]
    patterns += [generator.randrange(0x4B189680, 0x5A0E1BCA) for _ in range(10000)]
    for exponent in range(7, 17):
        center = struct.unpack("<I", struct.pack("<f", 10.0**exponent))[0]
        patterns += [bits | sign for bits in range(center - 2, center + 3) for sign in (0, 0x80000000)]
    for bits in patterns:
        if (bits >> 23) & 0xFF == 0xFF:
            continue
        value = _float32_from_bits(bits)
        text = format_number(value)
        _expect_equal(dumps_compact(loads(text)), text, f"rewrite of float32 0x{bits:08X}")
        read = _float32_bits(_round_to_float32(float(loads(text))))
        _expect_equal(read, bits if value != 0.0 else 0, f"float32 that {text} reads back as")
    for _ in range(10000):
        value = struct.unpack("<d", generator.getrandbits(64).to_bytes(8, "little"))[0]
        if not math.isfinite(value) or _float32_bits(abs(value)) is not None:
            continue
        text = format_number(value)
        _expect_equal(dumps_compact(loads(text)), text, f"rewrite of double {value!r}")
        _expect_equal(float(loads(text)), value, f"double that {text} reads back as")


def _case_read_strict() -> None:
    _expect_json_error(lambda: loads('{"A": 1, "A": 2}'), "/A", "repeated key 'A'")
    _expect_json_error(lambda: loads('{"L": [{"K": 1, "B": 2, "K": 3}]}'), "/L/0/K", "repeated key 'K'")
    _expect_json_error(lambda: loads('{"A": NaN}'), "/A", "NaN is not a finite number")
    _expect_json_error(lambda: loads('[1, Infinity]'), "/1", "Infinity is not a finite number")
    _expect_json_error(lambda: loads('{"N": [-Infinity]}'), "/N/0", "-Infinity is not a finite number")
    _expect_json_error(lambda: loads('{"Big": 1e999}'), "/Big", "out of the range")
    _expect_json_error(lambda: loads('["\\ud800"]'), "/0", "lone surrogate")
    _expect_json_error(lambda: loads('{"\\udfff": 1}'), "/\udfff", "lone surrogate")
    _expect_json_error(lambda: loads(b'{"A": "\xff"}', source="Bad.json"), None, "Bad.json: invalid UTF-8")
    try:
        loads('{\n\t"A": 1\n\t"B": 2\n}', source="Doc.json")
        raise _CaseFailure("a missing comma was accepted")
    except JSONError as error:
        _expect_equal((error.source, error.line, error.column), ("Doc.json", 3, 2), "syntax error position")
        _expect(str(error).startswith("Doc.json:3:2: "), f"syntax error text {str(error)!r}")
    for bad in ("{} {}", "[1,]", '{"A": 1,}', "{'A': 1}", "01", "// x\n{}", "", "[1] x", '"\t"'):
        _expect_json_error(lambda bad=bad: loads(bad), None, "")
    _expect_equal(loads(b'\xef\xbb\xbf{"A": [1, 2.5, "x", null, true]}'), {"A": [1, 2.5, "x", None, True]}, "BOM")
    _expect_equal(loads('"\\ud83d\\ude00"'), "\U0001f600", "surrogate pair")
    _expect_equal(loads("-0"), 0, "-0 reads as the integer 0")


def _case_depth() -> None:
    _expect_equal(loads("[" * 64 + "]" * 64), loads("[" * 64 + "]" * 64), "depth 64")
    _expect_json_error(lambda: loads("[" * 65 + "]" * 65), "/0" * 64, "nesting deeper than 64 levels")
    _expect_json_error(lambda: loads('{"A": ' * 65 + "1" + "}" * 65), "/A" * 64, "nesting deeper than 64 levels")
    _expect_json_error(lambda: loads("[" * 100000 + "]" * 100000), None, "nesting deeper")
    _expect_equal(loads("[[1]]", max_depth=2), [[1]], "custom depth")


def _case_round_trip() -> None:
    canonical = (
        '{\n\t"Array": [1, -2.5, 0.1, 1e-07, 3.4028235e+38, "\\u0001", null],\n\t"Empty": {},\n'
        '\t"Nested": [\n\t\t{\n\t\t\t"Ä": "ü"\n\t\t}\n\t],\n\t"Number": 1e+300\n}\n'
    )
    _expect_equal(dumps(loads(canonical)), canonical, "canonical text round trip")
    _expect_equal(dumps(loads(canonical.encode("utf-8"))), canonical, "canonical bytes round trip")
    value = {"B": [1.5, {"C": "d"}], "A": 2}
    _expect_equal(loads(dumps(value)), value, "value round trip")
    _expect_equal(loads(dumps_compact(value)), value, "compact value round trip")


def _case_object_reader() -> None:
    document = loads('{"Name": "X", "Count": 2.0, "Ratio": 1, "Flag": true, "Postion": [1]}', source="R.json")
    reader = ObjectReader(document, "Thing", pointer="/Things/0", source="R.json")
    _expect_equal(reader.get("Name", str), "X", "string member")
    count = reader.get("Count", int)
    _expect(count == 2 and isinstance(count, int), "an integral float reads as an int")
    _expect_equal(reader.get("Ratio", float), 1, "an integer reads as a number")
    _expect_equal(reader.get("Missing", (str, type(None)), None), None, "default")
    _expect_json_error(lambda: reader.get("Flag", int), "/Things/0/Flag", "Thing.Flag must be an integer")
    _expect_json_error(lambda: reader.get("Absent", str), "/Things/0", "Thing needs 'Absent'")
    _expect_equal(reader.error("x", "Position", 2, "a/b").pointer, "/Things/0/Position/2/a~1b", "nested pointer")
    reader.get("Position", list, [])
    _expect_json_error(reader.finish, "/Things/0/Postion", "Thing has no field 'Postion'; did you mean 'Position'?")
    _expect_json_error(lambda: ObjectReader([1], "Root"), "", "Root must be an object, not an array")
    _expect_equal(closest_name("Kep", ["Keep", "Exclude"]), "Keep", "suggestion")
    _expect_equal(closest_name("Unrelated", ["Keep", "Exclude"]), None, "no suggestion")


def _case_atomic_write(scratch: Path) -> None:
    target = scratch / "Doc.json"
    write_file(target, {"B": 1, "A": [2]})
    _expect_equal(target.read_bytes(), b'{\n\t"A": [2],\n\t"B": 1\n}\n', "written bytes")
    _expect_equal(read_file(target), {"A": [2], "B": 1}, "read back")
    if os.name == "posix":
        os.chmod(target, 0o640)
    write_file(target, {"C": "é"})
    _expect_equal(target.read_bytes(), '{\n\t"C": "é"\n}\n'.encode("utf-8"), "replaced bytes")
    if os.name == "posix":
        _expect_equal(stat.S_IMODE(target.stat().st_mode), 0o640, "kept permission bits")
    _expect_json_error(lambda: write_file(target, {"D": math.nan}), "/D", "not a finite number")
    _expect_equal(target.read_bytes(), '{\n\t"C": "é"\n}\n'.encode("utf-8"), "untouched after a failed write")
    _expect_equal(sorted(path.name for path in scratch.iterdir()), ["Doc.json"], "no temporary file left")
    (scratch / "Broken.json").write_bytes(b'{"A": 1, "A": 2}')
    _expect_json_error(lambda: read_file(scratch / "Broken.json"), "/A", "Broken.json: /A: repeated key 'A'")


def _scratch_parent(environment: Mapping[str, str]) -> Path:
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


def _case_scratch_parent(scratch: Path) -> None:
    fallback = _REPOSITORY_ROOT / "build" / "Tmp"
    _expect_equal(_scratch_parent({}), fallback, "the scratch parent without TMPDIR")
    _expect_equal(_scratch_parent({"TMPDIR": "build/Tmp"}), fallback, "a relative TMPDIR")
    outside = os.path.normpath(_REPOSITORY_ROOT.parent / "OutsideTheRepository")
    _expect_equal(_scratch_parent({"TMPDIR": outside}), fallback, "a TMPDIR outside the repository")
    _expect_equal(_scratch_parent({"TMPDIR": str(scratch / "Missing")}), fallback, "a TMPDIR that does not exist")
    if scratch.resolve().is_relative_to(_REPOSITORY_ROOT):
        _expect_equal(_scratch_parent({"TMPDIR": str(scratch)}), scratch.resolve(), "a TMPDIR inside the repository")


def _run_self_test() -> int:
    cases: list[tuple[str, Callable[[], None]]] = [
        ("Core.md example: canonical and compact text", _case_core_example),
        ("layout: nesting, empty containers, one-line scalar arrays", _case_layout),
        ("object keys in UTF-8 byte order", _case_key_order),
        ("float32 values in fmt's shortest digits, fixed notation up to 1e16", _case_float32_vectors),
        ("doubles in fmt's shortest form", _case_double_vectors),
        ("-0, integers, booleans, null; NaN and infinities rejected", _case_special_numbers),
        ("string escapes; lone surrogates rejected", _case_strings),
        ("JSON Pointer escaping in errors", _case_pointer_escaping),
        ("shortest-digit search equals repr() for 20000 random doubles", _case_shortest_matches_repr),
        ("float32 text survives decimal -> double -> float32", _case_float32_round_trip),
        ("a rewrite keeps the text of every number", _case_rewrite_keeps_text),
        ("strict reading: duplicates, non-finite numbers, syntax, BOM", _case_read_strict),
        ("nesting depth limit", _case_depth),
        ("canonical text round-trips byte-identically", _case_round_trip),
        ("ObjectReader: kinds, defaults, unknown keys with suggestions", _case_object_reader),
    ]
    scratch = Path(tempfile.mkdtemp(prefix="OnyxJSONSelfTest-", dir=_scratch_parent(os.environ)))
    cases.append(("atomic writes", lambda: _case_atomic_write(scratch)))
    cases.append(("--self-test scratch: TMPDIR only inside the repository", lambda: _case_scratch_parent(scratch)))
    failures = 0
    try:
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
        shutil.rmtree(scratch, ignore_errors=True)
    print(f"OnyxJSON self-test: {len(cases) - failures} of {len(cases)} cases passed")
    return 1 if failures else 0


# ----------------------------------------------------------------------------------------------------------------------
# Command line


def _check_files(paths: Sequence[str], rewrite: bool) -> int:
    status = 0
    for path in paths:
        try:
            data = Path(path).read_bytes()
            canonical = dumps(loads(data, source=path)).encode("utf-8")
        except (OSError, JSONError) as error:
            print(f"{path}: error: {error}", file=sys.stderr)
            status = 1
            continue
        if data == canonical:
            continue
        if rewrite:
            write_bytes_atomic(path, canonical)
            print(f"{path}: rewritten in the canonical layout")
        else:
            print(f"{path}: not in the canonical layout")
            status = 1
    return status


def _parser() -> argparse.ArgumentParser:
    documentation = __doc__ or ""
    parser = argparse.ArgumentParser(
        prog="OnyxJSON.py",
        usage="%(prog)s --self-test\n       %(prog)s --check FILE [FILE ...]\n       %(prog)s --format FILE [FILE ...]",
        description=documentation.partition("\nUsage:")[0].rstrip(),
        epilog="Exit codes:" + documentation.partition("\nExit codes:")[2],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument(
        "--self-test", action="store_true", help="run the offline self-test (scratch under $TMPDIR or build/Tmp/)"
    )
    modes.add_argument("--check", nargs="+", metavar="FILE", help="report every FILE that is not canonical")
    modes.add_argument("--format", nargs="+", metavar="FILE", help="rewrite every FILE in the canonical layout")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _parser()
    arguments = parser.parse_args(argv)
    if arguments.self_test:
        return _run_self_test()
    if arguments.check:
        return _check_files(arguments.check, rewrite=False)
    return _check_files(arguments.format, rewrite=True)


if __name__ == "__main__":
    sys.exit(main())
