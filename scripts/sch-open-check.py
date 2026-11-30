"""The judge of scripts/sch-open-check.sh (M8b3-T6, the core of exit check 4 of the M8b3 plan): schematics saved for
KiCad 10.0 and 9.0 by KiCad's own downgrade, opened by those releases' own kicad-cli. Python 3 standard library only:
python3 -I scripts/sch-open-check.py <dir>. It reads the files the script left in <dir>/items/<id>/ and the list
<dir>/items.tsv, writes summary.md and summary.json into <dir> and prints the summary.

For each schematic and each release, from the files only:
  - written: our `save-copy --kicad-target` ended with exit 0 (else KiCad's refusal or the error, from its log);
  - same bytes (10.0 only): the copy made again in a second process has the same files, byte for byte (by the
    sha256 the script took before the images ran: their kicad-cli writes a .kicad_prl beside the copy it reads);
  - opened: the release's `kicad-cli sch export netlist` and `kicad-cli sch erc` both ended with exit 0;
  - netlist equal: the release's netlist against ours (KiCad's own exporter in our process, on the schematic before
    the downgrade): the same parts (reference, value, footprint) and the same nets by connectivity (each net as its
    set of REF.pin, as a multiset; names not compared), read by scripts/sch-crosscheck.py's own functions;
  - ERC: the release's error and warning counts are shown, not judged (our KiCad's ERC is judged elsewhere).
Exit 0 when every made design's KiCad 10.0 copy (unnamed and named) and every named KiCad 9.0 copy is written,
opened and equal (and the unnamed ones the same bytes); 1 if one is not. The demos and the `before` rows (a named
copy's project file as it was before the fix) are counted and shown; the lead judges the demos against N7.
"""

import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_SPEC = importlib.util.spec_from_file_location("sch_crosscheck", os.path.join(HERE, "sch-crosscheck.py"))
cc = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(cc)

RELEASES = ("10.0", "9.0")


def kicad_parts(path):
    """The (reference, value, footprint) of every part of a KiCad netlist text, sorted; None if not a netlist."""
    text = cc.read_text(path)
    if text is None:
        return None
    try:
        exports = [n for n in cc.parse_spans(text) if n.head == "export"]
    except ValueError:
        return None
    if len(exports) != 1:
        return None
    parts = []
    for components in exports[0].children("components"):
        for comp in components.children("comp"):
            parts.append(
                (cc.value_of(comp, "ref"), cc.value_of(comp, "value") or "", cc.value_of(comp, "footprint") or "")
            )
    return sorted(parts)


def compare_parts(ours, theirs):
    if ours is None or theirs is None:
        return False, f"parts: a netlist is missing ({'ours' if ours is None else 'the release'})"
    if ours == theirs:
        return True, f"parts: {len(ours)} equal"
    only_ours = sorted(set(ours) - set(theirs))
    only_theirs = sorted(set(theirs) - set(ours))
    return False, (
        f"parts: {len(ours)} ours, {len(theirs)} the release's; only ours: {only_ours[:4]}; "
        f"only the release's: {only_theirs[:4]}"
    )


def last_error(log_path):
    """The log's last line that says why (an "error" line of our worker), shortened."""
    text = cc.read_text(log_path) or ""
    lines = [line for line in text.splitlines() if line.strip()]
    errors = [line for line in lines if line.startswith("error")]
    line = (errors or lines or ["(no log)"])[-1]
    return line if len(line) <= 400 else line[:400] + " ..."


def report_lines(log_path):
    """The `change:` lines our save-copy printed (KiCad's report)."""
    text = cc.read_text(log_path) or ""
    return [line[len("change: ") :] for line in text.splitlines() if line.startswith("change: ")]


def erc_counts(path):
    text = cc.read_text(path)
    if text is None:
        return None
    try:
        report = json.loads(text)
    except ValueError:
        return None
    counts = {"error": 0, "warning": 0}
    for sheet in report.get("sheets", []):
        for violation in sheet.get("violations", []):
            severity = violation.get("severity", "")
            if severity in counts:
                counts[severity] += 1
    return counts


def judge_release(o, release, ours_parts, ours_nets):
    row = {"release": release}
    save = cc.read_exit(os.path.join(o, f"save-{release}.exit"))
    row["written"] = save == 0
    row["changes"] = report_lines(os.path.join(o, f"save-{release}.log"))
    if not row["written"]:
        row["why_not_written"] = last_error(os.path.join(o, f"save-{release}.log"))
        row["ok"] = False
        return row
    # The hashes the script took before KiCad's own kicad-cli read the copy (a named copy is made once: none).
    if release == "10.0" and os.path.exists(os.path.join(o, "kicad-10.0-again.sha")):
        a = cc.read_text(os.path.join(o, "kicad-10.0.sha"))
        b = cc.read_text(os.path.join(o, "kicad-10.0-again.sha"))
        row["same_bytes"] = bool(a) and a == b
    netlist_exit = cc.read_exit(os.path.join(o, f"theirs-netlist-{release}.exit"))
    erc_exit = cc.read_exit(os.path.join(o, f"theirs-erc-{release}.exit"))
    row["netlist_exit"] = netlist_exit
    row["erc_exit"] = erc_exit
    row["opened"] = netlist_exit == 0 and erc_exit == 0
    if netlist_exit != 0:
        row["why_not_opened"] = last_error(os.path.join(o, f"theirs-netlist-{release}.log"))
    parts_ok, parts_why = compare_parts(ours_parts, kicad_parts(os.path.join(o, f"theirs-{release}.net")))
    nets_ok, nets_why = cc.compare_nets(ours_nets, cc.kicad_nets(os.path.join(o, f"theirs-{release}.net")), "nets")
    row["parts"] = parts_why
    row["nets"] = nets_why
    row["netlist_equal"] = parts_ok and nets_ok
    row["erc"] = erc_counts(os.path.join(o, f"theirs-erc-{release}.json"))
    row["ok"] = row["opened"] and row["netlist_equal"] and row.get("same_bytes", True)
    return row


