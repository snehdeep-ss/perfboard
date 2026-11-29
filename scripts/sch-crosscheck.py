"""The judge of scripts/sch-crosscheck.sh (M8b-T3): exit checks 1 and 2 of the M8b plan on the files the script left
in build/sch-crosscheck/out/<project>/. Python 3 standard library only: python3 -I scripts/sch-crosscheck.py <dir>.

Run by the script with no --only, it also checks that all 16 folders and 35 projects were judged (--expect-all).

A project passes a check only if every part of it holds; a missing file or a failed run is a miss, never a pass. A
demo folder passes a check only if every project in it passes. Writes summary.md and summary.json into <dir>, prints
the summary, and exits 0 only if every folder judged passes both checks.

Exit check 1 (open and read): our netlist of the opened schematic equals kicad-cli's (no footprint table on either
side), compared by connectivity: each net as its set of REF.pin, as a multiset, names not compared (the atopile
spike's cmpnet.py way). Ours is KiCad's own netlist text of our load (`netlist --kicad-netlist`). Also: our
canonical netlist (the text our own reader made from that load) has the same nets of two pins or more, and every
pin, so the design the proof will use is the netlist KiCad wrote.

Exit check 2 (save), as set at gate G1 (the plan's G1 note):
  (i) B equals C byte for byte, every file (a file our KiCad wrote is a fixed point);
  (ii) A equals B, except in the sheet files exit check 2 names (as corrected on 2026-11-19: ALLOWED_FIRST_SAVE
      below), and there only in two kinds of line: in multichannel's channel_strip and multichannel_mixer and 19 of
      vme-wren's sheets, a (property "Field42" ...) or "Field42_<n>" inside (lib_symbols ...); in One-Air-Max's
      Battery-Holder, a (path ...) of R20 under a (project ...) of a symbol's (instances ...), and only one A has
      and B lacks (B517). Each file is compared with every such block taken out on both sides (and a (project ...)
      left with no path); the rest must be equal;
  (iii) A's netlist equals the original's (our canonical netlists, by connectivity);
  (iv) the source copy's files have the same sha256 before and after, and no lock file is left there or in A, B, C.
"""

import json
import os
import re
import sys
from collections import Counter

# The sheet files that may differ between A and B, by demo folder, and the one kind of line each may differ in: the
# plan's exit check 2 as corrected on 2026-11-19 (the G1 note named 4 of vme-wren's sheets, a list read short from the
# spike's judge; all 19 below hold an old library symbol with hidden texts, the same kind of line).
FIELD42 = "field42"
R20_PATH = "r20-path"
ALLOWED_FIRST_SAVE = {
    "multichannel": {"channel_strip.kicad_sch": FIELD42, "multichannel_mixer.kicad_sch": FIELD42},
    "vme-wren": {
        "clocks.kicad_sch": FIELD42,
        "fpga-config.kicad_sch": FIELD42,
        "fpga-hd-banks.kicad_sch": FIELD42,
        "fpga-hp-banks.kicad_sch": FIELD42,
        "fpga-mgts-power.kicad_sch": FIELD42,
        "fpga-mgts.kicad_sch": FIELD42,
        "fpga-mio.kicad_sch": FIELD42,
        "fpga-power-gnd.kicad_sch": FIELD42,
        "fpga-power.kicad_sch": FIELD42,
        "fpga-ps-ddr.kicad_sch": FIELD42,
        "io_driver.kicad_sch": FIELD42,
        "pcie_connector.kicad_sch": FIELD42,
        "power-supply-1.kicad_sch": FIELD42,
        "power-supply-3.kicad_sch": FIELD42,
        "user_interface.kicad_sch": FIELD42,
        "vme-wren.kicad_sch": FIELD42,
        "vme_interface.kicad_sch": FIELD42,
        "vme_p0.kicad_sch": FIELD42,
        "vme_p1_p2.kicad_sch": FIELD42,
    },
    "openair-max": {"Battery-Holder.kicad_sch": R20_PATH},
}
FIELD42_NAME = re.compile(r"^Field42(_\d+)?$")
EXPECTED_FOLDERS = 16  # the plan's table of 17, less one board no longer used since 2026-11 (BACKLOG B947)
EXPECTED_PROJECTS = 35
STEPS = ["netlist", "save-A", "netlist-A", "save-B", "save-C", "kicad-cli"]


