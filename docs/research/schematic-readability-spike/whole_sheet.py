#!/usr/bin/env python3
"""M8b2-T1, step S2 (throwaway, spike branch only): one engineer's sheet as schematic transactions.

Part 1's scripts/beacon-like.py, grown to take a WHOLE sheet, not a cut. Its own functions are used as they are
(reading KiCad's netlist, a sheet's lib_symbols, net names as our planner takes them). What is new:
  * the parts are every part of one demo sheet (its first instance, as S1 measures it), all onto one sheet of ours;
  * one transaction per anchor with its small parts: the group rule's third form (S1's readability.py), a set
    taken at its first anchor in reference order; small parts with no group come last, in one transaction;
  * each part's symbol text is the one its placed symbol uses (lib_name when the sheet has one), named
    "lib:name";
  * two demo nets that would get one name: the second gets "_2" (and so on), written in nets.tsv;
  * M8b2-T6a-1b D3: each AddSymbol carries what the engineer's sheet shows, when it is not the default (the
    Value shown, the user's own fields hidden): "shown": {"Value": false} where every placed unit hides the
    Value, and {"<field>": true} for a user field with a value that a placed unit shows.

Usage: whole_sheet.py <demo project folder> <netlist of its root> <sheet file, relative> <out folder>
Writes transactions.jsonl, expected-netlist.txt, parts.tsv, nets.tsv, plan.json into the out folder.
"""
from __future__ import annotations

import importlib.util
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import readability as rd  # noqa: E402

_spec = importlib.util.spec_from_file_location("beacon_like", HERE.parents[2] / "scripts" / "beacon-like.py")
bl = importlib.util.module_from_spec(_spec)
sys.modules["beacon_like"] = bl
_spec.loader.exec_module(bl)


def prefix_of(ref: str) -> str:
    match = re.match(r"[A-Za-z_]+", ref)
    return match.group(0) if match else ref


def is_hidden(prop: list) -> bool:
    """A placed symbol's (property ...) is hidden: (hide yes), or `hide` in its effects (older files)."""
    if rd.kid(prop, "hide") is not None and rd.kid(prop, "hide")[1:2] == ["yes"]:
        return True
    effects = rd.kid(prop, "effects")
    if effects is None:
        return False
    hide = rd.kid(effects, "hide")
    return (hide is not None and hide[1:2] != ["no"]) or "hide" in effects


def shown_marks(units: list, value: str, fields: dict[str, str]) -> dict[str, bool]:
    """D3: the marks of one part from its placed units, only those that differ from the default."""
    if not units:
        return {}
    shown_names = set()
    for placed in units:
        for prop in rd.kids(placed.node, "property"):
            if len(prop) >= 3 and not is_hidden(prop):
                shown_names.add(prop[1])
    marks: dict[str, bool] = {}
    if "Value" not in shown_names and value:
        marks["Value"] = False
    for name in sorted(fields):
        if fields[name] and name in shown_names:
            marks[name] = True
    return marks


