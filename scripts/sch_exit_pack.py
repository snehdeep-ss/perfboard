"""M8b2-T9: scripts/sch-exit-run.py's `pack` and `index` steps: the review pack's pictures by KiCad's plotter,
and its index.html."""

from __future__ import annotations

import argparse
import html
import json
import re
import shutil
import subprocess
from pathlib import Path
from typing import Any
from urllib.parse import quote

from sch_exit_common import (
    BAR,
    COUNTS,
    ENGINEER,
    REVIEW,
    ROOT_SHEET,
    limit_text,
    saved_root,
    value,
    worker_env,
    write_summary,
)


# ---------------------------------------------------------------------------------------------------- pack
def sheet_names(project: Path, stem: str) -> set[str]:
    """The names the project's sheet symbols give the sheet file `stem`, and the stem itself."""
    names = {stem}
    pattern = re.compile(r'\(property "Sheetname" "([^"]*)".*?\(property "Sheetfile" "([^"]*)"', re.DOTALL)
    for sheet in project.rglob("*.kicad_sch"):
        for name, file in pattern.findall(sheet.read_text(encoding="utf-8", errors="replace")):
            if Path(file).stem == stem:
                names.add(name)
    return names


def plot(kicad_cli: Path, root: Path, folder: Path, dpi: int, env: dict[str, str]) -> tuple[int, str]:
    folder.mkdir(parents=True, exist_ok=True)
    result = subprocess.run(
        [str(kicad_cli), "sch", "export", "png", "--dpi", str(dpi), "-o", str(folder), str(root)],
        capture_output=True,
        text=True,
        env=env,
        check=False,
        cwd=str(kicad_cli.parent),
    )
    return result.returncode, (result.stdout + result.stderr)[-2000:]


def keep_pages(folder: Path, project: Path, stems: tuple[str, ...]) -> dict[str, str]:
    """Keeps the PNG of each wanted sheet (found by its file stem or its sheet name), removes the others."""
    kept: dict[str, str] = {}
    files = sorted(folder.glob("*.png"))
    for stem in stems:
        names = sheet_names(project, stem)
        for png in files:
            if any(png.stem == n or png.stem.endswith(("-" + n, "_" + n)) for n in names):
                kept[stem] = png.name
                break
    for png in files:
        if png.name not in kept.values():
            png.unlink()
    return kept


def cmd_pack(args: argparse.Namespace) -> int:
    work, runs, out = Path(args.work).resolve(), Path(args.runs).resolve(), Path(args.out).resolve()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    kicad_cli = Path(args.kicad_cli).resolve()
    config = out / "kicad-config"
    env = worker_env(out)
    env.update(KICAD_RUN_FROM_BUILD_DIR="1", KICAD_CONFIG_HOME=str(config), HOME=str(out / "home"))
    (out / "home").mkdir()
    designs = json.loads((runs / "summary.json").read_text(encoding="utf-8"))["designs"]
    doc: dict[str, Any] = {"dpi": args.dpi, "designs": {}}
    failed = []
    for name in REVIEW:
        entry: dict[str, Any] = {}
        tidy_pages = sorted(designs[name]["tidy"].get("pages", {}))
        page_stems = tuple(p for p in tidy_pages if designs[name]["tidy"]["pages"][p].get("signal_pins", 0) > 0)
        for kind in ("tidy", "step"):
            copy = runs / name / kind
            root = saved_root(copy)
            if root is None:
                failed.append(f"{name} {kind}: no saved copy")
                continue
            folder = out / name / kind
            code, text = plot(kicad_cli, root, folder, args.dpi, env)
            entry[kind] = keep_pages(folder, copy, page_stems)
            if code != 0 or len(entry[kind]) != len(page_stems):
                failed.append(f"{name} {kind}: kicad-cli exit {code}, pages {entry[kind]}: {text}")
        project, stems = ENGINEER[name]
        copy = work / "projects" / project
        folder = out / name / "engineer"
        code, text = plot(kicad_cli, copy / ROOT_SHEET[project], folder, args.dpi, env)
        entry["engineer"] = keep_pages(folder, copy, stems)
        if code != 0 or len(entry["engineer"]) != len(stems):
            failed.append(f"{name} engineer: kicad-cli exit {code}, pages {entry['engineer']}: {text}")
        doc["designs"][name] = entry
    shutil.rmtree(config, ignore_errors=True)
    shutil.rmtree(out / "home", ignore_errors=True)
    shutil.rmtree(out / "engine-data", ignore_errors=True)
    shutil.copy(runs / "summary.json", out / "scores.json")
    shutil.copy(runs / "summary.md", out / "scores.md")
    doc["failed"] = failed
    rows = [f"kicad-cli sch export png --dpi {args.dpi} on every picture"]
    rows += [f"- {n}: {json.dumps(e)}" for n, e in doc["designs"].items()]
    rows += [f"- FAILED {f}" for f in failed]
    write_summary(out, "review pack pictures", rows, doc)
    return 1 if failed else 0


