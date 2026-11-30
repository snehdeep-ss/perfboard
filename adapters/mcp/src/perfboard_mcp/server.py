"""The MCP server: the Workbench's methods as MCP tools (D1-T16; list and examples: docs/design/mcp-tools.md).

24 tools in all; `plain` keeps the 10 without the search, the router, pictures, saving (L1-T2), the bug report
(L1-T7), the physics estimates (`check_physics`, M5-T19), the 6 calculators (SK-T8) and the layout playbook
(SK-T9, also an MCP prompt): the head-to-head's plain arm (D1-T17). `full-no-playbook` has all but the
playbook: the arm SK-T10 measures it against.
`--no-save` leaves save_board and bug_report out, the two tools that write into perfboard-out/ (the
head-to-head's runs, as they were measured). `schematics` True (`--schematic`, M8b-T9) adds the 8 schematic
tools to a full set (save_schematic only when saving) and, in `full`, the schematic playbook: off by default
(0.2.0: the image turns them on with `mcp --schematic`), so the launch's tool sets stay as they were.
`freerouting` False (the container image, `--no-freerouting`) offers perfboard's in-house router only: no
router to pick, no rip_up (B494). Each description is short: the AI reads them on every turn. A refusal (the
engine's, or a bad argument) comes back as a tool error with the engine's code and hint, never as a crash.
"""

from __future__ import annotations

from collections.abc import Awaitable, Callable
from typing import Annotated, Literal

from mcp.server.mcpserver import Context, Image, MCPServer
from mcp.server.mcpserver.exceptions import ToolError
from pydantic import BeforeValidator, Field

from perfboard_mcp import answers, calculators, kicadnames, playbook, publicname, reporting, schematic
from perfboard_mcp.calculators import Cited, Load, Mode, Rail, State
from perfboard_mcp.engine import EngineError
from perfboard_mcp.tools import Move, NetCurrent, Progress, Workbench

INSTRUCTIONS = (
    "perfboard: place, route and check a KiCad board. Open a board first (open_board with no name lists "
    "them). Parts by refdes; places in mm and angles in degrees, KiCad's axes (x right, y down). Every "
    "change is one revision you can undo. Views are capped: ask for fewer items or a region if an answer "
    "is cut. Part lists take patterns (RV*, J?). On a board that is already routed, placing parts throws the "
    "routing away: ask the user first."
)
# The full set's lines more, saving (L1-T2) and the calculators (SK-T8): the plain set has neither, and its
# instructions name neither.
SAVE_INSTRUCTIONS = (
    " When the user wants the result, save_board writes it into perfboard-out/ at the top of the folder you "
    "gave perfboard, never inside the board's own folder (a new folder each time, never over a file), for "
    "the user's own KiCad version where it can, and says which KiCad opens it."
)
REPORT_INSTRUCTIONS = (
    " When the user wants to report a problem, bug_report packs a zip in perfboard-out/ for them to share "
    "if they choose (nothing is sent); it holds their board unless they ask for none. Never upload, "
    "attach or send that file yourself, by any tool."
)
CALCULATOR_INSTRUCTIONS = (
    " The calculators (calc_*) need no board, and every number needs its source: {value, source: {kind, "
    "title, locator, quote}}; cite a calculator's result by its run (kind calc, title its method, locator "
    "its calc_id)."
)
PLAYBOOK_INSTRUCTIONS = (
    " Before placing a board, read layout_playbook: with no section it gives its sections and the order of "
    "work."
)

SCHEMATIC_INSTRUCTIONS = (
    " Schematics (one design open at a time: open_schematic closes the board, open_board the schematic): "
    "open_schematic, then apply_schematic with ops by meaning (sheets, parts with their symbol's KiCad text, "
    "pins joined by net name; never places); the engine numbers parts, draws, and proves every call."
)
SCHEMATIC_PLAYBOOK_INSTRUCTIONS = (
    " Before drawing a schematic, read schematic_playbook: with no section it gives its sections and the "
    "order of work."
)

ToolSet = Literal["full", "full-no-playbook", "plain"]
Names = tuple[str, ...]  # a list in JSON; a tuple so the default can be shared safely


def _kicad_form(bench: Workbench | None) -> frozenset[str]:
    """The net names an answer keeps in KiCad's form (B848): the open board's that read like another's."""
    return bench.read_alike_nets if bench is not None else frozenset()


