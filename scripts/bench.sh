#!/usr/bin/env bash
# Repeatable engine timings, as JSON. Usage: scripts/bench.sh [board.kicad_pcb ...]
# Default boards: the core tier of tests/boards/corpus.txt. RUNS and WARMUP set the run counts
# (default 20 and 2; below 20 runs, p95 is simply the slowest run). EDITS sets the number of timed
# one-op edits, each with its undo (default 1000; below 100, p99 is simply the slowest one; 0 skips).
# The edits run EDIT_RUNS times (default 5), each in its own process, after the load/DRC runs: one
# p99 from one run swings with random spikes (M2-T11), so the report's edit steps hold the MEDIAN of
# the runs' p50 / p95 / p99 (M2 exit check 3: median p99 <= 10 ms), plus every run's numbers.
# Results go to build/bench/<board>.json, with the commit, KiCad commit, date and CPU added; a
# summary is printed.
# Then the same edits over gRPC (M3 exit check 3): API_RUNS times (default 5), each with its own
# `perfboard-engine serve` and `perfboard-api-bench` process: EDITS edit + undo round trips, 1,000
# GetSessionInfo round trips and one full RunDrc. The report's api_steps hold the MEDIAN of the runs' p50 /
# p95 / p99 (as for the edits above); API_RUNS=0 skips them. SOAK=P (default 0: off) also runs P edit + undo
# pairs over gRPC and reads the server's memory, then the same soak in one process (perfboard-bench --soak):
# M3 exit check 4 (user decision, M3-T11) is server growth <= in-process journal growth + 2 MB; both go
# into build/bench/<board>.soak.json.
# Every report also has M5's timing rule (scripts/timing-rule.py): `machine`, `yardsticks`, and `quiet` with `disturbed`. A
# disturbed run can't pass an exit check.
# Then the board model (M4 exit checks 6 and 7): MODEL_RUNS times (default 5; 0 skips), each its own
# `perfboard-bench --model` process: build time, size, one-part and whole-candidate scores per second. The
# report's "model" block holds the median of each, every run's numbers, and whether every run gave the same
# scores (its digest; exit check 8).
# SCOPED_EDITS=N (default 0: off; M5-T9, exit check 6): each gRPC run also makes N one-op edits with the scoped
# DRC (a move, a turn or a flip, by turns, each undone with the scoped DRC too, after one full RunDrc and a warm-up
# pass) and 5 warm full RunDrc calls: api_steps grpc_apply_1op_scoped_drc, server_apply_1op_scoped_drc,
# server_scoped_check_1op and grpc_run_drc, and the summary prints the ratio of the full DRC to the edit.
# These are WARM numbers (one process, repeated runs): don't compare them with smoke.sh's
# first-run numbers. Only compare reports from the same machine, taken close together, and don't
# bench while something else runs: KiCad's DRC threads run at low priority and slow down first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
RUNS="${RUNS:-20}"
WARMUP="${WARMUP:-2}"
EDITS="${EDITS:-1000}"
EDIT_RUNS="${EDIT_RUNS:-5}"
API_RUNS="${API_RUNS:-5}"
SOAK="${SOAK:-0}"
MODEL_RUNS="${MODEL_RUNS:-5}"
SCOPED_EDITS="${SCOPED_EDITS:-0}"
DRC_CALLS=1
[ "$SCOPED_EDITS" -eq 0 ] || DRC_CALLS=5
if [ ! -f "$BUILD/build.ninja" ]; then
  echo "no build in $BUILD yet: run scripts/build.sh first" >&2
  exit 1
fi
if [ "$#" -gt 0 ]; then
  BOARDS=("$@")
else
  LIST="$("$ROOT/scripts/corpus-boards.sh" core)"   # fails here if the list is broken
  mapfile -t BOARDS <<< "$LIST"
fi
# Reports are named after the board file, so two boards with the same file name would clash.
dupes="$(for b in "${BOARDS[@]}"; do basename "$b" .kicad_pcb; done | sort | uniq -d)"
if [ -n "$dupes" ]; then
  echo "two boards share a file name ($dupes): bench them in separate runs" >&2
  exit 2
fi

