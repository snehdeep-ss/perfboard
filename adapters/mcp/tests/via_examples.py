"""Tiny made-up inputs for the via sheet's tests (M7c-T3): a board, Loom's and Freerouting's run outputs, a
trace and a DRC report, all of one small placement whose numbers are worked out by hand below.

The board: two signal layers (F.Cu, B.Cu) and a power plane (In1.Cu, closed to tracks), a GND pour, and one
connection per net, each from a pad at x 10 mm to a pad at x 30 mm (y as listed). Loom's copper:

| c | net | y | Loom's final copper | vias | cause by hand |
|---|---|---|---|---|---|
| 0 | GND | 10 | first pass, down and up | 2 | (a): GND has a pour |
| 1 | SIG | 20 | passes (the first pass found no path), down and up over OTHER's track | 2 | (b) |
| 2 | OTHER | 15 to 25 | a straight F.Cu track at x 20, crossing SIG's via pair | 0 | — |
| 3 | CLEAN | 40 | first pass, down and up, nothing crossed | 2 | (c) |
| 4 | THRU | 60 | first pass, F.Cu pad to B.Cu pad: the floor | 1 | (d) |
| 5 | OPEN | 70 | first pass, down and up; Freerouting left it open | 2 | (e) |
| 6 | REP | 80 | drawn by the clean-up, down and up, nothing crossed | 2 | (c): by shape, any stage |
| 7 | GND | 10 to 12 | joined by other copper (a GND track from C1.2 to C3.2) | 0 | — |
| 8 | LEFTNET | 90 | kept with 1 via, then left | 0 | — |
| 9 | UNDO | 100 | taken out by OTHER's pass, laid again (below); crosses nothing | 2 | (c), stage not known |

UNDO's lay-again counts 0 vias: it ran over the old copper, which stayed (join anywhere); so its stage is
not known, and the trace's own count (0) misses the copper's (2). The passes' stage line leaves nothing
(`left` empty), so no put-back can have undone SIG's kept pass (viacount._may_be_undone); REP's clean-up is
made up so (a real clean-up redraws a connection already joined).

Loom: 13 vias. The trace's own count misses on UNDO (0 against 2), as on the real boards (viacount.py's
header). Freerouting: 1 via, on OTHER (so every net's excess is Loom's count but OTHER's). E = 13: (a) 2,
(b) 2, (c) 6 (CLEAN, REP, UNDO), (d) 1, (e) 2.

new_trace_text is the same trace with the new lines (B438, B433): each try's `new_vias`, the `final_via` and
`final` lines. With them UNDO's two vias are the first pass's (its lay-again wrote none) and no via's stage
is unknown; the causes stay as above.
"""

from __future__ import annotations

import json
from typing import Any

LOOM_HASH = "a" * 64
SESSION_HASH = "b" * 64

# (reference, pad number, net, x mm, y mm, layer)
PADS = [
    ("R1", "2", "GND", 10, 10, "F.Cu"),
    ("C1", "2", "GND", 30, 10, "F.Cu"),
    ("C3", "2", "GND", 30, 12, "F.Cu"),
    ("R2", "1", "SIG", 10, 20, "F.Cu"),
    ("C2", "1", "SIG", 30, 20, "F.Cu"),
    ("X1", "1", "OTHER", 20, 15, "F.Cu"),
    ("X2", "1", "OTHER", 20, 25, "F.Cu"),
    ("Q1", "1", "CLEAN", 10, 40, "F.Cu"),
    ("Q2", "1", "CLEAN", 30, 40, "F.Cu"),
    ("P1", "1", "THRU", 10, 60, "F.Cu"),
    ("P2", "1", "THRU", 30, 60, "B.Cu"),
    ("L1", "1", "OPEN", 10, 70, "F.Cu"),
    ("L2", "1", "OPEN", 30, 70, "F.Cu"),
    ("M1", "1", "REP", 10, 80, "F.Cu"),
    ("M2", "1", "REP", 30, 80, "F.Cu"),
    ("N1", "1", "LEFTNET", 10, 90, "F.Cu"),
    ("N2", "1", "LEFTNET", 30, 90, "F.Cu"),
    ("U5", "1", "U5NET", 15, 23, "F.Cu"),
    ("W1", "1", "UNDO", 10, 100, "F.Cu"),
    ("W2", "1", "UNDO", 30, 100, "F.Cu"),
]
DOWN_AND_UP = {"GND": 10, "SIG": 20, "CLEAN": 40, "OPEN": 70, "REP": 80, "UNDO": 100}
MM = 1_000_000


