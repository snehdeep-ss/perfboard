"""The footprint library table pointed back for a saved copy (L1-T2, B446): only `(uri ...)` values change,
each written back in quotes as KiCad's reader takes it; a table the reader can't follow gives None."""

from __future__ import annotations

from perfboard_mcp.libtable import point_back

BACK = "../../mixer"


def table(*rows: str) -> bytes:
    return ("(fp_lib_table\n  (version 7)\n" + "".join(f"  {row}\n" for row in rows) + ")\n").encode()


def uri_of(text: bytes, name: str) -> str:
    """The text of the row named `name`, as written."""
    line = next(line for line in text.decode().splitlines() if f'(name "{name}")' in line)
    return line[line.index("(uri ") :]


def kicad_value(written: str) -> str:
    """A quoted value as KiCad's reader takes it (library_table_parser.cpp: `\\\\` and `\\"` escapes)."""
    inner = written[1:-1]
    out, index = [], 0
    while index < len(inner):
        if inner[index] == "\\" and index + 1 < len(inner):
            out.append(
                {"\\": "\\", '"': '"', "n": "\n", "r": "\r"}.get(inner[index + 1], inner[index : index + 2])
            )
            index += 2
        else:
            out.append(inner[index])
            index += 1
    return "".join(out)


def test_both_spellings_quoted_and_bare_are_pointed_back() -> None:
    text = point_back(
        table(
            '(lib (name "q")(type "KiCad")(uri "${KIPRJMOD}/q.pretty")(options "")(descr ""))',
            '(lib (name "old")(type "KiCad")(uri "$(KIPRJMOD)/old.pretty")(options "")(descr ""))',
            '(lib (name "bare")(type KiCad)(uri ${KIPRJMOD}/bare.pretty)(options "")(descr ""))',
        ),
        BACK,
    )
    assert text is not None
    assert uri_of(text, "q").startswith('(uri "${KIPRJMOD}/../../mixer/q.pretty")')
    assert uri_of(text, "old").startswith('(uri "${KIPRJMOD}/../../mixer/old.pretty")')
    assert uri_of(text, "bare").startswith('(uri "${KIPRJMOD}/../../mixer/bare.pretty")')  # now quoted


def test_a_folder_with_a_space_or_a_quote_stays_one_value() -> None:
    rows = ('(lib (name "q")(type "KiCad")(uri "${KIPRJMOD}/q.pretty")(options "")(descr ""))',)
    spaced = point_back(table(*rows), "../../My Board")
    assert spaced is not None and '(uri "${KIPRJMOD}/../../My Board/q.pretty")' in spaced.decode()
    quoted = point_back(table(*rows), '../../say "hi"')
    assert quoted is not None
    written = uri_of(quoted, "q").removeprefix("(uri ").split(")(options")[0]
    assert written == r'"${KIPRJMOD}/../../say \"hi\"/q.pretty"'
    assert kicad_value(written) == '${KIPRJMOD}/../../say "hi"/q.pretty'


def test_only_uri_values_change() -> None:
    rows = (
        '(lib (name "${KIPRJMOD}")(type "KiCad")(uri "/abs/lib.pretty")(options "${KIPRJMOD}")'
        '(descr "kept in ${KIPRJMOD}"))',
        '(lib (name "kicad")(type "KiCad")(uri "${KICAD9_FOOTPRINT_DIR}/R.pretty")(options "")(descr ""))',
    )
    original = table(*rows)
    assert point_back(original, BACK) == original  # absolute and KiCad's own paths, names, options, notes


def test_an_escaped_value_is_read_as_kicad_reads_it() -> None:
    row = r'(lib (name "e")(type "KiCad")(uri "${KIPRJMOD}/a\\b \"c\".pretty")(options "")(descr ""))'
    text = point_back(table(row), BACK)
    assert text is not None
    written = uri_of(text, "e").removeprefix("(uri ").split(")(options")[0]
    assert kicad_value(written) == '${KIPRJMOD}/../../mixer/a\\b "c".pretty'


def test_a_table_the_reader_cant_follow_gives_none() -> None:
    good = '(lib (name "q")(type "KiCad")(uri "${KIPRJMOD}/q.pretty")(options "")(descr ""))'
    assert point_back(table(good).replace(b'.pretty"', b".pretty"), BACK) is None  # a quote not closed
    assert point_back(table(good)[:-2], BACK) is None  # the last bracket missing
    assert point_back(table(good) + b")", BACK) is None  # one too many
    assert point_back(table('(lib (name "q")(uri)(type "KiCad"))'), BACK) is None  # a uri with no value
    assert point_back(table('(lib (name "q")(uri a b))'), BACK) is None  # two values
    assert point_back(b"(sym_lib_table)", BACK) is None
    assert point_back(b"\xff\xfe", BACK) is None