# ---- reading ---------------------------------------------------------------------------------------------------


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def read_exit(path):
    text = read_text(path)
    try:
        return int(text.strip()) if text is not None else None
    except ValueError:
        return None


def read_folder(folder):
    """Every file under the folder by its path relative to it, with its bytes; None if the folder is missing."""
    if not os.path.isdir(folder):
        return None
    files = {}
    for dirpath, _, names in os.walk(folder):
        for name in names:
            full = os.path.join(dirpath, name)
            with open(full, "rb") as f:
                files[os.path.relpath(full, folder).replace(os.sep, "/")] = f.read()
    return files


# ---- s-expressions with their places in the text -------------------------------------------------------------

TOKEN = re.compile(r'\(|\)|"(?:\\.|[^"\\])*"|[^\s()"]+')


class Node:
    """One list of an s-expression text: where it starts and ends in the text (end: after its ')'), its items."""

    def __init__(self, start):
        self.start = start
        self.end = None
        self.items = []  # str (an atom or a string's text) or Node

    @property
    def head(self):
        return self.items[0] if self.items and isinstance(self.items[0], str) else None

    def arg(self, index=1):
        return self.items[index] if len(self.items) > index and isinstance(self.items[index], str) else None

    def children(self, head=None):
        return [i for i in self.items if isinstance(i, Node) and (head is None or i.head == head)]


def parse_spans(text):
    """The text's top-level lists, with their spans. Raises ValueError if the brackets don't match."""
    top = Node(0)
    stack = [top]
    for match in TOKEN.finditer(text):
        token = match.group(0)
        if token == "(":
            node = Node(match.start())
            stack[-1].items.append(node)
            stack.append(node)
        elif token == ")":
            if len(stack) == 1:
                raise ValueError("a ')' with no '('")
            stack.pop().end = match.end()
        elif token.startswith('"'):
            stack[-1].items.append(re.sub(r"\\(.)", r"\1", token[1:-1]))
        else:
            stack[-1].items.append(token)
    if len(stack) != 1:
        raise ValueError("a '(' with no ')'")
    return top.children()


def walk(node):
    yield node
    for child in node.children():
        yield from walk(child)


def without_spans(text, spans):
    """The text with each span taken out, with its line when the span stands alone on its lines."""
    pieces = []
    last = 0
    for start, end in sorted(spans):
        line_start = text.rfind("\n", 0, start) + 1
        if text[line_start:start].strip() == "":
            start = line_start
        line_end = text.find("\n", end)
        line_end = len(text) if line_end < 0 else line_end + 1
        if text[end:line_end].strip() == "":
            end = line_end
        if start < last:  # inside a span already taken out
            continue
        pieces.append(text[last:start])
        last = end
    pieces.append(text[last:])
    return "".join(pieces)


def field42_spans(roots):
    """Spans of every (property "Field42"...) or "Field42_<n>" inside (lib_symbols ...)."""
    spans = []
    for root in roots:
        for lib_symbols in (n for n in walk(root) if n.head == "lib_symbols"):
            for node in walk(lib_symbols):
                if node.head == "property" and FIELD42_NAME.match(node.arg() or ""):
                    spans.append((node.start, node.end))
    return spans


def r20_path_spans(roots):
    """Spans of every (path ...) of R20 under a (project ...) of an (instances ...); a (project ...) whose paths
    are all R20's is taken out whole."""
    spans = []
    for root in roots:
        for instances in (n for n in walk(root) if n.head == "instances"):
            for project in instances.children("project"):
                paths = project.children("path")
                r20 = [p for p in paths if any(r.arg() == "R20" for r in p.children("reference"))]
                if r20 and len(r20) == len(paths):
                    spans.append((project.start, project.end))
                else:
                    spans.extend((p.start, p.end) for p in r20)
    return spans


def r20_paths(text):
    """Every (path ...) of R20 under an (instances (project ...)), whitespace collapsed, as a Counter."""
    found = Counter()
    for root in parse_spans(text):
        for instances in (n for n in walk(root) if n.head == "instances"):
            for project in instances.children("project"):
                for path in project.children("path"):
                    if any(r.arg() == "R20" for r in path.children("reference")):
                        found[" ".join(text[path.start : path.end].split())] += 1
    return found