# --------------------------------------------------------------------------------------------------- index
def png_size(path: Path) -> tuple[int, int]:
    data = path.read_bytes()[:24]
    return int.from_bytes(data[16:20], "big"), int.from_bytes(data[20:24], "big")


def svg_size(path: Path) -> tuple[int, int]:
    head = path.read_text(encoding="utf-8")[:400]
    found = re.search(r'width="(\d+)" height="(\d+)"', head)
    return (int(found.group(1)), int(found.group(2))) if found else (800, 800)


def picture(pack: Path, relative: str, caption: str, scale: float) -> str:
    path = pack / relative
    if not path.exists():
        return f"<figure><figcaption>{html.escape(caption)}: missing</figcaption></figure>"
    width = (png_size(path) if path.suffix == ".png" else svg_size(path))[0]
    shown = max(1, round(width * scale))
    return (
        f'<figure><a href="{html.escape(quote(relative))}"><img src="{html.escape(quote(relative))}" width="{shown}" '
        f'alt="{html.escape(caption)}"></a><figcaption>{html.escape(caption)}</figcaption></figure>'
    )


def score_table(entry: dict[str, Any]) -> str:
    engineer = entry.get("engineer")
    head = "<tr><th>Number</th><th>Ours (tidy)</th><th>The engineer's own</th><th>The bar</th><th>The limit</th>"
    head += "<th>Verdict</th><th>Ours, step by step (shown)</th></tr>"
    body = []
    for number in COUNTS:
        bar = BAR[number] / 10000
        at_most = COUNTS[number][2]
        bar_text = (
            f"{'&le;' if at_most else '&ge;'} {100 * bar:.2f} %"
            if number in ("R4", "R5")
            else f"{'&le;' if at_most else '&ge;'} {bar:.4f}"
        )
        step = entry.get("step", {}).get("counts")
        cells = [
            number,
            html.escape(value(number, entry["tidy"]["counts"])) if "counts" in entry["tidy"] else "-",
            html.escape(value(number, engineer)) if engineer else "-",
            bar_text,
            html.escape(limit_text(number, engineer)),
            html.escape(entry.get("verdicts", {}).get(number, "-")),
            html.escape(value(number, step)) if step else "-",
        ]
        body.append("<tr>" + "".join(f"<td>{c}</td>" for c in cells) + "</tr>")
    return f"<table>{head}{''.join(body)}</table>"


MOVE_PICKS = (
    ("a", "rule 5b's three longest label wires (B928)", "rule5b", "longest"),
    ("b", "the labels that read back toward their part (rule 5b; B928)", "rule5b", "back"),
    ("c", "one label teed off its lane (rule 5e; B930)", "rule5e", "first"),
)


def pick_moves(folder: Path) -> list[tuple[str, str, list[Path]]]:
    files = sorted(folder.glob("*.svg"))
    picks = []
    for key, title, rule, how in MOVE_PICKS:
        mine = [f for f in files if f"-{rule}-" in f.name]
        if how == "longest":
            chosen = sorted(mine, key=lambda f: int(f.name.split("-wire")[1][:3]), reverse=True)[:3]
        elif how == "back":
            chosen = [f for f in mine if f.name.endswith("-back.svg")]
        else:
            chosen = mine[:1]
        picks.append((key, title, chosen))
    return picks


