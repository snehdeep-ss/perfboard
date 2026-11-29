#!/usr/bin/env python3
"""Draws the simple pictures of chapters 9 and 10 into docs/learn/images/. Needs Pillow.

The rubber bands and the score plot come from a real run of tiny_placer.py. The two board comparisons paste together
pictures made by perfboard's Render call, saved in build/learn-pics/ (they aren't in the repo, so those two are
skipped if the files aren't there).

Run it:     python3 docs/learn/examples/draw_pictures.py
"""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

import tiny_placer

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "images"
PICS = HERE.parents[2] / "build" / "learn-pics"
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
BOLD = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
INK = "#1f2933"
SOFT = "#6b7a89"
RED = "#c8473a"
BLUE = "#3f6fb5"
GREEN = "#3a8f5c"
AMBER = "#d99a2b"
PAPER = "white"


def font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(BOLD if bold else FONT, size)


def label(draw: ImageDraw.ImageDraw, xy: tuple[float, float], text: str, size: int = 22, fill: str = INK, bold: bool = False, anchor: str = "mm") -> None:
    draw.text(xy, text, font=font(size, bold), fill=fill, anchor=anchor)


def rubber_bands() -> None:
    size = tiny_placer.SIZE
    _, wires = tiny_placer.make_puzzle(size)
    first, best, _ = tiny_placer.search(size, 1, tiny_placer.SHAKE, tiny_placer.TRIES)
    image = Image.new("RGB", (1120, 620), PAPER)
    draw = ImageDraw.Draw(image)
    for offset, layout, title in (
        (40, first, f"Parts seated at random: {tiny_placer.score(first, wires)} of rubber band"),
        (600, best, f"After 3,000 tries: {tiny_placer.score(best, wires)}"),
    ):
        step = 100
        at = lambda seat: (offset + 40 + seat[0] * step, 110 + seat[1] * step)  # noqa: E731
        label(draw, (offset + 240, 40), title, 22, bold=True)
        for a, b in wires:
            draw.line([at(layout[a]), at(layout[b])], fill=RED, width=3)
        for part, seat in layout.items():
            x, y = at(seat)
            draw.ellipse([x - 24, y - 24, x + 24, y + 24], fill="#f4f1ea", outline=INK, width=2)
            label(draw, (x, y), part, 22)
    image.save(OUT / "ch9-rubber-bands.png")


def wrapping_paper() -> None:
    image = Image.new("RGB", (760, 470), PAPER)
    draw = ImageDraw.Draw(image)
    scale, ox, oy = 90, 200, 70
    pins = [(0, 0), (4, 0), (0, 3), (4, 3)]
    at = lambda p: (ox + p[0] * scale, oy + p[1] * scale)  # noqa: E731
    draw.rectangle([at((0, 0)), at((4, 3))], outline=BLUE, width=9)
    draw.line([at((0, 0)), at((4, 0))], fill=RED, width=5)
    draw.line([at((0, 3)), at((4, 3))], fill=RED, width=5)
    draw.line([at((2, 0)), at((2, 3))], fill=RED, width=5)
    for pin in pins:
        x, y = at(pin)
        draw.ellipse([x - 14, y - 14, x + 14, y + 14], fill=INK)
    label(draw, (at((2, 0))[0], oy - 34), "4 mm wide", 22, BLUE, True)
    label(draw, (at((4, 1.5))[0] + 72, at((4, 1.5))[1]), "3 mm tall", 22, BLUE, True)
    label(draw, (380, 390), "Quick estimate: 4 + 3 = 7 mm. The red wire really needs 11 mm.", 22)
    label(draw, (380, 426), "Quick to work out, often close, and sometimes well off.", 20, SOFT)
    image.save(OUT / "ch9-wrapping-paper.png")


def car_park() -> None:
    image = Image.new("RGB", (1120, 500), PAPER)
    draw = ImageDraw.Draw(image)
    for offset, title, gap, note, colour in (
        (40, "Packed tight", 10, "Short walks, but no room left for roads", RED),
        (600, "With lanes", 62, "Slightly longer walks, and the crew can work", GREEN),
    ):
        label(draw, (offset + 240, 34), title, 26, colour, True)
        draw.rectangle([offset, 70, offset + 480, 420], outline=INK, width=3)
        y = 84
        while y + 56 < 416:
            x = offset + 14
            while x + 52 < offset + 470:
                draw.rounded_rectangle([x, y, x + 50, y + 54], 8, fill="#dfe6ee", outline=SOFT, width=2)
                x += 50 + gap
            y += 54 + gap
        if gap > 20:
            for row in range(3):
                ly = 84 + 54 + gap / 2 + row * (54 + gap)
                if ly < 415:
                    draw.line([(offset + 6, ly), (offset + 474, ly)], fill=AMBER, width=5)
            for col in range(4):
                lx = offset + 14 + 50 + gap / 2 + col * (50 + gap)
                if lx < offset + 470:
                    draw.line([(lx, 76), (lx, 414)], fill=AMBER, width=5)
        label(draw, (offset + 240, 456), note, 21)
    image.save(OUT / "ch9-car-park.png")


