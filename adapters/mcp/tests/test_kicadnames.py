"""B837: names as people read them (kicadnames), the one place every answer passes; B848: nets that read
alike, deep nesting, a naming fault; no engine."""

from __future__ import annotations

import asyncio
import json
import random
import re
from pathlib import Path
from typing import cast

import pytest
from mcp.server.mcpserver.exceptions import ToolError

from perfboard_mcp import answers, kicadnames, server
from perfboard_mcp.engine import EngineError
from perfboard_mcp.tools import Workbench


def test_a_net_name_reads_as_kicad_shows_it() -> None:
    assert kicadnames.unescape("Net-(U4-RXD2{slash}RMIISEL)") == "Net-(U4-RXD2/RMIISEL)"
    assert kicadnames.unescape("/sheet/SDA") == "/sheet/SDA"  # a sheet path's "/" is a real one
    assert kicadnames.unescape("GND") == "GND"


def test_kicads_own_round_trip_cases_and_every_rule() -> None:
    """KiCad's qa/tests/common/test_string_utils.cpp (StringEscape), and the same cases as the engine's
    KicadTextTest.cpp."""
    assert kicadnames.unescape("") == ""
    assert kicadnames.unescape("a{slash},b") == "a/,b"
    assert kicadnames.unescape("a{b}c") == "a{b}c"
    assert kicadnames.unescape("a{bc") == "a{bc"
    assert kicadnames.unescape("abc}") == "abc}"
    assert kicadnames.unescape("{dblquote}{quote}{lt}{gt}{backslash}{slash}{bar}") == "\"'<>\\/|"
    assert kicadnames.unescape("{comma}{colon}{space}{dollar}{tab}{return}{brace}") == ",: $\t\n{"
    assert kicadnames.unescape("${VAR}") == "${VAR}"
    assert kicadnames.unescape("~{RESET}") == "~{RESET}"
    assert kicadnames.unescape("x^{slash}") == "x^{slash}"
    assert kicadnames.unescape("a{unknown}b") == "a{unknown}b"
    assert kicadnames.unescape("{a{slash}b}") == "{a/b}"
    assert kicadnames.unescape("x{slash") == "x{slash"
    assert kicadnames.unescape("Ω{slash}µA") == "Ω/µA"


def test_every_kind_of_answer_reads_unescaped_and_a_view_stays_json() -> None:
    """A route's "left" line, a DRC line, a view (summary, then JSON) and a refusal's hint: no escaped name is
    left, and a view's JSON still reads, even with a name holding a quote."""
    left = "left: Net-(U4-RXD2{slash}RMIISEL) 2, GND 1"
    assert kicadnames.readable(left) == "left: Net-(U4-RXD2/RMIISEL) 2, GND 1"
    drc = "* clearance at (1, 2) mm on F.Cu (top copper) [pad of U4 [Net-(U4-RXD2{slash}RMIISEL)]]: x"
    assert "{slash}" not in kicadnames.readable(drc)
    view = (
        'net Net-(U4-RXD2{slash}RMIISEL): 3 pads\n{"net":"Net-(U4-RXD2{slash}RMIISEL)","odd":"a{dblquote}b"}'
    )
    summary, body = kicadnames.readable(view).split("\n", 1)
    assert summary == "net Net-(U4-RXD2/RMIISEL): 3 pads"
    assert json.loads(body) == {"net": "Net-(U4-RXD2/RMIISEL)", "odd": 'a"b'}
    hint = "no net named 'X'; closest: Net-(U9-P{slash}A3), GND"
    assert kicadnames.readable(hint) == "no net named 'X'; closest: Net-(U9-P/A3), GND"
    assert kicadnames.readable("no braces here") == "no braces here"


def test_a_pictures_summary_reads_unescaped_and_its_image_is_untouched() -> None:
    image = b"\x89PNG{slash}"
    assert kicadnames.readable_answer((image, "highlighted: A{slash}B (yellow)")) == (
        image,
        "highlighted: A/B (yellow)",
    )
    assert kicadnames.readable_answer(7) == 7


def test_deep_nesting_needs_no_call_per_level() -> None:
    """B848: 1,200 nested braces broke the tool call (RecursionError); the walk now keeps its own stack."""
    opened = "{" * 100_000
    assert kicadnames.unescape(opened + "x") == opened + "x"  # never closed
    left, right = "{" * 1_200, "}" * 1_200
    assert kicadnames.unescape(left + "{slash}" + right) == left + "/" + right
    assert kicadnames.unescape("{{slash}}") == "{/}"
    assert kicadnames.unescape("{a{b{slash}c}d}{colon}") == "{a{b/c}d}:"
    assert kicadnames.readable(left + "{slash}" + right) == left + "/" + right


