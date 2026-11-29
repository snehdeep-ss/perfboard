"""The via count (M7c-T3): what the via sheet reads from one placement's runs, with no engine. The plan is
docs/plan/milestones/M7c-loom-stage2.md ("The count's items" 1 to 7, "Gate GA: the decision lines").

What it reads, for one placement:
- Loom's run output (`perfboard-engine run` with a `journal` line at the end): the route line (vias, left, the
  track list's hash) and the journal's route entry with Loom's track list (kind, net, layers, ends, width).
- Loom's trace of the same run (`--loom-trace`): the connections, each try, the stage lines, what was left.
- Loom's saved copy (`--save-copy`): the pads (layers, places, boxes) and the nets with a pour.
- Freerouting's run output: the route line and the journal's whole session text (per net vias and track).
- kicad-cli's DRC of Freerouting's saved copy: the connections it left open, with their nets.
- The engineer's board as shipped: its vias per net, and its own part places for item 6.

Which vias a connection carries: the final copper decides, not the trace. Why (checked on the five
placements of M7c-T4, where the trace's own count missed the track list on 4 to 15 nets each):
- A try's `vias` are its found path's (RoutePasses::Tell gets `path->vias`), not the copper that joins its
  pads. Since M7b-T10 a path may start and end on copper already joined to its pads (PathQuery::joined,
  "join anywhere"), and DropCopperAlreadyThere drops pieces that are already there: a lay-again after a
  take-out redraws only the gap, and the old copper (its vias too) stays, uncounted on that line.
  One-Air-Max's +5VBAT: c66 first pass 2, laid again 1; c67 first pass 1, laid again 0; the track list has 3,
  the first pass's 2 + 1 still standing.
- A take-out names nets, not connections (RoutePasses::Write; RouteCopper::TakeOut: the pieces in the way go,
  then every loose piece of their nets). No line says which pieces of which connection went: on one board a
  connection's last kept try counted 2 vias, and a later take-out of its net took them out with no line
  naming the connection.
- The clean-up takes out a connection's own copper and then its net's loose pieces (CleanVias); the thermal
  repair takes out any net's copper too near a new ring (RunRepair); the fallback is KiCad's router.
So the trace can't tell which try's copper survived. The final copper is the truth: the track list gives each
net's tracks and vias exactly. The tool joins a net's pieces as the engine does (net_graph;
RouteCopper::PutIn): two pieces on a shared layer join where their copper overlaps (the centre lines nearer
than the two half widths, the journal's `width`), so a track that ends on another's middle joins it, and a
piece joins a pad of the net where it overlaps the pad's box on a layer of the pad; a via is on its layers
from `layer` to `end_layer`. For each connection it walks that copper from one of its pads to the other
(via_path): breadth first over pieces and pads, the neighbours in a fixed order, so the chain is one with the
fewest steps, the same every run. That is how RouteCopper::Walk walks, but the engine numbers its pieces and
pads its own way: where the net's copper has a loop, the chain taken here can differ from the engine's. The
sheet counts, per placement, the connections where the other tie-break gives other vias (`loop_choice`). Each
via goes to the first connection, in drawing order (the line of its first try that kept copper), whose path
uses it. A via on no path is "unassigned", shown per net. Per net the given and the unassigned vias sum to the
track list's by construction (check_via_sum only guards against a bug), so gate GA's line 5 is checked another
way (void_reasons): a placement with any unassigned via, or a drawn connection with no path and no known fact
(NO_PATH_FACTS), has its shares void. The cross-check beside it: how many connections have the trace's own
count (its last kept try's vias) equal to the vias on their path (trace_against_copper).

What the trace still gives with certainty: how a connection's last kept try drew it, when that drawing surely
stands (read_trace, `stage_known`): the connection has exactly one try that kept copper (a later lay-again or
pass of it means a take-out opened it, and its copper is then old and new together); that try can't have
been undone (PassesKeepingBest ends with PutBack(best), which undoes the tries after the last pass that
joined more, with no line saying so: a kept "pass" or "lay_again" try in the passes or in a repair whose
stage line's `left` is not empty may have been); and no later line may have touched its net's copper with
no line naming it: a kept try whose `taken_out_nets` holds its net, a kept clean-up of another connection of
its net, a `thermal_check` that a `repair` stage line follows (the repair's take-out, of any net), or a kept
fallback `draw` (KiCad's router shoves other nets; the line names none). Every other connection is "stage
not known" (item 4). In gate GA, cause (c) is read by shape alone, before the stage; "stage not known" is a
bucket only for the vias that are not (c), since (b), (d) and other each need the stage. A try's stage is the
next `stage` line after it (a stage line is written when its step ends); tries after the `clean_up` stage
line are the thermal repair's.

The new lines (BACKLOG B438 and B433; an engine from M7c on), used when the trace has them (Trace.final;
an older trace is read as above, unchanged):
- Each `try` line has `new_vias`: the store's numbers of the vias that try wrote, for a try that set copper
  (kept, laid again; empty for any other). A kept fallback `draw` line has `new_vias` and `same_vias` (old,
  new, ...: a via it took out and put in again on its own spot). The engine gives a number again only after
  a put back took its piece away, so the last line that names a via's number made it: a silent
  PutBack(best) needs no line of its own, and re-draws and take-outs no longer hide anything.
- At the end of the drawing (after every thermal repair) a `final_via` line for each via that stands (its
  number, net, place, and the connection it was made for) and a `final` line for every connection of the
  plan (`state`: joined, left or not_tried; `chain_vias`: the numbers of Loom's own vias on the engine's own
  chain between its pads, RouteCopper::FindChain, the board's fixed vias left out as from the tracks;
  `chain_came_on`: for each, the layer of the track the chain came along to it; `planned_vias`: the plan's
  layer changes for it). The `route` line has `planned_vias`, the plan's total. `made_for` -1 means the piece
  now in the store was put in by the fallback; its maker can still be an earlier try (`same_vias`).
- So each via of the final copper gets the stage of the line that drew it (read_trace, _FinalReader), and a
  connection's path and its hops are the engine's chain, not the tool's walk (where the two would differ the
  sheet counts the connections and their vias: `walk_differs`; a chain with no `chain_came_on` has no hops,
  so a connection that needs them is "unread", never guessed). One connection's vias can come from several
  stages (SEVERAL; connection_parts splits its causes by via). The `final` lines also name the connections
  no try line names (joined before their turn, or not tried: B439 (4)).
- The self-check (new_line_problems) voids the placement when the `final_via` lines are not the track list's
  vias one for one, when a final via has no line that drew it (the only way its stage stays unknown; the
  check names it), when a chain names a via not in the final copper, or when the `final` lines don't name
  every connection the route line counts.
- A cancelled route writes no `final` lines, so its trace reads as an older one; its `route_stopped` line
  and its run's refused route keep it out of the sheet anyway.
"""

from __future__ import annotations

import json
import math
import re
from collections import Counter, defaultdict
from collections.abc import Iterable
from dataclasses import dataclass, field
from typing import Any

from d1demo.boardfile import BoardFacts, Box, Pad, child, children, head, parse, words

# The ends of a try that set a connection's copper (LoomPasses.cpp, TryTracer).
_SETS_COPPER = frozenset({"kept", "laid_again"})
# What a final try's move is called on the sheet (LoomPasses.cpp, MoveName).
MOVE_WORDS = {
    "first_pass": "first pass",
    "pass": "passes",
    "lay_again": "drawn again at once",
    "clean_up": "clean-up",
}
REPAIR = "thermal repair"
FALLBACK = "fallback"
POUR_JOIN = "pour join"  # L1-V2, B711: a via placed before the first pass to join a walled-in pad to its pour
JOINED = "joined by other copper"
LEFT = "left"
NEVER = "never drawn"
NOT_TRIED = "not tried"  # the layers leave it no way (a `final` line's state, B438)
SEVERAL = "several stages"  # its vias were drawn by more than one stage (B438)
# Gate GA's causes, in the plan's order (the lead's order: power and ground first, then (e)).
CAUSES = ("a", "e", "c", "b", "d", "other", "stage not known", "unassigned", "unread")
CAUSE_WORDS = {
    "a": "(a) power and ground (a net with a pour)",
    "e": "(e) the price of finishing (a signal net Freerouting left open)",
    "c": "(c) clean-up could do it (by shape alone)",
    "b": "(b) push aside, not take out",
    "d": "(d) the plan",
    "other": "other (thermal repair, clean-up, fallback, the passes' vias with no hopping pair)",
    "stage not known": "stage not known (not (c), and the drawing that stands is not certain from the trace)",
    "unassigned": "unassigned (vias on no connection's path in the final copper)",
    "unread": "unread (a pad not found, or copper the tool could not follow)",
}
# Item 6: the fine-pitch chips of a board (docs/research/loom-left-and-vias.md); none named: not asked.
FINE_PITCH_PARTS: dict[str, tuple[str, ...]] = {"one-air-max": ("U5", "U6", "U8", "U4")}
NEAR_NM = 3_000_000
TOP_NETS = 15


class ViaSheetError(ValueError):
    """An input is missing or can't be read; the message names it."""


class ViaSumError(ViaSheetError):
    """Gate GA's line 5: the vias read per connection from the trace don't sum to the route's count."""


# --- the run output and the journal ---


@dataclass(frozen=True)
class Track:
    """One piece of a track list: a segment or an arc (a to b on `layer`) or a via (at a, from `layer` to
    `end_layer` and every copper layer between)."""

    kind: str  # "segment", "arc", "via"
    net: str
    layer: str
    ax: int
    ay: int
    bx: int
    by: int
    length_nm: float = 0.0
    width_nm: int = 0  # a track's width, a via's diameter (the journal's `width`)
    end_layer: str = ""  # a via's other end layer ("" for a track)


