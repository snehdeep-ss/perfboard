"""The judge of scripts/sch-exit-check4.sh (M8b-T10): exit check 4 of the M8b plan
(docs/plan/milestones/M8b-schematic-engine.md, "Exit checks", with its ERC part as the user's Q71 a set it) on the
files the script left in its output folder. Python 3 standard library only:
python3 -I scripts/sch-exit-check4.py <out dir> <tests/schematics/beacon-like>.

The folder holds: run.log (the worker's `run new transactions.jsonl --journal --save-copy` output: one JSON line a
request, then "saved:" and "file:" lines) and run.exit; journal.jsonl; erc.json, erc.log, erc.exit (our `erc` on
copy A of the saved project); kicad-cli.json, kicad-cli.log, kicad-cli.exit (`kicad-cli sch erc --format json
--severity-all` on copy B).

It judges three parts; a missing file or a failed run is a miss, never a pass:
  (a) the proof after every transaction: as many answer lines as transactions in the file (11), each accepted,
      with no refusal and no proof findings, revisions 1, 2, ... in turn; the journal has one entry each;
  (b) our ERC errors are exactly the 7 of BACKLOG B529 (allowed by Q71 a), each once, and no other error (an
      excluded error counts as another error). How a finding's items are matched:
        - a part's pin: by its reference and pin, "U3.15";
        - a power symbol's pin (#PWRnn): by the net it stands for, read from the journal's last layout text
          (`item power_symbol ... "<net>" "#PWRnn"`), checked against KiCad's own item description, whose pin name
          is the net's name (the engine makes each power symbol with one hidden power_in pin named after its net:
          "Symbol #PWR01 Hidden pin 1 [VDD, Power input, Line]"); the two must agree;
        - a PWR_FLAG's pin (#FLGnn): by the net the run's answers name for it (`pwr_flags`: net and reference);
        - `power_pin_not_driven` is matched by its net alone: KiCad marks the first power_in pin of the undriven
          net, which may be a power symbol's or a part's (a part's pin gets its net from expected-netlist.txt);
          the verdict says which it was;
        - anything else (a label, a wire, ...) matches nothing.
      Also: engine_skipped_rules names only K7's three checks, and the checks switched off are only KiCad's own
      defaults for a new project (shown);
  (c) kicad-cli's errors equal ours by type and count; its warnings equal ours by type and count, except for a type
      ours lists in engine_skipped_rules, where ours may be lower (the check did not run), never higher; the checks
      switched off equal kicad-cli's ignored_checks.
Writes verdict.txt and verdict.json into the folder, prints the verdict, exits 0 only if (a), (b) and (c) pass.
"""

import json
import os
import re
import sys
from collections import Counter

K7_CHECKS = {"footprint_link_issues", "pin_map_bad_pad", "pin_map_unmapped_pin"}
# KiCad's own defaults for a new project (eeschema/erc/erc_settings.cpp: the checks set to RPT_SEVERITY_IGNORE).
KICAD_DEFAULT_OFF = {"four_way_junction", "single_global_label", "simulation_model_issue", "footprint_filter"}

# The 7 errors of B529 (the T6 notes and tests/schematics/beacon-like/README.md), allowed by Q71 a.
# ("items", type, the items' keys, cause) or ("net", type, the net, cause).
ALLOWED = [
    ("items", "pin_not_driven", (("pin", "U3.15"),), "SHPHLD: an input whose driver was cut away"),
    ("items", "pin_not_driven", (("pin", "U1.K3"),), "SWD_TRG.SWDCLK: an input whose driver was cut away"),
    ("items", "pin_to_pin", (("pin", "U3.1"), ("pin", "U3.20")), "VSYS: two power_out pins, in KiCad's demo"),
    ("items", "pin_to_pin", (("pin", "U3.29"), ("pin", "U3.31")), "GND: two outputs of U3 tied to GND, in KiCad's demo"),
    ("items", "pin_to_pin", (("flag", "GND"), ("pin", "U3.31")), "GND: our PWR_FLAG (power_out) against U3's output"),
    ("net", "power_pin_not_driven", "USB.VBUS", "USB.VBUS: nothing in the cut feeds it"),
    ("net", "power_pin_not_driven", "VDD", "VDD: fed only through the solder jumper JP1, in KiCad's demo"),
]

