"""The route bar's verdict and its table (D1c, BACKLOG B196; split out of routebar.py in M7-T6): the bar
itself, how the runs compare, and the Markdown table under build/route-bar/<board>/<label>/table.md. The
router's name comes from the run's provenance (`made["router"]`, M7-T6); runs made before that were
Freerouting's.
"""

from __future__ import annotations

import json
import statistics
from typing import Any

from d1demo.cycle import ROUTE_BUDGET_MS
from perfboard_mcp.answers import ROUTER_NAMES, one_line

# The copper error types no run of ours may have more of than the engineer's board as shipped (KiCad's names,
# pcbnew/drc/drc_item.cpp): D1's exit check 13, and copper too close to the board edge (D1c decision 6, B202).
# `track_width` is shown too (B177: Freerouting narrows tracks). Errors only (as in exit check 13), except the
# types in ANY_SEVERITY_TYPES.
COPPER_TYPES = (
    "clearance",
    "shorting_items",
    "tracks_crossing",
    "hole_clearance",
    "track_dangling",
    "via_dangling",
    "copper_edge_clearance",
    "holes_co_located",
    # M7b's exit check 4 (the plan approved 2026-11-12): what a router's own vias can break.
    "hole_to_hole",
    "via_diameter",
    "annular_width",
    "drill_out_of_range",
    # A pad whose spokes to its pour a track cuts off (the user, 2026-11-12, BACKLOG B383: it counts).
    "starved_thermal",
)
SHOWN_TYPES = (*COPPER_TYPES, "track_width")
# Copper counted at any severity (M7-T12p, BACKLOG B345): KiCad grades a dangling track or via as a warning,
# so counting errors only let any router's loose stubs pass as "no copper errors".
# M7-T12j (BACKLOG B361): the same for two holes on one spot (KiCad's "holes co-located", a warning): KiCad's
# router, driven by Loom's plan, stacked two vias of a net there. KiCad runs that check only where the board's
# hole-to-hole minimum is above 0 (drc_test_provider_hole_to_hole.cpp): not on One-Air-Max (BACKLOG B363). The
# engine's own count (M7b-T4) is in every row since: `vias`.
ANY_SEVERITY_TYPES = frozenset({"track_dangling", "via_dangling", "holes_co_located"})


def route_hash(row: dict[str, Any]) -> str:
    """What the route gave, to tell two routes apart: Loom's track list or Freerouting's session."""
    return str(row.get("tracks_sha256") or row.get("session_sha256", ""))


def run_name(row: dict[str, Any]) -> str:
    """ "control 2", "seed 3"."""
    return f"control {row['run']}" if row["kind"] == "control" else f"seed {row['seed']}"


def _copper_count(row: dict[str, Any], kind: str) -> int:
    """A run's copper findings of `kind`: its errors, or every finding for a type in ANY_SEVERITY_TYPES."""
    found = row["drc"]["by_type"] if kind in ANY_SEVERITY_TYPES else row["drc"]["errors_by_type"]
    return int(found.get(kind, 0))


def copper_worse(shipped: dict[str, Any], row: dict[str, Any]) -> dict[str, list[int]]:
    """The copper types where `row` has more errors than the board as shipped: {type: [row's, shipped's]}."""
    return {
        kind: [_copper_count(row, kind), _copper_count(shipped, kind)]
        for kind in COPPER_TYPES
        if _copper_count(row, kind) > _copper_count(shipped, kind)
    }


