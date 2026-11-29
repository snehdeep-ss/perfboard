"""A small reader of KiCad's text files (M7c-T3, the via sheet): the s-expression text of a `.kicad_pcb`
board and of a Freerouting session (`.ses`, which the engine's journal keeps whole), and from a board only
what the via sheet needs: the copper layers, the pads (their part, number, net, copper layers and box), the
vias and the nets that have a pour.

- An s-expression is a list in brackets of words, quoted texts and lists. `parse` gives a word or a text as a
  `str` (quotes taken off, `\\"` and `\\\\` read back) and a list as a `list`. It knows nothing of KiCad.
- Board files of two ages are read: KiCad 9's (a net table, `(net 3 "GND")` on a pad and `(net 3)` on a via)
  and our pinned KiCad's (`(net "GND")` everywhere). Lengths in the file are mm; here they are whole nm.
- A pad's place: the part's place (`at`, or `transform`'s `translate` and `rotate` in our pinned KiCad's
  files) plus the pad's own place turned by the part's angle, as KiCad turns a point
  (RotatePoint: x' = x cos + y sin, y' = y cos - x sin, with y down). A pad's angle in the file is already its
  angle on the board (the part's angle in it). Its box is the box round its size turned by that angle: for a
  round or rounded pad a little larger than its copper, which is fine for "which pad does this point touch"
  and "how near is this via".
- A layer is routable if it is a copper layer whose type is not `power`: the engine closes power layers to
  tracks (kicad/RoutingReader.cpp, DsnBoard.cpp).

No KiCad and no engine here: plain text in, plain data out.
"""

from __future__ import annotations

import math
import re
from dataclasses import dataclass
from pathlib import Path

type Node = str | list[Node]

_TOKEN = re.compile(r'\(|\)|"(?:[^"\\]|\\.)*"|[^\s()"]+')
_ESCAPE = re.compile(r"\\(.)")
NM_PER_MM = 1_000_000


class BoardFileError(ValueError):
    """The text is not an s-expression, or not the KiCad file the reader expects; the message says where."""


def parse(text: str) -> Node:
    """The first s-expression in `text`, as nested lists of strings."""
    stack: list[list[Node]] = []
    root: list[Node] | None = None
    for match in _TOKEN.finditer(text):
        token = match.group()
        if token == "(":
            node: list[Node] = []
            if stack:
                stack[-1].append(node)
            stack.append(node)
        elif token == ")":
            if not stack:
                raise BoardFileError(f"a closing bracket with no opening one at character {match.start()}")
            done = stack.pop()
            if not stack:
                root = done
                break
        elif not stack:
            return _word(token)  # a bare word: the whole expression
        else:
            stack[-1].append(_word(token))
    if root is None:
        raise BoardFileError("the text ends before its first list is closed" if stack else "no list in it")
    return root


def _word(token: str) -> str:
    if token.startswith('"'):
        return _ESCAPE.sub(r"\1", token[1:-1])
    return token


def head(node: Node) -> str:
    """A list's first word (its kind: "pad", "via"), or "" for a word or an empty list."""
    return node[0] if isinstance(node, list) and node and isinstance(node[0], str) else ""


def children(node: Node | None, kind: str) -> list[list[Node]]:
    """The lists directly inside `node` whose first word is `kind`."""
    if not isinstance(node, list):
        return []
    return [child for child in node if isinstance(child, list) and head(child) == kind]


def child(node: Node | None, kind: str) -> list[Node] | None:
    """The first list directly inside `node` whose first word is `kind`, or None."""
    found = children(node, kind)
    return found[0] if found else None


def words(node: Node | None) -> list[str]:
    """The words of a list after its first one (lists inside are passed over)."""
    if not isinstance(node, list):
        return []
    return [item for item in node[1:] if isinstance(item, str)]


def find_all(node: Node, kind: str) -> list[list[Node]]:
    """Every list anywhere inside `node` (and `node` itself) whose first word is `kind`, in text order."""
    found: list[list[Node]] = []
    todo: list[Node] = [node]
    while todo:
        item = todo.pop()
        if isinstance(item, list):
            if head(item) == kind:
                found.append(item)
            todo.extend(reversed(item))
    return found


def nm(text: str) -> int:
    """A length in mm, as KiCad writes it, in whole nm."""
    return round(float(text) * NM_PER_MM)


# --- the board ---


@dataclass(frozen=True)
class CopperLayer:
    name: str  # "F.Cu", "In1.Cu"
    kind: str  # "signal", "power", "mixed", "jumper"
    user_name: str  # the name the board gives it ("PWR"), or the name itself

    @property
    def is_routable(self) -> bool:
        return self.kind != "power"


