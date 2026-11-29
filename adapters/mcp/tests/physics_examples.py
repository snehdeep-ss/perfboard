"""Made-up Analyze answers for check_physics' tests (M5-T19), in the engine's own words: each report's
estimate, heuristics and can't-know lines are read from the engine's source (src/perfboard/analysis/
EstimateWords.cpp), so an answer's size here is the size it has with the real engine, and the summaries are
written as the engine writes them (src/perfboard/api/AnalyzeMapping.cpp). The findings are One-Air-Max-like
(its parts and nets), not One-Air-Max's: the engine test reads the real board."""

from __future__ import annotations

import re
from dataclasses import dataclass

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp.engine import repo_root

WORDS_SOURCE = repo_root() / "src" / "perfboard" / "analysis" / "EstimateWords.cpp"
_LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
_STATEMENT = re.compile(
    r"words\.(estimate|limitsBrief|heuristics|cantKnow)(?:\.emplace_back\(|\s*=)\s*((?:\"(?:[^\"\\]|\\.)*\"\s*)+)"
)
_MAKERS = {
    pb.ANALYSIS_KIND_LOOP_AREA: "MakePowerLoopsWords",
    pb.ANALYSIS_KIND_RETURN_PATH: "MakeReturnPathWords",
    pb.ANALYSIS_KIND_TOO_THIN: "MakeTooThinWords",
}


@dataclass
class Words:
    estimate: str
    limits_brief: str
    heuristics: list[str]
    cant_know: list[str]


def engine_words(kind: pb.AnalysisKind.ValueType) -> Words:
    """One estimate's words as the engine sends them."""
    text = WORDS_SOURCE.read_text()
    body = text.split(f"EstimateWords {_MAKERS[kind]}()")[1].split("return words;")[0]
    words = Words("", "", [], [])
    for field, literals in _STATEMENT.findall(body):
        line = "".join(_LITERAL.findall(literals)).replace('\\"', '"')
        if field == "estimate":
            words.estimate = line
        elif field == "limitsBrief":
            words.limits_brief = line
        elif field == "heuristics":
            words.heuristics.append(line)
        else:
            words.cant_know.append(line)
    # Every statement of the source is read: a line written another way would be dropped without a word.
    for field, read in (("heuristics", words.heuristics), ("cantKnow", words.cant_know)):
        written = len(re.findall(rf"words\.{field}\.", body))
        assert written == len(read), (field, written, len(read))
    assert words.estimate and words.limits_brief
    return words


def report(kind: pb.AnalysisKind.ValueType, summary: str) -> pb.AnalysisReport:
    words = engine_words(kind)
    return pb.AnalysisReport(
        kind=kind,
        estimate=words.estimate,
        limits_brief=words.limits_brief,
        heuristics=words.heuristics,
        cant_know=words.cant_know,
        sources=[pb.Source(kind="app_note", title="TI, a guide", locator="§2.4, p. 6", quote="a quote")],
        summary=summary,
    )


def nm(mm: float) -> int:
    return round(mm * 1_000_000)


def vec(x: float, y: float) -> pb.Vec2:
    return pb.Vec2(x_nm=nm(x), y_nm=nm(y))