def same_but_allowed(a_text, b_text, kind):
    """(equal once the allowed blocks are out, how many blocks were taken out of A and of B). For R20's paths,
    also: every path B has, A has too (the first load keeps a stale path the second one prunes: B517); a path B
    has and A lacks is a miss."""
    finder = field42_spans if kind == FIELD42 else r20_path_spans
    a_spans = finder(parse_spans(a_text))
    b_spans = finder(parse_spans(b_text))
    equal = without_spans(a_text, a_spans) == without_spans(b_text, b_spans)
    if kind == R20_PATH and r20_paths(b_text) - r20_paths(a_text):
        equal = False
    return equal, len(a_spans), len(b_spans)


# ---- netlists --------------------------------------------------------------------------------------------------


def value_of(node, head):
    """The first argument of the node's first (head ...) child; None if it has none."""
    for child in node.children(head):
        return child.arg()
    return None


def kicad_nets(path):
    """KiCad's netlist text as a list of pin sets ('REF.pin'), one per net; None if missing or not a netlist."""
    text = read_text(path)
    if text is None:
        return None
    try:
        exports = [n for n in parse_spans(text) if n.head == "export"]
    except ValueError:
        return None
    if len(exports) != 1:
        return None
    nets = []
    for nets_node in exports[0].children("nets"):
        for net in nets_node.children("net"):
            pins = frozenset(f"{value_of(n, 'ref')}.{value_of(n, 'pin')}" for n in net.children("node"))
            if pins:
                nets.append(pins)
    return nets


def canonical_nets(path):
    """Our canonical netlist text (schematic/Netlist.hpp's ToCanonicalText) as a list of pin sets; None if
    missing. A line "<name>: <pins>"; the "no-connect: ..." line is not a net."""
    text = read_text(path)
    if text is None:
        return None
    nets = []
    for line in text.splitlines():
        if not line or line.startswith("no-connect: "):
            continue
        _, sep, pins = line.rpartition(": ")
        if not sep:
            return None
        nets.append(frozenset(pins.split()))
    return nets


def compare_nets(ours, theirs, what):
    """(equal, why) for two nets lists by connectivity (multisets of pin sets)."""
    if ours is None or theirs is None:
        return False, f"{what}: a netlist is missing ({'ours' if ours is None else 'the other'})"
    a, b = Counter(ours), Counter(theirs)
    if a == b:
        return True, f"{what}: {len(a)} nets equal"
    only_a, only_b = list((a - b).elements()), list((b - a).elements())
    pins_a = set().union(*a) if a else set()
    pins_b = set().union(*b) if b else set()
    why = f"{what}: {len(only_a)} nets only in ours, {len(only_b)} only in the other"
    if pins_a - pins_b:
        why += "; pins only in ours: " + ", ".join(sorted(pins_a - pins_b)[:8])
    if pins_b - pins_a:
        why += "; pins only in the other: " + ", ".join(sorted(pins_b - pins_a)[:8])
    if only_a:
        why += "; e.g. ours " + " ".join(sorted(only_a[0])[:6])
    return False, why


# ---- the checks ------------------------------------------------------------------------------------------------


def steps_ok(o, names):
    misses = []
    for name in names:
        code = read_exit(os.path.join(o, f"{name}.exit"))
        if code != 0:
            log = (read_text(os.path.join(o, f"{name}.log")) or "").strip().splitlines()
            misses.append(f"{name}: exit {code}" + (f" ({log[-1][:160]})" if log else ""))
    return misses