async def _guarded[T](bench: Workbench | None, call: Callable[[], Awaitable[T]]) -> T:
    """The tool's answer, or a tool error (at most 4 KB) the AI can act on; names in both as people read them
    (B837: kicadnames, the one place), but a net whose name reads like another's in KiCad's form (B848)."""
    try:
        answer = await call()
    except EngineError as error:
        plain = answers.engine_error_words(error.code, error.message)
        text = publicname.public_words(str(error)) + (f"\n{plain}" if plain else "")
        raise ToolError(answers.fit(kicadnames.readable(text, _kicad_form(bench)))) from error
    except ValueError as error:
        text = publicname.public_words(str(error))
        raise ToolError(answers.fit(kicadnames.readable(text, _kicad_form(bench)))) from error
    return kicadnames.readable_answer(answer, _kicad_form(bench), answers.MAX_ANSWER_BYTES)


def _progress(ctx: Context) -> Progress:
    async def report(value: float, total: float, stage: str) -> None:
        await ctx.report_progress(value, total, kicadnames.readable(publicname.public_words(stage)))

    return report


def build_server(
    bench: Workbench,
    tool_set: ToolSet,
    save: bool = True,
    freerouting: bool = True,
    schematics: bool = False,
) -> MCPServer:
    """The server with `tool_set`; `save` False leaves save_board out of a full set (the head-to-head's runs,
    which must stay as they were measured); `freerouting` False offers only perfboard's own router (the image,
    which has no Freerouting); `schematics` True adds the schematic tools to a full set (M8b-T9)."""
    saving = save and tool_set != "plain"
    with_schematics = schematics and tool_set != "plain"
    instructions = INSTRUCTIONS
    instructions += SAVE_INSTRUCTIONS + REPORT_INSTRUCTIONS if saving else ""
    instructions += CALCULATOR_INSTRUCTIONS if tool_set != "plain" else ""
    instructions += PLAYBOOK_INSTRUCTIONS if tool_set == "full" else ""
    instructions += SCHEMATIC_INSTRUCTIONS if with_schematics else ""
    instructions += SCHEMATIC_PLAYBOOK_INSTRUCTIONS if with_schematics and tool_set == "full" else ""
    server = MCPServer("perfboard", instructions=instructions)
    _add_plain_tools(server, bench)
    if with_schematics:
        _add_open_board_beside_schematics(server, bench)
    else:
        _add_open_board(server, bench)
    if tool_set != "plain":
        _add_full_tools(server, bench, freerouting)
        _add_physics(server, bench)
        _add_part_calculators(server, bench)
        _add_power_calculators(server, bench)
    if saving:
        _add_save(server, bench)
        _add_report(server, bench, reporting.RunFacts(tool_set, freerouting, bench.uses_named_engine))
    if tool_set == "full":
        _add_playbook(server)
    if with_schematics:
        _add_schematic_tools(server, bench)
        if saving:
            _add_schematic_save(server, bench)
        if tool_set == "full":
            _add_schematic_playbook(server)
    return server


def _add_open_board(server: MCPServer, bench: Workbench) -> None:
    """open_board, one of the 10 tools of both tool sets, as the launch has it."""

    @server.tool(structured_output=False)
    async def open_board(
        board: Annotated[str, Field(description="board path as listed; empty lists the boards")] = "",
    ) -> str:
        """Open a board (closing the one open), or list the boards when no name is given. If the answer has
        warnings (the board asks for what perfboard doesn't do), tell the user them before any change."""
        return await _guarded(bench, lambda: bench.open_board(board))


def _add_open_board_beside_schematics(server: MCPServer, bench: Workbench) -> None:
    """open_board with the schematic tools (M8b-T9): it also closes an open schematic, never one with changes
    not saved unless told to discard them."""

    @server.tool(structured_output=False)
    async def open_board(
        board: Annotated[str, Field(description="board path as listed; empty lists the boards")] = "",
        discard: Annotated[
            bool, Field(description="close an open schematic with changes not saved; ask the user first")
        ] = False,
    ) -> str:
        """Open a board (closing the open board or schematic), or list the boards when no name is given. A
        schematic with changes not saved is refused unless discard is true (its work can't be brought back):
        save_schematic first or ask the user. If the answer has warnings (the board asks for what perfboard
        doesn't do), tell the user them before any change."""
        return await _guarded(bench, lambda: bench.open_board(board, discard))


