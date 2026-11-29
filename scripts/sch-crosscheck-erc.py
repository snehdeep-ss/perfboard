"""The judge of scripts/sch-crosscheck.sh --erc (M8b-T4): exit check 3 of the M8b plan on the files the script left in
build/sch-crosscheck-erc/out/<project>/. Python 3 standard library only:
python3 -I scripts/sch-crosscheck-erc.py [--expect-all] <dir>.

Run by the script with no --only, it also checks that all 16 folders and 35 projects were judged (--expect-all).

Exit check 3 (ERC): our ERC (`perfboard-schematic erc`) against `kicad-cli sch erc --format json --severity-all` (our
pin, an empty config, on copies). A project passes only if all of these hold; a missing file or a failed run is a
miss, never a pass:
  (i) the counts by (type, severity, excluded) are equal, except for a type our report lists in
      engine_skipped_rules (the checks that need the footprint service, the plan's K7): there ours may be lower
      than kicad-cli's (the check did not run), never higher; such a difference is allowed, and shown. Our counts
      are taken twice, and both must agree: from our report's own `counts` and `excluded_counts` (errors and
      warnings apart, per type) and from its findings one by one;
  (ii) every type in engine_skipped_rules is one of K7's three (footprint_link_issues, pin_map_bad_pad,
      pin_map_unmapped_pin);
  (iii) the checks the project switches off are kicad-cli's: our disabled_rules equal its ignored_checks keys;
  (iv) two runs of ours (two processes) wrote the same bytes;
  (v) the source copy's files have the same sha256 before and after, and no lock file is left there.
A demo folder passes only if every project in it passes. Writes summary.md and summary.json into <dir>, prints the
summary, and exits 0 only if every folder judged passes.
"""

import json
import os
import sys
from collections import Counter