def main():
    if len(sys.argv) != 2:
        print("usage: python3 -I scripts/sch-open-check.py <dir>", file=sys.stderr)
        sys.exit(2)
    top = sys.argv[1]
    items = []
    with open(os.path.join(top, "items.tsv"), encoding="utf-8") as f:
        for line in f:
            if line.strip():
                ident, kind, name = line.rstrip("\n").split("\t")
                items.append((ident, kind, name))
    rows = []
    for ident, kind, name in items:
        o = os.path.join(top, "items", ident)
        ours_ok = cc.read_exit(os.path.join(o, "netlist.exit")) == 0
        ours_parts = kicad_parts(os.path.join(o, "ours.net")) if ours_ok else None
        ours_nets = cc.kicad_nets(os.path.join(o, "ours.net")) if ours_ok else None
        row = {"id": ident, "kind": kind, "root": name, "ours_netlist": ours_ok}
        row["releases"] = {release: judge_release(o, release, ours_parts, ours_nets) for release in RELEASES}
        rows.append(row)

    versions = {}
    for release in RELEASES:
        text = cc.read_text(os.path.join(top, f"kicad-cli-{release}.txt"))
        versions[release] = (text or "").strip().splitlines()[-1:] or ["?"]

    def count(kind, release, key):
        return sum(1 for r in rows if r["kind"] == kind and r["releases"][release].get(key))

    lines = ["# Schematics saved for KiCad 10.0 and 9.0, opened in their own images (M8b3-T6)", ""]
    lines.append(f"kicad-cli in the images: 10.0: {versions['10.0'][0]}; 9.0: {versions['9.0'][0]}")
    lines.append("")
    lines.append("| | schematics | written | same bytes | opened (netlist and ERC exit 0) | netlist equal |")
    lines.append("|---|---|---|---|---|---|")
    for kind in ("made", "named", "before", "demo"):
        total = sum(1 for r in rows if r["kind"] == kind)
        if not total:
            continue
        for release in RELEASES:
            same = str(count(kind, release, "same_bytes")) if release == "10.0" and kind in ("made", "demo") else "-"
            lines.append(
                f"| {kind}, KiCad {release} | {total} | {count(kind, release, 'written')} | {same} | "
                f"{count(kind, release, 'opened')} | {count(kind, release, 'netlist_equal')} |"
            )
    lines += ["", "## Each schematic", ""]
    for r in rows:
        for release in RELEASES:
            x = r["releases"][release]
            if not x["written"]:
                state = f"NOT WRITTEN: {x['why_not_written']}"
            else:
                state = (
                    f"{'ok' if x['ok'] else 'MISS'}; opened {x['opened']} (netlist exit {x['netlist_exit']}, "
                    f"erc exit {x['erc_exit']}); {x['parts']}; {x['nets']}; ERC {x['erc']}"
                )
                if "same_bytes" in x:
                    state += f"; same bytes {x['same_bytes']}"
                if "why_not_opened" in x:
                    state += f"; why: {x['why_not_opened']}"
            changes = f" (KiCad's report: {'; '.join(x['changes'])})" if x["changes"] else ""
            lines.append(f"- {r['id']} for {release}: {state}{changes}")
    judged = [(r, "10.0") for r in rows if r["kind"] in ("made", "named")]
    judged += [(r, "9.0") for r in rows if r["kind"] == "named"]
    passed = bool(judged) and all(r["releases"][rel]["written"] and r["releases"][rel]["ok"] for r, rel in judged)
    lines += [
        "",
        f"Made designs (unnamed and named, KiCad 10.0; named, KiCad 9.0): {'PASS' if passed else 'MISS'} "
        f"({len(judged)} copies). The rows `before` show the named copies as the engine wrote them before the fix.",
    ]
    text = "\n".join(lines) + "\n"
    with open(os.path.join(top, "summary.md"), "w", encoding="utf-8") as f:
        f.write(text)
    with open(os.path.join(top, "summary.json"), "w", encoding="utf-8") as f:
        json.dump({"rows": rows, "kicad_cli": versions, "made_pass": passed}, f, indent=1)
    print(text)
    sys.exit(0 if passed else 1)


if __name__ == "__main__":
    main()