def _add_plain_tools(server: MCPServer, bench: Workbench) -> None:
    """The other 9 tools of both tool sets: the views, moves, undo, DRC and the numbers."""

    @server.tool(structured_output=False)
    async def list_parts(
        parts: Annotated[
            Names,
            Field(description='refdes, a pattern ("RV*"), or "net:GND", "group:x", "region:y"; empty: all'),
        ] = (),
        region_mm: Annotated[list[float] | None, Field(description="[x1, y1, x2, y2] mm instead")] = None,
        max_items: Annotated[int, Field(description="at most this many parts")] = 25,
    ) -> str:
        """Parts with value, footprint, place (mm), rotation, side, lock and box; up to 5 named ones also each
        pin's net. A long list comes in a short form (name, place, angle, side)."""
        return await _guarded(bench, lambda: bench.list_parts(parts, region_mm, max_items))

    @server.tool(structured_output=False)
    async def show_net(net: str, max_items: int = 40) -> str:
        """A net's pads, copper and unrouted connections."""
        return await _guarded(bench, lambda: bench.show_net(net, max_items))

    @server.tool(structured_output=False)
    async def show_unrouted(max_items: int = 30) -> str:
        """Every connection still missing copper (ratsnest lines), by net."""
        return await _guarded(bench, lambda: bench.show_unrouted(max_items))

    @server.tool(structured_output=False)
    async def show_regions(max_items: int = 30) -> str:
        """Rule areas, groups and schematic sheets with their parts."""
        return await _guarded(bench, lambda: bench.show_regions(max_items))

    @server.tool(structured_output=False)
    async def show_decoupling(max_items: int = 30) -> str:
        """Power and ground nets, and which capacitor decouples which IC pin (each with its reason)."""
        return await _guarded(bench, lambda: bench.show_decoupling(max_items))

    @server.tool(structured_output=False)
    async def move_parts(moves: list[Move], intent: str = "") -> str:
        """Move, turn or flip parts (one move per part): all in one revision, or none if one is refused."""
        return await _guarded(bench, lambda: bench.move_parts(moves, intent))

    @server.tool(structured_output=False)
    async def undo(steps: Annotated[int, Field(description="how many of your changes to undo")] = 1) -> str:
        """Undo your last changes."""
        return await _guarded(bench, lambda: bench.undo(steps))

    @server.tool(structured_output=False)
    async def check_drc(
        max_findings: Annotated[
            int,
            Field(description="how many findings of each type to list (errors first); the answer holds 4 KB"),
        ] = 15,
        parts: Annotated[
            Names,
            Field(
                description='check only these parts (names, "U*"), fast; NOT the whole board; empty: full DRC'
            ),
        ] = (),
    ) -> str:
        """Design rule check: counts by type, then the first findings of each type (errors, then warnings)
        with their places, layers and items (each by kind, part and net: "pad of U5 [GND]", "zone [GND]").
        With parts: a quick check of those parts only, which says what it left out; run it with no parts to
        finish."""
        return await _guarded(bench, lambda: bench.check_drc(max_findings, parts))

    @server.tool(structured_output=False)
    async def metrics() -> str:
        """The open board now: revision, unrouted connections, ratsnest and track length, vias."""
        return await _guarded(bench, bench.metrics)


