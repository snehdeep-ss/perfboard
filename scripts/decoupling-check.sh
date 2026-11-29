#!/usr/bin/env bash
# Decoupling at the pin (D1 exit check 8, D1-T10): One-Air-Max's heap job over gRPC, with the `decoupling`
# view before it (the engineer's board) and after it (the search's placement). For the pairs that are no guess
# on the engineer's board, it prints the median and worst loop (capacitor to IC power pin plus capacitor to IC
# ground pin, straight lines), then the job's summary (wire length, legal seeds).
# Each argument is a `decap_distance` weight for one run, a multiple of the default (1: 2 per mm, the default;
# 0: the term off); with none, one run at the default. Each run is its own session on the same server.
# Usage: scripts/decoupling-check.sh [weight...]. Needs scripts/build.sh first. Output in build/decoupling-check/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
E="$ROOT/build/Release/bin/perfboard-engine"
C="$ROOT/build/Release/bin/perfboard-client"
OUT="$ROOT/build/decoupling-check"
BOARD="$ROOT/third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"
JOB="$ROOT/tests/integration/requests/one-air-max-heap.jsonl"
mkdir -p "$OUT"

SOCKET_DIR="$(mktemp -d)"
SOCKET="$SOCKET_DIR/engine.sock"
"$E" serve --board-root "$ROOT" --listen "unix:$SOCKET" 2> "$OUT/serve.err" &
SERVER=$!
trap 'kill "$SERVER" 2>/dev/null || true; rm -rf "$SOCKET_DIR"' EXIT
for _ in $(seq 1 300); do [[ -S "$SOCKET" ]] && break; sleep 0.1; done   # up to 30 s for KiCad to start
[[ -S "$SOCKET" ]] || { cat "$OUT/serve.err" >&2; echo "FAIL: serve did not start" >&2; exit 1; }

WEIGHTS=("$@")
[[ ${#WEIGHTS[@]} -gt 0 ]] || WEIGHTS=(1)
for weight in "${WEIGHTS[@]}"; do
  # The view, the heap, the job (with the weight), the view again.
  python3 -I - "$JOB" "$weight" > "$OUT/requests-$weight.jsonl" <<'PY'
import json, sys
view = json.dumps({"query": {"decoupling": True, "max_items": 1000}})
print(view)
for line in open(sys.argv[1]):
    if line.startswith('{"apply"'):
        sys.stdout.write(line)
    elif line.startswith('{"optimize_placement"'):
        job = json.loads(line)
        job["optimize_placement"].setdefault("score", {}).setdefault("weights", {})["decap_distance"] = float(sys.argv[2])
        print(json.dumps(job))
        print(view)
PY
  "$C" run "unix:$SOCKET" "$BOARD" "$OUT/requests-$weight.jsonl" > "$OUT/result-$weight.jsonl" 2> "$OUT/result-$weight.err" \
    || { cat "$OUT/result-$weight.err" >&2; echo "FAIL: weight $weight: perfboard-client exited" >&2; exit 1; }
  python3 -I - "$OUT/result-$weight.jsonl" "$weight" <<'PY'
import json, statistics, sys
lines = [json.loads(line) for line in open(sys.argv[1])]
views = [line["query"]["items"] for line in lines if "query" in line]
done = [line["optimize_placement"] for line in lines if "optimize_placement" in line]
if len(views) != 2 or len(done) != 1:
    sys.exit("FAIL: expected two views and one job result")
engineer = {pair["cap"]: pair["loop_mm"] for pair in views[0]["pairs"] if not pair.get("guess")}
search = {pair["cap"]: pair["loop_mm"] for pair in views[1]["pairs"] if pair["cap"] in engineer}
def loops(by_cap):
    values = list(by_cap.values())
    return f"median {statistics.median(values):.1f} mm, worst {max(values):.1f} mm"
print(f"weight {sys.argv[2]}: {len(engineer)} pairs; engineer {loops(engineer)}; search {loops(search)}; "
      f"{done[0]['summary']}")
PY
done
