"""One MCP session through the image, started the way Claude starts it (L1-T5's check, check-image.sh).

The client runs here; the server is `<tool> run -i --rm --init --network none -v <boards>:/boards <image>`,
so the run line, the entry point and the user id switch are all in the path. Steps: list the tools, list
the boards, open one, place it by search, route it with perfboard's in-house router, the full DRC, the physics
checks (`check_physics`, as exit check 4 lists it: an error fails the step), a picture, save_board; then a
route that names Freerouting, which is not in the image: it must fail with the plain answer
(ROUTER_UNAVAILABLE, "Freerouting is not in this build") and leave the board as it was (the metrics before
and after it are equal).
`--steps save` keeps only open, route and save (for the file owner checks).

Writes one JSON line per step to --out; exits 1 if a step did not answer as it must.
Run with a Python that has the `mcp` package (the adapter's venv, or `uv run --with mcp==<uv.lock's> python`).
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import hashlib
import json
import os
import re
import sys
import time
from pathlib import Path
from typing import Any, NamedTuple

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from mcp.types import CallToolResult, ImageContent, TextContent

# The answer a route that names Freerouting must give in the image (the adapter's answers.NO_FREEROUTING).
NO_FREEROUTING = "ROUTER_UNAVAILABLE: Freerouting is not in this build of perfboard"


class Step(NamedTuple):
    tool: str
    arguments: dict[str, Any]
    # "" if the call must work; else an error code its answer must name.
    expected_error: str = ""
    # A refusal that also counts as a pass (the call may work too): on multichannel the placement is refused
    # with "not legal: copper" (L1-P1, BACKLOG B830); exit check 4's words count that as a pass.
    may_error: str = ""


def full_steps(board: str) -> list[Step]:
    return [
        Step("open_board", {}),
        Step("open_board", {"board": board}),
        Step("place_parts", {}, may_error="not legal: copper"),
        Step("route_board", {"existing_tracks": "clear"}),
        Step("check_drc", {}),
        Step("check_physics", {}),
        Step("picture", {}),
        Step("save_board", {}),
        Step("metrics", {}),
        Step("route_board", {"existing_tracks": "clear", "router": "freerouting"}, NO_FREEROUTING),
        Step("metrics", {}),
    ]


def save_steps(board: str) -> list[Step]:
    return [
        Step("open_board", {"board": board}),
        Step("route_board", {"existing_tracks": "clear"}),
        Step("save_board", {}),
    ]


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", default="podman", help="podman or docker")
    parser.add_argument("--image", required=True)
    parser.add_argument("--boards", type=Path, required=True, help="the folder mounted at /boards")
    parser.add_argument("--board", required=True, help="the board's name under /boards")
    parser.add_argument("--run-arg", action="append", default=[], help="one more word for `run` (repeat it)")
    parser.add_argument("--steps", choices=("full", "save"), default="full")
    parser.add_argument("--out", type=Path, required=True, help="the JSON lines, one per step")
    args = parser.parse_args()
    # `-v` reads ':' as its own separator (and ',' as an option list under some tools).
    if any(sign in str(args.boards.resolve()) for sign in ":,"):
        parser.error(f"--boards {args.boards}: a folder whose path holds ':' or ',' can't be mounted with -v")
    return args


def summary(result: CallToolResult) -> dict[str, Any]:
    """The answer's text, and each picture's size and sha256 (the bytes themselves stay out of the log)."""
    texts: list[str] = []
    pictures: list[dict[str, Any]] = []
    for item in result.content:
        if isinstance(item, TextContent):
            texts.append(item.text)
        elif isinstance(item, ImageContent):
            data = base64.b64decode(item.data)
            pictures.append(
                {"mime": item.mime_type, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            )
    return {"error": bool(result.is_error), "text": "\n".join(texts), "pictures": pictures}


def board_references(board_file: Path) -> set[str]:
    """The part references the board file itself holds (newer KiCad: `(property "Reference" "R1"`; older:
    `(fp_text reference R1`)."""
    text = board_file.read_text(errors="replace")
    found = re.findall(r'\(property "Reference" "([^"]+)"', text)
    found += re.findall(r"\(fp_text reference (\S+)", text)
    return {name.strip('"') for name in found}


def names_a_part(text: str, references: set[str]) -> bool:
    """Whether the text names a part of the board, as a whole word (exit check 4: "the parts named")."""
    return any(re.search(rf"(?<![A-Za-z0-9_]){re.escape(name)}(?![A-Za-z0-9_])", text) for name in references)


def answered_as_expected(step: Step, line: dict[str, Any], references: set[str]) -> bool:
    if "Traceback" in line["text"]:
        return False
    if step.expected_error:
        return bool(line["error"]) and step.expected_error in line["text"]
    if not line["error"]:
        return True
    # A refusal that counts as a pass must also name a part of the board.
    return bool(step.may_error) and step.may_error in line["text"] and names_a_part(line["text"], references)


async def session(args: argparse.Namespace, steps: list[Step]) -> bool:
    command = [
        "run", "-i", "--rm", "--init", "--network", "none", *args.run_arg,
        "-v", f"{args.boards.resolve()}:/boards", args.image,
    ]  # fmt: skip
    # The container tool needs the caller's environment (rootless Podman reads XDG_RUNTIME_DIR, for one).
    server = StdioServerParameters(command=args.tool, args=command, env=dict(os.environ))
    passed = True
    references = board_references(args.boards / args.board)
    if not references:
        sys.exit(f"mcp_check: no part reference found in {args.board}: can't tell if a refusal names a part")
    metrics_texts: list[str] = []
    with args.out.open("w") as out:
        started = time.monotonic()
        async with stdio_client(server) as (read, write), ClientSession(read, write) as client:
            await client.initialize()
            tools = await client.list_tools()
            line: dict[str, Any] = {"step": "list_tools", "tools": len(tools.tools)}
            # What the AI reads of each tool (its description and arguments), so a check can search it (B687).
            line["described"] = {
                tool.name: {"description": tool.description, "arguments": tool.input_schema}
                for tool in tools.tools
            }
            line["seconds"] = round(time.monotonic() - started, 1)
            out.write(json.dumps(line) + "\n")
            for step in steps:
                begun = time.monotonic()
                result = await client.call_tool(step.tool, step.arguments, read_timeout_seconds=None)
                line = {"step": step.tool, "arguments": step.arguments, **summary(result)}
                line["seconds"] = round(time.monotonic() - begun, 1)
                line["as_expected"] = answered_as_expected(step, line, references)
                out.write(json.dumps(line) + "\n")
                passed = passed and line["as_expected"]
                if step.tool == "metrics":
                    metrics_texts.append(line["text"])
        # A refused route must leave the board as it was: the metrics around it are equal.
        unchanged = len(set(metrics_texts)) <= 1
        passed = passed and unchanged
        end = {"step": "end", "seconds": round(time.monotonic() - started, 1), "board_unchanged": unchanged}
        out.write(json.dumps(end) + "\n")
    return passed


def main() -> None:
    args = parse_args()
    steps = full_steps(args.board) if args.steps == "full" else save_steps(args.board)
    sys.exit(0 if asyncio.run(session(args, steps)) else 1)


if __name__ == "__main__":
    main()
