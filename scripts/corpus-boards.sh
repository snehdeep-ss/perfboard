#!/usr/bin/env bash
# Print the test boards of the given tiers, one absolute path per line, in list order.
# Usage: scripts/corpus-boards.sh <tier> [<tier> ...]      (tiers: core extended stress edge)
# The list is tests/boards/corpus.txt (also read by the integration tests); see that file.
# Exits 1 if the list is malformed, names an unknown tier or a missing board, or if no board matches;
# 2 on bad usage (incl. an unknown tier). Same parsing rules as tests/integration/common/TestBoards.cpp.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LIST="$ROOT/tests/boards/corpus.txt"
[ "$#" -gt 0 ] || { echo "usage: scripts/corpus-boards.sh <tier> [<tier> ...]" >&2; exit 2; }
python3 -I - "$ROOT" "$LIST" "$@" <<'PY'
import os, sys
TIERS = {"core", "extended", "stress", "edge"}
root, path, tiers = sys.argv[1], sys.argv[2], set(sys.argv[3:])
if not tiers <= TIERS:
    print(f"unknown tier(s): {' '.join(sorted(tiers - TIERS))} (known: {' '.join(sorted(TIERS))})", file=sys.stderr)
    sys.exit(2)
found = 0
for number, line in enumerate(open(path), start=1):
    line = line.strip()
    if not line or line.startswith("#"):
        continue
    fields = line.split()
    if len(fields) != 2:
        sys.exit(f"{path}:{number}: expected '<tier> <path>'")
    tier, board = fields[0], os.path.join(root, fields[1])
    if tier not in TIERS:
        sys.exit(f"{path}:{number}: unknown tier '{tier}'")
    if not os.path.isfile(board):
        sys.exit(f"{path}:{number}: no such board: {board}")
    if tier in tiers:
        print(board)
        found += 1
if found == 0:
    sys.exit(f"no board in {path} has tier(s): {' '.join(sorted(tiers))}")
PY