@dataclass(frozen=True)
class Box:
    """An upright box, in nm."""

    min_x: int
    min_y: int
    max_x: int
    max_y: int

    def holds(self, x: int, y: int) -> bool:
        return self.min_x <= x <= self.max_x and self.min_y <= y <= self.max_y

    def distance(self, x: int, y: int) -> float:
        """How far the point is from the box (0 inside), in nm."""
        dx = max(self.min_x - x, 0, x - self.max_x)
        dy = max(self.min_y - y, 0, y - self.max_y)
        return math.hypot(dx, dy)


@dataclass(frozen=True)
class Pad:
    part: str  # the part's reference ("U5")
    number: str  # "17"; "" for a pad with no number
    net: str
    layers: frozenset[str]  # its copper layers, by name
    x: int
    y: int
    box: Box

    @property
    def name(self) -> str:
        """As the engine's trace names a pad: "U5.17"."""
        return f"{self.part}.{self.number}"


@dataclass(frozen=True)
class Via:
    net: str
    x: int
    y: int
    locked: bool = False  # the board's own copper, fixed: a route keeps it


@dataclass(frozen=True)
class BoardFacts:
    copper: tuple[CopperLayer, ...]  # in the board's order (front first)
    pads: tuple[Pad, ...]  # the pads that have a net
    vias: tuple[Via, ...]
    pour_nets: frozenset[str]  # nets with a zone (a pour or a plane)

    @property
    def routable(self) -> frozenset[str]:
        return frozenset(layer.name for layer in self.copper if layer.is_routable)

    def layer_by_user_name(self) -> dict[str, str]:
        """Each copper layer's name by its own name and by the name the board gives it (Freerouting's session
        names a layer by the latter: "PWR")."""
        found = {layer.name: layer.name for layer in self.copper}
        found.update({layer.user_name: layer.name for layer in self.copper})
        return found


def _copper_layers(board: Node) -> tuple[CopperLayer, ...]:
    layers = child(board, "layers")
    if layers is None:
        raise BoardFileError("the board has no (layers ...) list")
    found: list[CopperLayer] = []
    for entry in layers[1:]:
        texts = words(entry)
        if not isinstance(entry, list) or len(texts) < 2 or not texts[0].endswith(".Cu"):
            continue
        found.append(CopperLayer(texts[0], texts[1], texts[2] if len(texts) > 2 else texts[0]))
    return tuple(found)


def _net_table(board: Node) -> dict[str, str]:
    """KiCad 9's net table: net number to name (our pinned KiCad writes none)."""
    return {texts[0]: texts[1] for texts in (words(n) for n in children(board, "net")) if len(texts) >= 2}


def _net_of(item: Node, table: dict[str, str]) -> str:
    """An item's net name: `(net "GND")`, `(net 3 "GND")` or `(net 3)` with the table; "" for none."""
    texts = words(child(item, "net"))
    if not texts:
        return ""
    if len(texts) >= 2:
        return texts[1]
    return table.get(texts[0], texts[0]) if texts[0].isdigit() else texts[0]


def _pad_layers(names: list[str], copper: tuple[CopperLayer, ...]) -> frozenset[str]:
    all_copper = [layer.name for layer in copper]
    found: set[str] = set()
    for name in names:
        if name == "*.Cu":
            found.update(all_copper)
        elif name == "F&B.Cu":
            found.update(layer for layer in ("F.Cu", "B.Cu") if layer in all_copper)
        elif name in all_copper:
            found.add(name)
    return frozenset(found)


def _turned(x: float, y: float, degrees: float) -> tuple[float, float]:
    """A point turned as KiCad's RotatePoint turns it (y down)."""
    angle = math.radians(degrees)
    return x * math.cos(angle) + y * math.sin(angle), y * math.cos(angle) - x * math.sin(angle)


def _place(node: Node) -> tuple[float, float, float]:
    """An item's place as nm, nm and degrees: `(at x y [angle])`, or our pinned KiCad's
    `(transform (translate x y) (rotate angle) ...)` on a part; the origin if it has neither (KiCad leaves
    out a place at the origin)."""
    texts = words(child(node, "at"))
    angle_texts: list[str] = texts[2:3]
    if len(texts) < 2 and (transform := child(node, "transform")) is not None:
        texts = words(child(transform, "translate"))
        angle_texts = words(child(transform, "rotate"))[:1]
    if len(texts) < 2:
        return 0.0, 0.0, 0.0
    angle = float(angle_texts[0]) if angle_texts else 0.0
    return float(nm(texts[0])), float(nm(texts[1])), angle