@dataclass(frozen=True)
class RouteRun:
    router: str  # "loom" or "freerouting"
    vias: int | None  # the route line's count
    left: int | None
    tracks_sha256: str  # Loom's
    session_sha256: str  # Freerouting's
    hpwl_nm: int | None  # the placement job's, if one ran
    may_have_hit_time_limit: bool
    tracks: tuple[Track, ...] = ()  # Loom's track list
    session: str = ""  # Freerouting's session text
    engine_commit: str = ""  # the journal header's
    kicad_commit: str = ""


def _json_lines(text: str) -> list[dict[str, Any]]:
    found = []
    for line in text.splitlines():
        if line.startswith("{"):
            try:
                found.append(json.loads(line))
            except json.JSONDecodeError:
                continue
    return found


def _point(value: Any) -> tuple[int, int]:
    if isinstance(value, dict):
        return int(value["x_nm"]), int(value["y_nm"])
    return int(value[0]), int(value[1])


def _track(data: dict[str, Any]) -> Track:
    ax, ay = _point(data["start"])
    width = int(data.get("width", 0))
    if data["kind"] == "via":
        end_layer = str(data.get("end_layer", data["layer"]))
        return Track("via", data["net"], data["layer"], ax, ay, ax, ay, 0.0, width, end_layer)
    bx, by = _point(data["end"])
    length = math.hypot(bx - ax, by - ay)
    if data["kind"] == "arc" and "mid" in data:  # two chords: near enough for a total
        mx, my = _point(data["mid"])
        length = math.hypot(mx - ax, my - ay) + math.hypot(bx - mx, by - my)
    return Track(data["kind"], data["net"], data["layer"], ax, ay, bx, by, length, width)


def read_run_output(text: str, where: str) -> RouteRun:
    """One `perfboard-engine run` output: its committed route and the journal's route entry. ViaSheetError if
    a step did not commit, or there is no route or no journal."""
    route: dict[str, Any] | None = None
    entry: dict[str, Any] | None = None
    header: dict[str, Any] = {}
    hpwl: int | None = None
    for data in _json_lines(text):
        for kind in ("apply", "optimize_placement"):
            body = data.get(kind)
            if isinstance(body, dict) and not body.get("committed", False):
                raise ViaSheetError(f"{where}: the {kind} step did not commit")
        if isinstance(body := data.get("optimize_placement"), dict):
            hpwl = body.get("report", {}).get("after", {}).get("hpwl_nm")
        if "route" in data:
            route = data["route"]
        if isinstance(journal := data.get("journal"), dict):
            header = journal.get("header", {})
            routes = [e for e in journal.get("entries", []) if e.get("kind") == "ROUTE"]
            entry = routes[-1] if routes else None
    if route is None or not route.get("committed", False):
        raise ViaSheetError(f"{where}: no committed route line")
    if entry is None:
        raise ViaSheetError(f"{where}: no journal with a route entry (the request file needs a journal line)")
    report = route.get("report", {})
    router = report.get("router", {})
    metrics = route.get("metrics", {})
    name = str(router.get("name") or entry.get("router", {}).get("name") or "")
    return RouteRun(
        router=name,
        vias=metrics.get("via_count", report.get("via_count")),
        left=metrics.get("unrouted_connections", report.get("unrouted_after")),
        tracks_sha256=str(router.get("tracks_sha256", "")),
        session_sha256=str(router.get("session_sha256", "")),
        hpwl_nm=hpwl,
        may_have_hit_time_limit=bool(router.get("may_have_hit_time_limit", False)),
        tracks=tuple(_track(t) for t in entry.get("tracks", [])),
        session=str(entry.get("session", "")),
        engine_commit=str(header.get("engine_commit", "")),
        kicad_commit=str(header.get("kicad_commit", "")),
    )


# --- copper per net ---


@dataclass
class NetCopper:
    vias: int = 0
    length_nm: dict[str, float] = field(default_factory=dict)  # by layer


def loom_copper(tracks: Iterable[Track]) -> dict[str, NetCopper]:
    """Vias and track length per net and layer of Loom's track list."""
    found: dict[str, NetCopper] = defaultdict(NetCopper)
    for track in tracks:
        net = found[track.net]
        if track.kind == "via":
            net.vias += 1
        else:
            net.length_nm[track.layer] = net.length_nm.get(track.layer, 0.0) + track.length_nm
    return dict(found)


_UNIT_NM = {"um": 1_000.0, "mm": 1_000_000.0, "mil": 25_400.0, "inch": 25_400_000.0}


@dataclass(frozen=True)
class SessionCopper:
    nets: dict[str, NetCopper]
    vias: tuple[tuple[str, int, int], ...]  # (net, x nm, y nm), board axes (y down)


def session_copper(session: str, layer_names: dict[str, str]) -> SessionCopper:
    """Vias and track length per net and layer of a Freerouting session (its `network_out`). The session's
    units are its `resolution` (One-Air-Max's: "um 10", a tenth of a micrometre); its y axis points up, so y
    is turned over. A layer is named as the session names it, then mapped by `layer_names` (the board's own
    names: "PWR" is In1.Cu)."""
    tree = parse(session)
    if head(tree) != "session":
        raise ViaSheetError("the Freerouting session does not start with (session")
    routes = child(tree, "routes")
    resolution = words(child(routes, "resolution")) if routes is not None else []
    if len(resolution) < 2 or resolution[0] not in _UNIT_NM:
        raise ViaSheetError(f"the Freerouting session has no resolution it can read ({resolution})")
    scale = _UNIT_NM[resolution[0]] / float(resolution[1])
    network = child(routes, "network_out")
    nets: dict[str, NetCopper] = {}
    vias: list[tuple[str, int, int]] = []
    for net_node in children(network, "net"):
        name = words(net_node)[0] if words(net_node) else ""
        copper = nets.setdefault(name, NetCopper())
        for via in children(net_node, "via"):
            texts = words(via)
            copper.vias += 1
            vias.append((name, round(float(texts[1]) * scale), round(-float(texts[2]) * scale)))
        for wire in children(net_node, "wire"):
            for path in children(wire, "path"):
                texts = words(path)
                layer = layer_names.get(texts[0], texts[0])
                points = [float(v) * scale for v in texts[2:]]
                length = sum(
                    math.hypot(points[i + 2] - points[i], points[i + 3] - points[i + 1])
                    for i in range(0, len(points) - 3, 2)
                )
                copper.length_nm[layer] = copper.length_nm.get(layer, 0.0) + length
    return SessionCopper(nets, tuple(vias))


# --- the trace ---


@dataclass(frozen=True)
class TraceConnection:
    c: int
    net: str
    from_pad: str  # "U5.17"
    to_pad: str


@dataclass(frozen=True)
class FinalCopper:
    """What the trace says of a connection's copper at the end: the vias of its last try that kept copper
    (`trace_vias`: that try's found path's, NOT the copper it holds: see the header), how that try drew it,
    whether that is surely the drawing that stands (`stage_known`), and when it was first drawn (`order`: the
    line of its first try that kept copper; none: after every line)."""

    trace_vias: int
    how: str  # MOVE_WORDS' words, REPAIR, FALLBACK, JOINED, LEFT or NEVER
    stage_known: bool = True
    order: int = 1 << 62


@dataclass(frozen=True)
class FinalVia:
    """A `final_via` line (B438): a via of the final copper, by its number in the engine's store."""

    id: int
    net: str
    x: int
    y: int
    made_for: int  # the connection it was made for; -1: none (the fallback's)
    is_pour: bool = False  # L1-V2, B711: a power or ground join's via ("pour": true), down to a pour


@dataclass(frozen=True)
class Maker:
    """The line that drew a via (B438): its place in the trace, how (MOVE_WORDS' words, REPAIR or
    FALLBACK) and its connection."""

    line: int
    how: str
    c: int


@dataclass(frozen=True)
class FinalLines:
    """What the new lines of a trace say (B438, B433), when the trace has them (the header).

    `makers`: by final via number, the line that drew it; a number missing has no such line (a gap in the
    engine's lines: the self-check voids the placement). `chains`: by connection, the final vias' numbers on
    the engine's own chain between its pads (RouteCopper::FindChain), from its first pad. `states`: by
    connection, "joined", "left" or "not_tried"."""

    vias: dict[int, FinalVia]
    makers: dict[int, Maker]
    chains: dict[int, tuple[int, ...]]
    states: dict[int, str]
    planned: dict[int, int]  # by connection: the plan's vias (B433)
    planned_total: int | None  # the `route` line's `planned_vias`
    # By connection: for each via of its chain, the layer of the track the chain came along to it ("": from
    # the first pad or a via); None: the line has no `chain_came_on`, so its hops can't be read.
    came_on: dict[int, tuple[str, ...] | None] = field(default_factory=dict)
    # L1-V2, B711: the vias each `pour_join` line placed (one tuple per line that placed any; a pad's name is
    # not unique, so a line, not a name, is one pad).
    join_vias: tuple[tuple[int, ...], ...] = ()
    # The vias a `pour_unjoined` line says the fill check kept as routing though no fill joins them.
    kept_unjoined: frozenset[int] = frozenset()