def verdict(
    shipped: dict[str, Any],
    control: list[dict[str, Any]],
    ours: list[dict[str, Any]],
    runs: int,
    router: str = "freerouting",
) -> dict[str, Any]:
    """The bar: the medians (routed share and unrouted count); the runs with a copper type worse than the
    board as shipped; how many routes the control's runs gave (Freerouting's sessions or Loom's track lists:
    one means the router gave one route for the board); the runs that failed; and the bar itself: "met",
    "not met", or "not judged" while a run failed, runs are missing or the control's runs disagree."""
    failed = [run_name(row) for row in (*control, *ours) if "failed" in row]
    control = [row for row in control if "failed" not in row]
    ours = [row for row in ours if "failed" not in row]
    control_median = statistics.median(row["routed"] for row in control) if control else None
    ours_median = statistics.median(row["routed"] for row in ours) if ours else None
    control_unrouted = statistics.median(row["unrouted"] for row in control) if control else None
    ours_unrouted = statistics.median(row["unrouted"] for row in ours) if ours else None
    worse = {}
    for row in ours:
        if found := copper_worse(shipped, row):
            worse[f"seed {row['seed']}"] = found
    sessions = len({route_hash(row) for row in control})
    if failed:
        bar = f"not judged: {', '.join(failed)} failed; make them again"
    elif control_unrouted is None or ours_unrouted is None or len(ours) < runs:
        bar = f"not judged: {len(ours)} of {runs} runs of ours, {len(control)} of the control"
    elif sessions > 1:
        named = ROUTER_NAMES[router]
        bar = f"not judged: the control's runs disagree, so {named} gave two routes for one board"
        bar += " (B195)" if router == "freerouting" else ""
    elif ours_unrouted <= control_unrouted - 1 and not worse:
        bar = "met"
    else:
        bar = "not met"
    clean = bool(ours) and all(
        row["unrouted"] == 0 and not any(_copper_count(row, kind) for kind in COPPER_TYPES) for row in ours
    )
    return {
        "control_median": control_median,
        "ours_median": ours_median,
        "control_unrouted_median": control_unrouted,
        "ours_unrouted_median": ours_unrouted,
        "bar": bar,
        "copper_worse": worse,
        "control_sessions": sessions,
        "failed": failed,
        "all_routed_no_copper_errors": clean,
    }


def share(routed: float | None) -> str:
    return "—" if routed is None else f"{routed * 100:.1f} %"


def _count(unrouted: float | None) -> str:
    return "—" if unrouted is None else f"{unrouted:g}"


def vias(row: dict[str, Any]) -> str:
    """The via count, with the engine's own count of vias whose hole overlaps a via hole of their own net
    (M7b-T4, BACKLOG B363): "41 (2 stacked)"; the count alone for a run made before the engine counted
    them."""
    if (stacked := row.get("stacked_vias")) is None:
        return str(row["vias"])
    return f"{row['vias']} ({stacked} stacked)"


def copper(row: dict[str, Any]) -> str:
    found = [f"{kind} {_copper_count(row, kind)}" for kind in SHOWN_TYPES if _copper_count(row, kind)]
    return ", ".join(found) or "none"


# --- Loom's own counts (M7b-T9): the route report's LoomCounts, as a run keeps it (`row["loom"]`; protobuf's
# JSON leaves a 0 out, and a cross-check that did not run has no `cross_check`) ---


def _loom_number(loom: dict[str, Any], name: str) -> int:
    return int(loom.get(name, 0))


def loom_left(row: dict[str, Any]) -> str:
    """Loom's own count of the connections left: those it tried and left unjoined plus those its layer rules
    gave no way (`failed` + `not_tried`, as the kernel's tests add them). It must equal KiCad's (`unrouted`,
    the M7b plan's exit check 4): "3 (1 left, 2 not tried)" when some were not tried, ", NOT KiCad's N" added
    when it differs; "n/a" for a run with no Loom counts."""
    if (loom := row.get("loom")) is None:
        return "n/a"
    failed, not_tried = _loom_number(loom, "failed"), _loom_number(loom, "not_tried")
    text = str(failed + not_tried)
    if not_tried:
        text += f" ({failed} left, {not_tried} not tried)"
    if failed + not_tried != row["unrouted"]:
        text += f", NOT KiCad's {row['unrouted']}"
    return text


def loom_left_differs(row: dict[str, Any]) -> bool:
    """Whether a run's Loom count of what is left differs from KiCad's (False with no Loom counts)."""
    if (loom := row.get("loom")) is None:
        return False
    return bool(_loom_number(loom, "failed") + _loom_number(loom, "not_tried") != row["unrouted"])