cmake --build "$BUILD" --target perfboard-bench perfboard-api-bench perfboard-engine -j "${JOBS:-$(nproc)}"

# Starts `perfboard-engine serve` for the board's folder on a socket in a fresh temporary folder (no
# journal limit: a soak adds two entries per pair). Sets SERVER (its pid) and SOCKET.
SERVER=""
SOCKET_DIR=""
start_server() {
  SOCKET_DIR="$(mktemp -d)"
  SOCKET="$SOCKET_DIR/engine.sock"
  "$BUILD/bin/perfboard-engine" serve --board-root "$(dirname "$1")" --listen "unix:$SOCKET" \
    --max-journal-entries 0 > "$SOCKET_DIR/serve.log" 2>&1 &
  SERVER=$!
  for _ in $(seq 1 300); do
    [[ -S "$SOCKET" ]] && return 0
    kill -0 "$SERVER" 2>/dev/null || break   # it died: report it now
    sleep 0.1
  done
  cat "$SOCKET_DIR/serve.log" >&2
  stop_server
  return 1
}
stop_server() {
  if [[ -n "${SERVER:-}" ]]; then
    kill -TERM "$SERVER" 2>/dev/null || true
    wait "$SERVER" 2>/dev/null || true
  fi
  [[ -z "${SOCKET_DIR:-}" ]] || rm -rf "$SOCKET_DIR"
  SERVER=""      # never signal a process ID twice: Linux may have given it to another process
  SOCKET_DIR=""
}
TIMING_DIR=""
trap 'stop_server; [[ -z "$TIMING_DIR" ]] || rm -rf "$TIMING_DIR"' EXIT

# Where these numbers came from. "-dirty" means uncommitted or untracked changes outside
# third_party; "-moved" means the KiCad submodule isn't at the commit HEAD records.
COMMIT="$(git -C "$ROOT" rev-parse --short HEAD)"
[ -z "$(git -C "$ROOT" status --porcelain -- . ':!third_party')" ] || COMMIT="$COMMIT-dirty"
KICAD_COMMIT="$(git -C "$ROOT/third_party/kicad" rev-parse --short HEAD)"
[ "$(git -C "$ROOT/third_party/kicad" rev-parse HEAD)" = "$(git -C "$ROOT" rev-parse HEAD:third_party/kicad)" ] \
  || KICAD_COMMIT="$KICAD_COMMIT-moved"
DATE_UTC="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
CPU="$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ *//')"

mkdir -p "$ROOT/build/bench"
# M5's timing rule (scripts/timing-rule.py): was the machine quiet? Every report says so.
TIMING_DIR="$(mktemp -d)"
TIMING_STATE="$TIMING_DIR/timing.json"
python3 -I "$ROOT/scripts/timing-rule.py" start "$BUILD/bin/perfboard-bench" "$TIMING_STATE"
failed=0
for b in "${BOARDS[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  out="$ROOT/build/bench/$name.json"
  rm -f "$out"   # never leave an older report that looks like this run's
  rc=0
  "$BUILD/bin/perfboard-bench" "$b" --runs "$RUNS" --warmup "$WARMUP" --edits 0 > "$out.tmp" || rc=$?
  edit_reports=()
  if [ "$EDITS" -gt 0 ]; then
    for i in $(seq 1 "$EDIT_RUNS"); do
      [ "$rc" -eq 0 ] || [ "$rc" -eq 3 ] || break
      "$BUILD/bin/perfboard-bench" "$b" --runs 1 --warmup 0 --edits "$EDITS" > "$out.edits$i.tmp" || rc=$?
      edit_reports+=("$out.edits$i.tmp")
    done
  fi
  if [ "$rc" -ne 0 ] && [ "$rc" -ne 3 ]; then
    echo "$name: perfboard-bench failed (exit $rc)" >&2
    rm -f "$out.tmp" "$out".edits*.tmp; failed=1; continue
  fi
  [ "$rc" -eq 0 ] || failed=1
  api_reports=()
  board="$(realpath "$b")"
  for i in $(seq 1 "$API_RUNS"); do
    start_server "$board" || { echo "$name: serve did not start" >&2; failed=1; break; }
    api_rc=0
    "$BUILD/bin/perfboard-api-bench" "unix:$SOCKET" "$board" --edits "$EDITS" --small 1000 --drc "$DRC_CALLS" \
      --scoped-edits "$SCOPED_EDITS" > "$out.api$i.tmp" || api_rc=$?
    stop_server
    if [ "$api_rc" -eq 0 ] || [ "$api_rc" -eq 3 ]; then   # 3 still prints a report (a check failed)
      api_reports+=("$out.api$i.tmp")
    fi
    [ "$api_rc" -eq 0 ] || { echo "$name: perfboard-api-bench run $i exited $api_rc" >&2; failed=1; }
  done
  if [ "$SOAK" -gt 0 ]; then
    soak="$ROOT/build/bench/$name.soak.json"
    rm -f "$soak"   # never leave an older soak report that looks like this run's
    if start_server "$board"; then
      "$BUILD/bin/perfboard-api-bench" "unix:$SOCKET" "$board" --soak "$SOAK" --server-pid "$SERVER" \
        > "$soak.grpc.tmp" || { echo "$name: a soak pair over gRPC went wrong" >&2; failed=1; }
      stop_server
      # The same soak in one process: its "session" growth is the journal's real memory.
      "$BUILD/bin/perfboard-bench" "$b" --soak "$SOAK" > "$soak.inproc.tmp" \
        || { echo "$name: the in-process soak failed" >&2; failed=1; }
      python3 -I - "$soak.grpc.tmp" "$soak.inproc.tmp" "$soak" <<'PY' || failed=1
