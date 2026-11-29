"""The checks the engine tests use on a route answer's groups (tests/route_answer_checks.py), with no engine:
each passes the answer the adapter really writes for the connections it is given, and each fails when the
answer is wrong in the way it is meant to catch (B730: a sentence that only a certain router result makes
true must be checked against that result)."""

from __future__ import annotations

import pytest
from route_answer_checks import check_groups, groups_in, named_in

from perfboard_mcp import answers
from perfboard_mcp.answers import NetKind, OpenConnection

POWER, POUR, SIGNAL = NetKind.POWER_OR_GROUND, NetKind.OTHER_POUR, NetKind.SIGNAL


def opened(kinds: list[NetKind]) -> list[OpenConnection]:
    """One connection per kind, N<k> on U1.<k> to C<k>.1, in the order given (the longest first)."""
    return [OpenConnection(f"N{k}", f"U1.{k}", f"C{k}.1", 2.5, kind) for k, kind in enumerate(kinds)]


def answer_for(kinds: list[NetKind], named: int = answers.MAX_OPEN_NAMED) -> str:
    return "\n".join(answers.left_lines(len(kinds), opened(kinds), named))


def check(answer: str, kinds: list[NetKind]) -> None:
    check_groups(answer, len(kinds), opened(kinds))


def named_line(k: int) -> str:
    return f"- N{k}: U1.{k} to C{k}.1 (2.5 mm)"


MIXES = {
    "nothing left": [],
    "only signal": [SIGNAL] * 3,
    "only power": [POWER] * 3,
    "all three kinds, signal first in the list": [SIGNAL, POUR, POWER, SIGNAL, POWER],
    "30 left, 3 of them power": [SIGNAL] * 17 + [POUR] * 10 + [POWER] * 3,
    "exactly 20 left": [SIGNAL] * 19 + [POWER],
}


@pytest.mark.parametrize("kinds", MIXES.values(), ids=MIXES.keys())
def test_the_answer_the_adapter_writes_passes(kinds: list[NetKind]) -> None:
    check(answer_for(kinds), kinds)


def test_an_answer_with_fewer_names_for_its_size_passes_when_its_head_says_so() -> None:
    """route_summary names fewer when the answer would pass 4 KB; the head says "the first N named"."""
    kinds = [SIGNAL] * 25 + [POWER] * 2
    answer = answer_for(kinds, named=15)
    assert "; the first 15 named:" in answer
    check(answer, kinds)


def test_the_groups_are_read_in_the_answers_order() -> None:
    groups = groups_in(answer_for([SIGNAL, POUR, POWER, SIGNAL, POWER]))
    assert [(head, count) for head, count, _ in groups] == [
        ("power and ground", 2),
        ("other nets with a copper pour", 1),
        ("signal", 2),
    ]


def test_a_power_group_with_no_power_left_fails() -> None:
    """The way B730's test broke: it asked for a power group of a board that had none left."""
    with pytest.raises(AssertionError, match="are not those of the open connections"):
        check_groups(answer_for([POWER, SIGNAL]), 1, opened([SIGNAL]))


def test_a_missing_group_fails() -> None:
    with pytest.raises(AssertionError, match="are not those of the open connections"):
        check_groups(answer_for([SIGNAL]), 2, opened([SIGNAL, POWER]))


def test_a_group_with_a_wrong_count_fails() -> None:
    with pytest.raises(AssertionError, match="are not those of the open connections"):
        check_groups(answer_for([POWER, POWER]), 2, opened([POWER, SIGNAL]))


def test_groups_in_the_wrong_order_fail() -> None:
    kinds = [SIGNAL, POWER]
    lines = answer_for(kinds).splitlines()
    first = next(i for i, line in enumerate(lines) if line.startswith("power and ground ("))
    # Move the power group (its head and its one named line) to the end.
    swapped = lines[:first] + lines[first + 2 :] + lines[first : first + 2]
    with pytest.raises(AssertionError, match="are not those of the open connections"):
        check("\n".join(swapped), kinds)


def test_a_name_under_the_wrong_group_fails() -> None:
    """A power connection named under signal and a signal under power: the counts and groups are right, only
    the names are swapped (power named after signal)."""
    kinds = [POWER, SIGNAL]  # N0 is power, N1 is signal
    answer = answer_for(kinds)
    check(answer, kinds)
    swapped = (
        answer.replace(named_line(0), "TMP")
        .replace(named_line(1), named_line(0))
        .replace("TMP", named_line(1))
    )
    assert [head for head, *_ in named_in(swapped)] == ["power and ground", "signal"]
    with pytest.raises(AssertionError, match="which is not its net's kind"):
        check(swapped, kinds)


