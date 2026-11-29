#!/usr/bin/env python3
"""A tiny placement search you can read in five minutes, for chapter 9 of the course.

The board is a square grid of seats, one part in each seat. Wires say which parts must be joined. The score is the
length of all the rubber bands, measured along the grid. Lower is better.

We build the puzzle from its answer, so we know the best possible score: in the secret layout (the letters in
order, row by row) every part is wired to its neighbour on the right and its neighbour below, so every wire has
length 1.

Run it:     python3 docs/learn/examples/tiny_placer.py

Things to try: change SIZE, TRIES or SHAKE. SHAKE = 0 means "never accept a worse layout".
"""

import math
import random
import string

SIZE = 5  # the board is SIZE x SIZE seats
TRIES = 3000
SHAKE = 2.0  # how willing the search is, at the start, to accept a worse layout

Layout = dict[str, tuple[int, int]]


def make_puzzle(size: int) -> tuple[str, list[tuple[str, str]]]:
    """The parts, and the wires of the secret layout."""
    parts = (string.ascii_uppercase + string.ascii_lowercase)[: size * size]
    wires = []
    for y in range(size):
        for x in range(size):
            if x + 1 < size:
                wires.append((parts[y * size + x], parts[y * size + x + 1]))
            if y + 1 < size:
                wires.append((parts[y * size + x], parts[(y + 1) * size + x]))
    return parts, wires


def score(layout: Layout, wires: list[tuple[str, str]]) -> int:
    """The length of all the rubber bands, along the grid."""
    return sum(abs(layout[a][0] - layout[b][0]) + abs(layout[a][1] - layout[b][1]) for a, b in wires)


def search(size: int, seed: int, shake: float, tries: int, log: bool = False) -> tuple[Layout, Layout, list[int]]:
    """Swap two parts, again and again. Keep a better layout. Sometimes keep a worse one, less often as time goes
    on. Returns the first layout, the best layout seen, and the score after every try."""
    parts, wires = make_puzzle(size)
    rng = random.Random(seed)
    seats = [(x, y) for y in range(size) for x in range(size)]
    rng.shuffle(seats)
    layout = dict(zip(parts, seats))
    first = dict(layout)
    best = dict(layout)
    now = score(layout, wires)
    best_score = now
    history = [now]
    for attempt in range(tries):
        heat = shake * (1 - attempt / tries)  # the shaking fades to nothing
        a, b = rng.sample(parts, 2)
        layout[a], layout[b] = layout[b], layout[a]
        new = score(layout, wires)
        change = new - now
        keep = change <= 0 or (heat > 0 and rng.random() < math.exp(-change / heat))
        if log and attempt < 10:
            verdict = "better, keep" if change < 0 else "same, keep" if change == 0 else "worse, keep anyway" if keep else "worse, undo"
            print(f"  try {attempt + 1:2}: swap {a} and {b}, score {now} -> {new}  {verdict}")
        if keep:
            now = new
        else:
            layout[a], layout[b] = layout[b], layout[a]
        if now < best_score:
            best, best_score = dict(layout), now
        history.append(now)
    return first, best, history


def show(layout: Layout, size: int) -> None:
    where = {seat: part for part, seat in layout.items()}
    for y in range(size):
        print("    " + " ".join(where[(x, y)] for x in range(size)))


def compare(size: int, tries: int) -> None:
    _, wires = make_puzzle(size)
    print(f"\n{size} x {size} board, {tries} tries, 20 different starts (the best possible score is {len(wires)}):")
    for name, shake in (("never accept worse", 0.0), ("shake, then settle", SHAKE)):
        scores = [score(search(size, seed, shake, tries)[1], wires) for seed in range(20)]
        print(f"  {name}: best {min(scores)}, worst {max(scores)}, average {sum(scores) / 20:.1f}")


def main() -> None:
    _, wires = make_puzzle(SIZE)
    first, best, _ = search(SIZE, 1, SHAKE, TRIES, log=False)
    print(f"The starting layout (score {score(first, wires)}):")
    show(first, SIZE)
    print("\nThe first ten tries:")
    search(SIZE, 1, SHAKE, TRIES, log=True)
    print(f"\nThe best layout after {TRIES} tries (score {score(best, wires)}; the best possible is {len(wires)}):")
    show(best, SIZE)

    compare(3, 300)
    compare(5, 3000)
    compare(5, 20000)
    compare(7, 20000)

    orders = math.factorial(SIZE * SIZE)
    years = orders / 1_000_000 / (3600 * 24 * 365)
    print(f"\nTrying every layout of {SIZE} x {SIZE}: {orders:.2e} of them.")
    print(f"At a million tries a second that takes {years:.1e} years.")


if __name__ == "__main__":
    main()
