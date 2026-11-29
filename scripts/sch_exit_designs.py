"""M8b2-T9: scripts/sch-exit-run.py's `designs` and `quiet` steps: the worker's runs of each design, and the
summary of exit checks 1 to 3 made from them (the module's header in sch-exit-run.py says what each measures)."""

from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path
from typing import Any

from sch_exit_common import (
    COUNTS,
    REVIEW,
    SECOND_HALF,
    added,
    engineer_counts,
    judge,
    limit_text,
    read_jsonl,
    run_logged,
    safe_stem,
    saved_root,
    transaction_lines,
    value,
    worker_env,
    write_summary,
)


def answer_facts(answers: list[dict[str, Any]], code: int, transactions: int) -> dict[str, Any]:
    """What one `run`'s answers say: accepted, refusals by code, H1 pairs, the re-layout's answer."""
    result: dict[str, Any] = {"run_exit": code, "transactions": transactions, "answers": len(answers)}
    refusals: dict[str, int] = {}
    for answer in answers:
        if not answer.get("accepted", True):
            code_name = answer.get("refusal", {}).get("code", "?")
            refusals[code_name] = refusals.get(code_name, 0) + 1
    result["accepted"] = sum(1 for a in answers if a.get("accepted") is True)
    result["refusals"] = refusals
    result["answer_overlaps"] = sum(int(a.get("overlaps", 0)) for a in answers)
    result["answers_with_overlaps_field"] = sum(1 for a in answers if "overlaps" in a)
    layout_answers = [a for a in answers if any(op.get("op_id") == "layout" for op in a.get("ops", []))]
    result["layout_answers"] = len(layout_answers)
    result["layout_accepted"] = sum(1 for a in layout_answers if a.get("accepted") is True)
    return result


def draw(worker: Path, folder: Path, out: Path, name: str, with_layout: bool, env: dict[str, str]) -> dict[str, Any]:
    """One `run new` of the design (and one re-layout if `with_layout`), then `readability` of its copy."""
    kind = "tidy" if with_layout else "step"
    requests = out / f"{kind}.requests.jsonl"
    lines = transaction_lines(folder)
    requests.write_text("\n".join(lines + (['{"layout": {}}'] if with_layout else [])) + "\n", encoding="utf-8")
    saved = out / kind
    if saved.exists():
        shutil.rmtree(saved)
    code = run_logged(
        [
            str(worker),
            "run",
            "new",
            str(requests),
            "--journal",
            str(out / f"{kind}.journal"),
            "--save-copy",
            str(saved),
            "--check-overlaps",
        ],
        out / f"{kind}.run.log",
        env,
    )
    result = answer_facts(read_jsonl(out / f"{kind}.run.log"), code, len(lines))
    root = saved_root(saved)
    if root is None:
        result["error"] = "no saved copy"
        return result
    read_log = out / f"{kind}.readability.jsonl"
    read_code = run_logged(
        [str(worker), "readability", str(root), "--signal-nets", str(folder / "signal-nets.txt"), "--overlaps"],
        read_log,
        env,
    )
    result["readability_exit"] = read_code
    pages = read_jsonl(read_log)
    result["pages"] = {p["sheet"]: p["counts"] for p in pages}
    result["page_overlaps"] = {p["sheet"]: len(p.get("overlaps", [])) for p in pages}
    result["page_split_pieces"] = {p["sheet"]: p["shown"].get("kicad_split_pieces", 0) for p in pages}
    result["counts"] = added([p["counts"] for p in pages])
    result["has_net_to_wire"] = any(p["counts"].get("has_net_to_wire") for p in pages)
    if read_code != 0:
        result["error"] = f"readability exit {read_code}"
    return result


def runner_compare(layout: list[dict[str, Any]], name: str, tidy: dict[str, Any]) -> list[str]:
    """The KiCad-free runner's counts of each page against the worker's from the tidy copy."""
    differences = []
    pages = tidy.get("pages", {})
    for line in layout:
        sheet = line.get("sheet", "")
        design, _, page = sheet.partition("/")
        if design != name:
            continue
        theirs = pages.get(safe_stem(page))
        if theirs is None:
            differences.append(f"{sheet}: not in the worker's readability of the tidy copy")
            continue
        for count, number in line["counts"].items():
            if theirs.get(count) != number:
                differences.append(f"{sheet}: {count} runner {number}, worker {theirs.get(count)}")
    if not any(line.get("sheet", "").partition("/")[0] == name for line in layout):
        differences.append(f"{name}: no page of it in layout.jsonl")
    return differences