def main() -> int:
    demo, netlist_path, sheet_rel, out = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4])
    sheet_file = demo / sheet_rel
    sheet_name = Path(sheet_rel).stem
    net_text = netlist_path.read_text(encoding="utf-8")
    parts, nets, pin_names = bl.read_netlist(net_text)

    # The parts of this sheet and their groups: S1's own reading (first instance, third form).
    sheet = rd.Sheet(sheet_file)
    netlist = rd.Netlist(netlist_path)
    _, detail = rd.measure(sheet, netlist, want_detail=True)
    mapping, _ = rd.instance_comps(sheet, netlist)
    lib_key_of: dict[str, str] = {}
    units_of: dict[str, list] = {}
    for placed in sheet.placed:
        comp = mapping.get(placed.uuid)
        if comp is not None and comp["ref"] in detail["parts"]:
            lib_key_of.setdefault(comp["ref"], placed.lib_key)
            units_of.setdefault(comp["ref"], []).append(placed)
    anchors = sorted(detail["anchors"], key=rd.ref_key)
    small = sorted(detail["small"], key=rd.ref_key)
    group = {s: (sorted(detail["group_v3"][s], key=rd.ref_key)[0] if detail["group_v3"][s] else None) for s in small}
    rows = []
    for a in anchors:
        rows.append((f"{a} and its small parts", [a] + [s for s in small if group[s] == a]))
    lonely = [s for s in small if group[s] is None]
    if lonely:
        rows.append(("the small parts with no group", lonely))
    wanted = [r for _, refs in rows for r in refs]
    missing = [r for r in wanted if r not in parts]
    if missing:
        print(f"whole-sheet: parts not in the netlist's components: {missing}", file=sys.stderr)
        return 1

    counters: dict[str, int] = {}
    ours: dict[str, str] = {}
    for ref in wanted:
        p = prefix_of(ref)
        counters[p] = counters.get(p, 0) + 1
        ours[ref] = f"{p}{counters[p]}"

    wanted_set = set(wanted)
    net_of: dict[tuple[str, str], str] = {}
    no_connects: set[tuple[str, str]] = set()
    net_rows = []
    used: dict[str, str] = {}
    for demo_name, nodes in nets:
        kept = [(r, p, k) for r, p, k in nodes if r in wanted_set]
        if not kept:
            continue
        if demo_name.startswith("unconnected-("):
            for r, p, k in kept:
                if k.endswith("+no_connect") and not k.startswith("power_in"):
                    no_connects.add((r, p))
            continue
        if len(nodes) == 1 and nodes[0][2].endswith("+no_connect"):
            no_connects.add((nodes[0][0], nodes[0][1]))
            continue
        first = min((ours[r], p) for r, p, _ in kept)
        demo_ref = next(r for r, p, _ in kept if (ours[r], p) == first)
        function = pin_names.get((demo_ref, first[1]), "")
        name = bl.our_net_name(demo_name, (first[0], function if function and function != "~" else first[1]))
        base, n = name, 1
        while name in used and used[name] != demo_name:
            n += 1
            name = f"{base}_{n}"
        used[name] = demo_name
        for r, p, _ in kept:
            net_of[(r, p)] = name
        net_rows.append((demo_name, name, len(nodes), sorted(f"{ours[r]}.{p}" for r, p, _ in kept)))

    texts = bl.lib_symbol_texts(sheet_file)
    transactions = []
    given: dict[str, str] = {}
    for index, (what, refs) in enumerate(rows):
        ops = []
        if index == 0:
            ops.append({"op_id": "sheet", "add_sheet": {"name": sheet_name}})
        for ref in refs:
            part = parts[ref]
            key = lib_key_of.get(ref, part.lib_id)
            if key not in texts:
                print(f"whole-sheet: no lib_symbols entry {key} for {ref}", file=sys.stderr)
                return 1
            text = texts[key]
            name = key if ":" in key else f"{part.lib_id.split(':')[0] or 'demo'}:{key}"
            if name != key:
                text = text.replace(f'(symbol "{key}"', f'(symbol "{name}"', 1)
            given.setdefault(name, text)
            fields = {"Value": part.value, "Datasheet": part.datasheet, "Description": part.description}
            if ":" in part.footprint:
                fields["Footprint"] = part.footprint
            fields.update(part.fields)
            add = {"refdes_prefix": prefix_of(ref), "symbol_text": given[name], "sheet": sheet_name, "fields": fields}
            marks = shown_marks(units_of.get(ref, []), part.value, part.fields)
            if marks:
                add["shown"] = marks
            ops.append({"op_id": f"add_{ref}", "rationale": f"the demo's {ref}", "add_symbol": add})
        by_net: dict[str, list[dict[str, str]]] = {}
        for ref in refs:
            for pin in sorted(parts[ref].pins):
                if (ref, pin) in net_of:
                    by_net.setdefault(net_of[(ref, pin)], []).append({"ref": f"@add_{ref}", "pin": pin})
        for number, net in enumerate(sorted(by_net)):
            ops.append({"op_id": f"net_{number + 1}", "connect": {"net": net, "pins": by_net[net]}})
        for number, (ref, pin) in enumerate(sorted((r, p) for r, p in no_connects if r in refs)):
            ops.append({"op_id": f"nc_{number + 1}", "mark_no_connect": {"pin": {"ref": f"@add_{ref}", "pin": pin}}})
        transactions.append({"intent": what, "ops": ops})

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
    groups.sort(key=lambda g: g[1][0])
    lines = [f"{name or '(no name)'}: " + " ".join(f"{r}.{p}" for r, p in pins) for name, pins in groups]
    marks = sorted((ours[r], p) for r, p in no_connects)
    if marks:
        lines.append("no-connect: " + " ".join(f"{r}.{p}" for r, p in marks))

    out.mkdir(parents=True, exist_ok=True)
    with open(out / "transactions.jsonl", "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# M8b2-T1 S2 (throwaway): the demo sheet {demo.name}/{sheet_rel}, whole, by whole_sheet.py\n")
        for t in transactions:
            f.write(json.dumps(t, ensure_ascii=False, sort_keys=True) + "\n")
    (out / "expected-netlist.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    with open(out / "parts.tsv", "w", encoding="utf-8", newline="\n") as f:
        f.write("demo_ref\tour_ref\tsymbol\tvalue\n")
        for ref in wanted:
            f.write(f"{ref}\t{ours[ref]}\t{lib_key_of.get(ref, parts[ref].lib_id)}\t{parts[ref].value}\n")
    with open(out / "nets.tsv", "w", encoding="utf-8", newline="\n") as f:
        f.write("demo_net\tour_net\tdemo_pins\tkept_pins\n")
        for d, n, c, k in sorted(net_rows, key=lambda r: r[1]):
            f.write(f"{d}\t{n}\t{c}\t{' '.join(k)}\n")
    (out / "plan.json").write_text(json.dumps({"sheet": sheet_name, "parts": len(wanted), "anchors": anchors,
                                               "transactions": len(transactions), "nets": len(net_rows),
                                               "no_connects": len(marks)}, indent=1) + "\n", encoding="utf-8")
    print(f"{demo.name}/{sheet_rel}: {len(wanted)} parts, {len(transactions)} transactions, {len(net_rows)} nets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