def footprint(ref: str, number: str, net: str, x: float, y: float, layer: str) -> str:
    return (
        f'(footprint "lib:{ref}" (layer "{layer}") (at {x} {y}) (property "Reference" "{ref}")'
        f' (pad "{number}" smd rect (at 0 0) (size 1 1) (layers "{layer}" "F.Mask") (net "{net}")))'
    )


def board_text() -> str:
    """Loom's saved copy (our pinned KiCad's way: nets by name)."""
    parts = "\n".join(footprint(*pad) for pad in PADS)
    return (
        '(kicad_pcb (version 20261031)\n (layers (0 "F.Cu" signal) (4 "In1.Cu" power "PWR") (2 "B.Cu" signal)'
        ' (5 "F.SilkS" user "F.Silkscreen"))\n'
        f"{parts}\n"
        ' (zone (net "GND") (layer "F.Cu") (polygon (pts (xy 0 0) (xy 40 0) (xy 40 5))))\n'
        ' (zone (layer "F.Cu") (keepout (tracks not_allowed)))\n)\n'
    )


def engineer_text() -> str:
    """The engineer's board, KiCad 9's way: a net table, `(net 1 "GND")` on pads, `(net 1)` on vias: GND 3
    vias, SIG 1, and U5 placed elsewhere."""
    return (
        '(kicad_pcb (version 20241229)\n (layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
        ' (net 0 "") (net 1 "GND") (net 2 "SIG") (net 3 "U5NET")\n'
        ' (footprint "lib:U5" (layer "F.Cu") (at 100 100) (property "Reference" "U5")'
        ' (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 3 "U5NET")))\n'
        ' (via (at 1 1) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))\n'
        ' (via (at 2 2) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))\n'
        ' (via (at 3 3) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))\n'
        ' (via (at 101 101) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))\n)\n'
    )


def segment(net: str, layer: str, a: tuple[float, float], b: tuple[float, float]) -> dict[str, Any]:
    start, end = [round(v * MM) for v in a], [round(v * MM) for v in b]
    return {"kind": "segment", "net": net, "layer": layer, "start": start, "end": end, "width": 250_000}


def via(net: str, x: float, y: float) -> dict[str, Any]:
    point = [round(x * MM), round(y * MM)]
    via_line = {"kind": "via", "net": net, "layer": "F.Cu", "end_layer": "B.Cu", "start": point}
    return via_line | {"drill": 400_000, "width": 800_000}


def loom_tracks() -> list[dict[str, Any]]:
    tracks: list[dict[str, Any]] = []
    for net, y in DOWN_AND_UP.items():
        tracks += [
            segment(net, "F.Cu", (10, y), (15, y)),
            via(net, 15, y),
            segment(net, "B.Cu", (15, y), (25, y)),
            via(net, 25, y),
            segment(net, "F.Cu", (25, y), (30, y)),
        ]
    tracks.append(segment("GND", "F.Cu", (30, 10), (30, 12)))  # C3.2 joined to C1.2: c7's path
    tracks.append(segment("OTHER", "F.Cu", (20, 15), (20, 25)))
    tracks += [segment("THRU", "F.Cu", (10, 60), (20, 60)), via("THRU", 20, 60)]
    tracks.append(segment("THRU", "B.Cu", (20, 60), (30, 60)))
    return tracks


def run_output(router: str, vias: int, left: int, entry: dict[str, Any], hpwl: int | None = None) -> str:
    """A `perfboard-engine run` output: an optional placement line, the route line, the journal line."""
    hashes = {"tracks_sha256": LOOM_HASH} if router == "loom" else {"session_sha256": SESSION_HASH}
    route = {
        "committed": True,
        "metrics": {"via_count": vias, "unrouted_connections": left},
        "report": {"router": {"name": router, **hashes}},
    }
    lines = []
    if hpwl is not None:
        lines.append({"optimize_placement": {"committed": True, "report": {"after": {"hpwl_nm": hpwl}}}})
    lines.append({"route": route, "timing": {"ms": 1234.5}})
    header = {"engine_commit": "abc1234", "kicad_commit": "137344c0"}
    lines.append({"journal": {"header": header, "entries": [{"kind": "ROUTE", **entry}]}})
    return "".join(json.dumps(line) + "\n" for line in lines)


