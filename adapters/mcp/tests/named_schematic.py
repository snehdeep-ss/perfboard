"""M8b3-T6's named copies: a design drawn as a NEW, named schematic through the schematic tools, and saved by
name, as a user's session saves it, for scripts/sch-open-check.sh.

Not a pytest file (its name has no `test_`): it needs a built `perfboard-engine` with `perfboard-schematic`
beside it (the adapter starts its own engine, as d1demo/opencheck.py does). Each transaction of the design
(the worker's JSON form, a design folder's transactions.jsonl) becomes one `apply_schematic` call, then (with
--tidy) one `layout_schematic` of every sheet. Then:
  - `save_schematic <name>-10`: the adapter's own save, for KiCad 10.0 (a new schematic's release);
  - `<name>-9`: the same session's Export for KiCad 9.0 (the files of `downgrade`, as the engine names them),
    written by this script, since save_schematic saves a new schematic for 10.0 only.
Both land in <board root>/perfboard-out/. Prints each folder's path (relative to the board root) and its root
sheet's file name, one per line: "<release>\\t<folder>\\t<root sheet>". Exit 1 if a call failed, a transaction
was not accepted, or a copy was not written.

    python tests/named_schematic.py --board-root <folder> --design <transactions.jsonl> --name <name> [--tidy]
"""

from __future__ import annotations

import argparse
import asyncio
import sys
from pathlib import Path

from live_schematic import PROOF_PASSED, ops_of, transactions
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import saving
from perfboard_mcp.engine import EngineError, default_engine_binary
from perfboard_mcp.tools import Workbench


async def run(board_root: Path, design: Path, name: str, is_tidy: bool) -> int:
    bench = Workbench(board_root, default_engine_binary(), None)
    try:
        await bench.open_schematic(name, "")
        for number, transaction in enumerate(transactions(design), start=1):
            answer = await bench.apply_schematic(ops_of(transaction), transaction["intent"])
            if PROOF_PASSED not in answer:
                print(f"transaction {number}: not proved: {answer.splitlines()[0]}", file=sys.stderr)
                return 1
        if is_tidy:
            await bench.layout_schematic([])
        answer = await bench.save_schematic(f"{name}-10")
        if "Saved for KiCad 10.0" not in answer:
            print(f"save_schematic did not save for KiCad 10.0:\n{answer}", file=sys.stderr)
            return 1
        print(f"10.0\t{saving.OUT_FOLDER}/{name}-10\t{name}.kicad_sch")
        engine, sheet = bench._sheet_session()
        exported = await engine.export_kicad(sheet.branch, "9.0")
        if exported.downgrade.outcome != pb.KicadDowngrade.OUTCOME_WRITTEN:
            print(f"no copy for KiCad 9.0: {exported.downgrade.reason}", file=sys.stderr)
            return 1
        saving.save_named(board_root, f"{name}-9", dict(exported.downgrade.files))
        print(f"9.0\t{saving.OUT_FOLDER}/{name}-9\t{name}.kicad_sch")
    except EngineError as error:
        print(f"refused: {error.code}: {error.message}", file=sys.stderr)
        return 1
    finally:
        await bench.shutdown()
    return 0


def main() -> None:
    parser = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    parser.add_argument("--board-root", type=Path, required=True)
    parser.add_argument("--design", type=Path, required=True, help="a design folder's transactions.jsonl")
    parser.add_argument("--name", required=True, help="the new schematic's name (its files' name)")
    parser.add_argument("--tidy", action="store_true", help="lay every sheet out again before saving")
    args = parser.parse_args()
    sys.exit(asyncio.run(run(args.board_root, args.design, args.name, args.tidy)))


if __name__ == "__main__":
    main()