def loom_drawn(row: dict[str, Any]) -> str:
    """The connections drawn by the first pass, the passes and the fallback, with the fallback's tries:
    "474 + 17 + 0 (1 try)"; "n/a" for a run with no Loom counts."""
    if (loom := row.get("loom")) is None:
        return "n/a"
    tries = _loom_number(loom, "fallback_tries")
    drawn = " + ".join(
        str(_loom_number(loom, name)) for name in ("drawn_first_pass", "drawn_in_passes", "drawn_fallback")
    )
    return f"{drawn} ({tries} {'try' if tries == 1 else 'tries'})"


def loom_refused(row: dict[str, Any]) -> str:
    """The paths our own exact check refused, with the three reasons when there are any, and the connections
    left with no search because no track can end at one of their pads (BACKLOG B399: they would have been
    refusals); "n/a" for a run with no Loom counts."""
    if (loom := row.get("loom")) is None:
        return "n/a"
    refused = _loom_number(loom, "own_check_refused")
    no_access = _loom_number(loom, "no_access")
    if no_access:
        return f"{_refused_with_reasons(loom, refused)}; no access {no_access}"
    return _refused_with_reasons(loom, refused)


def _refused_with_reasons(loom: dict[str, Any], refused: int) -> str:
    if not refused:
        return "0"
    reasons = ", ".join(
        f"{words} {_loom_number(loom, name)}"
        for words, name in (
            ("walls", "refused_by_walls"),
            ("copper", "refused_by_copper"),
            ("own via", "refused_by_own_via"),
        )
    )
    return f"{refused} ({reasons})"


def loom_cross_check(row: dict[str, Any]) -> str:
    """KiCad's router's check of the finished route: "0 of 812 pieces", "not checked", or "could not run:" and
    the check's own error (on one line, with no `|`); "n/a" for a run with no Loom counts."""
    if (loom := row.get("loom")) is None:
        return "n/a"
    if (check := loom.get("cross_check")) is None:
        return "not checked"
    if check.get("error"):
        return f"could not run: {one_line(check['error'])}"
    return f"{_loom_number(check, 'differences')} of {_loom_number(check, 'pieces')} pieces"


def _turned_on(made: dict[str, Any]) -> str:
    """What the route bar switched on in a copy of the board's project, said in a sentence (M7-T12p); empty
    if nothing. Runs made before M7-T12p were checked on the board's own project."""
    if "dangling_turned_on" not in made:
        return (
            " These runs came before M7-T12p: where the board's project ignores dangling copper, they show "
            "none."
        )
    kinds = made["dangling_turned_on"]
    if not kinds:
        return ""
    return (
        f" This board's project ignores {', '.join(kinds)}: the runs are checked on a copy that reports "
        "them as warnings."
    )


def _load(row: dict[str, Any]) -> str:
    samples = row.get("loads") or []
    if not samples:
        return "—"
    return f"{samples[0][1]:.2f} / {max(load for _, load in samples):.2f}"


def _times(row: dict[str, Any], router: str) -> str:
    """Freerouting's own time; or Loom's whole step, then its stages (M7-T6): copy, drawing, import (with
    the refill in it)."""
    if router != "loom":
        return f"{row['router_s']:,.1f}"
    stages = row["stages_ms"]
    # The engine's own time for the whole step (its ApplyResult), which a later plan stage is part of too.
    whole = row["step_ms"] / 1000
    return (
        f"{whole:,.1f} | {stages['export']:.1f} ms / {stages['router'] / 1000:.1f} / "
        f"{stages['import'] / 1000:.2f} ({stages['refill'] / 1000:.2f})"
    )


def _loom_cell(row: dict[str, Any]) -> str:
    """M7b-T9: Loom's own counts in one cell: drawn by the first pass, the passes and the fallback; left by
    its own count; refused by our check."""
    return f"{loom_drawn(row)}; left {loom_left(row)}; refused {loom_refused(row)}"