LAYOUT_ITEM = re.compile(r'^item (\S+) ((?:"(?:[^"\\]|\\.)*" ?){3})(\S+) ("(?:[^"\\]|\\.)*") ("(?:[^"\\]|\\.)*")')
DESCRIPTION_PIN_NAME = re.compile(r"\b[Pp]in \S+ \[([^,\]]*),")


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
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


def unquote(text):
    """A layout text's quoted word back to its text (\\" \\\\ \\xHH)."""
    body = text[1:-1]
    return re.sub(r'\\x([0-9A-F]{2})|\\(.)', lambda m: chr(int(m.group(1), 16)) if m.group(1) else m.group(2), body)


def count_transactions(path):
    text = read_text(path) or ""
    return sum(1 for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#"))


def pin_nets(path):
    """expected-netlist.txt: "NET: REF.pin REF.pin" lines -> {"REF.pin": NET}."""
    nets = {}
    for line in (read_text(path) or "").splitlines():
        if ":" not in line or line.startswith("no-connect:"):
            continue
        name, _, pins = line.rpartition(":")  # a pin ("U1.K3") has no colon; a net's name may
        name = re.sub(r" \(also .*\)$", "", name)
        for pin in pins.split():
            nets[pin] = name
    return nets


def last_layout(journal_text):
    lines = [line for line in (journal_text or "").splitlines() if line.strip()]
    if len(lines) < 2:
        return None, 0
    try:
        last = json.loads(lines[-1])
        return last["after"]["layout"], len(lines) - 1
    except (ValueError, KeyError, TypeError):
        return None, len(lines) - 1


def power_symbols(layout):
    """The layout's power symbols: {"#PWRnn": net}."""
    found = {}
    for line in (layout or "").splitlines():
        m = LAYOUT_ITEM.match(line)
        if m and m.group(1) == "power_symbol":
            found[unquote(m.group(5))] = unquote(m.group(4))
    return found


def check_proof(out, transactions_file):
    """Part (a): (passed, lines, flags {"#FLGnn": net})."""
    misses = []
    expected = count_transactions(transactions_file)
    code = read_exit(os.path.join(out, "run.exit"))
    if code != 0:
        misses.append(f"the run's exit is {code}")
    answers, flags = [], {}
    saved = False
    for line in (read_text(os.path.join(out, "run.log")) or "").splitlines():
        if line.startswith("saved: "):
            saved = True
        if not line.startswith("{"):
            continue
        try:
            answer = json.loads(line)
        except ValueError:
            continue
        if "transaction" in answer:
            answers.append(answer)
            for flag in answer.get("pwr_flags", []):
                flags[flag.get("reference", "?")] = flag.get("net", "?")
    proved = 0
    for index, answer in enumerate(answers, start=1):
        bad = []
        if answer.get("transaction") != index:
            bad.append(f"numbered {answer.get('transaction')}")
        if answer.get("accepted") is not True:
            bad.append("refused")
        if answer.get("revision") != index:
            bad.append(f"revision {answer.get('revision')}")
        if "refusal" in answer:
            bad.append(f"refusal {answer['refusal'].get('code', '?')}: {answer['refusal'].get('message', '')[:160]}")
        if answer.get("findings"):
            bad.append("proof findings: " + "; ".join(f.get("text", "?")[:120] for f in answer["findings"][:3]))
        if bad:
            misses.append(f"transaction {index}: " + ", ".join(bad))
        else:
            proved += 1
    if expected == 0:
        misses.append("transactions.jsonl holds no transaction")
    if len(answers) != expected:
        misses.append(f"{len(answers)} answers for {expected} transactions")
    if not saved:
        misses.append("the run printed no 'saved:' line")
    _, entries = last_layout(read_text(os.path.join(out, "journal.jsonl")))
    if entries != expected:
        misses.append(f"the journal has {entries} entries, not {expected}")
    lines = [f"(a) the proof: {proved} of {expected} transactions accepted and proved"]
    lines += [f"    miss: {m}" for m in misses]
    return not misses and proved == expected, lines, flags


def item_key(item, symbols, flags, problems):
    kind, ref, pin = item.get("kind", ""), item.get("ref", ""), item.get("pin", "")
    if kind != "pin":
        return ("other", kind, item.get("text") or item.get("sheet_name") or item.get("description", ""))
    if ref.startswith("#PWR"):
        m = DESCRIPTION_PIN_NAME.search(item.get("description", ""))
        from_description = m.group(1) if m else None
        from_layout = symbols.get(ref)
        if from_layout is not None and from_description is not None and from_layout != from_description:
            problems.append(f"{ref}: the layout says net {from_layout}, KiCad's description {from_description}")
            return ("unresolved", ref, "")
        net = from_layout if from_layout is not None else from_description
        if net is None:
            problems.append(f"{ref}: its net is in neither the layout nor KiCad's description")
            return ("unresolved", ref, "")
        return ("power", net)
    if ref.startswith("#FLG"):
        if ref not in flags:
            problems.append(f"{ref}: no answer names this PWR_FLAG's net")
            return ("unresolved", ref, "")
        return ("flag", flags[ref])
    return ("pin", f"{ref}.{pin}")


def show_items(keys):
    return " + ".join(k[1] if k[0] == "pin" else f"{k[0]} {k[1]}" for k in keys)


def check_errors(ours, symbols, flags, nets):
    """Part (b): (passed, lines)."""
    misses, problems, lines = [], [], []
    errors = [f for f in ours.get("findings", []) if f.get("severity") == "error"]
    excluded = [f for f in ours.get("excluded_findings", []) if f.get("severity") == "error"]
    if excluded:
        misses.append(f"{len(excluded)} excluded errors (" + ", ".join(sorted({f.get('type', '?') for f in excluded}))
                      + "): an exclusion may not hide one")
    left = list(range(len(ALLOWED)))
    for finding in errors:
        keys = tuple(sorted(item_key(i, symbols, flags, problems) for i in finding.get("items", [])))
        ftype = finding.get("type", "?")
        hit = None
        for n in left:
            how, atype, want, _ = ALLOWED[n]
            if atype != ftype:
                continue
            if how == "items" and keys == want:
                hit = (n, show_items(keys))
            elif how == "net" and len(keys) == 1:
                key = keys[0]
                net = key[1] if key[0] in ("power", "flag") else nets.get(key[1]) if key[0] == "pin" else None
                if net == want:
                    where = f"power symbol on {net}" if key[0] == "power" else show_items(keys) + f" on {net}"
                    hit = (n, where)
            if hit:
                break
        if hit:
            left.remove(hit[0])
            lines.append(f"    allowed: {ftype} {hit[1]} ({ALLOWED[hit[0]][3]})")
        else:
            misses.append(f"an error not in B529: {ftype} on {finding.get('sheet', '?')}: {show_items(keys) or '(no items)'}"
                          f" [{'; '.join(i.get('description', '') for i in finding.get('items', []))[:200]}]")
    for n in left:
        how, atype, want, cause = ALLOWED[n]
        misses.append(f"B529's {atype} {show_items(want) if how == 'items' else 'on ' + want} not found ({cause})")
    misses += [f"item: {p}" for p in problems]
    skipped = {c.get("type") for c in ours.get("engine_skipped_rules", [])}
    if skipped - K7_CHECKS:
        misses.append("engine_skipped_rules names a check K7 does not: " + ", ".join(sorted(skipped - K7_CHECKS)))
    disabled = set(ours.get("disabled_rules", []))
    if disabled - KICAD_DEFAULT_OFF:
        misses.append("checks switched off beyond KiCad's defaults: " + ", ".join(sorted(disabled - KICAD_DEFAULT_OFF)))
    head = [f"(b) our ERC: {len(errors)} errors, {len(ALLOWED) - len(left)} of the 7 of B529 matched;"
            f" {ours.get('warnings', '?')} warnings",
            f"    skipped (K7): {', '.join(sorted(skipped)) or '-'}; switched off (KiCad's defaults): "
            f"{', '.join(sorted(disabled)) or '-'}"]
    return not misses, head + lines + [f"    miss: {m}" for m in misses]


def counts_ours(report):
    counts = Counter()
    for key, excluded in (("findings", False), ("excluded_findings", True)):
        for f in report.get(key, []):
            counts[(f.get("type", "?"), f.get("severity", "?"), excluded)] += 1
    return counts


def counts_cli(report):
    counts = Counter()
    for sheet in report.get("sheets", []):
        for v in sheet.get("violations", []):
            counts[(v.get("type", "?"), v.get("severity", "?"), bool(v.get("excluded", False)))] += 1
    return counts


def check_kicad_cli(ours, theirs):
    """Part (c): (passed, lines)."""
    misses, allowed = [], []
    skipped = {c.get("type") for c in ours.get("engine_skipped_rules", [])}
    a, b = counts_ours(ours), counts_cli(theirs)
    for key in sorted(set(a) | set(b)):
        if a[key] == b[key]:
            continue
        t, s, e = key
        shown = f"{t}/{s}{'/excluded' if e else ''}: {a[key]} ours, {b[key]} kicad-cli"
        if s == "warning" and t in skipped and a[key] <= b[key]:
            allowed.append(shown)
        else:
            misses.append(shown)
    ours_off = sorted(ours.get("disabled_rules", []))
    cli_off = sorted(c.get("key", "?") for c in theirs.get("ignored_checks", []))
    if ours_off != cli_off:
        misses.append(f"checks switched off: ours {ours_off}, kicad-cli's {cli_off}")
    errors = lambda c: sum(n for (t, s, e), n in c.items() if s == "error")  # noqa: E731
    warnings = lambda c: sum(n for (t, s, e), n in c.items() if s == "warning")  # noqa: E731
    lines = [f"(c) kicad-cli: {errors(b)} errors, {warnings(b)} warnings; ours {errors(a)} and {warnings(a)}"]
    lines += [f"    allowed (skipped check): {x}" for x in allowed]
    lines += [f"    miss: {m}" for m in misses]
    return not misses, lines


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: python3 -I scripts/sch-exit-check4.py <out dir> <tests/schematics/beacon-like>")
    out, design = sys.argv[1], sys.argv[2]
    ok_a, lines_a, flags = check_proof(out, os.path.join(design, "transactions.jsonl"))
    layout, _ = last_layout(read_text(os.path.join(out, "journal.jsonl")))
    symbols = power_symbols(layout)
    nets = pin_nets(os.path.join(design, "expected-netlist.txt"))

    runs = []
    for step in ("erc", "kicad-cli"):
        code = read_exit(os.path.join(out, f"{step}.exit"))
        if code != 0:
            log = (read_text(os.path.join(out, f"{step}.log")) or "").strip().splitlines()
            runs.append(f"{step}: exit {code}" + (f" ({log[-1][:160]})" if log else ""))
    ours = read_json(os.path.join(out, "erc.json"))
    theirs = read_json(os.path.join(out, "kicad-cli.json"))
    if ours is None or theirs is None or runs:
        missing = [n for n, v in (("ours", ours), ("kicad-cli", theirs)) if v is None]
        why = runs + ([f"report missing or not JSON: {', '.join(missing)}"] if missing else [])
        ok_b, lines_b = False, ["(b) our ERC: not judged"] + [f"    miss: {w}" for w in why]
        ok_c, lines_c = False, ["(c) kicad-cli: not judged"]
        if ours is not None:
            ok_b, lines_b = check_errors(ours, symbols, flags, nets)
            ok_b = ok_b and not runs
            lines_b += [f"    miss: {w}" for w in runs]
    else:
        ok_b, lines_b = check_errors(ours, symbols, flags, nets)
        ok_c, lines_c = check_kicad_cli(ours, theirs)

    passed = ok_a and ok_b and ok_c
    lines = ["# Exit check 4 (M8b-T10): the beacon-like design built from nothing", ""]
    lines += lines_a + lines_b + lines_c
    lines += ["", f"Verdict: {'PASS' if passed else 'MISS'} ((a) {'pass' if ok_a else 'miss'}, "
                  f"(b) {'pass' if ok_b else 'miss'}, (c) {'pass' if ok_c else 'miss'})"]
    text = "\n".join(lines) + "\n"
    with open(os.path.join(out, "verdict.txt"), "w", encoding="utf-8") as f:
        f.write(text)
    with open(os.path.join(out, "verdict.json"), "w", encoding="utf-8") as f:
        json.dump({"pass": passed, "proof": ok_a, "errors": ok_b, "kicad_cli": ok_c, "lines": lines}, f, indent=2)
        f.write("\n")
    print(text, end="")
    sys.exit(0 if passed else 1)


if __name__ == "__main__":
    main()