def score_plot() -> None:
    size, tries = 7, 20000
    _, _, shaken = tiny_placer.search(size, 3, tiny_placer.SHAKE, tries)
    _, _, greedy = tiny_placer.search(size, 3, 0.0, tries)
    _, wires = tiny_placer.make_puzzle(size)
    best = len(wires)
    image = Image.new("RGB", (1000, 560), PAPER)
    draw = ImageDraw.Draw(image)
    left, right, top, bottom = 100, 960, 60, 470
    top_value = max(shaken + greedy)
    x_of = lambda i: left + (right - left) * i / tries  # noqa: E731
    y_of = lambda v: bottom - (bottom - top) * (v - best + 10) / (top_value - best + 10)  # noqa: E731
    draw.line([(left, top), (left, bottom), (right, bottom)], fill=INK, width=2)
    for values, colour, name, row in ((greedy, BLUE, f"never accept worse: stuck at {min(greedy)}", 80), (shaken, RED, f"shake, then settle: reaches {min(shaken)}", 112)):
        draw.line([(x_of(i), y_of(values[i])) for i in range(0, tries + 1, 40)], fill=colour, width=2)
        label(draw, (940, row), name, 22, colour, True, "rm")
    y = y_of(best)
    draw.line([(left, y), (right, y)], fill=GREEN, width=2)
    label(draw, (right, y - 16), f"the true best: {best}", 20, GREEN, True, "rm")
    label(draw, (530, 510), "tries  (20,000 on a 7 x 7 board)", 22)
    label(draw, (28, 265), "score", 22)
    image.save(OUT / "ch9-score-over-time.png")


def road_room() -> None:
    """Our One-Air-Max numbers, to scale: what fits in a 1 mm lane between two parts."""
    image = Image.new("RGB", (1000, 420), PAPER)
    draw = ImageDraw.Draw(image)
    scale = 200  # pixels per mm
    for offset, title in ((70, "2 tracks fit, with room to spare"), (560, "or exactly 1 via")):
        label(draw, (offset + 180, 34), title, 23, bold=True)
        draw.rectangle([offset, 70, offset + 70, 340], fill="#c9d2dc", outline=INK, width=2)
        draw.rectangle([offset + 70 + scale, 70, offset + 140 + scale, 340], fill="#c9d2dc", outline=INK, width=2)
        label(draw, (offset + 35, 205), "part", 18)
        label(draw, (offset + 105 + scale, 205), "part", 18)
    x = 70 + 70
    for centre in (0.225, 0.575):
        left = x + (centre - 0.125) * scale
        draw.rectangle([left, 70, left + 0.25 * scale, 340], fill=RED)
    label(draw, (x + 100, 375), "each track 0.25 mm, each gap at least 0.1 mm", 19)
    x = 560 + 70
    draw.ellipse([x + 20, 125, x + 180, 285], fill=RED)
    draw.ellipse([x + 60, 165, x + 140, 245], fill=PAPER)
    label(draw, (x + 100, 375), "the via 0.8 mm, plus 0.1 mm each side", 19)
    image.save(OUT / "ch10-road-room.png")


def side_by_side(name: str, left: str, right: str, left_title: str, right_title: str, crop: tuple[int, int, int, int] | None = None, size: int = 620) -> None:
    if not (PICS / left).exists() or not (PICS / right).exists():
        print(f"skipped {name}: run the renders first")
        return
    panels = []
    for file in (left, right):
        picture = Image.open(PICS / file).convert("RGB")
        if crop:
            picture = picture.crop(crop)
        panels.append(picture.resize((size, size * picture.height // picture.width)))
    height = panels[0].height
    image = Image.new("RGB", (size * 2 + 60, height + 80), PAPER)
    draw = ImageDraw.Draw(image)
    for i, (panel, title) in enumerate(zip(panels, (left_title, right_title))):
        x = 20 + i * (size + 20)
        image.paste(panel, (x, 64))
        label(draw, (x + size / 2, 32), title, 24, INK, True)
    image.save(OUT / name)


def main() -> None:
    rubber_bands()
    wrapping_paper()
    car_park()
    score_plot()
    road_room()
    side_by_side("ch9-strips.png", "oam-engineer-strips.png", "oam-with3-strips.png", "The engineer", "A playbook run, routed by Freerouting")
    side_by_side("ch10-engineer-vs-router.png", "mc-engineer-full.png", "mc-freerouting-full.png", "The engineer: 29 vias, 1,959 mm", "Freerouting: 69 vias, 2,461 mm, 5 unrouted", crop=(0, 250, 500, 750))


if __name__ == "__main__":
    main()
