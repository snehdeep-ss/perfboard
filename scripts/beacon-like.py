#!/usr/bin/env python3
"""The beacon-like reference design (BACKLOG B520; the M8b plan's exit check 4 and its G1 note).

Cuts KiCad's demo royalblue54L_feather (an nRF54L15 Bluetooth board, CERN-OHL-P v2) to about 30 parts on 2
sheets, from the demo's OWN netlist, so the reference is the engineers' wiring and nothing is typed by hand:

1. Copies the demo into a temporary folder (the demo itself is never touched), takes every fp-lib-table out
   (no footprint libraries: kicad-cli then keeps every pin, B513) and runs
   `kicad-cli sch export netlist --format kicadsexpr` there, with a fresh, empty KiCad config.
2. Keeps the parts the CUT below names (by the demo's sheet and reference), each pin on the demo's net, named as
   in the demo with its "/sheet/" prefix taken off (NAMES below says how names our planner can't take are
   written instead); a pin on a net of only cut-away parts stays on that net alone; a pin KiCad marks
   no-connect gets a no-connect mark.
3. Takes each part's symbol from the demo's own lib_symbols (the sheet's copy, as KiCad wrote it), unchanged
   (the radio module's stacked GND and VDD pins are drawn on one stub each since M8b-T6's B525).
4. Writes, into the output folder:
   - transactions.jsonl: the design as schematic transactions for `perfboard-schematic run` (sheets,
     AddSymbol with the symbol's text and the demo's fields, Connect by net name, MarkNoConnect), one
     transaction a group of the CUT, grouped by function. A net the demo left unnamed (KiCad named it itself,
     "Net-(") is connected with an empty name (Q99, the M8b2 plan's T2.7b rule 10) when the op rule takes it: 2
     or more kept pins, all on one sheet of ours, none power_in or power_out. Its first Connect waits for the
     transaction that brings its second pin; a later Connect names one pin already on it. The engine names it
     "N$<n>", n counting up in the order the nets are made. A "Net-(" net with one kept pin is left out: an open
     pin. Any other "Net-(" net keeps a made-up name (below);
   - expected-netlist.txt: the intended design's netlist in our canonical text (schematic/Netlist.hpp,
     ToCanonicalText), with the references the engine gives (the prefix and the next number, in the order of
     the transactions);
   - parts.tsv and nets.tsv: what was kept, the demo's name beside ours;
   - LICENSE: the demo's licence text, as it is.
   The README.md beside them is written by hand (the source, the licence, the notices).

Usage: scripts/beacon-like.py [--kicad-cli PATH] [--demo DIR] [--out DIR] [--date YYYY-MM-DD]
Exits 0 when written; 1 on a problem, with one line on stderr.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# The cut: (what, our sheet, the demo's references), one transaction a row, in this order; the first also adds
# the two sheets. Our sheet "radio" takes the demo's sheet "nRF54L15", "power" its "nPM1300" (DEMO_SHEET); the
# battery connector J4 comes from the demo's "Connectors" sheet onto "power" (MOVED).
CUT = [
    ("the radio module and its decoupling", "radio", ["U1", "C9", "C12"]),
    ("the 32.768 kHz crystal", "radio", ["Y1"]),
    ("the NFC antenna's tuning capacitors", "radio", ["C13", "C14"]),
    ("the reset and user buttons", "radio", ["SW1", "SW2"]),
    ("the I2C pull-ups", "radio", ["R2", "R3", "R5", "R7"]),
    ("the user LED and its resistor", "radio", ["D1", "R6"]),
    ("the external flash", "radio", ["U4"]),
    ("the PMIC, its voltage-set resistor and its VDD capacitor", "power", ["U2", "R4", "C1"]),
    ("the PMIC's supply and battery capacitors", "power", ["C2", "C3", "C4", "C5", "C6", "C11"]),
    ("the buck converter's inductor, output capacitor and jumper", "power", ["L1", "C8", "JP1"]),
    ("the battery connector and the RGB LED", "power", ["J4", "D3"]),
]
DEMO_SHEET = {"radio": "/nRF54L15/", "power": "/nPM1300/"}
MOVED = {"J4": "/Connectors/"}

KICAD_OWN_FIELDS = {"reference", "value", "footprint", "datasheet", "description", "sheetname", "sheetfile"}


def fail(message: str) -> None:
    print(f"beacon-like: {message}", file=sys.stderr)
    sys.exit(1)


# ---- s-expressions ------------------------------------------------------------------------------------------


def parse_sexpr(text: str) -> list:
    """KiCad's s-expression text as nested lists of strings (quoted strings unquoted)."""
    pos = 0
    stack: list[list] = [[]]
    length = len(text)
    while pos < length:
        char = text[pos]
        if char == "(":
            stack.append([])
            pos += 1
        elif char == ")":
            done = stack.pop()
            stack[-1].append(done)
            pos += 1
        elif char.isspace():
            pos += 1
        elif char == '"':
            out = []
            pos += 1
            while text[pos] != '"':
                if text[pos] == "\\":
                    nxt = text[pos + 1]
                    out.append({"n": "\n", "r": "\r", "t": "\t"}.get(nxt, nxt))
                    pos += 2
                else:
                    out.append(text[pos])
                    pos += 1
            stack[-1].append("".join(out))
            pos += 1
        else:
            end = pos
            while end < length and not text[end].isspace() and text[end] not in "()":
                end += 1
            stack[-1].append(text[pos:end])
            pos = end
    return stack[0]