@dataclass(frozen=True)
class Trace:
    connections: dict[int, TraceConnection]
    finals: dict[int, FinalCopper]
    left: frozenset[int]
    tracks_sha256: str  # the `kicad_left` line's: the route's track list hash
    connection_count: int | None  # the `route` line's
    # Every try and kept fallback draw of each connection, in order: (move (stage), end, vias).
    tries: dict[int, list[tuple[str, str, int]]] = field(default_factory=dict)
    final: FinalLines | None = None  # None: an older trace, with no `final` lines


_NO_STAGE: dict[str, Any] = {}


def _stages_after(lines: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """For each line, the first `stage` line after it (empty if none: the route stopped first)."""
    found = [_NO_STAGE] * len(lines)
    upcoming = _NO_STAGE
    for i in range(len(lines) - 1, -1, -1):
        found[i] = upcoming
        if lines[i].get("ev") == "stage":
            upcoming = lines[i]
    return found


def _sets_copper(line: dict[str, Any]) -> bool:
    if line.get("ev") == "draw":
        return bool(line.get("kept"))
    return line.get("ev") == "try" and line.get("end") in _SETS_COPPER


def _may_be_undone(line: dict[str, Any], stage: dict[str, Any]) -> bool:
    """Whether a kept try may have been undone with no line saying so: PassesKeepingBest (RoutePasses.cpp)
    ends with PutBack(best), which undoes every try after the last pass that joined more. It runs in the
    passes and, after a repair's first tries, in the repair (RedrawOpened); its tries' moves are "pass" and
    "lay_again". If its stage line's `left` is empty, the best drawing joined all, so the last pass made it
    and nothing was undone; else it may have."""
    return (
        line.get("ev") == "try"
        and line.get("move") in ("pass", "lay_again")
        and stage.get("name") in ("passes", "repair")
        and bool(stage.get("left"))
    )


def _repair_starts(lines: list[dict[str, Any]]) -> set[int]:
    """The `thermal_check` lines a repair follows (LoomThermal.cpp: none after the last round, none when no
    pad is starved): those whose next `thermal_check` or `repair` stage line is a `repair` stage line. The
    repair's take-out (RunRepair: any net's copper too near a new ring) comes first, right after the check."""
    found: set[int] = set()
    check: int | None = None
    for i, line in enumerate(lines):
        if line.get("ev") == "thermal_check":
            check = i
        elif line.get("ev") == "stage" and line.get("name") == "repair" and check is not None:
            found.add(check)
            check = None
    return found


def _disturbs(line: dict[str, Any], net: str, c: int, nets: dict[int, str], is_repair: bool) -> bool:
    """Whether `line` may change copper of connection `c` (net `net`) that is already drawn, with no line
    naming `c` (the header's list). `is_repair`: the line is a thermal check a repair follows."""
    event = line.get("ev")
    if event == "try" and line.get("end") in _SETS_COPPER and net in line.get("taken_out_nets", []):
        return True  # a take-out of the net (RoutePasses::Write, RouteCopper::TakeOut)
    if event == "try" and line.get("move") == "clean_up" and line.get("end") == "kept":
        other = int(line["c"])
        return other != c and nets.get(other) == net  # CleanVias: TakeOut(own), then the net's loose pieces
    if is_repair:
        return True  # RunRepair takes out any net's copper too near a new ring, naming no net
    # A kept fallback draw: KiCad's router shoves, and the try takes in every net it touched
    # (LoomFallback.cpp, TakeIn), but the line names none of them: any net.
    return event == "draw" and bool(line.get("kept"))


def _how(line: dict[str, Any], stage: str) -> str:
    """How a line that set copper drew it: the fallback, the thermal repair, or its move."""
    if line.get("ev") == "draw":
        return FALLBACK
    return REPAIR if stage == "repair" else MOVE_WORDS.get(line.get("move", ""), line.get("move", ""))


class _FinalReader:
    """Reads the new lines (B438, B433) as read_trace walks the trace: who drew each via number last, the
    `final_via` lines and the `final` lines."""

    def __init__(self) -> None:
        self.makers: dict[int, Maker] = {}
        self.vias: dict[int, FinalVia] = {}
        self.chains: dict[int, tuple[int, ...]] = {}
        self.came_on: dict[int, tuple[str, ...] | None] = {}
        self.states: dict[int, str] = {}
        self.planned: dict[int, int] = {}
        self.planned_total: int | None = None
        self.join_vias: list[tuple[int, ...]] = []
        self.kept_unjoined: set[int] = set()

    def read(self, i: int, line: dict[str, Any], stage: str) -> None:
        event = line.get("ev")
        if event == "route":
            self.planned_total = line.get("planned_vias")
        elif event == "final_via":
            via = FinalVia(
                int(line["id"]),
                line["net"],
                int(line["x_nm"]),
                int(line["y_nm"]),
                int(line["made_for"]),
                bool(line.get("pour", False)),
            )
            self.vias[via.id] = via
        elif event == "pour_join":
            # A join's via is made by this line (B711): no connection (-1), and the lines after it that
            # give the same number again (a put back took the piece away) take the maker over, as for a try.
            vias = tuple(int(v) for v in line.get("new_vias", []))
            for v in vias:
                self.makers[v] = Maker(i, POUR_JOIN, -1)
            if vias:
                self.join_vias.append(vias)
        elif event == "pour_unjoined":
            # The fill check found the join's via not joined by a fill and kept it as routing (the engine's
            # LoomPour.cpp, ApplyPourCheck): it stands, but it is not down to a pour.
            if line.get("then") == "via_kept_unjoined":
                self.kept_unjoined.add(int(line["via"]))
        elif event == "final":
            c = int(line["c"])
            self.states[c] = str(line["state"])
            self.chains[c] = tuple(int(v) for v in line.get("chain_vias", []))
            came_on = line.get("chain_came_on")
            self.came_on[c] = None if came_on is None else tuple(str(layer) for layer in came_on)
            self.planned[c] = int(line.get("planned_vias", 0))
        elif _sets_copper(line):
            # A number is given again only after a put back took its piece away, so the last line that
            # names a via's number made it. A kept fallback draw takes its nets' copper out and puts KiCad's
            # copy in: a via put in again on its own spot keeps its maker (`same_vias`: old, new, ...).
            same = [int(v) for v in line.get("same_vias", [])]
            for old, new in zip(same[::2], same[1::2], strict=True):
                if old in self.makers:
                    self.makers[new] = self.makers[old]
            for via in line.get("new_vias", []):
                self.makers[int(via)] = Maker(i, _how(line, stage), int(line["c"]))

    def lines(self) -> FinalLines | None:
        if not self.states:
            return None
        makers = {k: m for k, m in self.makers.items() if k in self.vias}
        return FinalLines(
            self.vias,
            makers,
            self.chains,
            self.states,
            self.planned,
            self.planned_total,
            self.came_on,
            tuple(self.join_vias),
            frozenset(self.kept_unjoined),
        )


def read_trace(text: str) -> Trace:
    """A trace's connections and what it says of each one's final copper (the module's header)."""
    lines = [json.loads(line) for line in text.splitlines() if line.strip()]
    stages = _stages_after(lines)
    connections: dict[int, TraceConnection] = {}
    finals: dict[int, FinalCopper] = {}
    left: set[int] = set()
    tries: dict[int, list[tuple[str, str, int]]] = defaultdict(list)
    setting: dict[int, list[int]] = defaultdict(list)  # the lines that kept copper, by connection
    new_lines = _FinalReader()
    tracks_sha256 = ""
    count: int | None = None
    for i, (line, stage_line) in enumerate(zip(lines, stages, strict=True)):
        stage = str(stage_line.get("name", ""))
        event = line.get("ev")
        new_lines.read(i, line, stage)
        if event == "route":
            count = line.get("connections")
        elif event == "kicad_left":
            tracks_sha256 = str(line.get("tracks_sha256", ""))
        if "c" not in line or event not in ("try", "draw", "left", "final"):
            continue
        c = int(line["c"])
        connections.setdefault(c, TraceConnection(c, line["net"], line["from"], line["to"]))
        if event == "final":
            continue
        if event != "left":
            what = "fallback" if event == "draw" else f"{line.get('move', '')} ({stage or 'no stage'})"
            end = "kept" if line.get("kept") else str(line.get("end", "not kept"))
            tries[c].append((what, end, int(line.get("vias", 0))))
        if _sets_copper(line):
            setting[c].append(i)
        if event == "left":
            left.add(c)
            finals[c] = FinalCopper(0, LEFT)
        elif _sets_copper(line):
            finals[c] = FinalCopper(int(line.get("vias", 0)), _how(line, stage))
        elif event == "try" and line.get("end") == "joined_before":
            finals[c] = FinalCopper(0, JOINED)
    final = new_lines.lines()
    _settle_finals(lines, stages, connections, finals, setting, final)
    return Trace(connections, finals, frozenset(left), tracks_sha256, count, dict(tries), final)


def _settle_finals(
    lines: list[dict[str, Any]],
    stages: list[dict[str, Any]],
    connections: dict[int, TraceConnection],
    finals: dict[int, FinalCopper],
    setting: dict[int, list[int]],
    final: FinalLines | None,
) -> None:
    """Each connection's FinalCopper made whole (read_trace's second half): whether the drawing that its
    last kept try made surely stands (the header's rule for an older trace), and when it was first drawn. A
    connection named only by its `final` line (B439 (4)) is "joined by other copper" or "not tried"."""
    nets = {c: conn.net for c, conn in connections.items()}
    repairs = _repair_starts(lines)
    for c in connections:
        final_copper = finals.setdefault(c, FinalCopper(0, NEVER))
        how = final_copper.how
        if final is not None and how == NEVER:
            how = {"joined": JOINED, "not_tried": NOT_TRIED}.get(final.states.get(c, ""), NEVER)
        kept = setting.get(c, [])
        known = (
            len(kept) <= 1
            and not _may_be_undone(lines[kept[0]], stages[kept[0]])
            and not any(
                _disturbs(lines[k], nets[c], c, nets, k in repairs) for k in range(kept[0] + 1, len(lines))
            )
            if kept
            else True
        )
        order = kept[0] if kept else FinalCopper.order
        finals[c] = FinalCopper(final_copper.trace_vias, how, known, order)


@dataclass(frozen=True)
class NetSum:
    """A net whose vias by the trace (each connection's last kept try) are not its vias in the track list."""

    net: str
    from_trace: int
    in_track_list: int


def via_sum_mismatch(trace: Trace, tracks: Iterable[Track]) -> list[NetSum]:
    """The nets where the trace's own count (the sum of each connection's last kept try's vias) is not the
    track list's: shown on the sheet as a number, to say how far the trace alone is from the copper."""
    in_list = Counter(track.net for track in tracks if track.kind == "via")
    from_trace: Counter[str] = Counter()
    for c, final in trace.finals.items():
        from_trace[trace.connections[c].net] += final.trace_vias
    return [
        NetSum(net, from_trace[net], in_list[net])
        for net in sorted(set(from_trace) | set(in_list))
        if from_trace[net] != in_list[net]
    ]


# --- kicad-cli's DRC ---


@dataclass(frozen=True)
class OpenItem:
    """One "missing connection" of a DRC report: its net and the pads it names ("U102.34")."""

    net: str
    pads: tuple[str, ...]


# KiCad's PAD::GetItemDescription (pcbnew/pad.cpp): "Pad 34 [+3.3V] of U102 on F.Cu" for an SMD pad,
# "PTH pad [GND] of J1" for a plated through-hole pad (no number), "NPTH pad of H1" (no net).
_PAD_ITEM = re.compile(r"(?:PTH pad|Pad)(?: ([^\s\[]+))? \[([^\]]*)\] of (\S+)")
_NET_IN_BRACKETS = re.compile(r"\[([^\]]*)\]")


def read_drc(text: str) -> list[OpenItem]:
    """The open connections of a kicad-cli DRC report (JSON): "Pad 34 [+3.3V] of U102 on F.Cu" gives pad
    "U102.34" and net "+3.3V"; a track, via or zone gives only its net."""
    try:
        report = json.loads(text)
    except json.JSONDecodeError as error:
        raise ViaSheetError(f"the DRC report is not JSON ({error})") from error
    found = []
    for item in report.get("unconnected_items", []):
        net, pads = "", []
        for part in item.get("items", []):
            description = str(part.get("description", ""))
            if match := _PAD_ITEM.match(description):
                if match[1] is not None:  # a through-hole pad is named with no number: no pad to match
                    pads.append(f"{match[3]}.{match[1]}")
                net = net or match[2]
            elif match := _NET_IN_BRACKETS.search(description):
                net = net or match[1]
        found.append(OpenItem(net, tuple(pads)))
    return found


# --- the copper of one connection: its vias in order (item 5 and causes (b), (c)) ---


@dataclass(frozen=True)
class ViaStep:
    x: int
    y: int
    layer_left: str | None  # the layer of the track the path came along to this via (None: from a pad)
    track: int = -1  # the via's index in its net's track list


def pad_key(name: str) -> str:
    """A trace's pad name as the board file has it: the engine names a part "R1@123" when two parts share a
    reference (model/Board.hpp); the board file has only "R1", so every pad of the net with that reference and
    number stands for it (both parts' pads, if both are on the net)."""
    part, _, number = name.rpartition(".")
    return f"{part.split('@')[0]}.{number}"


type Node = tuple[str, int]  # ("k", i): the net's track list piece i; ("p", p): the net's pad p
_CELL_NM = 2_000_000  # the grid that finds the pieces and pads near a piece


def piece_layers(track: Track, copper: list[str]) -> frozenset[str]:
    """The copper layers a piece is on: a track's own; a via's from `layer` to `end_layer` and every layer
    between, in the board's order (front first); every layer if a name is not a copper layer."""
    if track.kind != "via":
        return frozenset({track.layer})
    if track.layer not in copper or (track.end_layer or track.layer) not in copper:
        return frozenset(copper)
    ends = sorted((copper.index(track.layer), copper.index(track.end_layer or track.layer)))
    return frozenset(copper[ends[0] : ends[1] + 1])


def _square_to_segment(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    dx, dy = bx - ax, by - ay
    length = dx * dx + dy * dy
    t = 0.0 if length == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / length))
    return (px - ax - t * dx) ** 2 + (py - ay - t * dy) ** 2