def _add_full_tools(server: MCPServer, bench: Workbench, freerouting: bool) -> None:
    """The 4 tools only the full set has: the placement search, the refill of the pours (M5-T10), the router
    (with Freerouting by name, or perfboard's own only) and pictures."""

    @server.tool(structured_output=False)
    async def place_parts(
        ctx: Context,
        movable: Annotated[
            Names, Field(description='parts it may move (names, "R*"); empty: all it may')
        ] = (),
        fixed: Annotated[Names, Field(description='parts to keep where they are (names, "RV*")')] = (),
        seeds: Annotated[int, Field(description="independent searches, best kept; 0: 8")] = 0,
        time_limit_s: Annotated[int, Field(description=f"0: {answers.DEFAULT_PLACE_S} s; at most 1800")] = 0,
        intent: str = "",
        gap_mm: Annotated[
            float,
            Field(description="mm kept between parts for tracks and vias, 0 to 10; 1 may route more"),
        ] = answers.DEFAULT_GAP_MM,
    ) -> str:
        """EXPERIMENTAL. Place parts by search: short wires, decoupling caps at their pins, no overlaps. One
        revision. Before it commits, KiCad's clearance, short and hole-clearance checks judge the parts it
        moved: a try with a new finding is not committed (it takes the next best clean try, or refuses: "not
        legal: copper", the parts named). Pours, the old tracks and the other DRC types are not judged then.
        Always check the result: check_drc with no parts. On a board packed tighter
        than our rule allows (roughly: no two parts' courtyards may meet) it may refuse, or leave parts
        further apart than a designer would; a refusal names each part's rule and the other part, and says
        how many parts already broke the rule before the job. On a board that is already placed,
        route and check it as placed first (route_board, check_drc); place parts only when the user asks (a
        task that asks for placement counts as asking). Locked parts stay; connectors, mounting holes, test
        points and keepout owners too unless named in movable; a movable list moves only its parts. On a
        routed board this throws the routing away: ask the user first."""
        return await _guarded(
            bench,
            lambda: bench.place_parts(movable, fixed, seeds, time_limit_s, intent, _progress(ctx), gap_mm),
        )

    @server.tool(structured_output=False)
    async def refill_zones() -> str:
        """Refill every copper pour for the parts as they are now: one revision, undo takes it back. Call it
        once the placing and routing are done, before the last check_drc, not after every move (a refill
        takes about a second; route_board refills them too). check_drc with no parts then sees the pours'
        findings, which a quick check never looks at."""
        return await _guarded(bench, bench.refill_zones)

    if freerouting:
        _add_router_choice(server, bench)
    else:
        _add_own_router(server, bench)

    @server.tool(structured_output=False)
    async def picture(
        layers: Annotated[Names, Field(description="e.g. F.Cu, B.Cu, F.SilkS, Edge.Cuts; empty: those")] = (),
        highlight_nets: Annotated[Names, Field(description="up to 8 nets in bright colours")] = (),
        marks: Annotated[
            tuple[Literal["drc", "decoupling", "fixed"], ...], Field(description="what to mark")
        ] = (),
        region_mm: Annotated[list[float] | None, Field(description="[x1, y1, x2, y2] mm; empty: all")] = None,
        width_px: Annotated[int, Field(description=f"0: {answers.DEFAULT_PICTURE_PX}; at most 1568")] = 0,
    ) -> list[Image | str]:
        """A PNG of the board: nets highlighted; DRC errors, decoupling pairs or fixed parts marked."""
        image, summary = await _guarded(
            bench, lambda: bench.picture(layers, highlight_nets, marks, region_mm, width_px)
        )
        return [Image(data=image, format="png"), summary]


PhysicsCheck = Literal["power_loops", "return_path", "too_thin"]


def _add_physics(server: MCPServer, bench: Workbench) -> None:
    """check_physics (M5-T19): the engine's physics estimates, in both full sets (with the playbook and
    without: the playbook stays the only difference between the head-to-head's arms) and the image's."""

    @server.tool(structured_output=False)
    async def check_physics(
        checks: Annotated[
            tuple[PhysicsCheck, ...],
            Field(description="empty: power_loops and return_path, and too_thin when currents are given"),
        ] = (),
        parts: Annotated[
            Names, Field(description='only findings on these parts (names, "U*") or their nets; empty: all')
        ] = (),
        nets: Annotated[
            Names,
            Field(
                description="only findings on these nets; for a plane net (GND), the likely fast findings "
                "over it are listed, the rest counted"
            ),
        ] = (),
        region_mm: Annotated[
            list[float] | None, Field(description="[x1, y1, x2, y2] mm instead of parts and nets")
        ] = None,
        currents: Annotated[
            tuple[NetCurrent, ...],
            Field(description="for too_thin: each net's current and allowed rise, each with its source"),
        ] = (),
        list_slow: Annotated[
            bool, Field(description="return_path: also list findings on nets no name calls fast")
        ] = False,
        details: Annotated[
            bool,
            Field(description="each check's full list of what it can't know, its rules of thumb and sources"),
        ] = False,
    ) -> str:
        """Estimates of what KiCad's DRC doesn't check, on the board as it is now (reads only): power loops (a
        switching regulator's hot loop and switch node, decoupling loops: pad centre to pad centre), return
        path (signal tracks over a gap in their plane, layer changes with no return via near), tracks too
        thin for a given current. Estimates from geometry by simple rules, never measurements: each check's
        answer says in one line what it can't know; pass that on, and never call a board right or wrong by
        it. Call it with details true once when you first tell the user about a check's result, so you can
        say what the check does not cover. Call it after routing, before you tell the user the board is
        done, and after a refill_zones if the answer says the pours are stale. too_thin needs each net's
        current and allowed rise with a source (a datasheet's number or the user's); never give a guessed
        current: ask the user. A net with no current is not checked."""
        return await _guarded(
            bench, lambda: bench.check_physics(checks, parts, nets, region_mm, currents, list_slow, details)
        )