def loom_output(tracks_hash: str = LOOM_HASH) -> str:
    return run_output("loom", 13, 1, {"tracks": loom_tracks()}).replace(LOOM_HASH, tracks_hash)


SESSION = """(session board
  (base_design board)
  (routes
    (resolution um 10)
    (network_out
      (net OTHER
        (wire (path F.Cu 2500 200000 -150000 200000 -250000))
        (via "Via[0-1]_800:400_um" 200000 -200000)
      )
      (net "THRU"
        (wire (path PWR 2500 100000 -600000 200000 -600000))
      )
    )
  )
)
"""


def freerouting_output() -> str:
    return run_output("freerouting", 1, 1, {"session": SESSION})


def try_line(
    c: int,
    net: str,
    ends: tuple[str, str],
    move: str,
    end: str,
    vias: int,
    run: int = 0,
    taken_out: list[str] | None = None,
) -> str:
    line = {"ev": "try", "c": c, "net": net, "from": ends[0], "to": ends[1], "pass": run, "move": move}
    line |= {"end": end, "cost_nm": 1, "vias": vias, "refusals": 0, "taken_out_nets": taken_out or []}
    return json.dumps(line)


def trace_text(c3_vias: int = 2, tracks_hash: str = LOOM_HASH) -> str:
    """Loom's trace of the placement; `c3_vias` other than 2 makes the trace's own count miss on CLEAN."""
    lines = [
        json.dumps({"ev": "route", "connections": 10, "fallback": False}),
        try_line(0, "GND", ("R1.2", "C1.2"), "first_pass", "kept", 2),
        try_line(1, "SIG", ("R2.1", "C2.1"), "first_pass", "no_path", 0),
        try_line(2, "OTHER", ("X1.1", "X2.1"), "first_pass", "kept", 0),
        try_line(3, "CLEAN", ("Q1.1", "Q2.1"), "first_pass", "kept", c3_vias),
        try_line(4, "THRU", ("P1.1", "P2.1"), "first_pass", "kept", 1),
        try_line(5, "OPEN", ("L1.1", "L2.1"), "first_pass", "kept", 2),
        try_line(6, "REP", ("M1.1", "M2.1"), "first_pass", "no_path", 0),
        try_line(7, "GND", ("R1.2", "C3.2"), "first_pass", "joined_before", 0),
        try_line(8, "LEFTNET", ("N1.1", "N2.1"), "first_pass", "kept", 1),
        try_line(9, "UNDO", ("W1.1", "W2.1"), "first_pass", "kept", 2),
        json.dumps({"ev": "stage", "name": "first_pass", "ms": 1.0, "left": [6]}),
        try_line(2, "OTHER", ("X1.1", "X2.1"), "pass", "kept", 0, run=1, taken_out=["UNDO"]),
        try_line(9, "UNDO", ("W1.1", "W2.1"), "lay_again", "laid_again", 0, run=1),
        try_line(1, "SIG", ("R2.1", "C2.1"), "pass", "kept", 2, run=1),
        try_line(6, "REP", ("M1.1", "M2.1"), "pass", "not_kept", 3, run=1),
        try_line(1, "SIG", ("R2.1", "C2.1"), "pass", "not_kept", 6, run=2),
        json.dumps({"ev": "stage", "name": "passes", "ms": 1.0, "left": []}),
        try_line(6, "REP", ("M1.1", "M2.1"), "clean_up", "kept", 2),
        json.dumps({"ev": "stage", "name": "clean_up", "ms": 1.0, "left": [8]}),
        json.dumps({"ev": "thermal_check", "round": 0, "starved": 0}),
        json.dumps({"ev": "left", "c": 8, "net": "LEFTNET", "from": "N1.1", "to": "N2.1"}),
        json.dumps({"ev": "kicad_left", "loom_failed": 1, "tracks_sha256": tracks_hash, "unrouted": []}),
    ]
    return "\n".join(lines) + "\n"


