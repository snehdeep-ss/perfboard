"""M8b-T9's live run: the beacon-like design drawn through the schematic tools, on a running engine.

Not a pytest file (its name has no `test_`): it needs a built `perfboard-engine` with `perfboard-schematic`
beside it, already serving. No Claude, no MCP client: the tools' own methods are called, as `server.py` does.
Each transaction of the design (`tests/schematics/beacon-like/transactions.jsonl`, the worker's JSON form)
becomes one `apply_schematic` call; then `run_erc`, `schematic_sheet` on both sheets, one `render_sheet` and
`save_schematic` into a new folder. It prints what each returned (sizes, counts) and exits 1 if a call failed
or an accepted call's answer doesn't say the proof passed.

    python tests/live_schematic.py --engine unix:<socket> --board-root <folder> [--folder <new name>]

`ops_of` (the worker's JSON op into the tool's op) is also what test_schematic.py checks each transaction by.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import sys
from pathlib import Path
from typing import Any

from pydantic import TypeAdapter

from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.schematic import SchOp
from perfboard_mcp.tools import Workbench

DESIGN = repo_root() / "tests" / "schematics" / "beacon-like" / "transactions.jsonl"
PROOF_PASSED = "the proof passed"
_OP = TypeAdapter[SchOp](SchOp)
# The worker's JSON keys that the tool spells otherwise.
_RENAMED = {"refdes_prefix": "prefix", "symbol_lib_id": "library_name", "ref": "part"}


def transactions(path: Path = DESIGN) -> list[dict[str, Any]]:
    """The design's transactions, comment lines left out."""
    lines = path.read_text(encoding="utf-8").splitlines()
    return [json.loads(line) for line in lines if line.strip() and not line.startswith("#")]


def _renamed(value: Any) -> Any:
    if isinstance(value, dict):
        return {_RENAMED.get(key, key): _renamed(item) for key, item in value.items()}
    if isinstance(value, list):
        return [_renamed(item) for item in value]
    return value


def ops_of(transaction: dict[str, Any]) -> list[SchOp]:
    """A transaction's ops, from the worker's JSON form (`{"op_id", "connect": {...}}`) into the tool's
    (`{"id", "op": "connect", ...}`): the same meaning, the tool's names."""
    ops = []
    for given in transaction["ops"]:
        common = {key: given[key] for key in ("rationale", "sources") if key in given}
        kinds = [key for key in given if key not in ("op_id", "rationale", "sources")]
        if len(kinds) != 1:
            raise ValueError(f"op {given.get('op_id')}: not one kind: {kinds}")
        kind = kinds[0]
        body = _renamed(given[kind])
        if kind in ("set_fields", "remove_symbol"):
            body["part"] = body.pop("symbol")
        ops.append(_OP.validate_python({"op": kind, "id": given["op_id"], **common, **body}))
    return ops


def _line(what: str, text: str) -> str:
    first = text.splitlines()[0] if text else ""
    return f"{what}: {len(text.encode())} bytes; {first}"


async def run(engine: str, board_root: Path, folder: str) -> int:
    bench = Workbench(board_root, Path("unused"), engine)
    failed = 0
    try:
        print(_line("open_schematic", await bench.open_schematic("beacon", "")))
        for number, transaction in enumerate(transactions(), start=1):
            try:
                answer = await bench.apply_schematic(ops_of(transaction), transaction["intent"])
            except EngineError as error:
                print(f"apply_schematic {number}: REFUSED {error}")
                failed += 1
                continue
            proved = PROOF_PASSED in answer
            failed += not proved
            print(_line(f"apply_schematic {number} ({len(transaction['ops'])} ops, proof {proved})", answer))
            for line in answer.splitlines()[1:]:
                print(f"    {line}")
        erc = await bench.run_erc(15)
        print(_line("run_erc", erc))
        print("\n".join(f"    {line}" for line in erc.splitlines()[1:]))
        for sheet in ("radio", "power"):
            print(_line(f"schematic_sheet {sheet}", await bench.schematic_sheet(sheet, 40)))
        image, summary = await bench.render_sheet("power", "png", 0)
        print(f"render_sheet power: {len(image)} bytes; {summary}")
        saved = await bench.save_schematic(folder)
        print(_line("save_schematic", saved))
        print("\n".join(f"    {line}" for line in saved.splitlines()[1:]))
    finally:
        await bench.shutdown()
    print(f"calls failed or not proved: {failed}")
    return 1 if failed else 0


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--engine", required=True, help="a running serve's address, unix:<socket>")
    parser.add_argument("--board-root", type=Path, required=True, help="the folder that serve was given")
    parser.add_argument("--folder", default="beacon-live", help="save_schematic's new folder")
    args = parser.parse_args()
    sys.exit(asyncio.run(run(args.engine, args.board_root, args.folder)))


if __name__ == "__main__":
    main()