def _add_router_choice(server: MCPServer, bench: Workbench) -> None:
    """route_board with both routers: perfboard's in-house router by default (the engine's "loom"),
    Freerouting by name (a build from source). The old value "loom" is still accepted but not named (B687)."""

    @server.tool(structured_output=False)
    async def route_board(
        ctx: Context,
        existing_tracks: Annotated[
            Literal["auto", "keep", "clear", "rip_up"],
            Field(description="auto: start empty if parts moved since the tracks were made, else keep them"),
        ] = "auto",
        time_limit_s: Annotated[int, Field(description=f"0: {answers.DEFAULT_ROUTE_S} s; at most 1800")] = 0,
        intent: str = "",
        router: Annotated[
            Literal["in-house", "freerouting"],
            BeforeValidator(publicname.accept_old_spelling),
            Field(
                description="in-house: perfboard's in-house router, fast; more vias than Freerouting on "
                "dense boards. freerouting: minutes on big boards; the only one for rip_up"
            ),
        ] = publicname.IN_HOUSE,
    ) -> str:
        """Route the board: perfboard's in-house router by default, or Freerouting. One revision; says
        completion, vias, and names what is left. The in-house router may leave connections on a big board:
        check show_unrouted."""
        return await _guarded(
            bench, lambda: bench.route_board(existing_tracks, time_limit_s, intent, _progress(ctx), router)
        )


def _add_own_router(server: MCPServer, bench: Workbench) -> None:
    """route_board with perfboard's own router only (the image: no Freerouting in it, BACKLOG B494). A router
    named anyway, or the engine's ROUTER_UNAVAILABLE, gets the plain answer `answers.NO_FREEROUTING`."""

    @server.tool(structured_output=False)
    async def route_board(
        ctx: Context,
        existing_tracks: Annotated[
            Literal["auto", "keep", "clear"],
            Field(description="auto: start empty if parts moved since the tracks were made, else keep them"),
        ] = "auto",
        time_limit_s: Annotated[int, Field(description=f"0: {answers.DEFAULT_ROUTE_S} s; at most 1800")] = 0,
        intent: str = "",
        router: Annotated[
            str, Field(description="leave it out: perfboard's in-house router is the only one")
        ] = "",
    ) -> str:
        """Route the board with perfboard's in-house router. One revision; says completion, vias, and names
        what is left. It may leave connections on a big board: check show_unrouted."""
        if router not in ("", publicname.IN_HOUSE, publicname.ENGINE_NAME):
            raise ToolError(answers.NO_FREEROUTING)
        try:
            return await _guarded(
                bench,
                lambda: bench.route_board(
                    existing_tracks, time_limit_s, intent, _progress(ctx), publicname.ENGINE_NAME
                ),
            )
        except ToolError as error:
            if str(error).startswith("ROUTER_UNAVAILABLE"):
                raise ToolError(answers.NO_FREEROUTING) from error
            raise


def _add_save(server: MCPServer, bench: Workbench) -> None:
    """save_board (L1-T2): the full sets have it, unless the adapter is started with --no-save."""

    @server.tool(structured_output=False)
    async def save_board(
        accept_loss: Annotated[
            bool,
            Field(
                description="only after a save_board answer named what the user's KiCad would lose and the "
                "user said yes to exactly that; never set it on your own"
            ),
        ] = False,
    ) -> str:
        """Save the board as it is now into perfboard-out/ at the top of the folder you gave perfboard (not
        inside the board's own folder), with this session's journal:
        a new folder each time, never over a file; the user's own files are not touched. Saved for the KiCad
        version of the board file the user gave (9.0 or 10.0), unless KiCad would have to cut something: then
        in the newest format, and the answer names the losses. Ask the user before saving again with
        accept_loss. Says which KiCad opens it."""
        return await _guarded(bench, lambda: bench.save_board(accept_loss))


