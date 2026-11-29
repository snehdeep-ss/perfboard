#!/usr/bin/env python3
"""A tiny router you can read in five minutes, for chapter 10 of the course.

The board is a grid. '#' is blocked. A wire walks from square to square. A second copper layer can be used too, by
paying for a via (a little bridge between layers).

Run it:     python3 docs/learn/examples/tiny_router.py

Things to try: move the wall in scene 1, swap the order in scene 2, or change the prices in scene 3.
"""

import heapq

Square = tuple[int, int, int]  # x, y, layer


def flood(width: int, height: int, start: Square, goal: Square, blocked: set[Square], layers: int = 1, via_cost: int = 5):
    """Pour water in at the start. It spreads one square at a time, around anything blocked. A via costs extra.
    Returns how far the water had to go to reach each square, and the path back from the goal."""
    distance = {start: 0}
    came_from: dict[Square, Square] = {}
    waiting = [(0, start)]
    while waiting:
        here_cost, here = heapq.heappop(waiting)
        if here_cost > distance[here]:
            continue
        x, y, layer = here
        steps = [((x + dx, y + dy, layer), 1) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))]
        steps += [((x, y, other), via_cost) for other in range(layers) if other != layer]
        for (nx, ny, nl), cost in steps:
            next_square = (nx, ny, nl)
            if not (0 <= nx < width and 0 <= ny < height) or next_square in blocked:
                continue
            if here_cost + cost < distance.get(next_square, 1_000_000):
                distance[next_square] = here_cost + cost
                came_from[next_square] = here
                heapq.heappush(waiting, (here_cost + cost, next_square))
    if goal not in distance:
        return distance, None
    path = [goal]
    while path[-1] != start:
        path.append(came_from[path[-1]])
    return distance, path[::-1]


def draw(width: int, height: int, layer: int, marks: dict[Square, str]) -> None:
    for y in range(height):
        print("    " + " ".join(f"{marks.get((x, y, layer), '.'):>2}" for x in range(width)))


def scene_one() -> None:
    print("Scene 1: one wire and a wall. The numbers are how far the water has spread.")
    width, height = 7, 4
    wall = {(3, y, 0) for y in range(0, 3)}
    start, goal = (0, 1, 0), (6, 1, 0)
    distance, path = flood(width, height, start, goal, wall)
    marks = {square: "#" for square in wall}
    marks.update({square: str(value) for square, value in distance.items()})
    draw(width, height, 0, marks)
    marks = {square: "#" for square in wall}
    marks.update({square: "*" for square in path})
    marks[start], marks[goal] = "S", "G"
    print(f"  Walk back from G along falling numbers. The wire is {len(path) - 1} squares long:")
    draw(width, height, 0, marks)


def route_in_order(order: list[str]) -> None:
    """Route the wires one after another on one layer. Each wire becomes a wall for the next."""
    width, height = 7, 5
    pins = {"A": ((0, 2, 0), (6, 2, 0)), "B": ((3, 1, 0), (3, 3, 0))}
    every_pin = {square for pair in pins.values() for square in pair}
    used: set[Square] = set()
    marks: dict[Square, str] = {}
    for name in order:
        start, goal = pins[name]
        others = every_pin - {start, goal}
        _, path = flood(width, height, start, goal, used | others)
        if path is None:
            print(f"  {name}: no way through. It stays unrouted.")
            continue
        print(f"  {name}: routed, {len(path) - 1} squares.")
        used |= set(path)
        marks.update({square: name.lower() for square in path})
    for name, (start, goal) in pins.items():
        marks[start], marks[goal] = name, name
    draw(width, height, 0, marks)


def scene_two() -> None:
    print("Scene 2: the same two wires, in two different orders, on one layer.")
    print(" A first:")
    route_in_order(["A", "B"])
    print(" B first:")
    route_in_order(["B", "A"])


def scene_three() -> None:
    print("Scene 3: two layers. A is drawn across layer 0, but not edge to edge. How does B get past?")
    width, height = 7, 5
    wire_a = {(x, 2, 0) for x in range(1, 6)}
    start, goal = (3, 1, 0), (3, 3, 0)
    for via_cost in (1, 5):
        _, path = flood(width, height, start, goal, wire_a, layers=2, via_cost=via_cost)
        vias = sum(1 for a, b in zip(path, path[1:]) if a[2] != b[2])
        squares = sum(1 for a, b in zip(path, path[1:]) if a[2] == b[2])
        print(f"  A via costs {via_cost}: B uses {vias} vias and {squares} squares of wire.")
        for layer in range(2):
            marks = {square: "a" for square in wire_a if square[2] == layer}
            marks.update({square: "b" for square in path if square[2] == layer})
            changes = {a[:2] for a, b in zip(path, path[1:]) if a[2] != b[2]}
            marks.update({(x, y, layer): "V" for x, y in changes})
            marks[start], marks[goal] = "B", "B"
            print(f"    Layer {layer}:")
            draw(width, height, layer, marks)


if __name__ == "__main__":
    scene_one()
    print()
    scene_two()
    print()
    scene_three()