def _reference(footprint: Node) -> str:
    for prop in children(footprint, "property"):
        texts = words(prop)
        if len(texts) >= 2 and texts[0] == "Reference":
            return texts[1]
    for text in children(footprint, "fp_text"):  # older files
        texts = words(text)
        if len(texts) >= 2 and texts[0] == "reference":
            return texts[1]
    return ""


def _pads(footprint: Node, copper: tuple[CopperLayer, ...], table: dict[str, str]) -> list[Pad]:
    part = _reference(footprint)
    fx, fy, fangle = _place(footprint)
    found: list[Pad] = []
    for pad in children(footprint, "pad"):
        net = _net_of(pad, table)
        texts = words(pad)
        if not net or (len(texts) > 1 and texts[1] == "np_thru_hole"):
            continue
        px, py, pangle = _place(pad)
        dx, dy = _turned(px, py, fangle)
        x, y = round(fx + dx), round(fy + dy)
        size = words(child(pad, "size"))
        w, h = (nm(size[0]), nm(size[1])) if len(size) >= 2 else (0, 0)
        angle = math.radians(pangle)
        half_w = (abs(w * math.cos(angle)) + abs(h * math.sin(angle))) / 2
        half_h = (abs(w * math.sin(angle)) + abs(h * math.cos(angle))) / 2
        box = Box(round(x - half_w), round(y - half_h), round(x + half_w), round(y + half_h))
        layers = _pad_layers(words(child(pad, "layers")), copper)
        found.append(Pad(part, texts[0] if texts else "", net, layers, x, y, box))
    return found


def read_board(text: str) -> BoardFacts:
    """The facts of a `.kicad_pcb` text."""
    board = parse(text)
    if head(board) != "kicad_pcb":
        raise BoardFileError("not a KiCad board: it does not start with (kicad_pcb")
    copper = _copper_layers(board)
    table = _net_table(board)
    pads = [pad for footprint in children(board, "footprint") for pad in _pads(footprint, copper, table)]
    vias = []
    for via in children(board, "via"):
        texts = words(child(via, "at"))
        vias.append(Via(_net_of(via, table), nm(texts[0]), nm(texts[1]), is_locked(via)))
    pours = {_net_of(zone, table) for zone in children(board, "zone")}
    pours |= {texts[0] for texts in (words(child(z, "net_name")) for z in children(board, "zone")) if texts}
    return BoardFacts(copper, tuple(pads), tuple(vias), frozenset(net for net in pours if net))


def is_locked(item: Node) -> bool:
    """Whether a board item is locked: the bare word `locked`, `(locked yes)`, or `(locked)` with no value
    (KiCad's parser reads that as yes: `parseMaybeAbsentBool( true )`)."""
    if "locked" in words(item):
        return True
    mark = child(item, "locked")
    return mark is not None and (not words(mark) or words(mark)[0] == "yes")


NIL_ID = "00000000-0000-0000-0000-000000000000"
_LEGACY_PREFIX = "00000000-0000-0000-0000-0000"


def kicad_id(text: str) -> str:
    """The ID the engine names an item by, from the text a file gives it, as KiCad reads it (`KIID( const
    std::string& )`, common/kiid.cpp): 1 to 8 hex digits (a KiCad 5 `tstamp`) fill the last 4 bytes of the
    ID, so they are the text padded with zeros to 8 digits after `00000000-0000-0000-0000-0000`; any other
    text is taken as the ID itself (lower case). KiCad gives text that is not an ID a random one, which
    nothing can match."""
    if 1 <= len(text) <= 8 and all(c in "0123456789abcdefABCDEF" for c in text):
        return _LEGACY_PREFIX + text.lower().rjust(8, "0")
    return text.lower()


def track_locks(text: str) -> dict[str, bool]:
    """The board's tracks, arcs and vias by the ID the engine names them by (`kicad_id` of the item's `uuid`,
    or of its `tstamp` in older files): whether each is locked. An item with no ID, or with the ID 0 (KiCad
    gives it a nil or a random one: B612's case), is left out: nothing can match it, so a finding that names
    it counts, which errs toward counting. Items that share an ID count as locked if any of them is."""
    board = parse(text)
    if head(board) != "kicad_pcb":
        raise BoardFileError("not a KiCad board: it does not start with (kicad_pcb")
    found: dict[str, bool] = {}
    for kind in ("segment", "arc", "via"):
        for item in children(board, kind):
            ids = words(child(item, "uuid") or child(item, "tstamp"))
            key = kicad_id(ids[0]) if ids else NIL_ID
            if key != NIL_ID:
                found[key] = found.get(key, False) or is_locked(item)
    return found


def read_board_file(path: Path) -> BoardFacts:
    try:
        return read_board(path.read_text())
    except BoardFileError as error:
        raise BoardFileError(f"{path}: {error}") from error