def test_a_signal_named_before_power_is_all_named_fails() -> None:
    """25 power connections and one signal: the 20 names all go to power. A signal's name in place of one of
    them is the wrong order of naming."""
    kinds = [POWER] * 25 + [SIGNAL]
    lines = answer_for(kinds).splitlines()
    check("\n".join(lines), kinds)
    signal_head = next(i for i, line in enumerate(lines) if line.startswith("signal ("))
    last_power = lines.index(named_line(19))
    wrong = lines[:last_power] + lines[last_power + 1 : signal_head + 1]
    wrong += [named_line(25), *lines[signal_head + 1 :]]
    with pytest.raises(AssertionError, match="is named while an earlier group is not named whole"):
        check("\n".join(wrong), kinds)


def test_a_name_that_is_not_open_fails() -> None:
    kinds = [SIGNAL, SIGNAL]
    wrong = answer_for(kinds).replace(named_line(1), "- N9: U1.9 to C9.1 (2.5 mm)")
    with pytest.raises(AssertionError, match="named but not open"):
        check(wrong, kinds)


def test_a_name_twice_fails() -> None:
    kinds = [SIGNAL, SIGNAL]
    wrong = answer_for(kinds).replace(named_line(1), named_line(0))
    assert len(named_in(wrong)) == 2
    with pytest.raises(AssertionError, match="named but not open, or named twice"):
        check(wrong, kinds)


def test_a_wrong_number_of_names_fails() -> None:
    kinds = [SIGNAL] * 3
    lines = answer_for(kinds).splitlines()
    with pytest.raises(AssertionError, match="2 named, expected 3"):
        check("\n".join(line for line in lines if line != named_line(2)), kinds)
    with pytest.raises(AssertionError, match="named, expected"):
        check(answer_for([SIGNAL] * 25, named=15).replace("; the first 15 named", ""), [SIGNAL] * 25)


def test_a_head_that_says_fewer_names_than_there_are_fails() -> None:
    kinds = [SIGNAL] * 25
    wrong = answer_for(kinds).replace("then the longest:", "then the longest; the first 15 named:")
    with pytest.raises(AssertionError, match="20 named, expected 15"):
        check(wrong, kinds)


def test_the_line_of_the_ones_not_named_is_checked() -> None:
    kinds = [SIGNAL] * 25
    answer = answer_for(kinds)
    check(answer, kinds)
    assert "5 more not named here: N20 1, N21 1, N22 1, N23 1, N24 1" in answer
    without = "\n".join(
        line
        for line in answer.splitlines()
        if not line.startswith("5 more not named here") and line != answers.REST_POINTER
    )
    with pytest.raises(AssertionError, match="5 not named, but no line says so"):
        check(without, kinds)
    with pytest.raises(AssertionError, match="the answer says 3 more, but 5 are not named"):
        check(answer.replace("5 more not named here", "3 more not named here"), kinds)
    with pytest.raises(AssertionError, match="no line says where the rest are"):
        check(answer.replace(answers.REST_POINTER, "see elsewhere"), kinds)


def test_a_line_of_more_when_all_are_named_fails() -> None:
    kinds = [SIGNAL] * 3
    wrong = answer_for(kinds) + "\n2 more not named here: N1 1"
    with pytest.raises(AssertionError, match="all are named, but a line says more are not"):
        check(wrong, kinds)


def test_pour_words_on_the_signal_group_fail() -> None:
    kinds = [SIGNAL]
    wrong = answer_for(kinds).replace("draw these by hand in KiCad", "add a via to its own pour")
    with pytest.raises(AssertionError, match="wrong words after 'signal'"):
        check(wrong, kinds)


def test_nothing_left_with_a_group_fails_and_all_joined_with_a_left_fails() -> None:
    with pytest.raises(AssertionError, match="are not those of the open connections"):
        check_groups(answer_for([POWER]), 0, [])
    with pytest.raises(AssertionError, match="says all are joined"):
        check(answer_for([SIGNAL]) + "\nevery connection is joined", [SIGNAL])


def test_a_list_that_is_not_the_count_fails() -> None:
    with pytest.raises(AssertionError, match="but KiCad's count is"):
        check_groups(answer_for([SIGNAL]), 2, opened([SIGNAL]))