def _add_report(server: MCPServer, bench: Workbench, run: reporting.RunFacts) -> None:
    """bug_report (L1-T7): offered with save_board, since both write into perfboard-out/; so the full sets
    have it, unless the adapter is started with --no-save."""

    @server.tool(structured_output=False)
    async def bug_report(
        include_board: Annotated[
            bool,
            Field(
                description="false: leave the board out (journal and versions only); ask the user, who may "
                "not want their design in the file"
            ),
        ] = True,
    ) -> str:
        """Only when the user wants to report a problem: pack this session into one zip in perfboard-out/ at
        the top of the folder you gave perfboard, on their disk. NOTHING IS SENT: the user decides whether
        to share the file. Never upload, attach or send this file yourself, by any tool; only the user
        shares it. It holds the session's journal, the versions and, unless include_board is false, the
        user's board as it was opened with its project and rules: their design, which a public issue would
        make public. Ask the user about the board first if they have not said. A new file each time, never
        over one. The answer lists every file with its size and what to tell the user."""
        return await _guarded(bench, lambda: bench.bug_report(include_board, run))


# Which part of a list calculator's answer to give, when the whole doesn't fit in 4 KB.
ShowArgument = Annotated[
    calculators.Show,
    Field(
        description='all: what fits in 4 KB; "rows", "inputs" or "working": that part alone, when an answer '
        "says it left lines out"
    ),
]


def _add_part_calculators(server: MCPServer, bench: Workbench) -> None:
    """3 of the 6 calculators (SK-T8), full set only: a crystal's, a regulator's and a track's. Each needs no
    board; each number comes with its source."""

    @server.tool(structured_output=False)
    async def calc_crystal_caps(load_capacitance_pf: Cited, stray_capacitance_pf: Cited) -> str:
        """A crystal's two equal load capacitors (ST AN2867): CL from the crystal's datasheet; Cs the
        microcontroller pins' capacitance plus the board's."""
        return await _guarded(
            bench,
            lambda: bench.calculate(
                calculators.crystal_caps_request(load_capacitance_pf, stray_capacitance_pf)
            ),
        )

    @server.tool(structured_output=False)
    async def calc_regulator_heat(
        kind: Literal["linear", "switching"],
        input_voltage_v: Cited,
        output_voltage_v: Cited,
        output_current_ma: Cited,
        theta_ja_c_per_w: Annotated[Cited, Field(description="junction to air, °C per W")],
        ambient_c: Cited,
        max_junction_c: Cited,
        ground_current_ma: Annotated[Cited | None, Field(description="linear: its own current")] = None,
        efficiency_percent: Annotated[Cited | None, Field(description="switching: at this load")] = None,
        outside_loss_mw: Annotated[Cited | None, Field(description="switching: the inductor's loss")] = None,
    ) -> str:
        """A regulator's loss, junction temperature and the limits that keep it cool (linear: TI SBVA027;
        switching: TI LM26420, SNVA951)."""
        request = calculators.regulator_heat_request(
            kind=kind,
            input_voltage_v=input_voltage_v,
            output_voltage_v=output_voltage_v,
            output_current_ma=output_current_ma,
            theta_ja_c_per_w=theta_ja_c_per_w,
            ambient_c=ambient_c,
            max_junction_c=max_junction_c,
            ground_current_ma=ground_current_ma,
            efficiency_percent=efficiency_percent,
            outside_loss_mw=outside_loss_mw,
        )
        return await _guarded(bench, lambda: bench.calculate(request))

    @server.tool(structured_output=False)
    async def calc_track_width(
        layer: Literal["outer", "inner"],
        current_ma: Cited,
        copper_thickness_mm: Annotated[
            Cited, Field(description="the fab's finished copper: 2 oz is 0.06858")
        ],
        temperature_rise_c: Annotated[Cited | None, Field(description="gives the width")] = None,
        width_mm: Annotated[Cited | None, Field(description="gives the rise")] = None,
    ) -> str:
        """A track's width for a current and temperature rise, or its rise at a width (Brooks and Adam's fit
        of IPC-2152's charts; inner layers at 2 oz only). Give the rise or the width."""
        return await _guarded(
            bench,
            lambda: bench.calculate(
                calculators.track_width_request(
                    layer=layer,
                    current_ma=current_ma,
                    copper_thickness_mm=copper_thickness_mm,
                    temperature_rise_c=temperature_rise_c,
                    width_mm=width_mm,
                )
            ),
        )