def cmd_designs(args: argparse.Namespace) -> int:
    work, out = Path(args.work).resolve(), Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = worker_env(out)
    reference = json.loads(Path(args.reference).read_text(encoding="utf-8"))
    own = engineer_counts(reference)
    layout = read_jsonl(Path(args.layout))
    runner_designs = {line["design"]: line for line in layout if "design" in line}
    doc: dict[str, Any] = {
        "reference": {"differences": reference.get("differences"), "table_misses": reference.get("table_misses")},
        "designs": {},
    }
    failed = []
    for name in REVIEW + SECOND_HALF:
        folder = work / "designs" / name
        mine = out / name
        mine.mkdir(parents=True, exist_ok=True)
        if not (folder / "transactions.jsonl").exists():
            failed.append(f"{name}: no design folder")
            continue
        step = draw(args.worker, folder, mine, name, False, env)
        tidy = draw(args.worker, folder, mine, name, True, env)
        for kind, result in (("step", step), ("tidy", tidy)):
            if "error" in result or result["run_exit"] != 0:
                failed.append(f"{name} {kind}: run exit {result['run_exit']}, {result.get('error', '')}")
        refused = sum(tidy["refusals"].values()) > 0 or tidy["layout_accepted"] != 1
        engineer = own.get(name)
        verdicts = {}
        step_verdicts = {}
        if "counts" in tidy:
            verdicts = {
                number: ("misses" if refused else judge(number, tidy["counts"], engineer, tidy["has_net_to_wire"]))
                for number in COUNTS
            }
        if "counts" in step:
            step_verdicts = {n: judge(n, step["counts"], engineer, step["has_net_to_wire"]) for n in COUNTS}
        doc["designs"][name] = {
            "step": step,
            "tidy": tidy,
            "engineer": engineer,
            "verdicts": verdicts,
            "step_verdicts": step_verdicts,
            "refused": refused,
            "runner_verdicts": runner_designs.get(name, {}).get("verdicts"),
            "runner_differences": runner_compare(layout, name, tidy) if name in REVIEW else [],
        }
    rows = summary_rows(doc, failed)
    doc["failed"] = failed
    write_summary(out, "exit run: checks 1 to 3 from the worker's runs", rows, doc)
    return 1 if failed else 0


def first_half_rows(doc: dict[str, Any]) -> list[str]:
    """Check 1's 15 checks of the review designs, and the runner's counts against the worker's."""
    designs = doc["designs"]
    rows = [
        (
            f"The engineers' sheets by the worker against T2.2's tables (the `reference` step): "
            f"{doc['reference']['differences']} differences with the spike's Python, table misses: "
            f"{doc['reference']['table_misses']}"
        ),
        "",
        "## Check 1, first half: the 15 checks (the tidy sheet: transactions, then one re-layout)",
        "",
        "| Design | Number | Ours | The engineer's own | The limit | Verdict | The runner's verdict |",
        "|---|---|---|---|---|---|---|",
    ]
    passes = 0
    for name in REVIEW:
        entry = designs.get(name)
        if not entry or "counts" not in entry["tidy"]:
            rows.append(f"| {name} | (all) | not measured | | | | |")
            continue
        for number in COUNTS:
            verdict = entry["verdicts"][number]
            passes += verdict in ("meets_bar", "no_worse_than_engineer")
            runner = (entry["runner_verdicts"] or {}).get(number, "-")
            engineer = entry["engineer"]
            rows.append(
                f"| {name} | {number} | {value(number, entry['tidy']['counts'])} | "
                f"{value(number, engineer) if engineer else '-'} | {limit_text(number, engineer)} | {verdict} | "
                f"{runner} |"
            )
    rows += ["", f"**{passes} of 15 pass.**", ""]
    rows += ["The KiCad-free runner's counts against the worker's (tidy copy), page by page:", ""]
    for name in REVIEW:
        differences = designs.get(name, {}).get("runner_differences", ["not measured"])
        rows.append(f"- {name}: {len(differences)} differences" + "".join(f"\n  - {d}" for d in differences))
    return rows