def _square_between(one: Track, other: Track) -> float:
    """The squared distance between two pieces' centre lines (0 if they cross), as CopperTouch's
    SquareBetween."""
    a, b, c, d = (one.ax, one.ay), (one.bx, one.by), (other.ax, other.ay), (other.bx, other.by)
    if _crosses(a, b, c, d):
        return 0.0
    return min(
        _square_to_segment(*a, *c, *d),
        _square_to_segment(*b, *c, *d),
        _square_to_segment(*c, *a, *b),
        _square_to_segment(*d, *a, *b),
    )


def _square_to_box(track: Track, box: Box) -> float:
    """The squared distance from a piece's centre line to an upright box (0 if it touches or crosses it)."""
    if box.holds(track.ax, track.ay) or box.holds(track.bx, track.by):
        return 0.0
    corners = [(box.min_x, box.min_y), (box.max_x, box.min_y), (box.max_x, box.max_y), (box.min_x, box.max_y)]
    sides = [(corners[k], corners[(k + 1) % 4]) for k in range(4)]
    a, b = (track.ax, track.ay), (track.bx, track.by)
    if any(_crosses(a, b, p, q) for p, q in sides):
        return 0.0
    to_sides = min(_square_to_segment(*a, *p, *q) for p, q in sides)
    to_sides = min(to_sides, *(_square_to_segment(*b, *p, *q) for p, q in sides))
    return min(to_sides, *(_square_to_segment(*corner, *a, *b) for corner in corners))