def child(node: list, name: str) -> list | None:
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == name:
            return item
    return None


def children(node: list, name: str) -> list[list]:
    return [item for item in node[1:] if isinstance(item, list) and item and item[0] == name]


def value_of(node: list, name: str) -> str:
    found = child(node, name)
    return found[1] if found is not None and len(found) > 1 and isinstance(found[1], str) else ""


def balanced(text: str, start: int) -> int:
    """The index just after the s-expression that opens at text[start] == '('."""
    depth = 0
    pos = start
    in_string = False
    while True:
        char = text[pos]
        if in_string:
            if char == "\\":
                pos += 1
            elif char == '"':
                in_string = False
        elif char == '"':
            in_string = True
        elif char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if depth == 0:
                return pos + 1
        pos += 1


# ---- the demo's netlist -------------------------------------------------------------------------------------


@dataclass
class Part:
    ref: str
    sheet_path: str
    lib_id: str
    value: str
    footprint: str
    datasheet: str
    description: str
    fields: dict[str, str]
    pins: list[str] = field(default_factory=list)


def read_netlist(text: str):
    """The parts, the nets (name, [(ref, pin, pintype)]) and each pin's name ((ref, pin) -> pinfunction)."""
    export = parse_sexpr(text)[0]
    libparts: dict[str, list[str]] = {}
    for libpart in children(child(export, "libparts") or ["libparts"], "libpart"):
        lib_id = f"{value_of(libpart, 'lib')}:{value_of(libpart, 'part')}"
        pins = child(libpart, "pins")
        libparts[lib_id] = [value_of(pin, "num") for pin in children(pins, "pin")] if pins else []
    parts: dict[str, Part] = {}
    for comp in children(child(export, "components"), "comp"):
        source = child(comp, "libsource")
        lib_id = f"{value_of(source, 'lib')}:{value_of(source, 'part')}"
        fields: dict[str, str] = {}
        for entry in children(child(comp, "fields") or ["fields"], "field"):
            name = value_of(entry, "name")
            text_value = next((item for item in entry[1:] if isinstance(item, str)), "")
            lowered = name.lower()
            if lowered not in KICAD_OWN_FIELDS and not lowered.startswith("ki_"):
                fields[name] = text_value
        sheet_path = value_of(child(comp, "sheetpath"), "names")
        parts[value_of(comp, "ref")] = Part(
            value_of(comp, "ref"),
            sheet_path,
            lib_id,
            value_of(comp, "value"),
            value_of(comp, "footprint"),
            value_of(comp, "datasheet"),
            value_of(comp, "description"),
            fields,
            list(libparts.get(lib_id, [])),
        )
    nets = []
    pin_names: dict[tuple[str, str], str] = {}
    for net in children(child(export, "nets"), "net"):
        for node in children(net, "node"):
            pin_names[(value_of(node, "ref"), value_of(node, "pin"))] = value_of(node, "pinfunction")
        nodes = [(value_of(node, "ref"), value_of(node, "pin"), value_of(node, "pintype")) for node in children(net, "node")]
        nets.append((value_of(net, "name"), nodes))
        for ref, pin, _ in nodes:
            if ref in parts and pin not in parts[ref].pins:
                parts[ref].pins.append(pin)
    return parts, nets, pin_names


# ---- symbols: the demo's own lib_symbols --------------------------------------------------------------------