def check_open_and_read(o):
    misses = steps_ok(o, ["netlist", "kicad-cli"])
    if misses:
        return False, "; ".join(misses)
    ours_kicad = kicad_nets(os.path.join(o, "netlist.net"))
    ok, why = compare_nets(ours_kicad, kicad_nets(os.path.join(o, "kicad-cli.net")), "against kicad-cli")
    if not ok:
        return False, why
    canonical = canonical_nets(os.path.join(o, "netlist.txt"))
    if canonical is None:
        return False, "our canonical netlist is missing or malformed"
    joined_kicad = Counter(n for n in ours_kicad if len(n) >= 2)
    joined_ours = Counter(n for n in canonical if len(n) >= 2)
    all_kicad = set().union(*ours_kicad) if ours_kicad else set()
    all_ours = set().union(*canonical) if canonical else set()
    if joined_kicad != joined_ours or not all_kicad <= all_ours:
        return False, (
            f"our reader: {len(joined_ours)} joined nets against KiCad's {len(joined_kicad)}; "
            f"pins KiCad has and our design lacks: {', '.join(sorted(all_kicad - all_ours)[:8]) or 'none'}"
        )
    return True, why + f"; our design agrees ({len(joined_ours)} joined nets, {len(all_ours)} pins)"


def unnamed_kind(a_bytes, b_bytes):
    """For a file the G1 note does not name: whether it differs only in one of the two kinds anyway (shown, still a
    miss), so a reader can tell a wrong file list from a new kind of difference."""
    try:
        a_text, b_text = a_bytes.decode("utf-8"), b_bytes.decode("utf-8")
        for kind in (FIELD42, R20_PATH):
            if same_but_allowed(a_text, b_text, kind)[0]:
                return f" (it differs only in {kind} lines)"
    except (UnicodeDecodeError, ValueError):
        pass
    return " (and not only in field42 or r20-path lines)"


def first_save_differences(folder, a_files, b_files):
    """(misses, notes) for A against B by the G1 rule."""
    misses, notes = [], []
    if set(a_files) != set(b_files):
        misses.append("A and B hold different files: " + ", ".join(sorted(set(a_files) ^ set(b_files))))
        return misses, notes
    allowed = ALLOWED_FIRST_SAVE.get(folder, {})
    for name in sorted(a_files):
        if a_files[name] == b_files[name]:
            continue
        kind = allowed.get(os.path.basename(name))
        if kind is None:
            misses.append(f"{name} differs between A and B, and the G1 note allows no difference there"
                          + unnamed_kind(a_files[name], b_files[name]))
            continue
        try:
            equal, in_a, in_b = same_but_allowed(a_files[name].decode("utf-8"), b_files[name].decode("utf-8"), kind)
        except (UnicodeDecodeError, ValueError) as error:
            misses.append(f"{name}: can't be read as a schematic ({error})")
            continue
        if not equal:
            misses.append(f"{name} differs between A and B in more than the {kind} lines the G1 note allows")
        else:
            notes.append(f"{name}: differs only in {kind} lines ({in_a} blocks in A, {in_b} in B)")
    return misses, notes


def check_save(o, folder):
    misses = steps_ok(o, ["netlist", "save-A", "netlist-A", "save-B", "save-C"])
    if misses:
        return False, "; ".join(misses), []
    a, b, c = (read_folder(os.path.join(o, x)) for x in "ABC")
    if not a or not b or not c:
        return False, "a saved copy is missing or empty", []
    if b != c:
        differ = sorted(n for n in set(b) | set(c) if b.get(n) != c.get(n))
        misses.append("B and C differ: " + ", ".join(differ))
    first, notes = first_save_differences(folder, a, b)
    misses.extend(first)
    ok, why = compare_nets(
        canonical_nets(os.path.join(o, "netlist-A.txt")), canonical_nets(os.path.join(o, "netlist.txt")), "A's netlist"
    )
    if not ok:
        misses.append(why)
    before = read_text(os.path.join(o, "source-before.sha"))
    after = read_text(os.path.join(o, "source-after.sha"))
    if before is None or before != after or not before.strip():
        misses.append("the source's files changed (sha256 before and after differ, or were not taken)")
    locks = read_text(os.path.join(o, "source-locks.txt"))
    locks = "(the source's lock files were not listed)" if locks is None else locks.strip().replace("\n", ", ")
    locks_in_copies = sorted(
        f"{x}/{n}" for x, files in zip("ABC", (a, b, c), strict=True) for n in files if n.endswith(".lck")
    )
    if locks or locks_in_copies:
        misses.append("lock files left: " + ", ".join(([locks] if locks else []) + locks_in_copies))
    if misses:
        return False, "; ".join(misses), notes
    return True, f"B equals C ({len(b)} files); A equals B" + (" but for the allowed lines" if notes else ""), notes


