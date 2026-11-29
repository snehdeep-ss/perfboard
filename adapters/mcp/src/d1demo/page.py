"""The demo page (D1-T18, exit check 20): one self-contained HTML file, offline, from the demo's results. The
pictures are KiCad's own SVG plots (T18 decision 2), gzipped into the page and unpacked by the browser
(DecompressionStream), which keeps the page near 2 MB instead of about 6.5 MB.

`page_parts` gives the page's head part (title, styles) and body part; `full_page` wraps them as a whole HTML
document for docs/demo/d1/index.html (system fonts only: it loads nothing), and `artifact_page` keeps them
bare, as the Artifact tool's page wants, with the web fonts added."""

from __future__ import annotations

import base64
import gzip
import html
import re
from pathlib import Path
from typing import Any

from d1demo.boards import LICENCE, LICENCE_URL
from headtohead.settings import MODEL
from perfboard_mcp.engine import repo_root

TITLE = "perfboard D1 Demo"
HEAD_TO_HEAD = repo_root() / "docs" / "research" / "head-to-head-d1.md"
PICTURES = (("before", "Before"), ("placed", "Placed by the search"), ("routed", "Routed by Freerouting"),
            ("ground", "Ground net highlighted"))  # fmt: skip
STEP_NAMES = {"open": "open", "place": "place", "route": "route", "drc": "full DRC",
              "picture_board": "picture", "picture_ground": "ground picture"}  # fmt: skip
# The saved boards' format (version 20261017, made by KiCad 10.99): a released KiCad 10 refuses them.
KICAD_TO_OPEN = "a KiCad nightly build (10.99) from 2026-10-17 or newer"

_FONTS = (
    '<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>\n'
    '<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=IBM+Plex+Mono:wght@400;500'
    '&family=IBM+Plex+Sans+Condensed:wght@600&family=IBM+Plex+Sans:wght@400;600&display=swap">\n'
)

