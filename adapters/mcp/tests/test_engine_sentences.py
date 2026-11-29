"""The guard for new engine sentences that name the router (BACKLOG B696 (a), L1-T10).

The adapter says the engine's sentences in the public name with an exact-phrase map (`publicname.py`, tested
in test_public_name.py). The map only knows the sentences it was given: a new engine sentence with "Loom" in
it would reach a user unchanged. So this test reads every string literal of the engine's C++ (src/perfboard/
and apps/; no engine runs, nothing is built) and fails, naming the literal and its file, when one names the
router and is neither said by the map nor on the short list below of texts that may keep the name, each with
why.

It sees string literals only. A sentence that puts the router's name in at run time, from a constant or a
variable (`k_loomName`, or `"routed by " + entry.router.router` in kernel/Journal.cpp), is outside its reach;
test_public_name.py's guard reads the adapter's answers made from engine facts for that.

What to do when it fails: if a user or their AI can read the new text (an error, a refusal, a hint, a progress
line, a report's words), add its phrase to `publicname._ENGINE_PHRASES` and its sentence to
test_public_name.py's ENGINE_SENTENCES; if no user can, add it to ALLOWED here with the reason.
"""

from __future__ import annotations

import re
from pathlib import Path

from test_public_name import INTERNAL, phrase_pieces

from perfboard_mcp import publicname
from perfboard_mcp.engine import repo_root

ENGINE_CODE = (repo_root() / "src" / "perfboard", repo_root() / "apps")

# The engine's texts that may keep the router's internal name: (the whole literal, as a pattern; why).
ALLOWED: tuple[tuple[str, str], ...] = (
    ("loom", "the `router` value of a route job and of the journal: an identifier the adapter maps"),
    ("loom_fallback", "a route job's field and the journal's: a format replays and saved runs read"),
    ("loom_failed", "a field of the route trace (`--loom-trace`), a file for the authors"),
    (
        r"--loom-(?:cross-check|no-pour-joins|pass-prices|trace|via-prices)",
        "the engine program's own flags for check runs; the adapter never passes them",
    ),
    (r"usage: perfboard-engine .*", "the engine program's usage text, for someone who runs it by hand"),
    (r"can't write Loom's trace to |--loom-trace names ", "the --loom-trace flag's own refusals"),
    (r"perfboard: Loom's trace stopped: .*", "the trace's line on stderr, only with --loom-trace"),
    (r"LoomPlan: Loom never rips up tracks", "a contract's message: a bug, never a refusal"),
)

# A string literal (plain, or raw: R"x(...)x"), a character literal, or a comment: one pattern, so a quote
# inside a comment and a "//" inside a string are each read as what they are. A character literal starts only
# after a character that is not part of a word (with KiCad's prefixes u8, u, U, L), so a digit separator
# (1'000) is not read as one.
_TOKEN = re.compile(
    r'R"(?P<tag>[^(\s"\\]{0,16})\((?P<raw>.*?)\)(?P=tag)"'
    r'|"(?P<text>(?:[^"\\\n]|\\.)*)"'
    r"|(?<![A-Za-z0-9_])(?:u8|[uUL])?'(?:[^'\\\n]|\\.)*'"
    r"|//[^\n]*"
    r"|/\*.*?\*/",
    re.DOTALL,
)
_ESCAPES = {"n": "\n", "t": "\t"}


def _unescaped(text: str) -> str:
    return re.sub(r"\\(.)", lambda escape: _ESCAPES.get(escape.group(1), escape.group(1)), text)


def engine_literals(code: str) -> list[str]:
    """The string literals of a C++ file as the program holds them: escapes read, literals that stand side by
    side joined as the compiler joins them; comments and the file names of #include lines left out (other
    preprocessor lines, such as a #define's text, are read)."""
    found: list[str] = []
    end = -1
    for token in _TOKEN.finditer(code):
        if token.group("raw") is None and token.group("text") is None:
            continue  # a comment or a character literal
        line_start = code.rfind("\n", 0, token.start()) + 1
        if re.match(r"\s*#\s*include\b", code[line_start : token.start()]):
            continue  # an #include's file name
        text = token.group("raw") if token.group("raw") is not None else _unescaped(token.group("text"))
        if found and end >= 0 and code[end : token.start()].strip() == "":
            found[-1] += text
        else:
            found.append(text)
        end = token.end()
    return found


