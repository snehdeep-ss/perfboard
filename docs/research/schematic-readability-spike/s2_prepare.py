#!/usr/bin/env python3
"""M8b2-T1, step S2 (throwaway): KiCad's netlists of the reference projects, then each reference sheet as
transactions (whole_sheet.py). Run where kicad-cli is built (KICAD_CLI names it).

Usage: s2_prepare.py <demos folder> <work folder>
Writes <work>/projects/<project>/ (copies: sheets, project file, symbol table; no fp-lib-table),
<work>/netlists/<project>.net and <work>/designs/<sheet>/ (whole_sheet.py's files). Prints one line a sheet.
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import readability as rd  # noqa: E402


def main() -> int:
    demos, work = Path(sys.argv[1]), Path(sys.argv[2]).resolve()
    failed = 0
    for project, root_name, sheets in rd.TABLE:
        dst = work / "projects" / project
        rd.copy_project(demos / project, dst)
        net = work / "netlists" / f"{project}.net"
        net.parent.mkdir(parents=True, exist_ok=True)
        ok, message = rd.export_netlist(dst / root_name, net, work)
        if not ok:
            print(f"{project}: netlist export failed: {message}")
            failed += 1
            continue
        for sheet in sheets:
            name = Path(sheet).stem
            result = subprocess.run([sys.executable, str(HERE / "whole_sheet.py"), str(dst), str(net), sheet,
                                     str(work / "designs" / name)], capture_output=True, text=True, check=False)
            print((result.stdout + result.stderr).strip().splitlines()[-1] if (result.stdout + result.stderr).strip()
                  else f"{name}: exit {result.returncode}")
            failed += result.returncode != 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
