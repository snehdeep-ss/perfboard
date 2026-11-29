"""L1's exit check 7 (scripts/kicad-open-check.sh): runs INSIDE KiCad's own container image, with KiCad's
Python. For each board file named (relative to the working folder): one JSON line with KiCad's version, whether
it opens, and what adapters/mcp/src/d1demo/opencheck.py counts on our side: parts, tracks, arcs, vias, zones
and filled polygons (each zone's filled outlines on each of its layers). From L1-S1b's spike (board_facts.py).
"""

import json
import sys

import pcbnew


def filled_outlines(zone):
    """The zone's filled outlines on all its layers; a layer with no fill (a rule area, an unfilled zone) has
    none, and KiCad raises for it."""
    total = 0
    for layer in zone.GetLayerSet().Seq():
        try:
            total += zone.GetFilledPolysList(layer).OutlineCount()
        except Exception:  # no fill on this layer
            continue
    return total


def facts(path):
    row = {"file": path, "kicad": pcbnew.Version()}
    try:
        board = pcbnew.LoadBoard(path)
    except Exception as error:  # KiCad's refusal is the answer
        row.update(opens=False, error=str(error))
        return row
    if board is None:
        row.update(opens=False, error="LoadBoard gave no board")
        return row
    tracks = list(board.GetTracks())
    zones = list(board.Zones())
    row.update(
        opens=True,
        footprints=len(board.GetFootprints()),
        tracks=sum(1 for track in tracks if track.Type() == pcbnew.PCB_TRACE_T),
        arcs=sum(1 for track in tracks if track.Type() == pcbnew.PCB_ARC_T),
        vias=sum(1 for track in tracks if track.Type() == pcbnew.PCB_VIA_T),
        zones=len(zones),
        filled_polygons=sum(filled_outlines(zone) for zone in zones),
    )
    return row


for name in sys.argv[1:]:
    print(json.dumps(facts(name)), flush=True)