def second_half_rows(designs: dict[str, Any]) -> list[str]:
    """Check 1's second half: the 50 pairs of the 10 other designs, the share that passes, the pairs not judged."""
    rows = ["", "## Check 1, second half: 10 designs, 50 pairs", ""]
    rows += ["| Design | Refused | R1 | R2 | R3 | R4 | R5 |", "|---|---|---|---|---|---|---|"]
    judged = second_passes = 0
    not_judged = []
    for name in SECOND_HALF:
        entry = designs.get(name)
        if not entry or not entry["verdicts"]:
            rows.append(f"| {name} | not measured | | | | | |")
            judged += 5
            continue
        cells = []
        for number in COUNTS:
            verdict = entry["verdicts"][number]
            if verdict == "not_judged":
                not_judged.append(f"{name} {number}")
            else:
                judged += 1
                second_passes += verdict in ("meets_bar", "no_worse_than_engineer")
            cells.append(f"{verdict}: {value(number, entry['tidy']['counts'])}")
        rows.append(f"| {name} | {'yes' if entry['refused'] else 'no'} | " + " | ".join(cells) + " |")
    share = 100 * second_passes / judged if judged else 0
    rows += [
        "",
        (
            f"**{second_passes} of {judged} judged pairs pass ({share:.1f} %; the line 75 %); {judged} of 50 judged "
            f"(the line 39).** Not judged: {', '.join(not_judged) or 'none'}."
        ),
    ]
    return rows


def step_rows(designs: dict[str, Any]) -> list[str]:
    """The step-by-step drawing's numbers of the review designs (shown, not judged)."""
    rows = [
        "",
        "## Check 1: the step-by-step drawing (before the re-layout; shown, not judged)",
        "",
        "| Design | R1 | R2 | R3 | R4 | R5 |",
        "|---|---|---|---|---|---|",
    ]
    for name in REVIEW:
        entry = designs.get(name)
        if entry and "counts" in entry["step"]:
            cells = [f"{entry['step_verdicts'][n]}: {value(n, entry['step']['counts'])}" for n in COUNTS]
            rows.append(f"| {name} | " + " | ".join(cells) + " |")
    return rows


def run_rows(designs: dict[str, Any], failed: list[str]) -> list[str]:
    """Checks 2 and 3 from the runs: answers, proofs, refusals, H1 pairs; and the runs that could not be made."""
    rows = [
        "",
        "## Checks 2 and 3 from these runs",
        "",
        (
            "| Design | Run | Answers | Accepted (proved) | Refusals by code | Re-layout accepted | H1 pairs (answers) "
            "| H1 pairs (readability, by page) | KiCad split pieces |"
        ),
        "|---|---|---|---|---|---|---|---|---|",
    ]
    for name in REVIEW + SECOND_HALF:
        entry = designs.get(name)
        if not entry:
            continue
        for kind in ("step", "tidy"):
            r = entry[kind]
            rows.append(
                f"| {name} | {kind} | {r['answers']} of {r['transactions'] + (kind == 'tidy')} | {r['accepted']} | "
                f"{r['refusals'] or 'none'} | {r['layout_accepted'] if kind == 'tidy' else '-'} | "
                f"{r['answer_overlaps']} ({r['answers_with_overlaps_field']} answers with the field) | "
                f"{r.get('page_overlaps', '-')} | {r.get('page_split_pieces', '-')} |"
            )
    if failed:
        rows += ["", "## Runs that could not be made", ""] + [f"- {f}" for f in failed]
    return rows


def summary_rows(doc: dict[str, Any], failed: list[str]) -> list[str]:
    designs = doc["designs"]
    return first_half_rows(doc) + second_half_rows(designs) + step_rows(designs) + run_rows(designs, failed)


# --------------------------------------------------------------------------------------------------- quiet
def cmd_quiet(args: argparse.Namespace) -> int:
    """One process of exit check 6's same-bytes part: every review design's runs into --out/<design>/<tag>."""
    work, out = Path(args.work).resolve(), Path(args.out).resolve()
    env = worker_env(out / args.tag)
    failed = 0
    for name in REVIEW:
        folder = work / "designs" / name
        lines = transaction_lines(folder)
        count = len(lines)
        plans = {
            "full": lines + ['{"layout": {}}', f'{{"undo_to": {count}}}', f'{{"undo_to": {count + 1}}}'],
        }
        if args.tag == "A":
            plans["to-layout"] = lines + ['{"layout": {}}']
            plans["undo-before"] = lines + ['{"layout": {}}', f'{{"undo_to": {count}}}']
            plans["plain"] = lines
        for plan, requests in plans.items():
            mine = out / name / args.tag / plan
            mine.mkdir(parents=True, exist_ok=True)
            (mine / "requests.jsonl").write_text("\n".join(requests) + "\n", encoding="utf-8")
            code = run_logged(
                [
                    str(args.worker),
                    "run",
                    "new",
                    str(mine / "requests.jsonl"),
                    "--journal",
                    str(mine / "journal"),
                    "--save-copy",
                    str(mine / "saved"),
                ],
                mine / "run.log",
                env,
            )
            failed += code != 0
    return 1 if failed else 0