_STYLE = """
<style>
/* One column, a report: each board a section of four plots and two tables; numbers in a mono face. */
:root {
  --bg: #f4f7f5; --surface: #ffffff; --ink: #18211c; --muted: #56675d; --line: #d3ddd6;
  --copper: #9c4f22; --good: #2c7a4b; --bad: #b0281f; --plot: #0e1611; --plot-ink: #cfd8d2;
  --step-open: #56675d; --step-place: #2c7a4b; --step-route: #9c4f22; --step-drc: #18211c;
  --step-picture: #2f6d8c; --step-ground: #8a6d1f;
  --sans: "IBM Plex Sans", "Segoe UI", system-ui, sans-serif;
  --head: "IBM Plex Sans Condensed", "IBM Plex Sans", "Arial Narrow", system-ui, sans-serif;
  --mono: "IBM Plex Mono", ui-monospace, "SFMono-Regular", Menlo, monospace;
}
@media (prefers-color-scheme: dark) { :root:not([data-theme="light"]) {
  --bg: #0e1612; --surface: #15201a; --ink: #e4ece6; --muted: #9db0a4; --line: #283a30;
  --copper: #e39462; --good: #72c995; --bad: #f08a80; --plot: #0e1611; --plot-ink: #cfd8d2;
  --step-open: #9db0a4; --step-place: #72c995; --step-route: #e39462; --step-drc: #e4ece6;
  --step-picture: #7fb8d6; --step-ground: #d9b75a; color-scheme: dark; } }
:root[data-theme="dark"] {
  --bg: #0e1612; --surface: #15201a; --ink: #e4ece6; --muted: #9db0a4; --line: #283a30;
  --copper: #e39462; --good: #72c995; --bad: #f08a80; --plot: #0e1611; --plot-ink: #cfd8d2;
  --step-open: #9db0a4; --step-place: #72c995; --step-route: #e39462; --step-drc: #e4ece6;
  --step-picture: #7fb8d6; --step-ground: #d9b75a; color-scheme: dark; }
body { background: var(--bg); color: var(--ink); font: 15px/1.55 var(--sans); }
.page { max-width: 1080px; margin: 0 auto; padding-block: 32px 64px;
  padding-left: max(16px, env(safe-area-inset-left, 0px));
  padding-right: max(16px, env(safe-area-inset-right, 0px));
  display: grid; gap: 40px; }
.page > * { min-width: 0; }
h1, h2, h3 { font-family: var(--head); text-wrap: balance; margin: 0; line-height: 1.15; }
h1 { font-size: 2.1rem; font-weight: 600; }
h2 { font-size: 1.5rem; font-weight: 600; }
h3 { font-size: 1.05rem; font-weight: 600; color: var(--muted);
  text-transform: uppercase; letter-spacing: 0.06em; }
p { margin: 0; max-width: 68ch; }
a { color: var(--copper); }
.lede { display: grid; gap: 12px; }
.lede p { color: var(--muted); }
section { display: grid; gap: 18px; }
section > * { min-width: 0; }
.eyebrow { font-family: var(--mono); font-size: 0.78rem; color: var(--copper);
  letter-spacing: 0.08em; text-transform: uppercase; }
.timing { display: grid; gap: 10px; background: var(--surface); border: 1px solid var(--line);
  border-radius: 6px; padding: 18px; }
.timing > * { min-width: 0; }
.big { font-family: var(--mono); font-size: 2.2rem; font-variant-numeric: tabular-nums; }
.big small { font-size: 0.95rem; color: var(--muted); }
.bar { display: flex; height: 14px; border-radius: 3px; overflow: hidden; background: var(--line); }
.bar span { display: block; height: 100%; }
.legend { display: flex; flex-wrap: wrap; gap: 6px 16px; font: 0.82rem/1.4 var(--mono); color: var(--muted); }
.legend span { display: inline-flex; align-items: center; gap: 6px; }
.legend i { width: 10px; height: 10px; border-radius: 2px; display: inline-block; }
.s-open { background: var(--step-open); } .s-place { background: var(--step-place); }
.s-route { background: var(--step-route); } .s-drc { background: var(--step-drc); }
.s-picture_board { background: var(--step-picture); } .s-picture_ground { background: var(--step-ground); }
.plots { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 12px; }
@media (max-width: 640px) { .plots { grid-template-columns: minmax(0, 1fr); } }
figure { margin: 0; display: grid; gap: 6px; min-width: 0; }
figure .frame { background: var(--plot); border-radius: 4px; aspect-ratio: 4 / 3; max-width: 100%;
  display: grid; place-items: center; overflow: hidden; }
figure img { max-width: 100%; max-height: 100%; display: block; }
figure figcaption { font: 0.82rem/1.4 var(--mono); color: var(--muted); }
figure.failed .frame::after {
  content: "This picture needs a current browser (Chrome, Edge, Firefox or Safari).";
  color: var(--plot-ink); padding: 12px; font-size: 0.85rem; }
.table { overflow-x: auto; border: 1px solid var(--line); border-radius: 6px; background: var(--surface); }
table { border-collapse: collapse; width: 100%; font-size: 0.88rem; }
th, td { text-align: left; padding: 8px 10px; border-bottom: 1px solid var(--line); vertical-align: top; }
tr:last-child td { border-bottom: none; }
th { font: 600 0.75rem/1.3 var(--mono); color: var(--muted);
  text-transform: uppercase; letter-spacing: 0.05em; }
td.n { font-family: var(--mono); font-variant-numeric: tabular-nums; white-space: nowrap; }
tr.ours td { background: color-mix(in srgb, var(--copper) 9%, transparent); }
.ok { color: var(--good); } .no { color: var(--bad); }
.note { color: var(--muted); font-size: 0.9rem; }
code, pre { font-family: var(--mono); font-size: 0.85rem; }
pre { background: var(--surface); border: 1px solid var(--line); border-radius: 6px; padding: 14px;
  overflow-x: auto; margin: 0; }
footer { color: var(--muted); font: 0.8rem/1.5 var(--mono); border-top: 1px solid var(--line);
  padding-top: 16px; display: grid; gap: 8px; }
</style>
"""

_SCRIPT = """
<script>
(async () => {
  for (const img of document.querySelectorAll("img[data-svg-gz]")) {
    try {
      const bytes = Uint8Array.from(atob(img.dataset.svgGz), (c) => c.charCodeAt(0));
      const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"));
      const svg = await new Response(stream).text();
      img.src = URL.createObjectURL(new Blob([svg], { type: "image/svg+xml" }));
    } catch (error) {
      img.closest("figure").classList.add("failed");
    }
  }
})();
</script>
"""


def _escaped(text: object) -> str:
    return html.escape(str(text))


def _mm(value: float) -> str:
    return f"{value:,.1f}"


def _duration(ms: float) -> str:
    return f"{ms / 1000:.1f} s" if ms >= 1000 else f"{ms:.0f} ms"


