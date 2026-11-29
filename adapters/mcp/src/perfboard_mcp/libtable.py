"""A project's footprint library table (`fp-lib-table`), pointed back to the project's folder for a saved copy
(L1-T2, BACKLOG B446).

KiCad names a project's own libraries relative to the project's folder: `${KIPRJMOD}/x.pretty`. A saved copy
lives in another folder, so each such path gets the way back added: `${KIPRJMOD}/../../board/x.pretty`. Only
the value of each `(uri ...)` changes; names, options and descriptions stay as they are, byte for byte.

The reader follows KiCad's own (third_party/kicad/common/libraries/library_table_parser.cpp): a value is one
bare token, or text in double quotes where a backslash escapes `\\`, `"`, `n` and `r` (any other pair is kept
as written). A changed value is always written back in quotes. A table this reader can't follow is not
guessed at: `point_back` gives None.
"""

from __future__ import annotations

from collections.abc import Iterator
from dataclasses import dataclass

# How KiCad names the project's folder in a path (both spellings expand).
PROJECT_FOLDER = ("${KIPRJMOD}", "$(KIPRJMOD)")
_ESCAPED = {"n": "\n", "r": "\r", "\\": "\\", '"': '"'}


class _UnreadableError(Exception):
    """The table is not one this reader can follow."""


@dataclass(frozen=True)
class _Token:
    kind: str  # "(", ")", "bare" or "quoted"
    start: int  # where it starts in the text
    end: int  # one past its end
    value: str  # the text it stands for (a quoted value unescaped)


def point_back(table: bytes, back: str) -> bytes | None:
    """`table` with every library path in the project's folder reached through `back` (a relative path from
    the copy's folder to the project's, with `/`); None if the table can't be read."""
    try:
        text = table.decode("utf-8")
        values = _uri_values(list(_tokens(text)))
    except (UnicodeDecodeError, _UnreadableError):
        return None
    pieces, done = [], 0
    for value in values:
        moved = value.value
        for name in PROJECT_FOLDER:
            moved = moved.replace(name, f"${{KIPRJMOD}}/{back}")
        if moved != value.value:
            pieces += [text[done : value.start], _quoted(moved)]
            done = value.end
    pieces.append(text[done:])
    return "".join(pieces).encode("utf-8")


def _quoted(value: str) -> str:
    """`value` in double quotes, as KiCad's reader takes it back."""
    escaped = value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\r", "\\r")
    return f'"{escaped}"'


def _tokens(text: str) -> Iterator[_Token]:
    index = 0
    while index < len(text):
        char = text[index]
        if char.isspace():
            index += 1
        elif char in "()":
            yield _Token(char, index, index + 1, char)
            index += 1
        elif char == '"':
            end, value = _quoted_text(text, index)
            yield _Token("quoted", index, end, value)
            index = end
        else:
            end = index
            while end < len(text) and not text[end].isspace() and text[end] not in '()"':
                end += 1
            yield _Token("bare", index, end, text[index:end])
            index = end


def _quoted_text(text: str, start: int) -> tuple[int, str]:
    """The quoted text starting at `start`: one past its closing quote, and its value unescaped."""
    value: list[str] = []
    index = start + 1
    while index < len(text):
        char = text[index]
        if char == '"':
            return index + 1, "".join(value)
        if char == "\\" and index + 1 < len(text):
            following = text[index + 1]
            value.append(_ESCAPED.get(following, "\\" + following))
            index += 2
        else:
            value.append(char)
            index += 1
    raise _UnreadableError("a quote is not closed")


def _uri_values(tokens: list[_Token]) -> list[_Token]:
    """The value token of every `(uri <value>)`, in a table that starts `(fp_lib_table` and closes."""
    if len(tokens) < 2 or tokens[0].kind != "(" or tokens[1].value != "fp_lib_table":
        raise _UnreadableError("not a footprint library table")
    depth = 0
    values = []
    for index, token in enumerate(tokens):
        if token.kind == "(":
            depth += 1
        elif token.kind == ")":
            depth -= 1
            if depth < 0 or (depth == 0 and index != len(tokens) - 1):
                raise _UnreadableError("the brackets don't match")
        elif token.kind == "bare" and token.value == "uri" and tokens[index - 1].kind == "(":
            following = tokens[index + 1 : index + 3]
            if len(following) != 2 or following[0].kind not in ("bare", "quoted") or following[1].kind != ")":
                raise _UnreadableError("a uri without one value")
            values.append(following[0])
    if depth != 0:
        raise _UnreadableError("the brackets don't match")
    return values