def lib_symbol_texts(sheet_file: Path) -> dict[str, str]:
    """Every (symbol "lib:name" ...) of a sheet's lib_symbols, as KiCad wrote it (tabs and all)."""
    text = sheet_file.read_text(encoding="utf-8")
    start = text.index("(lib_symbols")
    end = balanced(text, start)
    block = text[start:end]
    symbols: dict[str, str] = {}
    pos = block.index("(", 1)
    while pos < len(block) - 1:
        if block[pos] != "(":
            pos += 1
            continue
        stop = balanced(block, pos)
        entry = block[pos:stop]
        name = re.match(r'\(symbol\s+"([^"]+)"', entry)
        if name:
            symbols[name.group(1)] = entry + "\n"
        pos = stop
    return symbols


# ---- net names ----------------------------------------------------------------------------------------------


def our_net_name(demo_name: str, first_pin: tuple[str, str]) -> str:
    """The demo's net name as our planner takes it (README: "Net names").

    A net KiCad named itself ("Net-(D1-K)") is named as KiCad would name it in our design: by its first kept pin,
    with our reference and the pin's name (its number when it has none): "D1-K".
    """
    name = demo_name
    if name.startswith("Net-(") and name.endswith(")"):
        name = f"{first_pin[0]}-{first_pin[1]}"
    elif name.startswith("/"):
        name = name.rstrip("/").rsplit("/", 1)[-1]
    name = re.sub(r"~\{([^}]*)\}", r"\1_N", name)  # KiCad's overbar ~{RESET}: RESET_N
    # KiCad writes a "/" in a label's text as "{slash}" in its netlist's net names, so the proof would see
    # another name: no "/" in our names (M8b-T6 found it).
    name = name.replace("{slash}", "_").replace("/", "_")
    name = re.sub(r"[\[\]{}]", "_", name)
    return name


# ---- the design and its transactions -----------------------------------------------------------------------


def prefix_of(ref: str) -> str:
    match = re.match(r"[A-Z]+", ref)
    if not match:
        fail(f"no reference prefix in {ref}")
    return match.group(0)