def test_a_naming_fault_never_breaks_an_answer(monkeypatch: pytest.MonkeyPatch) -> None:
    """B848: whatever goes wrong while naming, the answer goes out as the engine gave it."""

    def broken(text: str, tokens: dict[str, str] = kicadnames._TOKENS) -> str:
        raise RecursionError(text)

    monkeypatch.setattr(kicadnames, "unescape", broken)
    assert kicadnames.readable("left: A{slash}B 2") == "left: A{slash}B 2"
    assert kicadnames.readable_answer(("png", "A{slash}B")) == ("png", "A{slash}B")


def test_nets_that_read_alike_stay_in_kicads_form() -> None:
    """B848: /A{slash}B and /A/B both read /A/B: the escaped one keeps KiCad's form (the readable one in
    brackets in words, not in a view's JSON), so no answer shows two nets alike; other names read as before,
    also a longer name that starts with a kept one."""
    alike = frozenset({"/A{slash}B", "/A/B"})
    left = "left: /A{slash}B 2, /A/B 1, /A{slash}BC 1, Net-(U4-RXD2{slash}RMIISEL) 1"
    assert kicadnames.readable(left, alike) == (
        "left: /A{slash}B (KiCad shows /A/B) 2, /A/B 1, /A/BC 1, Net-(U4-RXD2/RMIISEL) 1"
    )
    view = 'net /A{slash}B: 3 pads\n{"net":"/A{slash}B","other":"/A{slash}BC"}'
    summary, body = kicadnames.readable(view, alike).split("\n", 1)
    assert summary == "net /A{slash}B (KiCad shows /A/B): 3 pads"
    assert json.loads(body) == {"net": "/A{slash}B", "other": "/A/BC"}
    assert kicadnames.readable(left) == "left: /A/B 2, /A/B 1, /A/BC 1, Net-(U4-RXD2/RMIISEL) 1"


def test_a_refusal_for_two_nets_that_read_alike_names_each_once() -> None:
    """B848: the engine's AMBIGUOUS_NET and UNKNOWN_NET texts, as the adapter shows them: each net once, told
    apart."""
    alike = frozenset({"x{slash}{colon}", "x/{colon}"})
    refused = "two nets read the same, 'x/:': x{slash}{colon}, x/{colon} (as KiCad keeps them)"
    assert kicadnames.readable(refused, alike) == (
        "two nets read the same, 'x/:': x{slash}{colon} (KiCad shows x/:), x/{colon} (KiCad shows x/:) "
        "(as KiCad keeps them)"
    )
    hint = (
        "a net is named as KiCad shows it or as the board file keeps it; the closest: x{slash}{colon}, "
        "x/{colon}"
    )
    shown = kicadnames.readable(hint, alike)
    assert shown.endswith("the closest: x{slash}{colon} (KiCad shows x/:), x/{colon} (KiCad shows x/:)")


def test_the_server_keeps_the_open_boards_alike_names(tmp_path: Path) -> None:
    """B848: _guarded reads the names from the workbench after the call (open_board sets them), for an answer
    and for a refusal; with no board open, nothing is kept."""

    class Bench:
        read_alike_nets = frozenset({"/A{slash}B", "/A/B"})

    async def answer() -> str:
        return "net /A{slash}B"

    async def refusal() -> str:
        raise EngineError("UNKNOWN_NET", "no net named 'Q'; the closest: /A{slash}B")

    bench = cast(Workbench, Bench())
    assert asyncio.run(server._guarded(bench, answer)) == "net /A{slash}B (KiCad shows /A/B)"
    with pytest.raises(ToolError, match=re.escape("/A{slash}B (KiCad shows /A/B)")):
        asyncio.run(server._guarded(bench, refusal))
    assert asyncio.run(server._guarded(None, answer)) == "net /A/B"

    async def long_answer() -> str:
        return answers.fit("left: " + ", ".join(["/A{slash}B 1"] * 400))

    assert len(asyncio.run(server._guarded(bench, long_answer)).encode()) <= answers.MAX_ANSWER_BYTES
    assert Workbench(tmp_path, Path("no-engine"), "fake").read_alike_nets == frozenset()