def head_to_head_rows() -> list[list[str]]:
    """The "In short" table of docs/research/head-to-head-d1.md (the medians of 3 runs), as cells."""
    lines = HEAD_TO_HEAD.read_text().splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith("### In short"))
    rows: list[list[str]] = []
    for line in lines[start + 1 :]:
        if rows and not line.startswith("|"):
            break
        if line.startswith("|") and not line.startswith("|---"):
            rows.append([cell.strip() for cell in line.strip().strip("|").split("|")])
    return rows


def _cell(text: str) -> str:
    """A markdown cell's text as HTML: **bold** kept, the rest escaped."""
    return re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", _escaped(text))


def _plot(label: str, svg: bytes) -> str:
    packed = base64.b64encode(gzip.compress(svg, compresslevel=9, mtime=0)).decode("ascii")
    return (f'<figure><div class="frame"><img alt="{_escaped(label)}" data-svg-gz="{packed}"></div>'
            f"<figcaption>{_escaped(label)}</figcaption></figure>")  # fmt: skip


def _by_type(counts: dict[str, int], capped: set[str], most: int | None = None) -> str:
    shown = list(counts.items())[:most] if most else list(counts.items())
    text = ", ".join(f"{_escaped(kind)} {count}{'+' if kind in capped else ''}" for kind, count in shown)
    return text + (", ..." if most and len(counts) > most else "")


def _errors(row: dict[str, Any]) -> str:
    errors = row["drc"]["errors_by_type"]
    if not errors:
        return '<span class="ok">none</span>'
    return _by_type(errors, set(row["drc"]["capped"]))


def _warnings(row: dict[str, Any]) -> str:
    """The warnings' total and their 3 biggest types (exit check 13 asks for the DRC by type, not only
    errors)."""
    drc = row["drc"]
    kinds = {k: n for k, n in drc["by_type"].items() if k not in drc["errors_by_type"]}
    kinds = dict(sorted(kinds.items(), key=lambda kind_count: (-kind_count[1], kind_count[0])))
    if not kinds:
        return '<span class="ok">none</span>'
    return f"{drc['warnings']}: {_by_type(kinds, set(drc['capped']), most=3)}"


def _rows_table(rows: list[dict[str, Any]]) -> str:
    head = ("<tr><th>Board</th><th>Routed</th><th>Unrouted</th><th>Track mm</th><th>Vias</th>"
            "<th>Freerouting</th><th>DRC errors by type</th><th>DRC warnings</th></tr>")  # fmt: skip
    body = []
    for row in rows:
        if "routed" in row:
            routed = f"{row['routed'] * 100:.1f} %"
        else:
            routed = "100.0 %" if row["unrouted"] == 0 else "-"
        router = f"{row['router_s']:.1f} s" if "router_s" in row else "by hand"
        css = ' class="ours"' if row["label"].startswith("ours") else ""
        numbers = (routed, row["unrouted"], _mm(row["track_mm"]), row["vias"], router)
        cells = "".join(f'<td class="n">{value}</td>' for value in numbers)
        body.append(f"<tr{css}><td>{_escaped(row['label'])}</td>{cells}<td>{_errors(row)}</td>"
                    f"<td>{_warnings(row)}</td></tr>")  # fmt: skip
    return f'<div class="table"><table>{head}{"".join(body)}</table></div>'


def _check_table(rows: list[dict[str, Any]], left_out: dict[str, int]) -> str:
    head = "<tr><th>DRC type</th><th>perfboard</th><th>kicad-cli</th><th></th></tr>"
    body = []
    for row in rows:
        mark = '<span class="ok">same</span>' if row["agrees"] else '<span class="no">differs</span>'
        capped = " (KiCad stops counting here)" if row["capped"] else ""
        body.append(f"<tr><td>{_escaped(row['type'])}{capped}</td><td class=\"n\">{row['ours']}</td>"
                    f"<td class=\"n\">{row['kicad_cli']}</td><td>{mark}</td></tr>")  # fmt: skip
    table = f'<div class="table"><table>{head}{"".join(body)}</table></div>'
    if not left_out:
        return table
    found = ", ".join(f"{_escaped(kind)} {count}" for kind, count in sorted(left_out.items()))
    return (table + '<p class="note">Left out on both sides: the footprint library checks, which the engine '
            f"can't run yet (it has no library table; BACKLOG B1). kicad-cli found {found}.</p>")  # fmt: skip