def _cells(x0: int, y0: int, x1: int, y1: int) -> list[tuple[int, int]]:
    return [
        (cx, cy)
        for cx in range(x0 // _CELL_NM, x1 // _CELL_NM + 1)
        for cy in range(y0 // _CELL_NM, y1 // _CELL_NM + 1)
    ]


def _piece_cells(track: Track) -> list[tuple[int, int]]:
    reach = (track.width_nm + 1) // 2
    low_x, high_x = min(track.ax, track.bx) - reach, max(track.ax, track.bx) + reach
    return _cells(low_x, min(track.ay, track.by) - reach, high_x, max(track.ay, track.by) + reach)


def net_graph(tracks: list[Track], net_pads: list[Pad], copper: list[str]) -> dict[Node, list[Node]]:
    """One net's copper as the engine joins it (RouteCopper::PutIn): two pieces that share a layer join when
    their copper overlaps, more than touching at an edge (CopperOverlaps: the centre lines nearer than the
    two half widths: a track that ends on another's middle joins it); a piece joins a pad of the net that
    shares a layer with it when its copper overlaps the pad's box (CopperOverlapsBox; the box is the pad's
    upright box, a little larger than a round or turned pad's copper). An arc is taken as its chord. Each
    node's neighbours are sorted (pieces by their place in the track list, then pads), so a walk over them is
    the same every run."""
    edges: dict[Node, list[Node]] = defaultdict(list)
    layers = [piece_layers(track, copper) for track in tracks]
    grid: dict[tuple[int, int], list[int]] = defaultdict(list)
    for i, track in enumerate(tracks):
        for cell in _piece_cells(track):
            grid[cell].append(i)
    for i, track in enumerate(tracks):
        near = sorted({j for cell in _piece_cells(track) for j in grid[cell] if j > i})
        for j in near:
            reach = (track.width_nm + tracks[j].width_nm) / 2
            if layers[i] & layers[j] and _square_between(track, tracks[j]) < reach * reach:
                edges[("k", i)].append(("k", j))
                edges[("k", j)].append(("k", i))
    for p, pad in enumerate(net_pads):
        box = pad.box
        near = sorted({i for cell in _cells(box.min_x, box.min_y, box.max_x, box.max_y) for i in grid[cell]})
        for i in near:
            reach = tracks[i].width_nm / 2
            if layers[i] & pad.layers and _square_to_box(tracks[i], box) < max(reach * reach, 1e-9):
                edges[("k", i)].append(("p", p))
                edges[("p", p)].append(("k", i))
    return {node: sorted(set(found)) for node, found in edges.items()}


def via_path(
    edges: dict[Node, list[Node]],
    sources: list[int],
    targets: list[int],
    tracks: list[Track],
    reverse: bool = False,
) -> list[ViaStep] | None:
    """The vias, in order, on a chain of copper joining a `sources` pad to a `targets` pad (indexes into the
    net's pads) with the fewest steps, walked as RouteCopper::Walk walks: breadth first over pieces and pads
    (pads of the net on the way carry it on), the neighbours in their sorted order, so of several chains as
    short the one through the lowest numbers (`reverse`: the highest, to see whether the choice matters).
    The engine numbers its pieces and pads its own way, so where a net's copper has a loop the chain taken
    here can differ from the engine's; it is the same every run. None if no copper joins them."""
    start: list[Node] = [("p", p) for p in sources]
    goal = {("p", p) for p in targets} - set(start)
    came_from: dict[Node, Node | None] = dict.fromkeys(start)
    queue = list(start)
    for node in queue:  # breadth first: the queue grows as it is walked
        if node in goal:
            return _vias_on(node, came_from, tracks)
        found = edges.get(node, [])
        for nxt in reversed(found) if reverse else found:
            if nxt not in came_from:
                came_from[nxt] = node
                queue.append(nxt)
    return None


def _vias_on(end: Node, came_from: dict[Node, Node | None], tracks: list[Track]) -> list[ViaStep]:
    path = [end]
    while (before := came_from[path[-1]]) is not None:
        path.append(before)
    path.reverse()
    steps = []
    for k, node in enumerate(path):
        if node[0] == "k" and tracks[node[1]].kind == "via":
            track = tracks[node[1]]
            previous = path[k - 1] if k > 0 else None
            came_along = tracks[previous[1]] if previous and previous[0] == "k" else None
            left = came_along.layer if came_along is not None and came_along.kind != "via" else None
            steps.append(ViaStep(track.ax, track.ay, left, node[1]))
    return steps


def _crosses(a: tuple[int, int], b: tuple[int, int], c: tuple[int, int], d: tuple[int, int]) -> bool:
    """Whether segment a-b and segment c-d cross (touching at an end or lying on one line is not crossing)."""

    def side(p: tuple[int, int], q: tuple[int, int], r: tuple[int, int]) -> int:
        value = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        return (value > 0) - (value < 0)

    return side(a, b, c) * side(a, b, d) < 0 and side(c, d, a) * side(c, d, b) < 0


def hops_over(
    first: ViaStep,
    second: ViaStep,
    net: str,
    tracks_by_layer: dict[str, list[Track]],
    routable: Iterable[str],
) -> int:
    """The stand-in for "what a via pair hops over" (the plan's item 5): the other nets' track pieces that
    cross the straight line between the two vias, on the layer the path left at the first via (on every
    routable layer if it left from a pad). A detour round them is not seen (the plan's risk 9)."""
    layers = [first.layer_left] if first.layer_left else list(routable)
    a, b = (first.x, first.y), (second.x, second.y)
    low_x, high_x, low_y, high_y = min(a[0], b[0]), max(a[0], b[0]), min(a[1], b[1]), max(a[1], b[1])
    count = 0
    for layer in layers:
        for track in tracks_by_layer.get(layer, []):
            if track.net == net:
                continue
            if max(track.ax, track.bx) < low_x or min(track.ax, track.bx) > high_x:
                continue
            if max(track.ay, track.by) < low_y or min(track.ay, track.by) > high_y:
                continue
            count += _crosses(a, b, (track.ax, track.ay), (track.bx, track.by))
    return count


# --- one placement ---


@dataclass(frozen=True)
class PlacementInput:
    """What count_placement needs; the via sheet reads it from a run folder."""

    name: str  # "one-air-max control"
    board: str  # "one-air-max"
    trace: Trace
    loom: RouteRun
    loom_board: BoardFacts  # Loom's saved copy
    engineer_board: BoardFacts
    freerouting: RouteRun | None = None
    open_items: list[OpenItem] | None = None  # None: no DRC of Freerouting's saved copy


@dataclass
class ConnectionFacts:
    c: int
    net: str
    vias: int  # the vias given to it from the final copper (the first on its path in drawing order)
    how: str  # how its last try that kept copper drew it (the trace)
    shares_layer: bool | None  # None: a pad not found in the saved copy
    hops: list[int] | None  # per via pair on its path; None: fewer than 2 vias on it, or no path
    path_vias: int | None = None  # the vias on its path in the final copper; None: no copper joins its pads
    trace_vias: int = 0  # what its last try that kept copper says (that try's found path's vias)
    stage_known: bool = True  # whether that try's drawing surely stands (read_trace)
    cause: str = ""
    choice_matters: bool = False  # another chain as short has other vias (a loop in the net's copper)
    # With the new lines (B438): how each of its given vias was drawn (STAGE_NOT_KNOWN: no line drew it);
    # None: an older trace, where `how` and `stage_known` speak for the whole connection.
    via_hows: tuple[str, ...] | None = None
    walk_differs: bool = False  # the tool's walk has other vias than the engine's chain (B438)
    parts: dict[str, int] = field(default_factory=dict)  # its given vias by cause (connection_parts)


def _layers(pads: list[Pad], routable: frozenset[str]) -> frozenset[str] | None:
    if not pads:
        return None
    return frozenset().union(*(pad.layers for pad in pads)) & routable


STAGE_NOT_KNOWN = "stage not known"


def _shape_cause(facts: ConnectionFacts) -> str:
    """Cause (c) by shape alone (the plan: no stage needed), "unread" if the shape can't be read, else ""."""
    share = facts.shares_layer
    vias = facts.path_vias if facts.path_vias is not None else facts.vias
    if share is None:
        return "unread"
    if share and vias >= 2:
        if facts.hops is None:
            return "unread"
        if all(h == 0 for h in facts.hops):
            return "c"
    if not share and vias >= 3:
        return "c"
    return ""


def _stage_cause(facts: ConnectionFacts, how: str, known: bool) -> str:
    """The cause by the stage that drew the copper (`how`), once (c) is ruled out."""
    if not known:
        return STAGE_NOT_KNOWN
    if how in (REPAIR, FALLBACK, MOVE_WORDS["clean_up"]):
        return "other"
    vias = facts.path_vias if facts.path_vias is not None else facts.vias
    hops_some = facts.shares_layer and vias >= 2
    if hops_some and how in (MOVE_WORDS["pass"], MOVE_WORDS["lay_again"]):
        return "b"
    if how == MOVE_WORDS["first_pass"]:
        return "d"
    return "other"


def connection_cause(facts: ConnectionFacts) -> str:
    """The cause of a signal connection's vias by gate GA's line 2, after (a) and (e). First (c), by shape
    alone, whatever drew it; then by the stage that drew it: a pair that hops over other nets' tracks, drawn
    by the passes or drawn again at once, is (b); the rest drawn by the first pass is (d); a known other stage
    (thermal repair, clean-up, fallback; or the passes with no hopping pair) is "other"; a stage that is not
    known is "stage not known"."""
    if shape := _shape_cause(facts):
        return shape
    return _stage_cause(facts, facts.how, facts.stage_known)


def connection_parts(facts: ConnectionFacts) -> dict[str, int]:
    """A connection's given vias by cause. (c), by shape, takes them all. Else, with the new lines (B438),
    each via by the stage that drew it, so one connection can hold a first pass's via (d) and a pass's (b);
    with an older trace, all by the connection's one cause."""
    if facts.via_hows is None or _shape_cause(facts):
        return {connection_cause(facts): facts.vias} if facts.vias else {}
    return dict(Counter(_stage_cause(facts, how, how != STAGE_NOT_KNOWN) for how in facts.via_hows))


def _main_cause(facts: ConnectionFacts) -> str:
    """The cause that holds most of a connection's vias (ties: CAUSES' order); with none, its own."""
    if not facts.parts:
        return connection_cause(facts)
    return max(facts.parts, key=lambda cause: (facts.parts[cause], -CAUSES.index(cause)))


@dataclass(frozen=True)
class _NetTables:
    """One placement's copper by net and by layer, and the pads by net (what each connection's walk needs)."""

    copper: list[str]
    routable: frozenset[str]
    pads_by_net: dict[str, list[Pad]]
    tracks_by_net: dict[str, list[Track]]
    tracks_by_layer: dict[str, list[Track]]


def _net_tables(data: PlacementInput) -> _NetTables:
    board = data.loom_board
    pads_by_net: dict[str, list[Pad]] = defaultdict(list)
    for pad in board.pads:
        pads_by_net[pad.net].append(pad)
    tracks_by_net: dict[str, list[Track]] = defaultdict(list)
    tracks_by_layer: dict[str, list[Track]] = defaultdict(list)
    for track in data.loom.tracks:
        tracks_by_net[track.net].append(track)
        if track.kind != "via":
            tracks_by_layer[track.layer].append(track)
    copper = [layer.name for layer in board.copper]
    return _NetTables(copper, board.routable, pads_by_net, tracks_by_net, tracks_by_layer)


def _pad_ends(conn: TraceConnection, net_pads: list[Pad]) -> list[list[int]]:
    """The net's pads at each end of a connection (two parts may share a reference: pad_key)."""
    ends = [
        [i for i, p in enumerate(net_pads) if p.name == pad_key(name)]
        for name in (conn.from_pad, conn.to_pad)
    ]
    if conn.from_pad == conn.to_pad and len(ends[0]) > 1:  # two pads with one name: one to the others
        ends = [ends[0][:1], ends[0][1:]]
    return ends


def _walk(
    tables: _NetTables, graphs: dict[str, dict[Node, list[Node]]], net: str, ends: list[list[int]]
) -> tuple[list[ViaStep] | None, bool]:
    """A connection's vias on its path, and whether the other tie-break gives other vias."""
    if not (ends[0] and ends[1] and net in tables.tracks_by_net):
        return None, False
    tracks = tables.tracks_by_net[net]
    if net not in graphs:
        graphs[net] = net_graph(tracks, tables.pads_by_net[net], tables.copper)
    steps = via_path(graphs[net], ends[0], ends[1], tracks)
    other = via_path(graphs[net], ends[0], ends[1], tracks, reverse=True)
    mine = None if steps is None else {s.track for s in steps}
    return steps, mine != (None if other is None else {s.track for s in other})


@dataclass(frozen=True)
class _EngineChain:
    """A connection's chain as the engine walked it at the end (B438): its vias as indexes into its net's
    track list, from its first pad (None: copper doesn't join its pads), and how each via was drawn (by
    index; a via missing: no line drew it)."""

    tracks: list[int] | None
    hows: dict[int, str]
    # Its vias in order with the layer the chain came along to each, for the hops; None: the trace doesn't
    # say (then a connection that needs its hops is "unread", never guessed).
    steps: list[ViaStep] | None = None


def _engine_chains(data: PlacementInput, tables: _NetTables) -> dict[int, _EngineChain] | None:
    """Each connection's chain from the new lines (None: an older trace). A final via is found in the track
    list by its net and place (the engine never puts two vias of a net on one spot); one that is not there
    is left out here, and the self-check (new_line_problems) voids the placement."""
    final = data.trace.final
    if final is None:
        return None
    spot = {
        (net, track.ax, track.ay): k
        for net, tracks in tables.tracks_by_net.items()
        for k, track in enumerate(tracks)
        if track.kind == "via"
    }
    index = {via.id: spot.get((via.net, via.x, via.y)) for via in final.vias.values()}
    chains = {}
    for c in data.trace.connections:
        if final.states.get(c) != "joined":
            chains[c] = _EngineChain(None, {})
            continue
        ids = final.chains.get(c, ())
        tracks = [k for v in ids if (k := index.get(v)) is not None]
        hows = {k: final.makers[v].how for v in ids if (k := index.get(v)) is not None and v in final.makers}
        came_on = final.came_on.get(c)
        steps = None
        if came_on is not None and len(came_on) == len(ids) and len(tracks) == len(ids):
            vias = [final.vias[v] for v in ids]
            steps = [
                ViaStep(via.x, via.y, layer or None, k)
                for via, layer, k in zip(vias, came_on, tracks, strict=True)
            ]
        chains[c] = _EngineChain(tracks, hows, steps)
    return chains


def _one_connection(
    tables: _NetTables,
    graphs: dict[str, dict[Node, list[Node]]],
    conn: TraceConnection,
    final: FinalCopper,
    given: set[int],
    engine: _EngineChain | None = None,
) -> ConnectionFacts:
    """One connection's facts; the vias on its path not in `given` (its net's, so far) are its own and go
    into `given`. Its path is the engine's chain when the trace has the new lines (`engine`), else the tool's
    walk; the walk always gives the shape (hops, loop choice)."""
    net_pads = tables.pads_by_net.get(conn.net, [])
    ends = _pad_ends(conn, net_pads)
    layers = [_layers([net_pads[i] for i in end], tables.routable) for end in ends]
    shares = None if layers[0] is None or layers[1] is None else bool(layers[0] & layers[1])
    walk, choice_matters = _walk(tables, graphs, conn.net, ends)
    walked = None if walk is None else [step.track for step in walk]
    path = walked if engine is None else engine.tracks
    mine = [track for track in path or [] if track not in given]
    given.update(mine)
    # The hops along the path that gives the vias: the engine's chain when the trace has it.
    steps = walk if engine is None else engine.steps
    hops = None
    if steps is not None and len(steps) >= 2:
        routable = sorted(tables.routable)
        hops = [
            hops_over(steps[k], steps[k + 1], conn.net, tables.tracks_by_layer, routable)
            for k in range(len(steps) - 1)
        ]
    how, known, via_hows, differs = final.how, final.stage_known, None, False
    if engine is not None:
        via_hows = tuple(engine.hows.get(track, STAGE_NOT_KNOWN) for track in mine)
        known = STAGE_NOT_KNOWN not in via_hows
        drawn_by = set(via_hows)
        how = how if not drawn_by else drawn_by.pop() if len(drawn_by) == 1 else SEVERAL
        differs = (None if walked is None else set(walked)) != (None if path is None else set(path))
    facts = ConnectionFacts(
        conn.c,
        conn.net,
        len(mine),
        how,
        shares,
        hops,
        None if path is None else len(path),
        final.trace_vias,
        known,
        choice_matters=choice_matters,
        via_hows=via_hows,
        walk_differs=differs,
    )
    facts.parts = connection_parts(facts)
    facts.cause = _main_cause(facts)
    return facts


def _pour_vias(data: PlacementInput, tables: _NetTables) -> tuple[dict[str, set[int]], dict[str, set[int]]]:
    """By net, the track list's vias that the trace marks `"pour": true` (a power or ground join's via, B711),
    laid before the first pass for a walled-in pad, for no connection: those a fill joins (down to a pour),
    and those the fill check kept as routing though no fill joins them (`pour_unjoined` with
    `via_kept_unjoined`). Both empty for an older trace. A via is found in the track list by its net and
    place, as _engine_chains does."""
    final = data.trace.final
    joined: dict[str, set[int]] = defaultdict(set)
    kept: dict[str, set[int]] = defaultdict(set)
    if final is None:
        return joined, kept
    spot = {
        (net, track.ax, track.ay): k
        for net, tracks in tables.tracks_by_net.items()
        for k, track in enumerate(tracks)
        if track.kind == "via"
    }
    for via in final.vias.values():
        if via.is_pour and (k := spot.get((via.net, via.x, via.y))) is not None:
            (kept if via.id in final.kept_unjoined else joined)[via.net].add(k)
    return joined, kept


def _connection_facts(
    data: PlacementInput,
) -> tuple[list[ConnectionFacts], dict[str, int], dict[str, int], dict[str, int]]:
    """Each connection's facts, per net the vias on no connection's path ("unassigned"), per net the vias
    down to a pour (a join's via that a fill joins: B711), and per net the join vias the fill check kept
    though no fill joins them. Both kinds are counted apart and are in no connection's count; a chain that
    runs over one still has it in its path and its hop numbers (shapes, cause (c)), and gate GA does not
    move because of that: these are pour nets, whose excess goes to cause (a) whole. A via goes to
    the first connection, in drawing order (FinalCopper.order, then the connection's number), whose path in
    the final copper uses it, so per net the given vias and the unassigned ones sum to the track list's.
    With the new lines the path and the hops are the engine's chain (its vias in order, with the layer it
    came along to each); the tool's walk then only says whether it would differ (`walk_differs`)."""
    tables = _net_tables(data)
    graphs: dict[str, dict[Node, list[Node]]] = {}
    given: dict[str, set[int]] = defaultdict(set)  # by net: the vias (track indexes) given so far
    joined, kept = _pour_vias(data, tables)
    for found_by_net in (joined, kept):
        for net, indexes in found_by_net.items():
            given[net] |= indexes  # a join's via belongs to no connection: it is counted apart (B711)
    finals = data.trace.finals
    chains = _engine_chains(data, tables)
    found = []
    for c in sorted(data.trace.connections, key=lambda k: (finals[k].order, k)):
        conn = data.trace.connections[c]
        engine = None if chains is None else chains[c]
        found.append(_one_connection(tables, graphs, conn, finals[c], given[conn.net], engine))
    unassigned = {
        net: n
        for net, tracks in sorted(tables.tracks_by_net.items())
        if (n := sum(1 for t in tracks if t.kind == "via") - len(given[net]))
    }
    counts = [{net: len(k) for net, k in sorted(by_net.items())} for by_net in (joined, kept)]
    return sorted(found, key=lambda f: f.c), unassigned, counts[0], counts[1]


def new_line_problems(trace: Trace, tracks: Iterable[Track]) -> list[str]:
    """The self-check of the new lines (B438), each a reason to void the placement (gate GA's line 5): the
    `final_via` lines are the track list's vias, one for one (net and place); every final via has a line
    that drew it (else its stage is not known, and this says which); every chain names only final vias; the
    `final` lines name every connection the route line counts; a final via is marked `"pour": true` exactly
    when a `pour_join` line made it (B711). Nothing for an older trace."""
    final = trace.final
    if final is None:
        return []
    found = []
    in_list = Counter((t.net, t.ax, t.ay) for t in tracks if t.kind == "via")
    in_trace = Counter((v.net, v.x, v.y) for v in final.vias.values())
    if missing := in_list - in_trace:
        found.append(f"{missing.total()} vias of the track list have no final_via line")
    if extra := in_trace - in_list:
        found.append(f"{extra.total()} final_via lines are not in the track list")
    if no_maker := sorted(set(final.vias) - set(final.makers)):
        names = ", ".join(f"{final.vias[v].net} #{v}" for v in no_maker)
        found.append(
            f"{len(no_maker)} final vias that no trace line drew, so their stage is not known ({names})"
        )
    if wrong := sorted(
        v
        for v, via in final.vias.items()
        if via.is_pour != (v in final.makers and final.makers[v].how == POUR_JOIN)
    ):
        names = ", ".join(f"{final.vias[v].net} #{v}" for v in wrong)
        found.append(
            f"{len(wrong)} final vias where the `pour` mark and the `pour_join` line that made it "
            f"disagree ({names})"
        )
    if bad := sorted(c for c, ids in final.chains.items() if any(v not in final.vias for v in ids)):
        found.append(f"{len(bad)} connections whose final chain names a via not in the final copper ({bad})")
    if trace.connection_count is not None and len(final.states) != trace.connection_count:
        found.append(
            f"the final lines name {len(final.states)} connections, the route line {trace.connection_count}"
        )
    return found


def _new_lines_facts(trace: Trace, conns: list[ConnectionFacts]) -> dict[str, Any] | None:
    """What the sheet says of the new lines (B438, B433); None for an older trace."""
    final = trace.final
    if final is None:
        return None
    return {
        "final_vias": len(final.vias),
        "with_a_maker": len(final.makers),
        "walk_differs": sum(1 for f in conns if f.walk_differs),
        "walk_differs_vias": sum(f.vias for f in conns if f.walk_differs),
        "planned_vias": final.planned_total,
        "planned_vias_by_connection": sum(final.planned.values()),
        "connections": len(final.states),
    }


def check_via_sum(
    placement: str,
    conns: list[ConnectionFacts],
    unassigned: dict[str, int],
    tracks: Iterable[Track],
    pour: dict[str, int] | None = None,
) -> None:
    """Per net, the vias given to connections, the unassigned ones and the joins' vias down to a pour
    (`pour`, B711) must be the track list's (they are by construction; ViaSumError names the placement and
    the net if a bug breaks it)."""
    in_list = Counter(track.net for track in tracks if track.kind == "via")
    given: Counter[str] = Counter()
    for facts in conns:
        given[facts.net] += facts.vias
    apart = pour or {}
    for net in sorted(set(in_list) | set(given)):
        if given[net] + unassigned.get(net, 0) + apart.get(net, 0) != in_list[net]:
            raise ViaSumError(
                f"{placement}: net {net}: {given[net]} vias given to connections, "
                f"{unassigned.get(net, 0)} unassigned and {apart.get(net, 0)} down to a pour, but the track "
                f"list has {in_list[net]} (a bug in the tool)"
            )


# Drawn connections with no path in the final copper that are a fact of the route, not a gap of the reader:
# (placement, connection) to the fact, each found by hand. None on M7c-T4's five placements.
NO_PATH_FACTS: dict[tuple[str, int], str] = {}


def no_path_rows(placement: str, conns: list[ConnectionFacts]) -> list[dict[str, Any]]:
    """The drawn connections (not left, not never drawn) whose pads no copper joins in the final copper, each
    with its fact from NO_PATH_FACTS ("" if none is known: then it may be a gap of the reader)."""
    return [
        {"c": f.c, "net": f.net, "how": f.how, "fact": NO_PATH_FACTS.get((placement, f.c), "")}
        for f in conns
        if f.path_vias is None and f.how not in (LEFT, NEVER, NOT_TRIED)
    ]


def void_reasons(placement: str, unassigned: dict[str, int], no_path: list[dict[str, Any]]) -> list[str]:
    """Gate GA's line 5 on one placement: its vias must all sit on a connection's path, and every drawn
    connection must have a path or a known fact. check_via_sum can't fail (the unassigned take up any
    difference), so this is the check: else the placement's shares are void."""
    found = []
    if total := sum(unassigned.values()):
        found.append(f"{total} vias on no connection's path ({', '.join(sorted(unassigned))})")
    if unexplained := [row for row in no_path if not row["fact"]]:
        names = ", ".join(f"c{row['c']} ({row['net']})" for row in unexplained)
        found.append(f"{len(unexplained)} drawn connections with no path and no known fact: {names}")
    return found


def trace_against_copper(conns: list[ConnectionFacts]) -> dict[str, int]:
    """The cross-check beside the split: of the connections the final copper joins, how many have the
    trace's own via count (its last kept try's) equal to the vias on their path; the same for those whose
    stage is known."""
    joined = [f for f in conns if f.path_vias is not None and f.how not in (JOINED, LEFT, NEVER, NOT_TRIED)]
    known = [f for f in joined if f.stage_known]
    return {
        "joined": len(joined),
        "trace_equals_path": sum(1 for f in joined if f.trace_vias == f.path_vias),
        "stage_known": len(known),
        "stage_known_trace_equals_path": sum(1 for f in known if f.trace_vias == f.path_vias),
        "no_path": sum(1 for f in conns if f.path_vias is None and f.how not in (LEFT, NEVER, NOT_TRIED)),
    }


def _mm(nm: float) -> float:
    return round(nm / 1_000_000, 1)


def _lengths(copper: NetCopper | None) -> dict[str, float]:
    return {} if copper is None else {k: _mm(v) for k, v in sorted(copper.length_nm.items())}


def _floor(data: PlacementInput, conns: list[ConnectionFacts]) -> dict[str, Any]:
    """Item 1: connections whose pads share no routable layer, and nets whose pads don't all share one."""
    routable = data.loom_board.routable
    no_share = [f for f in conns if f.shares_layer is False]
    by_net: dict[str, list[Pad]] = defaultdict(list)
    for pad in data.loom_board.pads:
        by_net[pad.net].append(pad)
    tried = {f.net for f in conns}
    needs_via = sorted(
        net
        for net, pads in by_net.items()
        if net in tried and len(pads) > 1 and not frozenset.intersection(*(p.layers & routable for p in pads))
    )
    pours = data.loom_board.pour_nets
    return {
        "routable_layers": sorted(routable),
        "connections_sharing_no_layer": len(no_share),
        "on_nets": len({f.net for f in no_share}),
        "pads_not_found": sum(1 for f in conns if f.shares_layer is None),
        "nets_needing_a_via": len(needs_via),
        "nets_needing_a_via_pour": sum(1 for n in needs_via if n in pours),
        "nets_needing_a_via_signal": sum(1 for n in needs_via if n not in pours),
    }


def _by_net(data: PlacementInput, fr: SessionCopper | None) -> dict[str, Any]:
    """Items 2 and 7: per net, Loom's, Freerouting's and the engineer's vias and track length."""
    loom = loom_copper(data.loom.tracks)
    theirs = fr.nets if fr is not None else {}
    engineer = Counter(via.net for via in data.engineer_board.vias)
    pours = data.loom_board.pour_nets
    names = sorted(set(loom) | set(theirs) | set(engineer))
    rows = []
    for net in names:
        mine = loom[net].vias if net in loom else 0
        row: dict[str, Any] = {
            "net": net,
            "pour": net in pours,
            "loom_vias": mine,
            "freerouting_vias": theirs[net].vias if net in theirs else 0 if fr is not None else None,
            "engineer_vias": engineer.get(net, 0),
            "loom_mm": _lengths(loom.get(net)),
            "freerouting_mm": _lengths(theirs.get(net)),
        }
        row["gap"] = None if row["freerouting_vias"] is None else mine - row["freerouting_vias"]
        rows.append(row)
    if fr is not None:
        top = sorted(rows, key=lambda r: (-r["gap"], r["net"]))[:TOP_NETS]
    else:
        top = sorted(rows, key=lambda r: (-r["loom_vias"], r["net"]))[:TOP_NETS]

    def total(kind: str, pour: bool) -> int | None:
        if kind == "freerouting_vias" and fr is None:
            return None
        return int(sum(r[kind] for r in rows if r["pour"] == pour))

    return {
        "rows": rows,
        "top": [r["net"] for r in top],
        "totals": {
            kind: {"pour": total(kind, True), "signal": total(kind, False)}
            for kind in ("loom_vias", "freerouting_vias", "engineer_vias")
        },
    }


def _like_for_like(
    data: PlacementInput, by_net: dict[str, Any], conns: list[ConnectionFacts]
) -> dict[str, Any] | None:
    """Item 3: nets Freerouting left open, Loom's vias on them against Freerouting's, and the gap without
    them; by connection only where both open pads are a Loom connection's pads (shown, not used)."""
    if data.open_items is None or data.freerouting is None:
        return None
    open_nets = sorted({item.net for item in data.open_items if item.net})
    rows = {r["net"]: r for r in by_net["rows"]}
    loom_on = sum(rows[n]["loom_vias"] for n in open_nets if n in rows)
    fr_on = sum(rows[n]["freerouting_vias"] or 0 for n in open_nets if n in rows)
    gap = sum(r["gap"] or 0 for r in by_net["rows"])
    pairs = {frozenset((pad_key(c.from_pad), pad_key(c.to_pad))) for c in data.trace.connections.values()}
    two_pads = [item for item in data.open_items if len(item.pads) == 2]
    matched = [item for item in two_pads if frozenset(item.pads) in pairs]
    by_conn = {c.c: c for c in conns}
    matched_vias = sum(
        by_conn[c].vias
        for c, conn in data.trace.connections.items()
        if any(
            frozenset(i.pads) == frozenset((pad_key(conn.from_pad), pad_key(conn.to_pad))) for i in matched
        )
    )
    return {
        "open_items": len(data.open_items),
        "open_nets": open_nets,
        "open_by_net": dict(sorted(Counter(item.net for item in data.open_items).items())),
        "loom_vias_on_open_nets": loom_on,
        "freerouting_vias_on_open_nets": fr_on,
        "gap": gap,
        "gap_without_open_nets": gap - (loom_on - fr_on),
        "open_items_with_two_pads": len(two_pads),
        "matched_to_a_loom_connection": len(matched),
        "loom_vias_on_matched_connections": matched_vias,
    }


def unknown_vias(facts: ConnectionFacts) -> int:
    """A connection's given vias whose stage is not known."""
    if facts.via_hows is not None:
        return facts.via_hows.count(STAGE_NOT_KNOWN)
    return 0 if facts.stage_known else facts.vias


def _by_stage(conns: list[ConnectionFacts]) -> dict[str, dict[str, int]]:
    """Item 4: connections and their given vias by how their final copper was drawn, where that is surely
    the drawing that stands; the rest under "stage not known". With the new lines (B438) each via is counted
    under the stage that drew it, and a connection whose vias several stages drew under SEVERAL."""
    found: dict[str, dict[str, int]] = {}

    def row(how: str) -> dict[str, int]:
        return found.setdefault(how, {"connections": 0, "vias": 0})

    for facts in conns:
        how = facts.how if facts.stage_known else STAGE_NOT_KNOWN
        row(how)["connections"] += 1
        if facts.via_hows is None:
            row(how)["vias"] += facts.vias
        for via_how in facts.via_hows or ():
            row(via_how)["vias"] += 1
    order = [*MOVE_WORDS.values(), REPAIR, FALLBACK, SEVERAL, JOINED, LEFT, NOT_TRIED, NEVER, STAGE_NOT_KNOWN]
    return {how: found[how] for how in sorted(found, key=lambda h: (order.index(h) if h in order else 99, h))}


def _bucket(value: int) -> str:
    return str(value) if value < 3 else "3 or more"


def _by_shape(conns: list[ConnectionFacts]) -> dict[str, Any]:
    """Item 5: connections by the vias on their path in the final copper; the down and up pairs and what each
    hops over."""
    by_vias = Counter("no path" if f.path_vias is None else _bucket(f.path_vias) for f in conns)
    down_up = [f for f in conns if f.path_vias == 2 and f.shares_layer]
    hops = Counter(_bucket(f.hops[0]) if f.hops else "not read" for f in down_up)
    pairs = [h for f in conns if f.hops for h in f.hops]
    return {
        "connections_by_vias": {k: by_vias.get(k, 0) for k in ("0", "1", "2", "3 or more", "no path")},
        "down_and_up": len(down_up),
        "down_and_up_by_hops": {k: hops.get(k, 0) for k in ("0", "1", "2", "3 or more", "not read")},
        "via_pairs_read": len(pairs),
        "via_pairs_hopping_nothing": sum(1 for h in pairs if h == 0),
        "connections_with_2_or_more_vias_not_read": sum(
            1 for f in conns if (f.path_vias or 0) >= 2 and f.hops is None
        ),
    }


def _near(points: Iterable[tuple[int, int]], boxes: list[Any]) -> tuple[int, int]:
    near = far = 0
    for x, y in points:
        if any(box.distance(x, y) <= NEAR_NM for box in boxes):
            near += 1
        else:
            far += 1
    return near, far


def _by_place(data: PlacementInput, fr: SessionCopper | None) -> dict[str, Any] | None:
    """Item 6: vias within 3 mm of the fine-pitch chips' pad boxes, against the rest of the board."""
    parts = FINE_PITCH_PARTS.get(data.board)
    if not parts:
        return None
    boxes = [pad.box for pad in data.loom_board.pads if pad.part in parts]
    theirs = [pad.box for pad in data.engineer_board.pads if pad.part in parts]
    loom = _near(((t.ax, t.ay) for t in data.loom.tracks if t.kind == "via"), boxes)
    engineer = _near(((v.x, v.y) for v in data.engineer_board.vias), theirs)
    found: dict[str, Any] = {"parts": list(parts), "loom": loom, "engineer": engineer}
    found["freerouting"] = _near(((x, y) for _, x, y in fr.vias), boxes) if fr is not None else None
    return found


def _excess_by_cause(
    by_net: dict[str, Any], conns: list[ConnectionFacts], open_nets: set[str], unassigned: dict[str, int]
) -> dict[str, Any]:
    """Gate GA's lines 1 and 2 on one placement: each net's excess over Freerouting's vias, given to one
    cause; a signal net's excess shared over its connections' vias in proportion."""
    causes = dict.fromkeys(CAUSES, 0.0)
    a_on_open = 0.0
    per_net: dict[str, list[ConnectionFacts]] = defaultdict(list)
    for facts in conns:
        per_net[facts.net].append(facts)
    for row in by_net["rows"]:
        excess = max(0, row["gap"] or 0)
        if not excess:
            continue
        if row["pour"]:
            causes["a"] += excess
            a_on_open += excess if row["net"] in open_nets else 0
            continue
        if row["net"] in open_nets:
            causes["e"] += excess
            continue
        weights = [(cause, n) for f in per_net.get(row["net"], []) for cause, n in f.parts.items() if n]
        if unassigned.get(row["net"]):
            weights.append(("unassigned", unassigned[row["net"]]))
        total = sum(v for _, v in weights)
        if not total:
            causes["unread"] += excess
            continue
        for cause, vias in weights:
            causes[cause] += excess * vias / total
    return {
        "causes": {k: round(v, 3) for k, v in causes.items()},
        "a_on_nets_freerouting_left_open": a_on_open,
        "excess": round(sum(causes.values()), 3),
        "gap": sum(r["gap"] or 0 for r in by_net["rows"]),
    }


def _most_per_pad(data: PlacementInput) -> int:
    """The most vias one pad's join left standing (B711; exit check 14 wants at most one): 0 with no joins.
    A `pour_join` line is one pad (a pad's name is not unique), so the lines are counted, not the names."""
    final = data.trace.final
    if final is None:
        return 0
    return max((sum(1 for v in ids if v in final.vias) for ids in final.join_vias), default=0)


def count_placement(data: PlacementInput) -> dict[str, Any]:
    """Items 1 to 7 and gate GA's excess by cause for one placement (check_via_sum: ViaSumError)."""
    fr = None
    if data.freerouting is not None:
        fr = session_copper(data.freerouting.session, data.loom_board.layer_by_user_name())
    conns, unassigned, pour_vias, kept_vias = _connection_facts(data)
    apart = {net: pour_vias.get(net, 0) + kept_vias.get(net, 0) for net in set(pour_vias) | set(kept_vias)}
    check_via_sum(data.name, conns, unassigned, data.loom.tracks, apart)
    no_path = no_path_rows(data.name, conns)
    by_net = _by_net(data, fr)
    like = _like_for_like(data, by_net, conns)
    found: dict[str, Any] = {
        "name": data.name,
        "board": data.board,
        "loom_vias": sum(1 for t in data.loom.tracks if t.kind == "via"),
        "loom_left": data.loom.left,
        "freerouting_vias": None if fr is None else sum(n.vias for n in fr.nets.values()),
        "freerouting_left": None if data.freerouting is None else data.freerouting.left,
        "engineer_vias": len(data.engineer_board.vias),
        "connections": len(conns),
        "trace_connection_count": data.trace.connection_count,
        "item1_floor": _floor(data, conns),
        "item2_by_net": by_net,
        "item3_like_for_like": like,
        "item4_by_stage": _by_stage(conns),
        "item5_by_shape": _by_shape(conns),
        "item6_by_place": _by_place(data, fr),
        "causes_by_connection": dict(Counter(f.cause for f in conns if f.vias)),
        "unassigned": unassigned,
        "pour_vias": sum(pour_vias.values()),
        "pour_vias_by_net": pour_vias,
        "pour_vias_kept_unjoined": sum(kept_vias.values()),
        "pour_vias_kept_unjoined_by_net": kept_vias,
        "pour_vias_per_pad_max": _most_per_pad(data),
        "stage_not_known": {
            "connections": sum(1 for f in conns if unknown_vias(f)),
            "vias": sum(unknown_vias(f) for f in conns),
        },
        "unread_vias": sum(f.vias for f in conns if f.cause == "unread"),
        "trace_against_copper": trace_against_copper(conns),
        "trace_nets_differ": len(via_sum_mismatch(data.trace, data.loom.tracks)),
        "no_path": no_path,
        "loop_choice": sum(1 for f in conns if f.choice_matters),
        "void_reasons": void_reasons(data.name, unassigned, no_path)
        + new_line_problems(data.trace, data.loom.tracks),
        "new_lines": _new_lines_facts(data.trace, conns),
    }
    if fr is not None and like is not None:
        found["gate_ga"] = _excess_by_cause(by_net, conns, set(like["open_nets"]), unassigned)
    return found


# --- gate GA over all placements ---

CANDIDATES = ("a", "b", "c", "d")


def _line3(share: float) -> str:
    if share >= 0.30:
        return "30 % or more: switches its task on"
    if share < 0.10:
        return "under 10 %: no task"
    return "10 % to 30 %: the lead decides and writes why"


def gate_ga(placements: list[dict[str, Any]]) -> dict[str, Any]:
    """Gate GA's shares over every placement that has them and is not void, and what decision lines 3 and 4
    say (the arithmetic only: the lead reads it and decides). Partial when a placement is left out (no
    Freerouting half) or void (gate GA's line 5): then no decision line applies yet, and the lines say only
    what they would say if these rows were all."""
    used = [p for p in placements if "gate_ga" in p and not p.get("void_reasons")]
    causes = {k: round(sum(p["gate_ga"]["causes"][k] for p in used), 3) for k in CAUSES}
    excess = sum(causes.values())
    shares = {k: (v / excess if excess else 0.0) for k, v in causes.items()}
    partial = len(used) < len(placements)
    line3 = {k: _line3(shares[k]) for k in CANDIDATES}
    line3["e"] = "never a code task: goes to the user with the via bar (Q29)"
    candidates_sum = sum(shares[k] for k in CANDIDATES)
    stopped = excess > 0 and all(shares[k] < 0.30 for k in CANDIDATES) and candidates_sum < 0.60
    return {
        "placements": [p["name"] for p in used],
        "left_out": [p["name"] for p in placements if "gate_ga" not in p],
        "void": {p["name"]: p["void_reasons"] for p in placements if p.get("void_reasons")},
        "partial": partial,
        "rows_used": len(used),
        "rows_needed": len(placements),
        "causes": causes,
        "shares": {k: round(v, 4) for k, v in shares.items()},
        "excess": round(excess, 3),
        "gap": sum(p["gate_ga"]["gap"] for p in used),
        "a_on_nets_freerouting_left_open": sum(p["gate_ga"]["a_on_nets_freerouting_left_open"] for p in used),
        "line3": line3,
        "line4_stopped": stopped,
        "candidates_share": round(candidates_sum, 4),
    }