# The new lines (B438, B433): each via's number in the engine's store (here 100 plus its place in the track
# list), the connection each net's vias were made for, and each connection's pads.
VIA_MAKER = {"GND": 0, "SIG": 1, "CLEAN": 3, "THRU": 4, "OPEN": 5, "REP": 6, "UNDO": 9}
ENDS = {
    0: ("GND", "R1.2", "C1.2"),
    1: ("SIG", "R2.1", "C2.1"),
    2: ("OTHER", "X1.1", "X2.1"),
    3: ("CLEAN", "Q1.1", "Q2.1"),
    4: ("THRU", "P1.1", "P2.1"),
    5: ("OPEN", "L1.1", "L2.1"),
    6: ("REP", "M1.1", "M2.1"),
    7: ("GND", "R1.2", "C3.2"),
    8: ("LEFTNET", "N1.1", "N2.1"),
    9: ("UNDO", "W1.1", "W2.1"),
}
LEFTNET_VIA = 999  # LEFTNET's first try drew a via that a later take-out removed: no `final_via` line


def via_ids(net: str) -> list[int]:
    return [100 + k for k, t in enumerate(loom_tracks()) if t["kind"] == "via" and t["net"] == net]


# The vias each kept try wrote, by (connection, move); every other try wrote none.
WROTE_VIAS = {
    (0, "first_pass"): via_ids("GND"),
    (1, "pass"): via_ids("SIG"),
    (3, "first_pass"): via_ids("CLEAN"),
    (4, "first_pass"): via_ids("THRU"),
    (5, "first_pass"): via_ids("OPEN"),
    (6, "clean_up"): via_ids("REP"),
    (8, "first_pass"): [LEFTNET_VIA],
    (9, "first_pass"): via_ids("UNDO"),
}


def final_lines() -> list[str]:
    """The `final_via` lines (the track list's vias, in its order) and a `final` line per connection: c7's
    chain runs over c0's vias (R1.2 down and up to C1.2, then the track to C3.2)."""
    lines = [
        json.dumps(
            {"ev": "final_via", "id": 100 + k, "net": t["net"], "x_nm": t["start"][0], "y_nm": t["start"][1]}
            | {"made_for": VIA_MAKER[t["net"]]}
        )
        for k, t in enumerate(loom_tracks())
        if t["kind"] == "via"
    ]
    chains = {c: via_ids(net) for c, (net, _, _) in ENDS.items() if VIA_MAKER.get(net) == c}
    chains[7] = via_ids("GND")
    planned = {0: 2, 4: 1}
    for c, (net, start, end) in ENDS.items():
        state = "left" if c == 8 else "joined"
        line = {"ev": "final", "c": c, "net": net, "from": start, "to": end, "state": state}
        chain = chains.get(c, [])
        came_on = ["F.Cu", "B.Cu"][: len(chain)]  # down from F.Cu, up from B.Cu (THRU: down only)
        line |= {"chain_vias": chain, "chain_came_on": came_on, "planned_vias": planned.get(c, 0)}
        lines.append(json.dumps(line))
    return lines


def new_trace_text() -> str:
    """trace_text with the new lines: each try's `new_vias` (only a try that set copper names any: the via
    numbers it wrote; UNDO's lay-again wrote none, it ran over its old copper), `planned_vias` on the route
    line, and the final lines after the last thermal check (where DrawAll writes them)."""
    lines = []
    for text in trace_text().splitlines():
        line = json.loads(text)
        if line["ev"] == "route":
            line["planned_vias"] = 3
        if line["ev"] == "try":
            wrote = WROTE_VIAS.get((line["c"], line["move"]), [])
            line["new_vias"] = wrote if line["end"] in ("kept", "laid_again") else []
        lines.append(json.dumps(line))
        if line["ev"] == "thermal_check":
            lines += final_lines()
    return "\n".join(lines) + "\n"


def drc_text() -> str:
    """kicad-cli's report of Freerouting's copy: OPEN left open, between L1.1 and L2.1."""
    items = [
        {"description": "Pad 1 [OPEN] of L1 on F.Cu", "pos": {"x": 10, "y": 70}},
        {"description": "Pad 1 [OPEN] of L2 on F.Cu", "pos": {"x": 30, "y": 70}},
    ]
    return json.dumps({"unconnected_items": [{"description": "Missing connection", "items": items}]})