# ---- the summary -----------------------------------------------------------------------------------------------


def main():
    args = sys.argv[1:]
    expect_all = "--expect-all" in args
    args = [a for a in args if a != "--expect-all"]
    if len(args) != 1:
        sys.exit("usage: python3 -I scripts/sch-crosscheck.py [--expect-all] build/sch-crosscheck")
    root = args[0]
    out = os.path.join(root, "out")
    projects = []
    with open(os.path.join(out, "projects.tsv"), encoding="utf-8") as f:
        for line in f:
            if line.strip():
                pid, folder, rootrel = line.rstrip("\n").split("\t")
                projects.append((pid, folder, rootrel))
    if not projects:
        sys.exit("sch-crosscheck: no project was run")

    rows = []
    for pid, folder, rootrel in projects:
        o = os.path.join(out, pid)
        ok1, why1 = check_open_and_read(o)
        ok2, why2, notes = check_save(o, folder)
        rows.append({"project": pid, "folder": folder, "root": rootrel, "check1": ok1, "check1_why": why1,
                     "check2": ok2, "check2_why": why2, "check2_notes": notes})

    folders = sorted({r["folder"] for r in rows})
    summary = {}
    for check in ("check1", "check2"):
        passed = [f for f in folders if all(r[check] for r in rows if r["folder"] == f)]
        summary[check] = {"passed": len(passed), "folders": len(folders),
                          "missed": [f for f in folders if f not in passed]}
    all_pass = not summary["check1"]["missed"] and not summary["check2"]["missed"]
    incomplete = ""
    if expect_all and (len(folders) != EXPECTED_FOLDERS or len(rows) != EXPECTED_PROJECTS):
        incomplete = (
            f"only {len(folders)} folders and {len(rows)} projects were judged, "
            f"not {EXPECTED_FOLDERS} and {EXPECTED_PROJECTS}"
        )
        all_pass = False

    lines = ["# Schematic cross-check (M8b-T3): exit checks 1 and 2", ""]
    lines.append(f"- Exit check 1 (open and read): **{summary['check1']['passed']} of {len(folders)}** folders")
    lines.append(f"- Exit check 2 (save, as set at G1): **{summary['check2']['passed']} of {len(folders)}** folders")
    lines.append(f"- {len(rows)} projects. Verdict: **{'pass' if all_pass else 'miss'}**")
    if incomplete:
        lines.append(f"- **Incomplete:** {incomplete}")
    lines.append("")
    misses = [r for r in rows if not (r["check1"] and r["check2"])]
    if misses:
        lines.append("## Every miss")
        for r in misses:
            if not r["check1"]:
                lines.append(f"- {r['project']} ({r['folder']}), check 1: {r['check1_why']}")
            if not r["check2"]:
                lines.append(f"- {r['project']} ({r['folder']}), check 2: {r['check2_why']}")
        lines.append("")
    lines.append("## Projects")
    lines.append("| Project | Folder | Check 1 | Check 2 |")
    lines.append("|---|---|---|---|")
    for r in rows:
        c1 = ("pass: " if r["check1"] else "**miss**: ") + r["check1_why"]
        c2 = ("pass: " if r["check2"] else "**miss**: ") + r["check2_why"]
        lines.append(f"| {r['project']} | {r['folder']} | {c1} | {c2} |")
    notes = [(r["project"], n) for r in rows for n in r["check2_notes"]]
    if notes:
        lines += ["", "## First-save differences allowed by the G1 note (shown)"]
        lines += [f"- {p}: {n}" for p, n in notes]

    text = "\n".join(lines) + "\n"
    with open(os.path.join(root, "summary.md"), "w", encoding="utf-8") as f:
        f.write(text)
    with open(os.path.join(root, "summary.json"), "w", encoding="utf-8") as f:
        json.dump({"summary": summary, "pass": all_pass, "incomplete": incomplete, "projects": rows}, f, indent=2)
        f.write("\n")
    print(text, end="")
    sys.exit(0 if all_pass else 1)


if __name__ == "__main__":
    main()