import json, sys
grpc = json.load(open(sys.argv[1]))
inproc = json.load(open(sys.argv[2]))
s = grpc["soak"]
# M3 exit check 4 (user decision, M3-T11): the server grows by at most the in-process journal's growth + 2 MB.
journal = inproc["session"]["heap_growth_bytes"]
limit = journal + (2 << 20)
s.update(in_process_session_growth_bytes=journal, in_process_editor_growth_bytes=inproc["editor"]["heap_growth_bytes"],
         limit_bytes=limit, within_limit=s["server_rss_growth_bytes"] <= limit)
grpc["in_process"] = inproc
json.dump(grpc, open(sys.argv[3], "w"), indent=2)
print(f'{"":28} soak {s["pairs"]} pairs: server +{s["server_rss_growth_bytes"] / 2**20:.1f} MB over gRPC, '
      f'in process +{journal / 2**20:.1f} MB (journal estimate +{s["journal_estimate_growth_bytes"] / 2**20:.1f} MB), '
      f'within limit: {s["within_limit"]}')
sys.exit(0 if s["within_limit"] and s["problems"] == 0 else 1)
PY
      rm -f "$soak.grpc.tmp" "$soak.inproc.tmp"
    else
      echo "$name: serve did not start for the soak" >&2; failed=1
    fi
  fi
  python3 -I - "$out.tmp" "$out" "$COMMIT" "$KICAD_COMMIT" "$DATE_UTC" "$CPU" "${#edit_reports[@]}" "${edit_reports[@]}" "${api_reports[@]}" <<'PY' || failed=1
import json, statistics, sys
d = json.load(open(sys.argv[1]))
d.update(commit=sys.argv[3], kicad_commit=sys.argv[4], date_utc=sys.argv[5], cpu=sys.argv[6])
count = int(sys.argv[7])
edit_runs = [json.load(open(path)) for path in sys.argv[8:8 + count]]
api_runs = [json.load(open(path)) for path in sys.argv[8 + count:]]
problem = ""
if edit_runs:
    # The edit steps are the median, over the runs (separate processes), of each run's p50 / p95 / p99.
    for step in ("edit_apply_1op", "edit_undo_1op", "model_sync_1op"):
        runs = [r["steps"][step] for r in edit_runs]
        d["steps"][step] = {"edits_per_run": runs[0]["runs"], "edit_runs": len(runs),
                            **{f"{k}_ms": statistics.median(r[f"{k}_ms"] for r in runs)
                               for k in ("median", "p95", "p99", "max")},
                            "per_run": runs}  # each run's full summary, every sample included
    digests = {r["edits"]["results_digest"] for r in edit_runs}
    exact = all(r["edits"]["problems"] == 0 and r["edits"]["fingerprint_restored"] for r in edit_runs)
    d["edits"] = {**edit_runs[0]["edits"], "problems": sum(r["edits"]["problems"] for r in edit_runs),
                  "results_identical": len(digests) == 1, "all_exact": exact}
    if len(digests) != 1:
        problem = "   EDIT RUNS FOUND DIFFERENT RESULTS"
    elif not exact:
        problem = "   AN EDIT OR UNDO WAS NOT EXACT"