def _route_cells(row: dict[str, Any], router: str) -> str:
    if failure := row.get("failed"):
        empty = " |" * (8 if router == "loom" else 6)  # every cell up to the load
        return f"failed: {failure['code']} after {failure['after_s']:,.0f} s{empty} {_load(row)} | —"
    loom = f" | {_loom_cell(row)}" if router == "loom" else ""
    return (
        f"{share(row['routed'])} | {row['unrouted']} | {vias(row)} | {row['track_mm']:,.1f} "
        f"| {copper(row)} | {_times(row, router)}{loom} | {_load(row)} | `{route_hash(row)[:8]}`"
    )


def _made(made: dict[str, Any]) -> str:
    changes = [name for name, key in (("engine", "engine_dirty"), ("adapter", "demo_dirty")) if made[key]]
    note = f" (with {' and '.join(changes)} changes not committed)" if changes else ""
    busy = f", next to {made['busy']} busy threads" if made.get("busy") else ""
    runs = f"{made.get('jobs', 1)} run(s) at a time{busy}"
    is_freerouting = made.get("router", "freerouting") == "freerouting"
    jar = (
        f", Freerouting `{made['freerouting_jar'][:8]}`"
        if is_freerouting and made.get("freerouting_jar")
        else ""
    )
    commit = f"commit `{made['engine_commit']}`"
    if path := made.get("engine_path"):  # made since M7b-T4: the commit is the engine's own
        commit += f" of the engine `{path}`"
    head = made.get("checkout_head")
    if head and head != made["engine_commit"]:
        commit += f" (the checkout's HEAD is `{head}`)"
    return f"{made['made']}, {commit}{note}{jar}, {runs}"


def _budget_lines(made: dict[str, Any], control_made: dict[str, Any]) -> list[str]:
    """One plain line (and a blank one after it) when a route's safety stop is not the usual 2 hours; none if
    both are. Runs made before the stop was written down used the usual one."""
    ours = made.get("route_budget_ms", ROUTE_BUDGET_MS) // 60_000
    control = control_made.get("route_budget_ms", ROUTE_BUDGET_MS) // 60_000
    if ROUTE_BUDGET_MS // 60_000 == ours == control:
        return []
    if ours == control:
        return [f"Each route's safety stop: {ours} minutes.", ""]
    return [f"Each route's safety stop: {ours} minutes for ours, {control} minutes for the control.", ""]


def _gap_words(ours: list[dict[str, Any]]) -> str:
    """How much room ours' job kept between parts, from its first placed run (D1c-T5); runs made before the
    gap was in the job say none."""
    placed = [row["placement"] for row in ours if "placement" in row]
    if not placed:
        return ""
    gap = placed[0].get("gap_mm", 0)
    return f" ({gap:g} mm between parts)" if gap else " (no gap between parts)"


