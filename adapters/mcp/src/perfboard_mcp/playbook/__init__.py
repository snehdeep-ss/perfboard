"""The playbooks, shipped with this package, whole or by section. No engine, no MCP.

`layout.md` (SK-T9): how to lay out a board. `schematic.md` (M8b-T9): how to draw a schematic by meaning.
Each is plain Markdown for any model, so another program can copy it. A section starts at a heading
"## name: title"; what comes before the first one says what the playbook is. Each has an `order` section, the
order of work, which the index gives with the list of sections.
"""

from __future__ import annotations

import re
from importlib.resources import files
from typing import Literal

_SECTION = re.compile(r"^## ([a-z-]+): (.+)$", re.MULTILINE)

Name = Literal["layout", "schematic"]


def whole(name: Name = "layout") -> str:
    """The whole playbook, as the MCP prompt gives it."""
    return (files(__package__) / f"{name}.md").read_text(encoding="utf-8")


def sections(name: Name = "layout") -> dict[str, str]:
    """Each section's text, heading included, by name, in the file's order."""
    text = whole(name)
    starts = list(_SECTION.finditer(text))
    ends = [*(match.start() for match in starts[1:]), len(text)]
    return {
        match.group(1): text[match.start() : end].strip() for match, end in zip(starts, ends, strict=True)
    }


def answer(section: str, name: Name = "layout") -> str:
    """A section's text; with no name, what the playbook is, its sections and the order of work. ValueError
    for a name it doesn't have, listing the names."""
    known = sections(name)
    wanted = section.strip().lower()
    if wanted and wanted not in known:
        raise ValueError(f"no section named '{section}'; the sections: {', '.join(known)}")
    if wanted:
        return known[wanted]
    text = whole(name)
    listed = "\n".join(f"- {match.group(1)}: {match.group(2)}" for match in _SECTION.finditer(text))
    intro = text[: text.index("\n## ")].strip()
    return f"{intro}\n\nSections (ask for one by name):\n{listed}\n\n{known['order']}"