# B848: the reviewer's hand-made cases, and the same in the engine's KicadTextTest.cpp.
_HAND_MADE = (
    "{a{b}c}",
    "{slash",
    "a}b",
    "{a{slash}b}",
    "~{slash}",
    "^{slash}",
    "_{slash}",
    "${slash}",
    "{}",
    "{{slash}}",
    "x{brace}slash}",
    "}{slash}{",
    "Ω{slash}µA",
)


def _kicads_rule(text: str, depth: int = 0) -> str:
    """KiCad's UnescapeString at our pin (common/string_utils.cpp), line by line: one call per brace level, so
    only for the short texts of the test below."""
    assert depth < 50, "the test's texts are short"
    if len(text) <= 2:
        return text
    out: list[str] = []
    previous = current = ""
    i = 0
    while i < len(text):
        previous, current = current, text[i]
        if current != "{":
            out.append(current)
            i += 1
            continue
        token: list[str] = []
        level = 1
        is_closed = False
        i += 1
        while i < len(text):
            current = text[i]
            level += 1 if current == "{" else -1 if current == "}" else 0
            if level <= 0:
                is_closed = True
                break
            token.append(current)
            i += 1
        inside = "".join(token)
        if not is_closed:
            out.append("{" + _kicads_rule(inside, depth + 1))
        elif previous in "$~^_" and previous:
            out.append("{" + _kicads_rule(inside, depth + 1) + "}")
        elif inside in kicadnames._TOKENS:
            out.append(kicadnames._TOKENS[inside])
        else:
            out.append("{" + _kicads_rule(inside, depth + 1) + "}")
        i += 1
    return "".join(out)


def test_the_walk_gives_kicads_own_results() -> None:
    """B848: the walk with its own stack against a line-by-line copy of KiCad's rule, on the hand-made cases
    and on 5,000 seeded random texts of braces, tokens and markup."""
    pieces = ["{", "}", "a", "/", "$", "~", "^", "_", " ", "{slash}", "{brace}", "{colon}", "slash", "Ω"]
    texts = list(_HAND_MADE)
    picker = random.Random(848)
    texts += ["".join(picker.choice(pieces) for _ in range(picker.randrange(14))) for _ in range(5_000)]
    for text in texts:
        assert kicadnames.unescape(text) == _kicads_rule(text), text


def test_a_name_inside_another_name_is_not_kept() -> None:
    """B848: a kept name that is only part of another net's name ("Net-(A{slash}B)") reads as before; the
    kept name on its own, and between our answers' marks, stays in KiCad's form."""
    alike = frozenset({"A{slash}B", "A/B"})
    assert kicadnames.readable("Net-(A{slash}B) 2", alike) == "Net-(A/B) 2"
    assert kicadnames.readable("~A{slash}B, $A{slash}B", alike) == "~A/B, $A/B"
    assert kicadnames.readable("[track [A{slash}B]], net A{slash}B: 2", alike) == (
        "[track [A{slash}B (KiCad shows A/B)]], net A{slash}B (KiCad shows A/B): 2"
    )


def test_the_brackets_never_take_an_answer_past_its_limit() -> None:
    """B848: an answer near 4 KB full of kept names would be twice as long with the brackets, so it goes out
    in KiCad's form only, within the limit; a view's JSON stays JSON (its names have no brackets anyway); a
    short answer keeps the brackets."""
    alike = frozenset({"/A{slash}B", "/A/B"})
    words = answers.fit("left: " + ", ".join(["/A{slash}B 1"] * 400))
    assert len(words.encode()) <= answers.MAX_ANSWER_BYTES
    shown = kicadnames.readable(words, alike, answers.MAX_ANSWER_BYTES)
    assert len(shown.encode()) <= answers.MAX_ANSWER_BYTES
    assert "KiCad shows" not in shown
    assert "/A/B" not in shown
    assert len(kicadnames.readable(words, alike).encode()) > answers.MAX_ANSWER_BYTES  # without the limit
    view = "net /A{slash}B\n" + json.dumps({"nets": ["/A{slash}B"] * 280})  # 3,945 bytes
    shown = kicadnames.readable(view, alike, answers.MAX_ANSWER_BYTES)
    assert len(shown.encode()) <= answers.MAX_ANSWER_BYTES
    summary, body = shown.split("\n", 1)
    assert summary == "net /A{slash}B (KiCad shows /A/B)"
    assert json.loads(body)["nets"] == ["/A{slash}B"] * 280