def power_loops(decoupling: int = 3) -> pb.AnalysisReport:
    """U5's two sides (a buck-boost), U2 (a buck), and `decoupling` decoupling loops."""
    loops = pb.PowerLoopsReport(
        hot_loops=[
            pb.HotLoop(
                ic="U5",
                ic_value="BQ25672",
                switch_net="/Solar_module/SW1",
                kind="buck-boost",
                switch_node_nm=nm(3.1),
                candidates=2,
                loop=pb.PowerLoop(
                    capacitor="C37",
                    capacitor_value="10uF",
                    ic_pin="U5.29 (PMID)",
                    ic_ground="U5.27 (PGND)",
                    length_nm=nm(4.2),
                    to_pin_nm=nm(2.0),
                    from_ground_nm=nm(2.2),
                    pad_gap_nm=nm(1.0),
                ),
                why="U5's SW1 on /Solar_module/SW1 meets L1 (an inductor): a switch node",
            ),
            pb.HotLoop(
                ic="U2",
                ic_value="TPS62902",
                switch_net="Net-(U2-SW)",
                kind="buck",
                switch_node_nm=nm(2.5),
                candidates=1,
                loop=pb.PowerLoop(
                    capacitor="C5",
                    capacitor_value="10uF",
                    ic_pin="U2.6 (VIN)",
                    ic_ground="U2.4 (GND)",
                    length_nm=nm(3.0),
                    to_pin_nm=nm(1.5),
                    from_ground_nm=nm(1.5),
                ),
                why="U2's SW on Net-(U2-SW) meets L2 (an inductor): a switch node",
            ),
        ],
        decoupling_loops=[
            pb.PowerLoop(
                capacitor=f"C{10 + k}",
                capacitor_value="100nF",
                ic_pin=f"U3.{k + 1} (VDD)",
                ic_ground="U3.9 (GND)",
                length_nm=nm(2.0 + k),
            )
            for k in range(decoupling)
        ],
        hot_loop_total_nm=nm(7.2),
        switch_node_total_nm=nm(5.6),
        decoupling_total_nm=nm(sum(2.0 + k for k in range(decoupling))),
    )
    summary = (
        f"power loops: 2 switch nodes, 2 hot loops with a length (total 7.200 mm), {decoupling} decoupling "
        f"loops (total {sum(2.0 + k for k in range(decoupling)):.3f} mm)"
    )
    made = report(pb.ANALYSIS_KIND_LOOP_AREA, summary)
    made.power_loops.CopyFrom(loops)
    return made


SLOW = (
    "{gaps} gaps and {changes} layer changes on nets no name calls fast are counted, not listed (a gap "
    "matters only for fast edges; the fast guess reads net and class names only, so a fast net with a plain "
    "name is among these; ask with list_slow_findings, or name the nets in an items scope: then they are "
    "listed in full)"
)


def gap(net: str, x: float, fast: bool = True) -> pb.PlaneGap:
    return pb.PlaneGap(
        net=net,
        layer="F.Cu",
        reference_layers=["In1.Cu"],
        kind="off-plane",
        start=vec(x, 20.0),
        end=vec(x + 1.5, 20.0),
        middle=vec(x + 0.75, 20.0),
        length_nm=nm(1.5),
        height_nm=nm(0.2),
        band_nm=nm(1.262),
        plane_nets=["GND"],
        far_plane=pb.FarPlane(layer="In2.Cu", net="GND", height_nm=nm(1.26)),
        likely_fast=f"heuristic: its name {net} has the word USB" if fast else "",
        why=(
            f"{net} on F.Cu over In1.Cu (h 0.2000 mm, band 1.262 mm (heuristic)) runs off GND: 1.500 mm with "
            "no plane on either side"
        ),
    )


def return_path(gaps: int = 2, slow_gaps: int = 97, slow_changes: int = 29) -> pb.AnalysisReport:
    listed = [gap(f"USB_D{'+' if k % 2 else '-'}{k // 2 or ''}", 10.0 + k) for k in range(gaps)]
    path = pb.ReturnPathReport(
        gaps=listed,
        layer_changes=[
            pb.ReturnLayerChange(
                net="USB_D+",
                at=vec(30.0, 12.0),
                from_layer="F.Cu",
                to_layer="B.Cu",
                from_reference="In1.Cu",
                from_plane_net="GND",
                to_reference="In2.Cu",
                to_plane_net="+5VUSB",
                nearest_return_nm=nm(6.2),
                likely_fast="heuristic: its name USB_D+ has the word USB",
                why=(
                    "USB_D+ goes from F.Cu to B.Cu at (30.000, 12.000) mm; its planes In1.Cu (GND) and "
                    "In2.Cu (+5VUSB) share no layer, and no capacitor between the two nets has a pad within "
                    "5.08 mm (TI SPRAAR7J p. 8: 200 mils, said for vias; for a capacitor heuristic); the "
                    "nearest: 6.200 mm"
                ),
            )
        ],
        gap_count=gaps + slow_gaps,
        likely_fast_gaps=gaps,
        gaps_with_far_plane=gaps,
        layer_change_count=1 + slow_changes,
        likely_fast_changes=1,
        slow_gaps_not_listed=slow_gaps,
        slow_changes_not_listed=slow_changes,
        slow_summary=SLOW.format(gaps=slow_gaps, changes=slow_changes) if slow_gaps or slow_changes else "",
        signal_pieces=2210,
        pieces_with_no_plane=0,
        signal_vias_changing=140,
        vias_with_no_plane_near=3,
        has_tracks=True,
    )
    summary = (
        f"return path: {gaps + slow_gaps} gaps ({gaps} on likely fast nets), {1 + slow_changes} layer "
        "changes (1 on likely fast nets)"
    )
    if path.slow_summary:
        summary += "; " + path.slow_summary
    made = report(pb.ANALYSIS_KIND_RETURN_PATH, summary)
    made.return_path.CopyFrom(path)
    return made