def build(parts, nets, pin_names, symbol_texts):
    rows = CUT
    wanted = {}
    for _, sheet, refs in rows:
        for ref in refs:
            if ref not in parts:
                fail(f"the demo has no part {ref}")
            expected = MOVED.get(ref, DEMO_SHEET[sheet])
            if parts[ref].sheet_path != expected:
                fail(f"{ref} is on the demo's sheet {parts[ref].sheet_path}, not {expected}")
            wanted[ref] = sheet

    # Our references: the prefix and the next number, in the order the transactions add the parts.
    counters: dict[str, int] = {}
    ours: dict[str, str] = {}
    for _, _, refs in rows:
        for ref in refs:
            prefix = prefix_of(ref)
            counters[prefix] = counters.get(prefix, 0) + 1
            ours[ref] = f"{prefix}{counters[prefix]}"

    # Nets of the kept pins, by our name; no-connect marks; renames; the nets left with no name (Q99).
    net_of: dict[tuple[str, str], str] = {}
    no_connects: set[tuple[str, str]] = set()
    net_rows = []
    used_names: dict[str, str] = {}
    unnamed: set[str] = set()  # our made-up names of the nets connected with an empty name
    for demo_name, nodes in nets:
        kept = [(ref, pin, kind) for ref, pin, kind in nodes if ref in wanted]
        if not kept:
            continue
        if demo_name.startswith("unconnected-("):
            for ref, pin, kind in kept:
                if kind.endswith("+no_connect") and not kind.startswith("power_in"):
                    no_connects.add((ref, pin))
            continue
        if len(nodes) == 1 and nodes[0][2].endswith("+no_connect"):
            no_connects.add((nodes[0][0], nodes[0][1]))
            continue
        if demo_name.startswith("Net-(") and len(kept) == 1:
            continue  # a net the demo left unnamed, cut to one pin: an open pin
        first = min((ours[r], p) for r, p, _ in kept)
        demo_ref = next(r for r, p, _ in kept if (ours[r], p) == first)
        function = pin_names.get((demo_ref, first[1]), "")
        name = our_net_name(demo_name, (first[0], function if function and function != "~" else first[1]))
        if name in used_names and used_names[name] != demo_name:
            fail(f"two demo nets become {name}: {used_names[name]} and {demo_name}")
        used_names[name] = demo_name
        for ref, pin, _ in kept:
            net_of[(ref, pin)] = name
        is_power = any(kind.startswith(("power_in", "power_out")) for _, _, kind in kept)
        if demo_name.startswith("Net-(") and not is_power and len({wanted[r] for r, _, _ in kept}) == 1:
            unnamed.add(name)
        net_rows.append((demo_name, name, len(nodes), sorted(f"{ours[r]}.{p}" for r, p, _ in kept)))

    def by_our_ref(pin: dict[str, str]) -> dict[str, str]:
        """A pin named "@add_<demo ref>" in its own transaction, named by our reference for later ones."""
        ref = pin["ref"]
        return {"ref": ours[ref.removeprefix("@add_")] if ref.startswith("@add_") else ref, "pin": pin["pin"]}

    transactions = []
    texts_given: dict[str, str] = {}
    engine_name: dict[str, str] = {}  # an unnamed net's engine name, once its first Connect made it
    first_pin_of: dict[str, dict[str, str]] = {}  # a pin on it, by our reference, for its later Connects
    waiting: dict[str, list[dict[str, str]]] = {}  # an unnamed net's pins not connected yet, by our reference
    for index, (what, _, refs) in enumerate(rows):
        ops = []
        if index == 0:
            ops += [{"op_id": "sheet_radio", "add_sheet": {"name": "radio"}},
                    {"op_id": "sheet_power", "add_sheet": {"name": "power"}}]
        for ref in refs:
            part = parts[ref]
            own = symbol_texts.get(part.sheet_path, {})
            if part.lib_id not in own:
                fail(f"no lib_symbols entry {part.lib_id} for {ref} in its sheet {part.sheet_path}")
            text = texts_given.get(part.lib_id)
            if text is None:
                # One text a symbol name (KiCad keeps one): the copy in the sheet of the first part that uses it.
                text = own[part.lib_id]
                texts_given[part.lib_id] = text
            fields = {"Value": part.value, "Datasheet": part.datasheet, "Description": part.description}
            if ":" in part.footprint:
                fields["Footprint"] = part.footprint
            fields.update(part.fields)
            ops.append({"op_id": f"add_{ref}", "rationale": f"the demo's {ref}",
                        "add_symbol": {"refdes_prefix": prefix_of(ref), "symbol_text": text, "sheet": wanted[ref],
                                       "fields": fields}})
        by_net: dict[str, list[dict[str, str]]] = {}
        for ref in refs:
            for pin in sorted(parts[ref].pins):
                if (ref, pin) in net_of:
                    by_net.setdefault(net_of[(ref, pin)], []).append({"ref": f"@add_{ref}", "pin": pin})
        connects = []
        for net in sorted(by_net):
            if net not in unnamed:
                connects.append({"net": net, "pins": by_net[net]})
                continue
            if net in engine_name:  # a pin already on it says which net with no name to join
                connects.append({"net": "", "pins": [first_pin_of[net], *by_net[net]]})
                continue
            pins = waiting.get(net, []) + by_net[net]
            if len(pins) < 2:  # its second pin comes later
                waiting[net] = [by_our_ref(p) for p in pins]
                continue
            waiting.pop(net, None)
            engine_name[net] = f"N${len(engine_name) + 1}"
            first_pin_of[net] = by_our_ref(pins[0])
            connects.append({"net": "", "pins": pins})
        for number, connect in enumerate(connects):
            ops.append({"op_id": f"net_{number + 1}", "connect": connect})
        marks = sorted((ref, pin) for ref, pin in no_connects if ref in refs)
        for number, (ref, pin) in enumerate(marks):
            ops.append({"op_id": f"nc_{number + 1}", "mark_no_connect": {"pin": {"ref": f"@add_{ref}", "pin": pin}}})
        transactions.append({"intent": what, "ops": ops})
    if waiting:
        fail(f"nets with no name never got a second pin: {', '.join(sorted(waiting))}")
    renamed = {name: engine_name[name] for name in unnamed}
    net_of = {pin: renamed.get(name, name) for pin, name in net_of.items()}
    net_rows = [(demo, renamed.get(name, name), count, kept) for demo, name, count, kept in net_rows]

    # The expected netlist, as schematic::ToCanonicalText writes it.
    nets_out: dict[str, list[tuple[str, str]]] = {}
    lone = []
    for ref in wanted:
        for pin in parts[ref].pins:
            name = net_of.get((ref, pin))
            if name is None:
                lone.append([(ours[ref], pin)])
            else:
                nets_out.setdefault(name, []).append((ours[ref], pin))
    groups = [(name, sorted(pins)) for name, pins in nets_out.items()] + [("", pins) for pins in lone]
    groups.sort(key=lambda group: group[1][0])
    lines = [f"{name or '(no name)'}: " + " ".join(f"{r}.{p}" for r, p in pins) for name, pins in groups]
    marks = sorted((ours[r], p) for r, p in no_connects)
    if marks:
        lines.append("no-connect: " + " ".join(f"{r}.{p}" for r, p in marks))
    expected = "\n".join(lines) + "\n"

    part_rows = [(ref, ours[ref], wanted[ref], parts[ref].sheet_path, parts[ref].lib_id, parts[ref].value)
                 for _, _, refs in rows for ref in refs]
    return transactions, expected, part_rows, sorted(net_rows, key=lambda row: row[1])


