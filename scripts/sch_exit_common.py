"""M8b2-T9: what scripts/sch-exit-run.py's steps share: the designs it runs, T2.2's rule for one number, and the
files and processes of the worker. Not a program of its own."""

from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path
from typing import Any

REVIEW = ("beacon-like", "recovery_usb", "rp2040")
SECOND_HALF = (
    "nRF54L15",
    "nPM1300",
    "Debugger",
    "sfp",
    "ecc83-pp",
    "channel_strip",
    "multichannel_mixer",
    "complex_hierarchy",
    "ampli_ht",
    "CM5_MINIMA_3",
)
# The engineer's own sheets of each review design: (project folder under work/projects, sheet file stems).
ENGINEER = {
    "beacon-like": ("royalblue54L_feather", ("nRF54L15", "nPM1300")),
    "recovery_usb": ("jetson-agx-thor-baseboard", ("recovery_usb",)),
    "rp2040": ("tiny_tapeout", ("rp2040",)),
}
ROOT_SHEET = {
    "royalblue54L_feather": "RoyalBlue54L-Feather.kicad_sch",
    "jetson-agx-thor-baseboard": "jetson-agx-thor-baseboard.kicad_sch",
    "tiny_tapeout": "tinytapeout-demo.kicad_sch",
}
# T2.2's bar as whole numbers: R1 to R3 at most top / 10,000 per bottom, R4 and R5 at least.
BAR = {"R1": 13043, "R2": 2528, "R3": 14973, "R4": 5221, "R5": 4768}
# Each number's counts: (top, bottom, at most?).
COUNTS = {
    "R1": ("labels", "signal_nets", True),
    "R2": ("crossings", "signal_nets", True),
    "R3": ("piece_wire_units", "half_perimeter_units", True),
    "R4": ("small_in_group", "small_with_group", False),
    "R5": ("wired_signal_pins", "signal_pins", False),
}
SUMMED = sorted({name for top, bottom, _ in COUNTS.values() for name in (top, bottom)})


def safe_stem(name: str) -> str:
    """The file name the worker gives a sheet (kicad_sch SafeFileStem)."""
    stem = "".join(c if (c.isascii() and c.isalnum()) or c in "-_" else "_" for c in name)
    return stem or "sheet"


def write_summary(out: Path, title: str, rows: list[str], doc: dict[str, Any]) -> None:
    out.mkdir(parents=True, exist_ok=True)
    (out / "summary.md").write_text(f"# {title}\n\n" + "\n".join(rows) + "\n", encoding="utf-8")
    (out / "summary.json").write_text(json.dumps(doc, indent=1, sort_keys=True) + "\n", encoding="utf-8")


def read_jsonl(path: Path) -> list[dict[str, Any]]:
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.startswith("{")]


def worker_env(out: Path) -> dict[str, str]:
    env = dict(os.environ)
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    env["PERFBOARD_ENGINE_DATA"] = str(out / "engine-data")
    return env


def run_logged(command: list[str], log: Path, env: dict[str, str]) -> int:
    result = subprocess.run(command, capture_output=True, text=True, env=env, check=False)
    log.write_text(result.stdout + result.stderr, encoding="utf-8")
    return result.returncode


def transaction_lines(folder: Path) -> list[str]:
    text = (folder / "transactions.jsonl").read_text(encoding="utf-8")
    return [line for line in text.splitlines() if line.strip() and not line.startswith("#")]


def saved_root(folder: Path) -> Path | None:
    roots = sorted(p.with_suffix(".kicad_sch") for p in folder.glob("*.kicad_pro"))
    return roots[0] if roots and roots[0].exists() else None


# --------------------------------------------------------------------------------------------- the judging
def added(pages: list[dict[str, int]]) -> dict[str, int]:
    return {name: sum(int(page.get(name, 0)) for page in pages) for name in SUMMED}


def judge(number: str, ours: dict[str, int], engineer: dict[str, int] | None, has_net_to_wire: bool) -> str:
    """T2.2's rule for one number: meets_bar, no_worse_than_engineer, misses or not_judged."""
    top_name, bottom_name, at_most = COUNTS[number]
    top, bottom = ours[top_name], ours[bottom_name]
    if bottom == 0:
        # R3 with no wired piece is a miss when the design has something to wire (T2.2).
        return "misses" if number == "R3" and has_net_to_wire else "not_judged"
    bar = BAR[number]
    meets = top * 10000 <= bar * bottom if at_most else top * 10000 >= bar * bottom
    if meets:
        return "meets_bar"
    if engineer is not None and engineer[bottom_name] != 0:
        e_top, e_bottom = engineer[top_name], engineer[bottom_name]
        no_worse = top * e_bottom <= e_top * bottom if at_most else top * e_bottom >= e_top * bottom
        if no_worse:
            return "no_worse_than_engineer"
    return "misses"


def value(number: str, counts: dict[str, int]) -> str:
    top_name, bottom_name, _ = COUNTS[number]
    top, bottom = counts[top_name], counts[bottom_name]
    if bottom == 0:
        return "-"
    if number in ("R4", "R5"):
        return f"{100 * top / bottom:.1f} % ({top} / {bottom})"
    return f"{top / bottom:.3f} ({top} / {bottom})"


def limit_text(number: str, engineer: dict[str, int] | None) -> str:
    """The limit that applies: the looser of the bar and the engineer's own."""
    top_name, bottom_name, at_most = COUNTS[number]
    bar = BAR[number] / 10000
    bar_text = (
        f"{'<=' if at_most else '>='} {100 * bar:.2f} %"
        if number in ("R4", "R5")
        else (f"{'<=' if at_most else '>='} {bar:.4f}")
    )
    if engineer is None or engineer[bottom_name] == 0:
        return f"{bar_text} (the bar)"
    own = engineer[top_name] / engineer[bottom_name]
    own_looser = own > bar if at_most else own < bar
    if not own_looser:
        return f"{bar_text} (the bar)"
    shown = f"{100 * own:.1f} %" if number in ("R4", "R5") else f"{own:.3f}"
    sign = "<=" if at_most else ">="
    return f"{sign} {engineer[top_name]} / {engineer[bottom_name]} ({shown}, the engineer's own)"


def engineer_counts(reference: dict[str, Any]) -> dict[str, dict[str, int]]:
    sheets = {name: entry["cpp"] for name, entry in reference.get("sheets", {}).items() if entry.get("cpp")}
    own = {name: added([counts]) for name, counts in sheets.items()}
    if "nRF54L15" in sheets and "nPM1300" in sheets:
        own["beacon-like"] = added([sheets["nRF54L15"], sheets["nPM1300"]])
    return own