def _cited(value: float, title: str) -> pb.CitedNumber:
    return pb.CitedNumber(value=value, source=pb.Source(kind="datasheet", title=title, locator="§1, p. 1"))


def too_thin(no_current: list[str] | None = None) -> pb.AnalysisReport:
    """PWR too thin, NECK covered by its own copper, EDGE_HI wide enough, INNER not checked; NOCUR and SW
    with no current; U1's switch node (the planted board's cases, tests/boards/too-thin/README.md)."""
    names = ["NOCUR", "SW"] if no_current is None else no_current

    def check(net: str, layer: str, verdict: str, why: str, width: float) -> pb.TrackWidthCheck:
        return pb.TrackWidthCheck(
            net=net,
            layer=layer,
            outer=layer != "In1.Cu",
            verdict=verdict,
            current_ma=_cited(2000, "the planted case"),
            temperature_rise_c=_cited(20, "the planted case"),
            narrowest=pb.TrackSpan(start=vec(15, 15), end=vec(25, 15), width_nm=nm(width), length_nm=nm(10)),
            why=why,
        )

    thin = pb.TooThinReport(
        checks=[
            check(
                "PWR",
                "F.Cu",
                "too thin",
                "the narrowest track, 0.250 mm, is narrower than the 0.506634 mm that 2000 mA needs for a 20 "
                "°C rise on 35.0 µm outer copper; 1 of 2 tracks (10.000 of 20.000 mm) are narrower and not "
                "on their own net's copper; at 0.250 mm, by the fit for a long track, it would rise about "
                "45.1 °C",
                0.25,
            ),
            check(
                "NECK",
                "F.Cu",
                "covered by its own copper: not judged",
                "every track narrower than the 0.506634 mm needed (1 of 1, 1.000 mm, the narrowest 0.200 mm) "
                "has its centre line inside a pad or a fill of its own net on this layer (sampled every 0.1 "
                "mm; heuristic): the fit for a long track says nothing about it, so not judged",
                0.2,
            ),
            check(
                "EDGE_HI",
                "B.Cu",
                "wide enough",
                "the narrowest track, 0.507 mm, is at least the 0.506634 mm needed",
                0.507,
            ),
            check(
                "INNER",
                "In1.Cu",
                "not checked",
                "not checked: the inner fit is for 2 oz copper only (UNSUPPORTED_CASE); give 2 oz",
                0.25,
            ),
        ],
        too_thin_count=1,
        covered_count=1,
        wide_enough_count=1,
        not_checked_count=1,
        nets_with_no_current=names,
        given_not_on_board=["NOSUCH"],
        fills_used_for_cover=True,
        pads_used_for_cover=True,
        method_sources=[
            pb.Source(kind="paper", title="Brooks and Adam (2015)", locator="Eq. 3-2, p. 11"),
        ],
        method_warnings=["This is Brooks and Adam's fit of IPC-2152's charts (2015), not IPC-2152 itself."],
        switch_nodes=[
            pb.SwitchNodeRoute(
                ic="U1",
                net="SW",
                straight_nm=nm(8),
                routed_nm=nm(7),
                tracks=2,
                vias=1,
                narrowest_width_nm=nm(0.5),
            )
        ],
    )
    summary = (
        "too thin: 1 too thin, 1 covered by their own copper (not judged), 1 wide enough, 1 not checked; "
        f"{len(names)} nets with tracks have no current given (not checked)"
    )
    made = report(pb.ANALYSIS_KIND_TOO_THIN, summary)
    made.too_thin.CopyFrom(thin)
    return made


def result(*reports: pb.AnalysisReport, revision: int = 0) -> pb.AnalyzeResult:
    """The engine's answer: the reports in its order (RETURN_PATH, LOOP_AREA, TOO_THIN)."""
    ordered = sorted(reports, key=lambda one: one.kind)
    return pb.AnalyzeResult(
        reports=ordered,
        revision=revision,
        pours=pb.PourAge(has_pours=True),
        scope=pb.CHECK_SCOPE_FULL,
        summary="; ".join(one.summary for one in ordered),
    )