def _map_pieces() -> list[str]:
    """What of each phrase of the map the engine writes whole (phrase_pieces), longest first."""
    pieces = {piece for phrase, _ in publicname._ENGINE_PHRASES for piece in phrase_pieces(phrase)}
    return sorted(pieces, key=len, reverse=True)


def unsaid(literal: str, pieces: list[str]) -> bool:
    """Whether `literal` names the router once the map's phrases are taken out and is not on the allowed
    list."""
    if any(re.fullmatch(pattern, literal, re.DOTALL) for pattern, _ in ALLOWED):
        return False
    for piece in pieces:
        literal = literal.replace(piece, "")
    return INTERNAL.search(literal) is not None


def unsaid_literals(roots: tuple[Path, ...]) -> list[str]:
    pieces = _map_pieces()
    return [
        f"{path.relative_to(root.parent)}: {literal!r}"
        for root in roots
        for path in sorted(root.rglob("*"))
        if path.suffix in (".cpp", ".hpp")
        for literal in engine_literals(path.read_text(encoding="utf-8", errors="replace"))
        if unsaid(literal, pieces)
    ]


def test_every_engine_text_that_names_the_router_is_said_in_the_public_name_or_allowed() -> None:
    assert unsaid_literals(ENGINE_CODE) == []


def test_each_allowed_text_is_still_in_the_engine() -> None:
    """A text the engine no longer writes leaves the list, so the list stays short and true."""
    literals = [
        literal
        for root in ENGINE_CODE
        for path in root.rglob("*")
        if path.suffix in (".cpp", ".hpp")
        for literal in engine_literals(path.read_text(encoding="utf-8", errors="replace"))
    ]
    assert len(literals) > 1000, "the reader found far fewer literals than there are"
    for pattern, why in ALLOWED:
        assert why, pattern
        assert any(re.fullmatch(pattern, literal, re.DOTALL) for literal in literals), (
            f"no longer written: {pattern}"
        )


def test_the_guard_finds_a_new_sentence_and_only_that(tmp_path: Path) -> None:
    source = tmp_path / "engine" / "kernel" / "New.cpp"
    source.parent.mkdir(parents=True)
    source.write_text(
        '#include "perfboard/kernel/LoomPlan.hpp"\n'
        '// a comment may name Loom and quote "Loom\'s words"\n'
        '/* so may "Loom" here */\n'
        "char quote = '\"';\n"
        'Refuse("Loom gave up on " + net + " (try again)");\n'  # new: the guard must name it
        "Refuse(\"Loom can't hold the board's own copper: \" + why);\n"  # in the map
        'Hint("leave loom_fallback out, or use router \\"" + k_loomName + "\\"");\n'  # in the map, in pieces
        'const char* flag = "--loom-trace";\n'  # allowed
        'Note("net BLOOM_5V and LOOMIS");\n'  # not the router's name
        'Say("a Loom" " run joined");\n'  # two literals the compiler joins
    )
    assert unsaid_literals((tmp_path / "engine",)) == [
        "engine/kernel/New.cpp: 'Loom gave up on '",
        "engine/kernel/New.cpp: 'a Loom run joined'",
    ]


def test_the_guard_sees_past_digit_separators_and_into_defines(tmp_path: Path) -> None:
    """Two gaps the review planted: a digit separator read as a character literal swallowed the string after
    it, and every preprocessor line was skipped, a #define's text too."""
    source = tmp_path / "engine" / "Gaps.cpp"
    source.parent.mkdir()
    source.write_text(
        "int x = 1'000; f(\"Loom ten\"); int y = 2'000;\n"
        '#define MSG "Loom seven"\n'
        '#  include "perfboard/kernel/LoomPlan.hpp"\n'
        "auto c = u8'a'; auto d = L'\"'; g(\"Loom eight\");\n"
    )
    assert unsaid_literals((tmp_path / "engine",)) == [
        "engine/Gaps.cpp: 'Loom ten'",
        "engine/Gaps.cpp: 'Loom seven'",
        "engine/Gaps.cpp: 'Loom eight'",
    ]


def test_the_reader_reads_the_engines_literals_as_the_compiler_does() -> None:
    code = 'f("a \\"b\\" c" "d\\n", x); // "not code"\n g(R"x(raw "Loom")x"); h(\'"\');\n#include "y.hpp"\n'
    assert engine_literals(code) == ['a "b" cd\n', 'raw "Loom"']