def table(
    board: str,
    label: str,
    runs: int,
    made: dict[str, Any],
    control_made: dict[str, Any],
    shipped: dict[str, Any],
    control: list[dict[str, Any]],
    ours: list[dict[str, Any]],
    *,
    ours_planned: bool = True,
) -> str:
    """The runs and the bar's verdict as Markdown. `made` is this run's provenance, `control_made` the
    control's (the same unless the control came from an earlier run); both name the router. `runs` is the
    number of our job seeds (the control may have any number of runs). Not `ours_planned` (--control-only):
    no block of ours, and nothing said of it."""
    control = sorted(control, key=lambda row: row.get("run", 0))  # the runs end in any order with --jobs
    ours = sorted(ours, key=lambda row: row["seed"]) if ours_planned else []
    router = made.get("router", "freerouting")
    result = verdict(shipped, control, ours, runs, router)
    if router == "loom":
        times = (
            "Loom (s) | Copy / draw (s) / import (refill) (s) "
            "| Loom: first + passes + fallback (tries); left; refused by our check"
        )
        route_name, rules = "Tracks", "|---" * 11
    else:
        times, route_name, rules = "Freerouting (s)", "Session", "|---" * 9
    head = (
        f"| Routed | Unrouted | Vias | Track (mm) | Copper errors | {times} "
        f"| Load (start / peak) | {route_name} |"
    )
    control_from = "" if control_made == made else f" (from an earlier run: {_made(control_made)})"
    lines = [
        f"# Route bar: {board}, {label}",
        "",
        f"Made {_made(made)}, {made['machine']}. Times compare only between runs made one at a time on a "
        "quiet machine (the load is shown).",
        "",
        *_budget_lines(made, control_made),
        f"**The engineer's board as shipped:** copper errors {copper(shipped)}.",
        "",
        "**Copper errors** are KiCad's errors of the copper types, and dangling tracks and vias at any "
        f"severity (counted since M7-T12p).{_turned_on(made)} Two holes on one spot count too, at any "
        "severity (since M7-T12j); KiCad skips that check on a board whose hole-to-hole minimum is 0 "
        "(One-Air-Max), so none shown there says nothing. The engine's own count, on every board and for "
        'every router, is under Vias: the vias whose hole overlaps a via hole of their own net ("stacked", '
        "since M7b-T4).",
        "",
        f"## The control: the engineer's placement, routed by {ROUTER_NAMES[router]}{control_from}",
        f"| Run {head}",
        f"{rules}|",
        *(f"| {i} | {_route_cells(row, router)} |" for i, row in enumerate(control, 1)),
        "",
    ]
    if ours_planned:
        lines += [
            f"## Ours: the demo's placement job{_gap_words(ours)}, one job seed per run",
            f"| Seed | HPWL (mm) | Decoupling median (mm) | Search (s) | Seeds legal {head}",
            f"{rules}|---|---|---|---|",
        ]
    for row in ours:
        if "failed" in row:
            lines.append(f"| {row['seed']} | | | | | {_route_cells(row, router)} |")
            continue
        placed = row["placement"]
        decoupling = placed["decoupling_median_mm"]
        lines.append(
            f"| {row['seed']} | {placed['hpwl_after_mm']:,.1f} | "
            f"{'—' if decoupling is None else f'{decoupling:.2f}'} | {placed['search_ms'] / 1000:.1f} "
            f"| {placed['seeds_legal']} of {placed['seeds']} | {_route_cells(row, router)} |"
        )
    if ours and (fields := ours[0].get("job_fields")):
        lines += ["", f"Job fields: `{json.dumps(fields, sort_keys=True)}`."]
    return "\n".join([*lines, "", *_summary(result, control, router, ours_planned)]) + "\n"


def _summary(
    result: dict[str, Any], control: list[dict[str, Any]], router: str, ours_planned: bool = True
) -> list[str]:
    """The lines under the table: the medians and the bar, and the checks. Not `ours_planned`: the control's
    median only."""
    if not ours_planned:
        lines = [
            f"**Median:** the control {share(result['control_median'])} "
            f"({_count(result['control_unrouted_median'])} unrouted). No runs of ours were asked for."
        ]
    else:
        lines = [
            f"**Medians:** the control {share(result['control_median'])} "
            f"({_count(result['control_unrouted_median'])} unrouted), ours {share(result['ours_median'])} "
            f"({_count(result['ours_unrouted_median'])} unrouted). **The bar (at least 1 more connection): "
            f"{result['bar']}.**",
            "Every run of ours 100 % routed with 0 copper errors: "
            f"{'yes' if result['all_routed_no_copper_errors'] else 'no'}.",
        ]
    if result["copper_worse"]:
        lines.append(f"Copper types worse than the board as shipped: {json.dumps(result['copper_worse'])}.")
    routed = [row for row in control if "failed" not in row]
    if len(routed) > 1:
        routes = result["control_sessions"]
        what = "track list(s)" if router == "loom" else "session(s)"
        lines.append(f"Same route check: the control's {len(routed)} runs give {routes} {what}.")
    elif routed:
        lines.append("Same route check: one control run, nothing to compare.")
    return lines
