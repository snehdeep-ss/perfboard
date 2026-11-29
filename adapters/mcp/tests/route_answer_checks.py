"""What a route answer's open-connection groups must be, given the connections the route really left open
(L1-R1, BACKLOG B730). Used by the engine tests (tests/test_route_answer_engine.py), which know the real list
from the engine, and tested with no engine by tests/test_route_answer_checks.py.

The rule it enforces: a sentence of the answer that depends on what the router left is only checked against
what the router left. A group is printed for each kind of net that has an open connection, and for no other
kind; the counts of the groups add up to KiCad's count; each named connection is one of the open ones and
sits under its own net's kind; power and ground are named before any other kind; the line of the ones not
named is there when some are not named, with their number, and not otherwise."""

from __future__ import annotations

import re
from collections import Counter
from collections.abc import Sequence

from perfboard_mcp import answers
from perfboard_mcp.answers import NetKind, OpenConnection

# The groups' heads in the answer's order, as answers.left_lines writes them.
HEADS = {
    NetKind.POWER_OR_GROUND: "power and ground",
    NetKind.OTHER_POUR: "other nets with a copper pour",
    NetKind.SIGNAL: "signal",
}
_GROUP = re.compile(r"^(" + "|".join(re.escape(head) for head in HEADS.values()) + r") \((\d+)\): (.*)$")
_NAMED = re.compile(r"^- (.+?): (\S+) to (\S+) \(")
_FEWER = re.compile(r"; the first (\d+) named:$", re.MULTILINE)
_REST = re.compile(r"^(\d+) more not named here: ", re.MULTILINE)
EVERY_CONNECTION_JOINED = "every connection is joined"
Named = tuple[str, str, str, str]  # the group's head, then the connection's net and its two ends


def groups_in(answer: str) -> list[tuple[str, int, str]]:
    """The groups the answer prints, in its order: head, count, and the line's words after the count."""
    found = []
    for line in answer.splitlines():
        grouped = _GROUP.match(line)
        if grouped:
            found.append((grouped.group(1), int(grouped.group(2)), grouped.group(3)))
    return found


def named_in(answer: str) -> list[Named]:
    """The connections the answer names, in its order, each with the head of the group it sits under ("" if
    it sits under none)."""
    found: list[Named] = []
    current = ""
    for line in answer.splitlines():
        grouped = _GROUP.match(line)
        named = _NAMED.match(line)
        if grouped:
            current = grouped.group(1)
        elif named:
            found.append((current, named.group(1), named.group(2), named.group(3)))
    return found


def names_expected(answer: str, left: int) -> int:
    """How many connections the answer should name: at most MAX_OPEN_NAMED, fewer when the head says "the
    first N named" (the answer is kept under its size limit)."""
    fewer = _FEWER.search(answer)
    return int(fewer.group(1)) if fewer else min(left, answers.MAX_OPEN_NAMED)


def check_groups(answer: str, left: int, connections: Sequence[OpenConnection]) -> None:
    """Fails (AssertionError, with the answer in the message) if the answer does not match `connections`,
    KiCad's list of what is left open (`left` of them, each with its net's kind): which groups are printed
    and their counts and order, the words that go with each, that each named line is one of the connections
    and sits under its own kind, that power and ground are named before any other kind, and the line of the
    ones not named."""
    shown = f"\n--- the answer ---\n{answer}\n--- end ---"
    kinds = [connection.kind for connection in connections]
    assert len(kinds) == left, f"the list holds {len(kinds)} connections but KiCad's count is {left}{shown}"
    expected = [(HEADS[kind], sum(1 for k in kinds if k == kind)) for kind in HEADS]
    expected = [(head, count) for head, count in expected if count]
    groups = groups_in(answer)
    assert [(head, count) for head, count, _ in groups] == expected, (
        f"the answer's groups {[(head, count) for head, count, _ in groups]} are not those of the open "
        f"connections {expected}{shown}"
    )
    for head, _, words in groups:
        pour_words = "own pour" in words
        assert pour_words == (head != HEADS[NetKind.SIGNAL]), f"wrong words after '{head}': {words}{shown}"
    if left == 0:
        assert EVERY_CONNECTION_JOINED in answer, f"nothing left, but the answer does not say it{shown}"
        assert not named_in(answer), f"nothing left, but the answer names connections{shown}"
        assert not _REST.search(answer), f"nothing left, but the answer has a line of more{shown}"
        return
    assert EVERY_CONNECTION_JOINED not in answer, f"{left} left, but the answer says all are joined{shown}"
    named = named_in(answer)
    assert all(head for head, *_ in named), f"a connection is named before any group{shown}"
    assert len(named) == names_expected(answer, left), (
        f"{len(named)} named, expected {names_expected(answer, left)}{shown}"
    )
    # Each named line is one of the open connections (each once), and sits under its own net's kind.
    listed: dict[tuple[str, str, str], list[NetKind]] = {}
    for connection in connections:
        listed.setdefault((connection.net, connection.a, connection.b), []).append(connection.kind)
    extra = Counter(line[1:] for line in named) - Counter(
        key for key, kinds_of in listed.items() for _ in kinds_of
    )
    assert not extra, f"named but not open, or named twice: {dict(extra)}{shown}"
    for head, net, a, b in named:
        assert any(HEADS[kind] == head for kind in listed[(net, a, b)]), (
            f"'{net}: {a} to {b}' is named under '{head}', which is not its net's kind{shown}"
        )
    # A group may be named in part only when no later group is named at all (power and ground first).
    under = Counter(head for head, *_ in named)
    partly = False
    for head, count, _ in groups:
        if partly:
            assert under[head] == 0, f"'{head}' is named while an earlier group is not named whole{shown}"
        assert under[head] <= count, f"'{head}' names {under[head]} of {count}{shown}"
        partly = partly or under[head] < count
    # The line of the ones not named: there when some are not named, with their number, and not otherwise.
    rest = _REST.search(answer)
    if left > len(named):
        assert rest is not None, f"{left - len(named)} not named, but no line says so{shown}"
        assert int(rest.group(1)) == left - len(named), (
            f"the answer says {rest.group(1)} more, but {left - len(named)} are not named{shown}"
        )
        assert answers.REST_POINTER in answer, f"no line says where the rest are{shown}"
    else:
        assert rest is None, f"all are named, but a line says more are not{shown}"
