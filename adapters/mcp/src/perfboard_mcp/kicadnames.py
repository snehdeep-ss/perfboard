"""Names as people read them (B837).

KiCad keeps some characters of a name escaped in its files and in what the engine reads from it: a net named
"Net-(U4-RXD2/RMIISEL)" is kept as "Net-(U4-RXD2{slash}RMIISEL)" (a bare "/" would read as a sheet path).
KiCad's own screens and kicad-cli show the name unescaped (`UnescapeString`, KiCad's common/string_utils.cpp).
So does every answer here: the server passes each tool's answer and error through `readable_answer`, the one
place, so no answer (a view, a route's list of what is left, a DRC finding, the physics words, a refusal's
hint) shows the escaped form. The engine takes a net name back in either form (its BoardNetName, B837).

B848: two nets can read the same once unescaped (/A{slash}B and /A/B). The engine names such nets at
open (OpenFacts.read_alike_nets), and every answer keeps them in KiCad's form, the readable one in brackets
after it in words, so no answer shows two nets alike, and the name an AI sends back is exact. The engine
refuses the readable form of a name two nets share (AMBIGUOUS_NET), and takes KiCad's form of either.

The same rule as the engine's `core::UnescapeKicadText`, in Python: both follow KiCad's function at our pin.
"""

from __future__ import annotations

import functools
import re
from dataclasses import dataclass
from typing import cast

# KiCad's tokens and the character each stands for.
_TOKENS: dict[str, str] = {
    "dblquote": '"',
    "quote": "'",
    "lt": "<",
    "gt": ">",
    "backslash": "\\",
    "slash": "/",
    "bar": "|",
    "comma": ",",
    "colon": ":",
    "space": " ",
    "dollar": "$",
    "tab": "\t",
    "return": "\n",
    "brace": "{",
}
# The same inside a JSON string (a view's JSON): the four characters JSON can't hold bare, as JSON
# writes them.
_JSON_TOKENS: dict[str, str] = {
    **_TOKENS,
    "dblquote": '\\"',
    "backslash": "\\\\",
    "tab": "\\t",
    "return": "\\n",
}
# A "{" right after one of these opens KiCad's own markup ("${VAR}", "~{overbar}"): it stays.
_MARKUP = frozenset("$~^_")
# A double-quoted run on one line, with JSON's backslash escapes inside: a JSON string.
_QUOTED = re.compile(r'"(?:[^"\\\n]|\\.)*"')


@dataclass(slots=True)
class _Level:
    """One "{...}" being unescaped, or the whole text: how far the walk has come in it, where it ends in the
    text, the last character it met (a "{" right after markup stays), and whether a "}" closes it."""

    at: int
    end: int
    previous: str = ""
    is_closed: bool = False


def _closing_braces(text: str) -> list[int]:
    """For each "{" of `text`, where its matching "}" is (braces inside it nest, as KiCad reads them); the
    text's length for a "{" never closed and for every other character."""
    closing = [len(text)] * len(text)
    opened: list[int] = []
    for i, character in enumerate(text):
        if character == "{":
            opened.append(i)
        elif character == "}" and opened:
            closing[opened.pop()] = i
    return closing


def unescape(text: str, tokens: dict[str, str] = _TOKENS) -> str:
    """`text` as KiCad's UnescapeString gives it: each token ("{slash}", ...) becomes its character; any other
    "{...}" stays, its inside unescaped; KiCad's markup ("${VAR}") and a "{" never closed stay. KiCad's
    function calls itself once per brace level; this one walks the levels with a stack of its own (B848), so
    no nesting can raise RecursionError, and the time grows with the text's length only."""
    if len(text) <= 2:  # the shortest token, "{x}", has three characters
        return text
    closing = _closing_braces(text)
    out: list[str] = []
    levels = [_Level(0, len(text))]
    while levels:
        level = levels[-1]
        if level.at >= level.end:
            if level.is_closed:
                out.append("}")
            levels.pop()
            continue
        current = text[level.at]
        if current != "{":
            out.append(current)
            level.at += 1
            level.previous = current
            continue
        start, close, previous = level.at + 1, closing[level.at], level.previous
        is_closed = close < len(text)
        level.at, level.previous = (close + 1 if is_closed else level.end), "}"
        if is_closed and text[start:close] in tokens and previous not in _MARKUP:
            out.append(tokens[text[start:close]])
            continue
        out.append("{")  # an unknown token or a "{" never closed stays, its inside unescaped
        levels.append(_Level(start, close if is_closed else level.end, is_closed=is_closed))
    return "".join(out)