def _timing(timing: dict[str, Any]) -> str:
    steps = timing["steps_ms"]
    total = sum(steps.values())
    bar = "".join(
        f'<span class="s-{k}" style="width:{steps[k] / total * 100:.2f}%"></span>' for k in STEP_NAMES
    )
    legend = "".join(f'<span><i class="s-{k}"></i>{_escaped(name)} {_duration(steps[k])}</span>'
                     for k, name in STEP_NAMES.items())  # fmt: skip
    runs = ", ".join(f"{run['wall_s']:.1f} s (load {run['load_1m']:.1f})" for run in timing["runs"])
    verdict = "within" if timing["median_s"] <= timing["target_s"] else "over"
    css = "ok" if verdict == "within" else "no"
    return (f'<div class="timing"><div class="eyebrow">One cycle, median of {len(timing["runs"])} runs'
            f'</div><div class="big">{timing["median_s"]:.1f} s <small>target {timing["target_s"]:.0f} s: '
            f'<span class="{css}">{verdict}</span></small></div>'
            f'<div class="bar" role="img" aria-label="time by step">{bar}</div>'
            f'<div class="legend">{legend}</div>'
            f'<p class="note">Runs: {runs}. Each run starts a fresh engine and is timed by one clock from '
            "opening the board to the second picture, over gRPC; the steps are the medians of the runs. The "
            "load is the machine's one-minute load average as the run started.</p></div>")  # fmt: skip


def _pictures(board: dict[str, Any], pictures: dict[str, bytes]) -> str:
    plots = "".join(_plot(label, pictures[name]) for name, label in PICTURES if name in pictures)
    note = ""
    if board.get("start_is_routed"):
        note = ('<p class="note">The first two pictures still draw the engineer\'s old tracks and vias '
                "under the moved parts: the route step clears them before it routes "
                "(BACKLOG B132).</p>")  # fmt: skip
    return f'<div class="plots">{plots}</div>{note}'


def _board_section(key: str, board: dict[str, Any], pictures: dict[str, bytes]) -> str:
    placement = board["placement"]
    parts = [f'<section id="{_escaped(key)}"><div class="eyebrow">{_escaped(key)}</div>'
             f'<h2>{_escaped(board["title"])}</h2>']  # fmt: skip
    gap = placement.get("gap_mm", 0)  # D1c-T5; D1's results have none
    room = f", keeping {_mm(gap)} mm between parts for tracks and vias" if gap else ""
    parts.append(f"<p>The search placed {placement['parts_placed']} parts in "
                 f"{placement['search_ms'] / 1000:.1f} s{room}: wire length (half-perimeter) "
                 f"{_mm(placement['hpwl_before_mm'])} mm before, "
                 f"{_mm(placement['hpwl_after_mm'])} mm after.</p>")  # fmt: skip
    if "timing" in board:
        parts.append(_timing(board["timing"]))
    else:
        parts.append('<p class="note">Not timed: Freerouting alone takes minutes on this board (see the '
                     "table); a faster router is planned with our own (milestone M7).</p>")  # fmt: skip
    parts.append(_pictures(board, pictures))
    parts.append("<h3>Three ways to route the same board</h3>")
    parts.append(_rows_table(board["rows"]))
    parts.append("<h3>Our DRC against KiCad's own kicad-cli, on the saved board</h3>")
    files = ", ".join(f"<code>boards/{_escaped(key)}/{_escaped(name)}</code>" for name in board["files"])
    parts.append(f'<p class="note">The finished board is saved as {files}. Open the <code>.kicad_pcb</code> '
                 f"in the PCB editor of {KICAD_TO_OPEN}; KiCad 10 and older refuse it as made by a newer "
                 "version.</p>")  # fmt: skip
    parts.append(_check_table(board["kicad_check"], board["kicad_cli_left_out"]))
    parts.append("</section>")
    return "".join(parts)


def _head_to_head() -> str:
    rows = head_to_head_rows()
    head = "<tr>" + "".join(f"<th>{_cell(cell)}</th>" for cell in rows[0]) + "</tr>"
    body = "".join("<tr>" + "".join(
        f'<td{" class=\"n\"" if i else ""}>{_cell(cell)}</td>' for i, cell in enumerate(row)) + "</tr>"
        for row in rows[1:])  # fmt: skip
    return ('<section id="head-to-head"><div class="eyebrow">head-to-head</div><h2>The same Claude, with '
            f"and without perfboard</h2><p>The model <code>{_escaped(MODEL)}</code> placed both boards from "
            "a heap three times with all of perfboard's tools (full) and three times with only views, moves "
            "and DRC (plain); a runner, not the model, scored and routed every result the same way. The "
            "medians (this table comes from <code>scripts/head-to-head.sh</code>'s 12 runs, not from this "
            "page's script):</p>"
            f'<div class="table"><table>{head}{body}</table></div>'
            '<p class="note">One limit: the courtyard overlaps are counted by our own model (estimated '
            "where a part has none), and only the full arm's tools report them; KiCad's own DRC found no "
            "courtyard overlap in any of the 12 runs. Every run, the method and why the plain arm won where "
            "it did: <code>docs/research/head-to-head-d1.md</code>.</p></section>")  # fmt: skip


