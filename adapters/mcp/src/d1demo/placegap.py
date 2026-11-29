"""L1-P1, for Q75: our placement alone on a launch board at a gap, and what the copper check did with it.

`launch-boards.sh --place-only --gap-mm G` runs place_parts' job (its defaults, seed 1, the gap named) once
per board in a fresh engine and nothing else: no route, no DRC. Each row says whether the placement was
committed with the search's winner (clean first), with a later seed (clean later), or refused for copper or
by the search's own rules; the winner's copper findings, the findings with old tracks, the check's time, the
search's time and the whole step's. The table is `place.md`; the rows are `runs.jsonl`. Q75 picks
place_parts' default gap by it: the gap that places more boards clean. L1-P2: a refused row keeps the answer
the MCP adapter gives for it, word for word ("answer"), and `place.md` quotes each after the table."""

from __future__ import annotations

import time
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers
from perfboard_mcp.engine import Engine, EngineError

_OUTCOMES = {
    pb.CopperCheck.OUTCOME_UNSPECIFIED: "not run",
    pb.CopperCheck.OUTCOME_NOT_RUN: "not run",
    pb.CopperCheck.OUTCOME_CLEAN_FIRST: "clean first",
    pb.CopperCheck.OUTCOME_CLEAN_LATER: "clean later",
    pb.CopperCheck.OUTCOME_NONE_CLEAN: "refused: copper",
}


def _named(findings: list[pb.Finding] | Any, limit: int = 3) -> list[str]:
    return [f"{answers.finding_items(f) or 'board copper'} ({f.type})" for f in list(findings)[:limit]]


def refusal_answer(done: pb.JobDone, job: pb.PlacementJob) -> str:
    """L1-P2: a refused job's answer as place_parts gives it ("CODE: text", as the MCP tool's error shows it);
    "" for a committed one."""
    if done.apply_result.committed:
        return ""
    code, text = answers.placement_refusal(done, job.time_budget_ms / 1000, job.gap_nm)
    return f"{code}: {text}"


def copper_record(done: pb.JobDone) -> dict[str, Any]:
    """What the copper check did with one job, as a row keeps it."""
    report = done.placement_report
    check = report.copper_check
    outcome = _OUTCOMES.get(check.outcome, "not run")
    if report.not_legal_reason == pb.PlacementReport.NOT_LEGAL_REASON_RULES:
        outcome = "refused: rules"
    return {
        "outcome": outcome,
        "committed": done.apply_result.committed,
        "legal_seeds": check.legal_seeds,
        "seeds_checked": check.seeds_checked,
        "capped": check.capped,
        "winner_findings": check.findings_total,
        "winner_named": _named(check.findings),
        "old_track_findings": check.old_track_total,
        "has_pours": check.has_pours,
        "check_ms": round(check.check_ms, 1),
        "search_ms": round(report.search_ms, 1),
        "seeds": len(report.seeds),
        "seeds_legal": sum(seed.legal for seed in report.seeds),
        "error": f"{done.apply_result.transaction_error.code}: {done.apply_result.transaction_error.message}"
        if done.apply_result.transaction_error.code
        else "",
    }


async def place_only_row(engine: Engine, board: Path, job: pb.PlacementJob) -> dict[str, Any]:
    """One placement in `engine` on `board` (opened here, closed after): its copper record and step times."""
    opened = await engine.open_session(board)
    job.branch.CopyFrom(pb.BranchRef(session_id=opened.session_id, branch_id=opened.main_branch_id))
    try:
        done: pb.JobDone | None = None
        start = time.monotonic()
        async for event in engine.place(job):
            if event.HasField("error"):
                raise EngineError(event.error.code, event.error.message, event.error.hint)
            if event.HasField("done"):
                done = event.done
        if done is None:
            raise EngineError("NO_RESULT", "the job ended without a result")
        place_s = round(time.monotonic() - start, 1)
        return {
            "gap_nm": job.gap_nm,
            "place_s": place_s,
            "copper": copper_record(done),
            "answer": refusal_answer(done, job),
        }
    finally:
        await engine.close_session(opened.session_id)


def place_table(label: str, made: dict[str, Any], rows: list[dict[str, Any]]) -> str:
    """The run's table: one line per board."""
    lines = [
        f"# Our placement alone: {label}",
        "",
        f"Engine `{made.get('engine_commit', '?')}`, gap {made.get('gap_mm', '?')} mm, seed 1, place_parts' "
        f"other defaults; machine {made.get('machine_use', '?')}; {made.get('started_utc', '?')} to "
        f"{made.get('ended_utc', '?')}. Times are shown, not judged.",
        "",
        "| board | outcome | seeds legal / checked | winner's copper findings | old tracks | pours "
        "| check ms | search ms | place s |",
        "|---|---|---|---|---|---|---:|---:|---:|",
    ]
    for row in sorted(rows, key=lambda r: str(r["board"])):
        if "copper" not in row:
            why = row.get("hung") or row.get("failed") or {}
            lines.append(f"| {row['board']} | failed: {answers.one_line(str(why))} | | | | | | | |")
            continue
        c = row["copper"]
        named = "; ".join(c["winner_named"]) + (
            " ..." if c["winner_findings"] > len(c["winner_named"]) else ""
        )
        cap = " (capped)" if c["capped"] else ""
        lines.append(
            f"| {row['board']} | {c['outcome']} | {c['legal_seeds']} / {c['seeds_checked']}{cap} | "
            f"{c['winner_findings']}{': ' + answers.one_line(named) if named else ''} | "
            f"{c['old_track_findings']} | {'yes' if c['has_pours'] else 'no'} | {c['check_ms']} | "
            f"{c['search_ms']} | {row.get('place_s', '')} |"
        )
    clean = sum(1 for r in rows if r.get("copper", {}).get("committed"))
    lines += ["", f"Placed (clean first or clean later): {clean} of {len(rows)} boards."]
    for row in sorted(rows, key=lambda r: str(r["board"])):
        if row.get("answer"):
            lines += ["", f"## {row['board']}: the answer place_parts gives", "", "```", row["answer"], "```"]
    return "\n".join(lines) + "\n"