# The characters that, right before or after a kept name, show it is part of a longer name
# ("Net-(A{slash}B)"): letters, digits and the punctuation KiCad's net names hold. Left out on purpose, as our
# answers write them around a name: a space, a quote, a comma, a colon ("net X: 3 pads") and square brackets
# ("[pad of U5 [X]]").
_NAME_EDGE = r"\w{}/.+\-()~$^#@!%&*=<>|?;"


@functools.cache
def _kicad_form_pattern(kicad_form: frozenset[str]) -> re.Pattern[str] | None:
    """A pattern that finds the names of `kicad_form` that read otherwise once unescaped, each as a whole name
    (no character that can continue a net name right before or after it: `_NAME_EDGE`), the longest first;
    None when no such name is there."""
    changing = sorted(
        (name for name in kicad_form if unescape(name) != name), key=lambda name: (-len(name), name)
    )
    if not changing:
        return None
    names = "|".join(re.escape(name) for name in changing)
    return re.compile(rf"(?<![{_NAME_EDGE}])(?:{names})(?![{_NAME_EDGE}])")


def _unescape_but(text: str, kept: re.Pattern[str] | None, tokens: dict[str, str], in_words: bool) -> str:
    """`text` unescaped, but the names `kept` finds left in KiCad's form; `in_words` (not inside a view's
    JSON) with the form KiCad shows in brackets after each."""
    if kept is None:
        return unescape(text, tokens)
    out: list[str] = []
    done = 0
    for name in kept.finditer(text):
        out.append(unescape(text[done : name.start()], tokens))
        out.append(f"{name.group()} (KiCad shows {unescape(name.group())})" if in_words else name.group())
        done = name.end()
    out.append(unescape(text[done:], tokens))
    return "".join(out)


def _readable(answer: str, kept: re.Pattern[str] | None, brackets: bool) -> str:
    """`readable`'s work, with or without the brackets after a kept name."""
    out: list[str] = []
    done = 0
    for quoted in _QUOTED.finditer(answer):
        out.append(_unescape_but(answer[done : quoted.start()], kept, _TOKENS, in_words=brackets))
        out.append(_unescape_but(quoted.group(), kept, _JSON_TOKENS, in_words=False))
        done = quoted.end()
    out.append(_unescape_but(answer[done:], kept, _TOKENS, in_words=brackets))
    return "".join(out)


def readable(answer: str, kicad_form: frozenset[str] = frozenset(), max_bytes: int | None = None) -> str:
    """An answer with every escaped name as people read it. Inside a double-quoted run (a JSON string of a
    view) a quote, a backslash, a tab or a line end is written as JSON writes it, so the view stays JSON.

    B848: a net in `kicad_form` (its name reads like another net's once unescaped: /A{slash}B and /A/B) stays
    in KiCad's form, the one that tells the two apart and the one to send back; in words, not inside a view's
    JSON, the form KiCad shows follows in brackets ("/A{slash}B (KiCad shows /A/B)"). A fault in the naming
    never breaks an answer: the answer then goes out as the engine gave it.

    The brackets make an answer longer. With `max_bytes` (the tools' answer limit: they cut an answer to it
    before it comes here) an answer the brackets take over the limit is made again without them, KiCad's
    form only, which is never longer than the answer given; it is never cut here, as that could cut a view's
    JSON."""
    if "{" not in answer:
        return answer
    try:
        kept = _kicad_form_pattern(kicad_form)
        shown = _readable(answer, kept, brackets=True)
        if max_bytes is not None and kept is not None and len(shown.encode()) > max_bytes:
            shown = _readable(answer, kept, brackets=False)
    except Exception:  # B848: any fault at all; the text as given is still a true answer
        return answer
    return shown


def readable_answer[T](
    answer: T, kicad_form: frozenset[str] = frozenset(), max_bytes: int | None = None
) -> T:
    """A tool's answer with its text readable (`readable`): a text, or each text of a tuple (a picture and its
    summary)."""
    if isinstance(answer, str):
        return cast(T, readable(answer, kicad_form, max_bytes))
    if isinstance(answer, tuple):
        return cast(
            T,
            tuple(
                readable(part, kicad_form, max_bytes) if isinstance(part, str) else part for part in answer
            ),
        )
    return answer
