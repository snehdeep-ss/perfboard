#!/usr/bin/env python3
"""The readability score's runs (M8b2-T3; T2.6 rules 7 and 10 of the plan M8b2-readable-drawing.md).

scripts/sch-readability.sh calls this with its folders. Four steps:

  prepare    KiCad's netlists of the reference projects (kicad-cli from our pin, on copies, no footprint
             tables) and one design folder per reference sheet (the spike's whole_sheet.py: part 1's
             beacon-like.py grown to a whole sheet), plus the beacon-like design. Each folder gets
             signal-nets.txt (Q98: the kept pins of every net with 2 or more pins in the engineer's project,
             from nets.tsv). groups/<project>.txt: the group rule's third form on each engineer's sheet (the
             spike's script): since T4 not an input but what `reference` sets the worker's own groups beside,
             part for part. --unnamed rewrites each design's Connect ops so the nets the engineer left unnamed
             are unnamed (Q99, T2.7b rule 10); the beacon-like design's own files are so since T4.
  reference  the worker's `readability` on the 19 reference pages (the spike's twentieth sheet,
             `level_shifter_x8`, is no page of its project), against the spike's results.json, count for
             count (R4's three counts from T4's FindSheetRoles), the worker's groups against the Python third
             form's part for part, and the engineers' own counts against T2.2's two tables.
  layout     the KiCad-free runner (tests/unit/schematic/DesignScoreTest.cpp) on every design folder: the
             tidy sheet's counts and verdicts; passes when the runner's own checks pass (since M8b2-T6a-1;
             before, it compared part 1's plain drawing with the spike's S2 counts, B584).
  ours       each design through the worker's `run` and a saved copy, then `readability` on the saved files
             with Q98's list, against the runner's counts of the same design (both fills, number for number).

Each step writes summary.md and summary.json into its output folder and exits 0 only if every compare is
equal.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
SPIKE = ROOT / "docs/research/schematic-readability-spike"
sys.path.insert(0, str(SPIKE))
import readability as rd  # noqa: E402  (the spike's script: the reference for every count)

DEMOS = ROOT / "third_party/kicad/demos"
BEACON = ROOT / "tests/schematics/beacon-like"
REVIEW = ("beacon-like", "recovery_usb", "rp2040")
# The one reference sheet the worker can't measure: no sheet symbol of its project names the file, so it is
# no page of the design (the spike's script read the file by itself). Out of exit check 1's second half by
# the lead's call (the plan's "M8b2-T3: the lead's calls", point 1). Any other sheet missing from the
# worker's output fails.
NOT_A_PAGE = {"level_shifter_x8"}

# T2.2's two tables, the engineers' own counts as printed there (counts where the table gives them, else the
# rounded number): what `reference` checks the worker's counts of the engineers' sheets against.
T22_REVIEW = {  # (labels, nets), crossings, (wire mm, half-perimeter mm), (in, with), (wired, pins)
    "beacon-like": ((84, 47), 0, (596.90, 581.66), (22, 28), (35, 75)),
    "recovery_usb": ((50, 46), 42, (2360.93, 2120.90), (20, 43), (106, 117)),
    "rp2040": ((68, 44), 6, (438.15, 266.70), (13, 21), (20, 66)),
}
T22_OTHERS = {  # R1 to R5 as T2.2 prints them (R4, R5 in percent)
    "nRF54L15": (1.857, 0.000, 1.051, 75.0, 43.1),
    "nPM1300": (1.583, 0.000, 1.000, 83.3, 58.8),
    "Debugger": (1.348, 0.174, 1.109, 87.5, 64.2),
    "sfp": (0.917, 0.458, 1.290, 25.0, 84.2),
    "ecc83-pp": (0.000, 0.125, 1.062, 83.3, 100.0),
    "channel_strip": (0.050, 0.200, 1.311, 56.5, 94.6),
    "multichannel_mixer": (0.000, 0.400, 1.992, 100.0, 93.3),
    "complex_hierarchy": (0.250, 0.000, 1.274, 100.0, 100.0),
    "ampli_ht": (0.182, 0.045, 1.139, 62.5, 94.8),
    "CM5_MINIMA_3": (1.167, 0.167, 1.789, 16.7, 60.0),
}


def safe_stem(name: str) -> str:
    """The file name the worker gives a sheet (kicad_sch SafeFileStem)."""
    stem = "".join(c if (c.isascii() and c.isalnum()) or c in "-_" else "_" for c in name)
    return stem or "sheet"


def write_summary(out: Path, title: str, rows: list[str], doc: dict[str, Any]) -> None:
    out.mkdir(parents=True, exist_ok=True)
    (out / "summary.md").write_text(f"# {title}\n\n" + "\n".join(rows) + "\n", encoding="utf-8")
    (out / "summary.json").write_text(json.dumps(doc, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    print("\n".join(rows))


def read_jsonl(path: Path) -> list[dict[str, Any]]:
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


# --------------------------------------------------------------------------------------------------- prepare
def signal_net_pins(nets_tsv: Path) -> list[str]:
    pins: list[str] = []
    for line in nets_tsv.read_text(encoding="utf-8").splitlines()[1:]:
        columns = line.split("\t")
        if len(columns) >= 4 and int(columns[2]) >= 2:
            pins += [" ".join(pin.rsplit(".", 1)) for pin in columns[3].split()]
    return sorted(set(pins))


def groups_text(sheet: rd.Sheet, netlist: rd.Netlist, name: str) -> list[str]:
    _, detail = rd.measure(sheet, netlist, want_detail=True)
    lines = [f"sheet {name}"] + [f"anchor {a}" for a in detail["anchors"]]
    for small in detail["small"]:
        members = sorted(detail["group_v3"][small] or [], key=rd.ref_key)
        lines.append(" ".join(["small", small, *members]))
    return lines


def unnamed_nets(design: Path, netlist: rd.Netlist, demo_of: dict[str, str]) -> set[str]:
    """Q99's rule (T2.7b rule 10): our names of the nets KiCad named itself ("Net-(") that the op rule
    takes: 2 or more kept pins, all on one sheet of ours, no power_in or power_out pin."""
    sheet_of = {}
    for line in (design / "parts.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        columns = line.split("\t")
        sheet_of[columns[1]] = columns[2] if len(columns) > 5 else ""
    names = set()
    for line in (design / "nets.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        demo_net, our_net, _, kept = line.split("\t")
        pins = [p.rsplit(".", 1) for p in kept.split()]
        if not demo_net.startswith("Net-(") or len(pins) < 2:
            continue
        types = {netlist.type_of.get((demo_of.get(ref, ref), pin), "") for ref, pin in pins}
        if any(t.startswith(("power_in", "power_out")) for t in types):
            continue
        if len({sheet_of.get(ref, "") for ref, _ in pins}) == 1:
            names.add(our_net)
    return names


def make_unnamed(design: Path, names: set[str], demo_of_ours: dict[str, str]) -> int:
    """Rewrites transactions.jsonl so the nets `names` are connected with an empty name (T2.7b rule 4): a net's
    first Connect waits for the transaction that brings its second pin (one pin alone needs a name) and then
    connects every pin so far; a later Connect names one pin already on it, by our reference, so its pins join
    that net. A transaction left with no op is kept with none removed (it always holds its AddSymbol ops)."""
    ours_of = {demo: ours for ours, demo in demo_of_ours.items()}

    def by_our_ref(pin: dict[str, str]) -> dict[str, str]:
        ref = pin["ref"]
        return {"ref": ours_of.get(ref[len("@add_") :], ref) if ref.startswith("@add_") else ref, "pin": pin["pin"]}

    on_net: dict[str, dict[str, str]] = {}  # a pin already on each net made so far
    waiting: dict[str, list[dict[str, str]]] = {}  # the pins of a net not made yet, by our reference
    lines_out = []
    for line in (design / "transactions.jsonl").read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            lines_out.append(line)
            continue
        transaction = json.loads(line)
        ops = []
        for op in transaction.get("ops", []):
            connect = op.get("connect")
            if connect is None or connect["net"] not in names:
                ops.append(op)
                continue
            name = connect["net"]
            connect["net"] = ""
            if name in on_net:
                connect["pins"].insert(0, on_net[name])
            else:
                pins = waiting.pop(name, []) + connect["pins"]
                if len(pins) < 2:
                    waiting[name] = [by_our_ref(pin) for pin in pins]
                    continue  # the op goes: its pin is connected with the net's second one
                connect["pins"] = pins
                on_net[name] = by_our_ref(pins[0])
            ops.append(op)
        transaction["ops"] = ops
        lines_out.append(json.dumps(transaction, ensure_ascii=False, sort_keys=True))
    if waiting:
        raise RuntimeError(f"{design.name}: nets with no name never got a second pin: {sorted(waiting)}")
    (design / "transactions.jsonl").write_text("\n".join(lines_out) + "\n", encoding="utf-8")
    return len(names)


def cmd_prepare(args: argparse.Namespace) -> int:
    work = Path(args.work).resolve()
    os.environ["KICAD_CLI"] = str(args.kicad_cli)
    rd.KICAD_CLI = str(args.kicad_cli)
    designs = work / "designs"
    if designs.exists():
        shutil.rmtree(designs)
    (work / "groups").mkdir(parents=True, exist_ok=True)
    rows = []
    failed = 0
    for project, root_name, sheets in rd.TABLE:
        dst = work / "projects" / project
        rd.copy_project(Path(args.demos) / project, dst)
        net = work / "netlists" / f"{project}.net"
        net.parent.mkdir(parents=True, exist_ok=True)
        ok, message = rd.export_netlist(dst / root_name, net, work)
        if not ok:
            rows.append(f"- {project}: netlist export failed: {message}")
            failed += 1
            continue
        netlist = rd.Netlist(net)
        lines: list[str] = []
        for sheet_file in sheets:
            name = Path(sheet_file).stem
            lines += groups_text(rd.Sheet(dst / sheet_file), netlist, name)
            result = subprocess.run(
                [
                    sys.executable,
                    str(SPIKE / "whole_sheet.py"),
                    str(dst),
                    str(net),
                    sheet_file,
                    str(designs / name),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            rows.append(f"- {name}: whole_sheet.py exit {result.returncode}")
            failed += result.returncode != 0
        (work / "groups" / f"{project}.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    beacon = designs / "beacon-like"
    shutil.copytree(BEACON, beacon)
    for design in sorted(p for p in designs.iterdir() if (p / "nets.tsv").exists()):
        pins = signal_net_pins(design / "nets.tsv")
        (design / "signal-nets.txt").write_text("\n".join(pins) + "\n", encoding="utf-8")
        if args.unnamed:
            demo_of = {}
            for line in (design / "parts.tsv").read_text(encoding="utf-8").splitlines()[1:]:
                columns = line.split("\t")
                demo_of[columns[1]] = columns[0]
            project = (
                "royalblue54L_feather"
                if design.name == "beacon-like"
                else next(p for p, _, s in rd.TABLE if design.name in {Path(x).stem for x in s})
            )
            if design.name == "beacon-like":  # the repo's files hold its nets with no name since M8b2-T4
                count = sum(1 for line in (design / "nets.tsv").read_text(encoding="utf-8").splitlines()
                            if line.split("\t")[1:2] and line.split("\t")[1].startswith("N$"))
                rows.append(f"- beacon-like: {count} nets with no name in its own files (Q99)")
                continue
            names = unnamed_nets(design, rd.Netlist(work / "netlists" / f"{project}.net"), demo_of)
            rows.append(f"- {design.name}: {make_unnamed(design, names, demo_of)} nets left unnamed (Q99)")
    write_summary(work, "prepare", rows, {"rows": rows, "failed": failed})
    return 1 if failed else 0


# ------------------------------------------------------------------------------------------------- reference
def script_counts(r: dict[str, Any]) -> dict[str, int]:
    return {
        "labels": r["labels"],
        "signal_nets": r["signal_nets"],
        "crossings": r["crossings"],
        "piece_wire_units": round(r["wire_in_pieces_mm"] * rd.U),
        "half_perimeter_units": round(r["hpwl_sum_mm"] * rd.U),
        "small_with_group": r["parts_with_group_v3"],
        "small_in_group": r["parts_in_group_v3"],
        "small_no_group": r["parts_no_group_v3"],
        "signal_pins": r["signal_pins"],
        "wired_signal_pins": r["signal_pins_wired"],
    }


def read_groups(path: Path) -> dict[str, dict[str, Any]]:
    """The Python third form's groups (groups/<project>.txt, written by `prepare`), by sheet: {"anchors": [...],
    "small": {ref: [anchors]}}."""
    groups: dict[str, dict[str, Any]] = {}
    current: dict[str, Any] | None = None
    for line in path.read_text(encoding="utf-8").splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] == "sheet":
            current = groups.setdefault(line[len("sheet ") :], {"anchors": [], "small": {}})
        elif current is not None and words[0] == "anchor":
            current["anchors"].append(words[1])
        elif current is not None and words[0] == "small":
            current["small"][words[1]] = words[2:]
    return groups


def compare_groups(name: str, python: dict[str, Any] | None, cpp: dict[str, Any] | None) -> list[str]:
    """T4's groups (the worker's "roles") against the Python third form, part for part: one row a
    difference."""
    if python is None or cpp is None:
        return [f"| {name} | groups | {'present' if python else 'missing'} | {'present' if cpp else 'missing'} |"]
    rows = []
    if python["anchors"] != cpp["anchors"]:
        rows.append(f"| {name} | anchors | {' '.join(python['anchors'])} | {' '.join(cpp['anchors'])} |")
    mine = {s["ref"]: s["group"] for s in cpp["small"]}
    for ref in sorted(set(python["small"]) | set(mine), key=rd.ref_key):
        if python["small"].get(ref) != mine.get(ref):
            rows.append(f"| {name} | group of {ref} | {python['small'].get(ref)} | {mine.get(ref)} |")
    rows += [f"| {name} | role of {s['ref']} | a role | none |" for s in cpp["small"] if not s.get("role")]
    return rows


def worker_env(out: Path) -> dict[str, str]:
    env = dict(os.environ)
    env["PERFBOARD_ENGINE_DATA"] = str(out / "engine-data")
    return env


def run_readability(
    worker: Path, root: Path, out_file: Path, env: dict[str, str], extra: list[str]
) -> list[dict[str, Any]]:
    result = subprocess.run(
        [str(worker), "readability", str(root), *extra], capture_output=True, text=True, env=env, check=False
    )
    out_file.write_text(result.stdout + result.stderr, encoding="utf-8")
    if result.returncode != 0:
        raise RuntimeError(f"readability of {root} exit {result.returncode}: {result.stderr.strip()[-300:]}")
    return [json.loads(line) for line in result.stdout.splitlines() if line.strip()]


def ratio(top: int, bottom: int, scale: float = 1.0) -> float | None:
    return None if bottom == 0 else scale * top / bottom


def cmd_reference(args: argparse.Namespace) -> int:
    work, out = Path(args.work).resolve(), Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    spike = {
        r["sheet"]: r for r in json.loads((SPIKE / "results.json").read_text(encoding="utf-8"))["sheets"]
    }
    env = worker_env(out)
    rows = ["| Sheet | Count | Python | C++ |", "|---|---|---|---|"]
    doc: dict[str, Any] = {"sheets": {}, "differences": 0}
    ours: dict[str, dict[str, Any]] = {}
    for project, root_name, sheets in rd.TABLE:
        reports = run_readability(
            args.worker,
            work / "projects" / project / root_name,
            out / f"{project}.jsonl",
            env,
            ["--overlaps"],
        )
        by_name = {r["sheet"]: r for r in reports}
        python_groups = read_groups(work / "groups" / f"{project}.txt")
        for sheet_file in sheets:
            name = Path(sheet_file).stem
            mine = by_name.get(name)
            want = script_counts(spike[name])
            if mine is None:
                if name in NOT_A_PAGE:
                    doc.setdefault("not_a_page", []).append(name)
                    rows.append(
                        f"| {name} | (all) | measured | not a page of its project (the lead's call) |"
                    )
                else:
                    doc["differences"] += 1
                    rows.append(f"| {name} | (all) | measured | missing from the worker's output |")
                continue
            got = {k: (mine["counts"][k] if mine else None) for k in want}
            ours[name] = got
            group_rows = compare_groups(name, python_groups.get(name), mine.get("roles"))
            doc["group_differences"] = doc.get("group_differences", 0) + len(group_rows)
            doc.setdefault("groups", {})[name] = {
                "small_parts": len(mine.get("roles", {}).get("small", [])),
                "differences": group_rows,
                "roles": sorted({s["role"] for s in mine.get("roles", {}).get("small", [])}),
            }
            rows += group_rows
            diffs = {k: (want[k], got[k]) for k in want if want[k] != got[k]}
            doc["sheets"][name] = {
                "python": want,
                "cpp": got,
                "overlaps": len(mine.get("overlaps", [])) if mine else None,
                "overlaps_whole_power": len(mine.get("overlaps_whole_power", [])) if mine else None,
                "kicad_split_pieces": mine["shown"]["kicad_split_pieces"] if mine else None,
                "mixed_net_pieces": mine["shown"]["mixed_net_pieces"] if mine else None,
            }
            doc["differences"] += len(diffs)
            rows += [f"| {name} | {k} | {a} | {b} |" for k, (a, b) in diffs.items()] or [
                f"| {name} | all 10 | equal | equal |"
            ]
    rows += [
        "",
        "H1 overlaps by KiCad's own boxes (shown, never judged; T2.5 rule 5: a power symbol's body and Value"
        " apart; in brackets with its whole box, B882), KiCad split pieces (must be 0):",
        "",
    ]
    rows += [
        f"- {n}: overlaps {s['overlaps']} ({s['overlaps_whole_power']}), split pieces {s['kicad_split_pieces']}"
        for n, s in doc["sheets"].items()
    ]
    # T2.2's tables against the C++ counts of the engineers' sheets.
    table_misses = []
    beacon = {k: ours["nRF54L15"][k] + ours["nPM1300"][k] for k in ours["nRF54L15"]}
    for name, table in T22_REVIEW.items():
        c = beacon if name == "beacon-like" else ours[name]
        measured = (
            (c["labels"], c["signal_nets"]),
            c["crossings"],
            (round(c["piece_wire_units"] / rd.U, 2), round(c["half_perimeter_units"] / rd.U, 2)),
            (c["small_in_group"], c["small_with_group"]),
            (c["wired_signal_pins"], c["signal_pins"]),
        )
        if measured != table:
            table_misses.append(f"{name}: table {table}, C++ {measured}")
    for name, printed in T22_OTHERS.items():
        if name not in ours:
            table_misses.append(f"{name}: not measured by the worker")
            continue
        c = ours[name]
        values = (
            ratio(c["labels"], c["signal_nets"]),
            ratio(c["crossings"], c["signal_nets"]),
            ratio(c["piece_wire_units"], c["half_perimeter_units"]),
            ratio(c["small_in_group"], c["small_with_group"], 100),
            ratio(c["wired_signal_pins"], c["signal_pins"], 100),
        )
        rounded = tuple(round(v, 3) if i < 3 else round(v, 1) for i, v in enumerate(values) if v is not None)
        if rounded != printed:
            table_misses.append(f"{name}: table {printed}, C++ {rounded}")
    doc["table_misses"] = table_misses
    rows += [
        "",
        f"T2.2's tables against the C++ counts: {len(table_misses)} misses",
        *[f"- {m}" for m in table_misses],
    ]
    groups_compared = sum(g["small_parts"] for g in doc.get("groups", {}).values())
    rows.insert(
        0,
        f"C++ against Python on {len(doc['sheets'])} sheets: {doc['differences']} differences; groups (T4's "
        f"FindSheetRoles against the Python third form): {groups_compared} small parts, "
        f"{doc.get('group_differences', 0)} differences\n",
    )
    write_summary(out, "reference", rows, doc)
    clean = doc["differences"] == 0 and doc.get("group_differences", 0) == 0 and not table_misses
    return 0 if clean else 1


# ---------------------------------------------------------------------------------------------------- layout
def cmd_layout(args: argparse.Namespace) -> int:
    work, out = Path(args.work).resolve(), Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    score = out / "layout.jsonl"
    score.unlink(missing_ok=True)
    folder = work / "designs"
    expected = []
    if folder.is_dir():
        expected = sorted(p.name for p in folder.iterdir() if (p / "transactions.jsonl").exists())
    if not expected:
        rows = [f"no design folder with a transactions.jsonl in {folder}: run `prepare` first"]
        write_summary(out, "layout", rows, {"designs": [], "exit": None, "error": rows[0]})
        return 1
    env = dict(os.environ, PERFBOARD_SCH_DESIGNS=str(folder), PERFBOARD_SCH_SCORE_OUT=str(score))
    result = subprocess.run(
        [str(args.test), "--gtest_filter=DesignScoreTest.*"],
        capture_output=True,
        text=True,
        env=env,
        check=False,
    )
    (out / "test.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    # A runner that wrote nothing (it did not start, or found no design) is a failure the summary names, not a
    # traceback.
    if not score.exists():
        rows = [f"runner exit {result.returncode}: it wrote no {score.name} (see {out / 'test.log'})"]
        write_summary(out, "layout", rows, {"designs": [], "exit": result.returncode, "error": rows[0]})
        return 1
    lines = read_jsonl(score)
    designs = [r for r in lines if "design" in r]
    found = sorted(d["design"] for d in designs)
    if found != expected:
        # One design line for each design folder, no more and no fewer.
        missing = sorted(set(expected) - set(found))
        extra = sorted(set(found) - set(expected) | {n for n in found if found.count(n) > 1})
        rows = [
            f"runner exit {result.returncode}: {score.name} holds {len(found)} design lines for "
            f"{len(expected)} design folders (missing: {', '.join(missing) or 'none'}; extra or twice: "
            f"{', '.join(extra) or 'none'}; see {out / 'test.log'})"
        ]
        write_summary(out, "layout", rows, {"designs": [], "exit": result.returncode, "error": rows[0]})
        return 1
    # Since M8b2-T6a-1 the runner scores the tidy sheet (T2.6 rule 10), so S2's counts of part 1's plain drawing
    # are no longer its answer (B584): the step shows the tidy sheet's counts and verdicts, and passes when the
    # runner's own checks (its "Done when" and the known misses) pass.
    rows = [
        f"runner exit {result.returncode} (DesignScoreTest: the tidy sheet's checks)",
        "",
        "| Design | Accepted | Refused | Layout | Findings | R4 (in group / with group) | R1 to R5 verdicts | Used (mm) |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for d in designs:
        used = "; ".join(f"{p['sheet'] or 'root'} {p['used_mm']}" for p in d.get("pages", []))
        layout = d["layout_refusal"].split(":")[0] if d["layout_refusal"] else "laid out"
        rows.append(
            f"| {d['design']} | {d['accepted']} | {d['refused']} | {layout} | {d['layout_findings']} | "
            f"{d['small_in_group']} / {d['small_with_group']} | {', '.join(d['verdicts'].values())} | {used} |"
        )
    write_summary(out, "layout", rows, {"designs": designs, "exit": result.returncode})
    return 0 if result.returncode == 0 else 1


# ------------------------------------------------------------------------------------------------------ ours
def cmd_ours(args: argparse.Namespace) -> int:
    work, out = Path(args.work).resolve(), Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    lines = read_jsonl(Path(args.layout))
    layout = {r["sheet"]: r for r in lines if "sheet" in r}
    scored = {r["design"] for r in lines if "design" in r}  # a design with no drawn sheet still has its line
    env = worker_env(out)
    rows = ["| Design/sheet | Count | runner (layout fill) | worker (KiCad fill) |", "|---|---|---|---|"]
    differences = 0
    compared = 0
    for design in sorted(p for p in (work / "designs").iterdir() if (p / "transactions.jsonl").exists()):
        saved = out / "saved" / design.name
        if saved.exists():
            shutil.rmtree(saved)
        run = subprocess.run(
            [str(args.worker), "run", "new", str(design / "transactions.jsonl"), "--save-copy", str(saved)],
            capture_output=True,
            text=True,
            env=env,
            check=False,
        )
        (out / f"{design.name}.run.log").write_text(run.stdout + run.stderr, encoding="utf-8")
        roots = sorted(p.with_suffix(".kicad_sch") for p in saved.glob("*.kicad_pro"))
        if run.returncode != 0 or not roots:
            rows.append(f"| {design.name} | run | exit {run.returncode} | no saved copy |")
            differences += 1
            continue
        reports = run_readability(
            args.worker,
            roots[0],
            out / f"{design.name}.jsonl",
            env,
            ["--signal-nets", str(design / "signal-nets.txt"), "--overlaps"],
        )
        by_stem = {r["sheet"]: r for r in reports}
        if design.name not in scored:
            differences += 1
            rows.append(f"| {design.name} | layout | no lines in layout.jsonl | - |")
        for key, mine in sorted(layout.items()):
            name, _, sheet = key.partition("/")
            if name != design.name:
                continue
            kicad = by_stem.get(safe_stem(sheet))
            compared += 1
            for part in ("counts", "shown"):
                for count, value in mine[part].items():
                    if part == "shown" and count in ("kicad_split_pieces", "area_width_nm", "area_height_nm"):
                        # the KiCad fill's own check; the area includes sheet symbols' boxes read apart
                        continue
                    other = kicad[part][count] if kicad else None
                    if other != value:
                        differences += 1
                        rows.append(f"| {key} | {count} | {value} | {other} |")
            if kicad and kicad["shown"]["kicad_split_pieces"]:
                differences += 1
                rows.append(f"| {key} | kicad_split_pieces | 0 | {kicad['shown']['kicad_split_pieces']} |")
    rows.insert(0, f"both fills on {compared} saved sheets: {differences} differences\n")
    write_summary(out, "ours", rows, {"differences": differences, "compared": compared})
    return 0 if differences == 0 and compared > 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = parser.add_subparsers(dest="step", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--work", required=True)
    p.add_argument("--kicad-cli", type=Path, required=True)
    p.add_argument("--unnamed", action="store_true")
    p.add_argument("--demos", default=str(DEMOS))
    p.set_defaults(run=cmd_prepare)
    r = sub.add_parser("reference")
    r.add_argument("--work", required=True)
    r.add_argument("--worker", type=Path, required=True)
    r.add_argument("--out", required=True)
    r.set_defaults(run=cmd_reference)
    lay = sub.add_parser("layout")
    lay.add_argument("--work", required=True)
    lay.add_argument("--test", type=Path, required=True)
    lay.add_argument("--out", required=True)
    lay.set_defaults(run=cmd_layout)
    o = sub.add_parser("ours")
    o.add_argument("--work", required=True)
    o.add_argument("--worker", type=Path, required=True)
    o.add_argument("--layout", required=True)
    o.add_argument("--out", required=True)
    o.set_defaults(run=cmd_ours)
    args = parser.parse_args()
    return int(args.run(args))


if __name__ == "__main__":
    sys.exit(main())