def export_netlist(kicad_cli: Path, demo: Path, work: Path) -> str:
    copy = work / "demo"
    shutil.copytree(demo, copy)
    for table in copy.rglob("fp-lib-table"):
        table.unlink()
    env = dict(os.environ)
    env.update({"KICAD_RUN_FROM_BUILD_DIR": "1", "KICAD_CONFIG_HOME": str(work / "config"),
                "KICAD_CACHE_HOME": str(work / "cache"), "KICAD_DOCUMENTS_HOME": str(work / "docs")})
    out = work / "demo.net"
    result = subprocess.run(
        [str(kicad_cli), "sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(out),
         str(copy / "RoyalBlue54L-Feather.kicad_sch")],
        env=env, capture_output=True, text=True, check=False)
    if result.returncode != 0 or not out.is_file():
        fail(f"kicad-cli failed ({result.returncode}): {result.stderr.strip() or result.stdout.strip()}")
    return out.read_text(encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--kicad-cli", type=Path, default=ROOT / "build/Release/kicad/kicad-cli")
    parser.add_argument("--demo", type=Path, default=ROOT / "third_party/kicad/demos/royalblue54L_feather")
    parser.add_argument("--out", type=Path, default=ROOT / "tests/schematics/beacon-like")
    parser.add_argument("--date", default="2026-11-19", help="the date in the files' notice")
    args = parser.parse_args()
    if not args.kicad_cli.is_file():
        fail(f"no kicad-cli at {args.kicad_cli} (build it: cmake --build build/Release --target kicad-cli)")
    with tempfile.TemporaryDirectory(prefix="beacon-like-") as work:
        netlist = export_netlist(args.kicad_cli, args.demo, Path(work))
    parts, nets, pin_names = read_netlist(netlist)
    # Each demo sheet's own lib_symbols, by its sheet path ("/nRF54L15/" is sch/nRF54L15.kicad_sch).
    symbol_texts = {f"/{sheet_file.stem}/": lib_symbol_texts(sheet_file)
                    for sheet_file in sorted((args.demo / "sch").glob("*.kicad_sch"))}
    transactions, expected, part_rows, net_rows = build(parts, nets, pin_names, symbol_texts)

    args.out.mkdir(parents=True, exist_ok=True)
    header = (f"# The beacon-like reference design, cut from KiCad's demo royalblue54L_feather (CERN-OHL-P v2) and\n"
              f"# changed by perfboard on {args.date}: written by scripts/beacon-like.py; README.md says what and how.\n")
    with open(args.out / "transactions.jsonl", "w", encoding="utf-8", newline="\n") as out:
        out.write(header)
        for transaction in transactions:
            out.write(json.dumps(transaction, ensure_ascii=False, sort_keys=True) + "\n")
    (args.out / "expected-netlist.txt").write_text(expected, encoding="utf-8", newline="\n")
    with open(args.out / "parts.tsv", "w", encoding="utf-8", newline="\n") as out:
        out.write("demo_ref\tour_ref\tour_sheet\tdemo_sheet\tsymbol\tvalue\n")
        for row in part_rows:
            out.write("\t".join(row) + "\n")
    with open(args.out / "nets.tsv", "w", encoding="utf-8", newline="\n") as out:
        out.write("demo_net\tour_net\tdemo_pins\tkept_pins\n")
        for demo_name, name, count, kept in net_rows:
            out.write(f"{demo_name}\t{name}\t{count}\t{' '.join(kept)}\n")
    shutil.copyfile(args.demo / "LICENSE", args.out / "LICENSE")
    print(f"beacon-like: {len(part_rows)} parts, 2 sheets, {len(transactions)} transactions, "
          f"{len(net_rows)} nets; written into {args.out}")

if __name__ == "__main__":
    main()