if api_runs:
    # Over gRPC (M3 exit check 3): the median, over the runs, of each run's p50 / p95 / p99.
    d["api_steps"] = {}
    for step in api_runs[0]["steps"]:
        runs = [r["steps"][step] for r in api_runs]
        d["api_steps"][step] = {"samples_per_run": runs[0]["runs"], "api_runs": len(runs),
                                **{f"{k}_ms": statistics.median(r[f"{k}_ms"] for r in runs)
                                   for k in ("median", "p95", "p99", "max")},
                                "per_run": runs}
    if "edits" in api_runs[0]:
        api_digests = {r["edits"]["results_digest"] for r in api_runs}
        d["api_edits"] = {**api_runs[0]["edits"], "problems": sum(r["edits"]["problems"] for r in api_runs),
                          "results_identical": len(api_digests) == 1}
        if len(api_digests) != 1 or d["api_edits"]["problems"] != 0:
            problem += "   API EDIT RUNS DIFFER OR WENT WRONG"
    if "scoped_edits" in api_runs[0]:
        d["api_scoped_edits"] = {**api_runs[0]["scoped_edits"],
                                 "problems": sum(r["scoped_edits"]["problems"] for r in api_runs)}
        if d["api_scoped_edits"]["problems"] != 0:
            problem += "   A SCOPED EDIT WENT WRONG"
json.dump(d, open(sys.argv[2], "w"), indent=2)
s = d["steps"]
note = "" if d["results_identical"] else "   RESULTS DIFFER BETWEEN RUNS: not comparable"
print(f'{d["board"].rsplit("/", 1)[-1]:28} runs {d["runs"]:3}  median / p95 ms:  '
      + "   ".join(f'{k} {s[k]["median_ms"]:.1f} / {s[k]["p95_ms"]:.1f}' for k in ("board_load", "ratsnest", "drc_full"))
      + note)
if edit_runs:
    e = d["edits"]
    print(f'{"":28} edits {len(edit_runs)}x{s["edit_apply_1op"]["edits_per_run"]}  median of runs, p50 / p95 / p99 ms:  '
          + "   ".join(f'{k} {s[k]["median_ms"]:.2f} / {s[k]["p95_ms"]:.2f} / {s[k]["p99_ms"]:.2f}'
                       for k in ("edit_apply_1op", "edit_undo_1op"))
          + f'   model_sync_1op p50 / p99 {s["model_sync_1op"]["median_ms"]:.4f} / {s["model_sync_1op"]["p99_ms"]:.4f}'
          + f'   digest {e["results_digest"]}' + problem)