def _footer(made: dict[str, Any], boards: dict[str, Any]) -> str:
    patches = ", ".join(name.split("-")[0] for name in made["patches"])
    engine_state = " (with changes not yet committed)" if made["engine_dirty"] else ""
    demo_state = "; the demo code had changes not yet committed" if made.get("demo_dirty") else ""
    credits = "; ".join(_escaped(board["credit"]) for board in boards.values())
    return (f"<footer><div>Made {_escaped(made['made'])} · engine {_escaped(made['engine_commit'])}"
            f"{engine_state}{demo_state} · KiCad {_escaped(made['kicad_commit'])} with patches "
            f"{_escaped(patches)} · {_escaped(made['machine'])}</div>"
            f"<div>The boards: {credits}. They are shared under "
            f'<a href="{LICENCE_URL}">{LICENCE}</a>, and so are the finished boards and their pictures here, '
            "changed from the originals: parts placed by perfboard, tracks routed by Freerouting.</div>"
            "</footer>")  # fmt: skip


def page_parts(results: dict[str, Any], pictures: dict[str, dict[str, bytes]]) -> tuple[str, str]:
    """The page's head part (title, styles) and body part."""
    head = (f"<title>{TITLE}</title>\n"
            '<meta name="claude:viewport-fit-sides" content="cover">\n'
            + _STYLE)  # fmt: skip
    boards = "".join(_board_section(k, b, pictures[k]) for k, b in results["boards"].items())
    reproduce = ("scripts/install-deps.sh && scripts/bootstrap.sh   # once: system packages, KiCad\n"
                 "scripts/build.sh && scripts/get-freerouting.sh && scripts/mcp-setup.sh\n"
                 "scripts/d1-cycle.sh multichannel 5   # the cycle, timed 5 times\n"
                 "scripts/d1-demo.sh                   # this page, made again from scratch")  # fmt: skip
    body = (
        '<main class="page">'
        '<header class="lede"><div class="eyebrow">perfboard · milestone D1</div>'
        "<h1>KiCad boards placed, routed and checked by an AI engine</h1>"
        "<p>perfboard is a headless engine on KiCad's own code. In D1 it places parts with its search, "
        "routes with Freerouting, and checks every result with KiCad's full design rule check (DRC). Every "
        "board number and picture below was made by one script from KiCad's demo boards, and the finished "
        "boards are saved as KiCad files.</p></header>"
        + boards + _head_to_head()
        + '<section id="reproduce"><div class="eyebrow">reproduce</div><h2>Make this page again</h2>'
        + f"<pre>{_escaped(reproduce)}</pre></section>"
        + _footer(results["provenance"], results["boards"])
        + "</main>" + _SCRIPT
    )  # fmt: skip
    return head, body


def full_page(head: str, body: str) -> str:
    """A whole HTML document (docs/demo/d1/index.html: opens offline in a browser and loads nothing)."""
    return ("<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
            '<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">\n'
            "<style>body{margin:0}img{max-width:100%}[hidden]{display:none!important}</style>\n"
            f"{head}</head>\n<body>\n{body}\n</body>\n</html>\n")  # fmt: skip


def artifact_page(head: str, body: str) -> str:
    """The bare page the Artifact tool publishes (it adds the document's skeleton itself), with web fonts."""
    return f"{head}\n{_FONTS}{body}\n"


def write(
    results: dict[str, Any], pictures: dict[str, dict[str, bytes]], page_dir: Path, build_dir: Path
) -> Path:
    """docs/demo/d1/index.html, and build/demo/d1/artifact.html for publishing. Returns the page's path."""
    head, body = page_parts(results, pictures)
    page_dir.mkdir(parents=True, exist_ok=True)
    build_dir.mkdir(parents=True, exist_ok=True)
    page = page_dir / "index.html"
    page.write_text(full_page(head, body))
    (build_dir / "artifact.html").write_text(artifact_page(head, body))
    return page