def _add_power_calculators(server: MCPServer, bench: Workbench) -> None:
    """The other 3 (SK-T8): average current, the power budget and battery life. The two that take lists also
    take `show`, for an answer that doesn't fit in 4 KB."""

    @server.tool(structured_output=False)
    async def calc_average_current(
        states: Annotated[list[State], Field(description="1 to 256")], show: ShowArgument = "all"
    ) -> str:
        """The average and peak current over a cycle of states, each a current and a time (TI SWRA478D)."""
        return await _guarded(
            bench, lambda: bench.calculate(calculators.average_current_request(states), show)
        )

    @server.tool(structured_output=False)
    async def calc_power_budget(
        battery_voltage_v: Cited,
        modes: Annotated[list[Mode], Field(description="1 to 32")],
        rails: Annotated[list[Rail], Field(description="1 to 64, each fed by the battery or a rail")],
        loads: Annotated[list[Load], Field(description="1 to 256")],
        show: ShowArgument = "all",
    ) -> str:
        """Each rail's current, power and regulator loss in each mode, back to the battery's average and peak
        (cite the run's calc_id in calc_battery_life)."""
        return await _guarded(
            bench,
            lambda: bench.calculate(
                calculators.power_budget_request(battery_voltage_v, modes, rails, loads), show
            ),
        )

    @server.tool(structured_output=False)
    async def calc_battery_life(capacity_mah: Cited, average_current_ma: Cited) -> str:
        """A battery's life: capacity over average current (TI SWRA478D); self-discharge left out."""
        return await _guarded(
            bench, lambda: bench.calculate(calculators.battery_life_request(capacity_mah, average_current_ma))
        )


def _add_playbook(server: MCPServer) -> None:
    """The layout playbook (SK-T9), full set only (its rules name the full set's tools): a tool by section,
    which every MCP client can call, and the whole text as a prompt."""

    @server.tool(structured_output=False)
    async def layout_playbook(
        section: Annotated[
            str, Field(description="a section's name; empty: the sections and the order of work")
        ] = "",
    ) -> str:
        """How to lay out a board: rules, each with why, the tool that checks it, and its source."""

        async def read() -> str:
            return playbook.answer(section)

        return await _guarded(None, read)

    @server.prompt(
        name="layout_playbook", description="The whole layout playbook: every rule, why, check and source"
    )
    def layout_playbook_prompt() -> str:
        return playbook.whole()


