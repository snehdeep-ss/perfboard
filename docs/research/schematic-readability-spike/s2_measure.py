#!/usr/bin/env python3
"""M8b2-T1, step S2 (throwaway): reads the S2 chain's runs and measures our plain drawings.

For each design folder of <runs>: the worker's answer lines (accepted, refusal codes), the proof on the saved
copy (kicad-cli's netlist of it against expected-netlist.txt, by part 1's compare of scripts/sch-crosscheck.py:
pin sets; and each named net's name), R1 to R4 of every sheet of the saved copy (S1's readability.py, third
form), and the ERC counts by type (the worker's `erc`).

Usage: s2_measure.py <runs folder> <S1 results.json> <out json>
"""
from __future__ import annotations

import importlib.util
import json
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import readability as rd  # noqa: E402

_spec = importlib.util.spec_from_file_location("sch_crosscheck", HERE.parents[2] / "scripts" / "sch-crosscheck.py")
xc = importlib.util.module_from_spec(_spec)
sys.modules["sch_crosscheck"] = xc
_spec.loader.exec_module(xc)


def answers(run_log: Path) -> list[dict]:
    out = []
    for line in run_log.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("{"):
            value = json.loads(line)
            if "transaction" in value:
                out.append(value)
    return out


def codes_of(answer: dict) -> list[str]:
    found = []
    if answer.get("refusal"):
        found.append(answer["refusal"]["code"])
    for op in answer.get("ops", []):
        if op.get("status") == "rejected" and op.get("error"):
            found.append(op["error"]["code"])
    return sorted(set(found))


def expected_names(path: Path) -> dict[frozenset, str]:
    names = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("no-connect: "):
            continue
        name, _, pins = line.rpartition(": ")
        if name != "(no name)":
            names[frozenset(pins.split())] = name
    return names


def cli_names(path: Path) -> dict[frozenset, str]:
    net = rd.Netlist(path)
    return {frozenset(f"{r}.{p}" for r, p, _, _ in nodes): name for name, nodes in net.nets.items()}


def main() -> int:
    runs, s1_path, out_path = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    s1 = {r["sheet"]: r for r in json.loads(s1_path.read_text(encoding="utf-8"))["sheets"]}
    rows = []
    for d in sorted(p for p in runs.iterdir() if p.is_dir()):
        row: dict = {"design": d.name}
        ans = answers(d / "run.log") if (d / "run.log").exists() else []
        row["transactions"] = len(ans)
        row["accepted"] = sum(1 for a in ans if a.get("accepted"))
        row["refusals"] = [{"transaction": a["transaction"], "codes": codes_of(a)} for a in ans if not a.get("accepted")]
        row["run_exit"] = (d / "run.exit").read_text().strip() if (d / "run.exit").exists() else "missing"
        row["went_through"] = bool(ans) and row["accepted"] == len(ans) and row["run_exit"] == "0"
        cli = d / "cli.net"
        if cli.exists():
            ok, why = xc.compare_nets(xc.canonical_nets(str(d / "expected-netlist.txt")), xc.kicad_nets(str(cli)),
                                      "kicad-cli's netlist of the saved copy against the design")
            exp, got = expected_names(d / "expected-netlist.txt"), cli_names(cli)
            named = [k for k in exp if k in got]
            row["proof_pins"] = {"equal": ok, "why": why}
            row["proof_names"] = {"named_nets": len(exp), "same_name": sum(1 for k in named if got[k] == exp[k]),
                                  "differ": sorted(f"{exp[k]} -> {got[k]}" for k in named if got[k] != exp[k])[:10]}
            netlist = rd.Netlist(cli)
            sheets = {}
            for f in sorted((d / "saved").glob("*.kicad_sch")):
                sheet = rd.Sheet(f)
                if not any(not p.props.get("Reference", "#").startswith("#") for p in sheet.placed):
                    continue  # the root page holds only sheet symbols
                res = rd.measure(sheet, netlist)
                one_pin = sum(1 for _, _, text in sheet.labels if len(netlist.nets.get(text, [None, None])) < 2)
                res["labels_on_one_pin_nets"] = one_pin
                sheets[f.stem] = {k: res[k] for k in (
                    "parts", "signal_nets", "labels", "labels_global", "labels_local", "labels_on_one_pin_nets",
                    "crossings", "wires", "wired_pieces", "wire_in_pieces_mm", "hpwl_sum_mm", "anchors", "small_parts",
                    "parts_with_group_v3", "parts_in_group_v3", "parts_no_group_v3", "group_not_nearest_v3",
                    "group_too_far_v3", "power_symbols", "pwr_flags", "R1", "R2", "R3", "R4_v3")}
            row["sheets"] = sheets
        erc = d / "erc.json"
        if erc.exists():
            e = json.loads(erc.read_text(encoding="utf-8"))
            row["erc"] = {"errors": e["errors"], "warnings": e["warnings"],
                          "types": {c["type"]: [c["errors"], c["warnings"]] for c in e["counts"]}}
        rows.append(row)
    codes = Counter(c for r in rows for ref in r["refusals"] for c in ref["codes"])
    doc = {"designs": rows, "refused_transactions_by_code": dict(sorted(codes.items())),
           "engineers": {k: {m: s1[k].get(m) for m in ("R1", "R2", "R3", "R4_v3", "signal_nets", "labels")} for k in s1}}
    out_path.write_text(json.dumps(doc, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    for r in rows:
        print(r["design"], "through" if r["went_through"] else "REFUSED", r["accepted"], "/", r["transactions"],
              [x["codes"] for x in r["refusals"]], r.get("proof_pins", {}).get("equal"))
    print("codes:", dict(codes))
    return 0


if __name__ == "__main__":
    sys.exit(main())