EXPECTED_FOLDERS = 16  # the plan's table of 17, less one board no longer used since 2026-11 (BACKLOG B947)
EXPECTED_PROJECTS = 35
K7_CHECKS = {"footprint_link_issues", "pin_map_bad_pad", "pin_map_unmapped_pin"}


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def read_bytes(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def read_json(path):
    text = read_text(path)
    if text is None:
        return None
    try:
        return json.loads(text)
    except ValueError:
        return None


def read_exit(path):
    text = read_text(path)
    try:
        return int(text.strip()) if text is not None else None
    except ValueError:
        return None


def our_counts(report):
    counts = Counter()
    for key, excluded in (("findings", False), ("excluded_findings", True)):
        for finding in report.get(key, []):
            counts[(finding.get("type", "?"), finding.get("severity", "?"), excluded)] += 1
    return counts


def our_reported_counts(report):
    """Our report's own counts lists, as (type, severity, excluded) -> count; zero counts left out."""
    counts = Counter()
    for key, excluded in (("counts", False), ("excluded_counts", True)):
        for row in report.get(key, []):
            for severity in ("error", "warning"):
                n = row.get(severity + "s", 0)
                if n:
                    counts[(row.get("type", "?"), severity, excluded)] += n
    return counts


def cli_counts(report):
    counts = Counter()
    for sheet in report.get("sheets", []):
        for violation in sheet.get("violations", []):
            key = (violation.get("type", "?"), violation.get("severity", "?"), bool(violation.get("excluded", False)))
            counts[key] += 1
    return counts


def show(key, a, b):
    t, s, e = key
    return f"{t}/{s}{'/excluded' if e else ''} {a[key]} ours, {b[key]} kicad-cli"


def judge(o):
    """(passed, why, allowed differences, our total, kicad-cli's total)."""
    misses = []
    for step in ("erc-1", "erc-2", "kicad-cli"):
        code = read_exit(os.path.join(o, f"{step}.exit"))
        if code != 0:
            log = (read_text(os.path.join(o, f"{step}.log")) or "").strip().splitlines()
            misses.append(f"{step}: exit {code}" + (f" ({log[-1][:160]})" if log else ""))
    ours = read_json(os.path.join(o, "erc-1.json"))
    theirs = read_json(os.path.join(o, "kicad-cli.json"))
    if ours is None or theirs is None:
        misses.append("a report is missing or not JSON (" + ", ".join(
            n for n, v in (("ours", ours), ("kicad-cli", theirs)) if v is None) + ")")
        return False, "; ".join(misses), [], None, None

    skipped = {c.get("type") for c in ours.get("engine_skipped_rules", [])}
    if skipped - K7_CHECKS:
        misses.append("engine_skipped_rules names a check K7 does not: " + ", ".join(sorted(skipped - K7_CHECKS)))
    a, b = our_counts(ours), cli_counts(theirs)
    reported = our_reported_counts(ours)
    if reported != a:
        misses.append("our report's counts lists do not match its findings: "
                      + "; ".join(f"{k}: {reported[k]} listed, {a[k]} found"
                                  for k in sorted(set(a) | set(reported)) if a[k] != reported[k]))
    differ = sorted(k for k in set(a) | set(b) if a[k] != b[k])
    allowed = [show(k, a, b) for k in differ if k[0] in skipped and a[k] <= b[k]]
    other = [show(k, a, b) for k in differ if not (k[0] in skipped and a[k] <= b[k])]
    if other:
        misses.append("counts differ: " + "; ".join(other))

    ours_disabled = sorted(ours.get("disabled_rules", []))
    cli_disabled = sorted(c.get("key", "?") for c in theirs.get("ignored_checks", []))
    if ours_disabled != cli_disabled:
        misses.append(f"checks switched off: ours {ours_disabled}, kicad-cli's {cli_disabled}")

    first, second = read_bytes(os.path.join(o, "erc-1.json")), read_bytes(os.path.join(o, "erc-2.json"))
    if first is None or first != second:
        misses.append("two runs of ours wrote different reports")

    before = read_text(os.path.join(o, "source-before.sha"))
    after = read_text(os.path.join(o, "source-after.sha"))
    if before is None or before != after or not before.strip():
        misses.append("the source's files changed (sha256 before and after differ, or were not taken)")
    locks = read_text(os.path.join(o, "source-locks.txt"))
    if locks is None or locks.strip():
        misses.append("lock files left in the source: " + (locks.strip() if locks else "(not listed)"))

    total_a, total_b = sum(a.values()), sum(b.values())
    why = f"{total_a} ours, {total_b} kicad-cli; {len(set(a))} type rows"
    if misses:
        return False, why + "; " + "; ".join(misses), allowed, total_a, total_b
    return True, why, allowed, total_a, total_b


def main():
    args = sys.argv[1:]
    expect_all = "--expect-all" in args
    args = [a for a in args if a != "--expect-all"]
    if len(args) != 1:
        sys.exit("usage: python3 -I scripts/sch-crosscheck-erc.py [--expect-all] build/sch-crosscheck-erc")
    root = args[0]
    out = os.path.join(root, "out")
    projects = []
    with open(os.path.join(out, "projects.tsv"), encoding="utf-8") as f:
        for line in f:
            if line.strip():
                pid, folder, rootrel = line.rstrip("\n").split("\t")
                projects.append((pid, folder, rootrel))
    if not projects:
        sys.exit("sch-crosscheck-erc: no project was run")

    rows = []
    for pid, folder, rootrel in projects:
        ok, why, allowed, total_ours, total_cli = judge(os.path.join(out, pid))
        rows.append({"project": pid, "folder": folder, "root": rootrel, "pass": ok, "why": why,
                     "allowed_differences": allowed, "ours": total_ours, "kicad_cli": total_cli})

    folders = sorted({r["folder"] for r in rows})
    passed = [f for f in folders if all(r["pass"] for r in rows if r["folder"] == f)]
    all_pass = len(passed) == len(folders)
    incomplete = ""
    if expect_all and (len(folders) != EXPECTED_FOLDERS or len(rows) != EXPECTED_PROJECTS):
        incomplete = (
            f"only {len(folders)} folders and {len(rows)} projects were judged, "
            f"not {EXPECTED_FOLDERS} and {EXPECTED_PROJECTS}"
        )
        all_pass = False

    lines = ["# Schematic cross-check (M8b-T4): exit check 3 (ERC)", ""]
    lines.append(f"- Exit check 3 (ERC against kicad-cli): **{len(passed)} of {len(folders)}** folders")
    lines.append(f"- {len(rows)} projects. Verdict: **{'pass' if all_pass else 'miss'}**")
    if incomplete:
        lines.append(f"- **Incomplete:** {incomplete}")
    lines.append("")
    misses = [r for r in rows if not r["pass"]]
    if misses:
        lines.append("## Every miss")
        lines += [f"- {r['project']} ({r['folder']}): {r['why']}" for r in misses]
        lines.append("")
    lines.append("## Projects")
    lines.append("| Project | Folder | Exit check 3 | Allowed differences (checks the engine lists as skipped) |")
    lines.append("|---|---|---|---|")
    for r in rows:
        verdict = ("pass: " if r["pass"] else "**miss**: ") + r["why"]
        lines.append(f"| {r['project']} | {r['folder']} | {verdict} | {'; '.join(r['allowed_differences']) or '-'} |")

    text = "\n".join(lines) + "\n"
    with open(os.path.join(root, "summary.md"), "w", encoding="utf-8") as f:
        f.write(text)
    with open(os.path.join(root, "summary.json"), "w", encoding="utf-8") as f:
        json.dump({"passed": len(passed), "folders": len(folders), "missed": [f for f in folders if f not in passed],
                   "pass": all_pass, "incomplete": incomplete, "projects": rows}, f, indent=2)
        f.write("\n")
    print(text, end="")
    sys.exit(0 if all_pass else 1)


if __name__ == "__main__":
    main()