def page_head(label: str, dpi: int, scale: float) -> list[str]:
    """The page's head, its style and the words over the pictures."""
    return [
        '<!doctype html><html lang="en"><head><meta charset="utf-8">',
        '<meta name="viewport" content="width=device-width, initial-scale=1">',
        "<title>M8b2 review pack</title><style>",
        "body{font-family:sans-serif;margin:16px;background:#fff;color:#111}",
        ".pair{display:flex;flex-wrap:wrap;gap:16px;align-items:flex-start}",
        "figure{margin:0;border:1px solid #ccc;padding:4px;max-width:100%;overflow:auto}",
        "img{display:block;background:#fff}table{border-collapse:collapse;margin:8px 0}",
        "td,th{border:1px solid #999;padding:3px 6px;font-size:14px;text-align:left}",
        "</style></head><body>",
        "<h1>M8b-2 review pack: our sheets beside the engineers'</h1>",
        (
            f"<p>Label <b>{html.escape(label)}</b>. Every sheet picture is KiCad's own plotter (the pinned "
            f"<code>kicad-cli sch export png --dpi {dpi}</code>), shown here at one scale: "
            f"{scale:.2f} screen pixels a plotted pixel, so a millimetre is the same size in every picture. Click a "
            f"picture for its full size. <b>Ours</b>: the design drawn by its AI-like transactions, then one "
            f"re-layout of every sheet (the tidy sheet). <b>Step by step</b>: the same transactions before the "
            f"re-layout. The numbers: R1 labels per signal net, R2 crossings per signal net, R3 wire detour, R4 "
            f"small parts in their group, R5 the wired share of signal pins (Q98's nets).</p>"
        ),
    ]


def design_parts(pack: Path, pictures: dict[str, Any], scores: dict[str, Any], scale: float) -> list[str]:
    """Each review design: its score table, our tidy pages beside the engineer's, our step-by-step pages."""
    parts = []
    for name in REVIEW:
        entry = pictures["designs"].get(name, {})
        parts.append(f"<h2>{html.escape(name)}</h2>")
        parts.append(score_table(scores[name]))
        parts.append('<div class="pair">')
        for page, file in entry.get("tidy", {}).items():
            parts.append(picture(pack, f"{name}/tidy/{file}", f"ours (tidy): {name}, page {page}", scale))
        for page, file in entry.get("engineer", {}).items():
            parts.append(picture(pack, f"{name}/engineer/{file}", f"the engineer's own: {page}", scale))
        parts.append('</div><h3>Step by step, before the re-layout (shown)</h3><div class="pair">')
        for page, file in entry.get("step", {}).items():
            parts.append(picture(pack, f"{name}/step/{file}", f"ours, step by step: {name}, page {page}", scale))
        parts.append("</div>")
    return parts


def move_parts(pack: Path, moves: Path) -> list[str]:
    """The fair 200-run's moved labels (B928, B930): the chosen SVG files copied into the pack, with their words."""
    parts = []
    target = pack / "fair-run"
    if target.exists():
        shutil.rmtree(target)
    target.mkdir()
    parts.append(
        "<h2>The fair 200-run's moved labels (for B928 and B930)</h2><p>Pictures by the KiCad-free "
        "runner's own drawing (plain boxes: bodies black, labels red, wires green, power symbols orange, "
        "fields grey), not KiCad's plotter. Each is the page right after the step that placed the label; "
        "the <b>magenta box</b> holds the pin's end and the label; the line over each picture names the "
        "label, the pin and its wire's length in grid steps.</p>"
    )
    for key, title, chosen in pick_moves(moves):
        parts.append(f'<h3>({key}) {html.escape(title)}</h3><div class="pair">')
        for file in chosen:
            shutil.copy(file, target / file.name)
            parts.append(picture(pack, f"fair-run/{file.name}", file.stem, 0.5))
        parts.append("</div>")
    return parts


def cmd_index(args: argparse.Namespace) -> int:
    pack = Path(args.pack).resolve()
    pictures = json.loads((pack / "summary.json").read_text(encoding="utf-8"))
    scores = json.loads((pack / "scores.json").read_text(encoding="utf-8"))["designs"]
    parts = page_head(args.label, pictures["dpi"], args.scale) + design_parts(pack, pictures, scores, args.scale)
    if args.moves:
        parts += move_parts(pack, Path(args.moves).resolve())
    parts.append("</body></html>")
    (pack / "index.html").write_text("\n".join(parts) + "\n", encoding="utf-8")
    return 0