def _add_schematic_tools(server: MCPServer, bench: Workbench) -> None:
    """The schematic tools (M8b-T9) but saving: open, change, lay out again (M8b2-T8), check, look, undo.
    Each is one engine call on the open schematic session."""

    @server.tool(structured_output=False)
    async def open_schematic(
        name: Annotated[str, Field(description="a new, empty schematic; its saved files get this name")] = "",
        project: Annotated[
            str,
            Field(description="instead: a KiCad project here (.kicad_pro, .kicad_sch or folder), read only"),
        ] = "",
        discard: Annotated[
            bool, Field(description="close a board or schematic with changes not saved; ask the user first")
        ] = False,
    ) -> str:
        """Start a new schematic, or open a KiCad project read only (ERC, sheets, pictures, saving; no
        edits); with neither, list the projects. Closes the open board or schematic: one design at a time; one
        with changes not saved is refused unless discard is true (save it first, or ask the user)."""
        return await _guarded(bench, lambda: bench.open_schematic(name, project, discard))

    @server.tool(structured_output=False)
    async def apply_schematic(
        ops: Annotated[
            list[schematic.SchOp],
            Field(
                description="in order: add_sheet, add_symbol (prefix, symbol_text or library_name, sheet, "
                "fields), set_fields, connect (net, pins), disconnect, name_net, mark_no_connect, "
                "remove_symbol"
            ),
        ],
        intent: Annotated[str, Field(description="what this call adds, in a few words")] = "",
    ) -> str:
        """Change the schematic by meaning, all or nothing: one revision. The engine gives references, draws
        power symbols, labels and PWR_FLAGs itself, and proves the drawing equals the design. Says each
        reference, note and flag; a refusal names each op's code and hint, and nothing changed."""
        return await _guarded(bench, lambda: bench.apply_schematic(ops, intent))

    @server.tool(structured_output=False)
    async def layout_schematic(
        sheets: Annotated[Names, Field(description='sheet names; "/" the root page; empty: every page')] = (),
    ) -> str:
        """Lay sheets out again at once, tidy: call it once the design is in and before a person looks, not
        after every change. It moves EVERY part of the sheets it is given (the design stays); one revision,
        which undo_schematic takes back. A SHEET_FULL hint names it last: it rarely helps after a SHEET_FULL,
        so try the hint's first cures."""
        return await _guarded(bench, lambda: bench.layout_schematic(sheets))

    @server.tool(structured_output=False)
    async def run_erc(
        max_findings: Annotated[int, Field(description="findings listed; counts are whole")] = 15,
    ) -> str:
        """KiCad's ERC of the schematic: errors and warnings by type, the checks it could NOT run and why,
        then the first findings with their pins and sheets."""
        return await _guarded(bench, lambda: bench.run_erc(max_findings))

    @server.tool(structured_output=False)
    async def schematic_sheet(
        sheet: Annotated[
            str, Field(description='its name ("power") or path ("/power/"); empty: the root')
        ] = "",
        max_items: Annotated[
            int, Field(description="at most this many of each list")
        ] = schematic.DEFAULT_SHEET_ITEMS,
    ) -> str:
        """One sheet: its parts (value, symbol, footprint, pins), nets (pins here, how many elsewhere), labels
        and power symbols, no-connect pins, and every sheet's path."""
        return await _guarded(bench, lambda: bench.schematic_sheet(sheet, max_items))

    @server.tool(structured_output=False)
    async def render_sheet(
        sheet: Annotated[str, Field(description="its name or path; empty: the root")] = "",
        format: Annotated[
            Literal["png", "svg"], Field(description="svg: for the user; not every client shows it")
        ] = "png",
        width_px: Annotated[
            int, Field(description=f"PNG: 0: {answers.DEFAULT_PICTURE_PX}; at most 1568")
        ] = 0,
    ) -> list[Image | str]:
        """A picture of one whole sheet with its frame, drawn by KiCad's plotter."""
        image, summary = await _guarded(bench, lambda: bench.render_sheet(sheet, format, width_px))
        return [Image(data=image, format="svg+xml" if format == "svg" else "png"), summary]

    @server.tool(structured_output=False)
    async def undo_schematic(
        to_revision: Annotated[int, Field(description="an earlier revision; 0: the schematic as opened")],
    ) -> str:
        """Go back to an earlier revision's design and drawing; the undo is itself a new revision."""
        return await _guarded(bench, lambda: bench.undo_schematic(to_revision))


def _add_schematic_save(server: MCPServer, bench: Workbench) -> None:
    """save_schematic (M8b-T9): with the schematic tools, unless the adapter is started with --no-save."""

    @server.tool(structured_output=False)
    async def save_schematic(
        folder: Annotated[
            str, Field(description="a NEW folder's name the user chose (letters, digits, -_.)")
        ],
        accept_loss: Annotated[
            bool,
            Field(
                description="true only after the user agreed to the losses a previous save_schematic answer "
                "named for their KiCad"
            ),
        ] = False,
    ) -> str:
        """Save the schematic as it is now (its sheets and project file) into perfboard-out/<folder>/ in the
        folder perfboard was given: a new folder, never over a file; the user's own files are never touched.
        Saved for the user's KiCad where it can (an opened project's release; a new schematic's KiCad 10.0) by
        KiCad's own downgrade; the answer says which KiCad opens it. KiCad's view settings (.kicad_prl) are
        not copied."""
        return await _guarded(bench, lambda: bench.save_schematic(folder, accept_loss))


def _add_schematic_playbook(server: MCPServer) -> None:
    """The schematic playbook (M8b-T9), full set only: a tool by section and the whole text as a prompt."""

    @server.tool(structured_output=False)
    async def schematic_playbook(
        section: Annotated[
            str, Field(description="a section's name; empty: the sections and the order of work")
        ] = "",
    ) -> str:
        """How to draw a schematic with these tools: the order of work; rules with why and their checks."""

        async def read() -> str:
            return playbook.answer(section, "schematic")

        return await _guarded(None, read)

    @server.prompt(
        name="schematic_playbook",
        description="The whole schematic playbook: every rule, why, check and source",
    )
    def schematic_playbook_prompt() -> str:
        return playbook.whole("schematic")