if api_runs:
    a = d["api_steps"]
    print(f'{"":28} grpc {len(api_runs)} runs, median of runs, p50 / p99 ms:  '
          + "   ".join(f'{k} {a[k]["median_ms"]:.2f} / {a[k]["p99_ms"]:.2f}'
                       for k in ("grpc_apply_1op", "grpc_undo_1op", "small_call", "grpc_run_drc") if k in a)
          + (f'   digest {d["api_edits"]["results_digest"]}' if "api_edits" in d else ""))
    if "grpc_apply_1op_scoped_drc" in a:
        edit, check, drc = a["grpc_apply_1op_scoped_drc"], a["server_scoped_check_1op"], a["grpc_run_drc"]
        print(f'{"":28} scoped {len(api_runs)} runs, median of runs, p50 / p99 ms:  '
              f'grpc_apply_1op_scoped_drc {edit["median_ms"]:.2f} / {edit["p99_ms"]:.2f}   '
              f'server_scoped_check_1op {check["median_ms"]:.2f} / {check["p99_ms"]:.2f}   '
              f'warm full DRC {drc["median_ms"]:.1f}: {drc["median_ms"] / edit["median_ms"]:.1f} times the edit at p50, '
              f'{drc["median_ms"] / edit["p99_ms"]:.1f} times its p99')
        if "grpc_apply_1op_after_scoped" in a and "grpc_apply_1op" in a:
            print(f'{"":28} plain edits before / after the scoped ones (B456), p50 / p99 ms: '
                  f'{a["grpc_apply_1op"]["median_ms"]:.2f} / {a["grpc_apply_1op"]["p99_ms"]:.2f} and '
                  f'{a["grpc_apply_1op_after_scoped"]["median_ms"]:.2f} / {a["grpc_apply_1op_after_scoped"]["p99_ms"]:.2f}')
        left = api_runs[0]["scoped_edits"]["types_not_checked"]
        by_reason = {}
        for kind, reason in sorted(left.items()):
            by_reason.setdefault(reason.removeprefix("NOT_CHECKED_REASON_").lower(), []).append(kind)
        print(f'{"":28} what the fast check leaves out ({len(left)} types'
              + (", and findings with copper pours" if api_runs[0]["scoped_edits"]["pour_findings_not_checked"] else "")
              + "): " + "; ".join(f"{reason}: {', '.join(kinds)}" for reason, kinds in by_reason.items()))
sys.exit(1 if problem else 0)
PY
  rm -f "$out.tmp" "$out".edits*.tmp "$out".api*.tmp
  model_reports=()
  for i in $(seq 1 "$MODEL_RUNS"); do
    if "$BUILD/bin/perfboard-bench" "$b" --model > "$out.model$i.tmp"; then
      model_reports+=("$out.model$i.tmp")
    else
      echo "$name: perfboard-bench --model failed" >&2; failed=1; break
    fi
  done
  if [ "${#model_reports[@]}" -gt 0 ] && [ -f "$out" ]; then
    python3 -I - "$out" "${model_reports[@]}" <<'PY' || failed=1
import json, statistics, sys
d = json.load(open(sys.argv[1]))
runs = [json.load(open(path))["model"] for path in sys.argv[2:]]
keys = ("build_ms", "one_part_scores_per_s", "accepted_moves_per_s", "whole_candidates_per_s")
digests = {r["scores_digest"] for r in runs}
d["model"] = {**{k: runs[0][k] for k in ("parts", "pads", "nets", "search_bytes", "total_bytes", "scorer_bytes",
                                          "outline_rings", "outline_edges", "as_placed", "scores_digest")},
              **{k: statistics.median(r[k] for r in runs) for k in keys},
              "model_runs": len(runs), "scores_identical": len(digests) == 1, "per_run": runs}
json.dump(d, open(sys.argv[1], "w"), indent=2)
m = d["model"]
print(f'{"":28} model {len(runs)} runs, median: build {m["build_ms"]:.1f} ms, {m["search_bytes"] / 1024:.1f} KiB '
      f'search ({m["total_bytes"] / 1024:.1f} KiB all, scorer {m["scorer_bytes"] / 1024:.1f} KiB), one-part {m["one_part_scores_per_s"] / 1e6:.2f} M/s, '
      f'accepted {m["accepted_moves_per_s"] / 1e6:.2f} M/s, whole {m["whole_candidates_per_s"] / 1e3:.1f} k/s, '
      f'outline {m["outline_rings"]} rings / {m["outline_edges"]} edges, digest {m["scores_digest"]}'
      + ("" if m["scores_identical"] else "   SCORES DIFFER BETWEEN RUNS"))
sys.exit(0 if m["scores_identical"] else 1)
PY
  fi
  rm -f "$out".model*.tmp
done
python3 -I "$ROOT/scripts/timing-rule.py" end "$TIMING_STATE"
for b in "${BOARDS[@]}"; do
  out="$ROOT/build/bench/$(basename "$b" .kicad_pcb).json"
  [ -f "$out" ] || continue
  python3 -I -c '
import json, sys
report = json.load(open(sys.argv[1]))
report.update(json.load(open(sys.argv[2])))
json.dump(report, open(sys.argv[1], "w"), indent=2)
' "$out" "$TIMING_STATE"
done
exit "$failed"
