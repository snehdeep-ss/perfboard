#!/usr/bin/env bash
# The too-thin check's known answers (M5-T17, M5 exit check 23): `perfboard-engine hello --no-drc --currents` on
# the planted board tests/boards/too-thin (every case in its README, each net 2 A and a 20 °C rise, 35 um copper),
# whose `too_thin` block (src/perfboard/analysis/TooThin.hpp) must give exactly the planted answers:
#   1. the board loads with its own stackup and its copper equal to KiCad's (copper_mismatches 0);
#   2. exactly 2 too thin, 1 covered by its own copper, 1 wide enough, 1 not checked;
#   3. PWR on F.Cu: too thin, its needed width 0.506634 mm, equal to the nm to Brooks and Adam's outer fit worked
#      here (the calculator's formula, rounded up to the next nm), its one thin track the 0.25 mm one (the 1 mm
#      track not listed), its rise at 0.25 mm 45.06 °C;
#   4. the controls: EDGE_LO (0.506 mm) too thin, EDGE_HI (0.507 mm, B.Cu) wide enough;
#   5. INNER (In1.Cu at 35 um) not checked, the calculator's UNSUPPORTED_CASE (B225);
#   6. named, not skipped: NOCUR and SW with no current, IO1 given with no tracks, NOSUCH not on the board;
#   7. every number has its source: each check's current, rise and copper thickness, and each needed width's
#      method (kind, title and locator each set);
#   8. the switch node: U1's SW routed 7.000 mm (2 tracks, 1 via), its straight line 8.000 mm;
#   9. with no currents file every net with tracks reads not checked (7 nets), nothing judged;
#  10. the same `too_thin` block (times apart) from a second process;
#  11. NECK's 0.2 mm track, wholly inside J1's pad of its own net: covered by its own copper, not judged, no rise.
# Usage: scripts/too-thin.sh [--engine PATH] [--label NAME] [--currents FILE]
# --currents: another currents file instead of the board's currents.json, to see the checks fail (M5-T17's
# review: EDGE_HI at 2001 mA needs 507 075 nm, so checks 2 and 4 must fail).
# Output: build/too-thin/<label>/ (the hello outputs, report.txt). Exit 1 if a check fails, 2 on bad usage. Needs
# scripts/build.sh first (so it runs on the build machine; about 3 s).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
engine="$ROOT/build/Release/bin/perfboard-engine"
label="latest"
currents=""
while (($#)); do
  case "$1" in
    --engine)
      [[ $# -ge 2 ]] || { echo "too-thin: --engine needs a value" >&2; exit 2; }
      engine="$(realpath -m -- "$2")"; shift 2 ;;
    --label)
      [[ $# -ge 2 ]] || { echo "too-thin: --label needs a value" >&2; exit 2; }
      label="$2"; shift 2 ;;
    --currents)
      [[ $# -ge 2 ]] || { echo "too-thin: --currents needs a value" >&2; exit 2; }
      currents="$(realpath -m -- "$2")"; shift 2 ;;
    *) echo "too-thin: unknown argument $1" >&2; exit 2 ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "too-thin: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -x "$engine" ]] || { echo "too-thin: no engine at $engine (scripts/build.sh)" >&2; exit 1; }
OUT="$ROOT/build/too-thin/$label"
rm -rf "$OUT"
mkdir -p "$OUT"
DIR="$ROOT/tests/boards/too-thin"
[[ -n "$currents" ]] || currents="$DIR/currents.json"
[[ -f "$currents" ]] || { echo "too-thin: no currents file $currents" >&2; exit 2; }
for run in 1 2; do
  "$engine" hello "$DIR/too-thin.kicad_pcb" --no-drc --currents "$currents" > "$OUT/hello-$run.json" \
    2> "$OUT/hello-$run.err" || { echo "too-thin: hello failed (see $OUT/hello-$run.err)" >&2; exit 1; }
done
"$engine" hello "$DIR/too-thin.kicad_pcb" --no-drc > "$OUT/hello-none.json" 2> "$OUT/hello-none.err" \
  || { echo "too-thin: hello with no currents failed (see $OUT/hello-none.err)" >&2; exit 1; }
python3 -I - "$OUT/hello-1.json" "$OUT/hello-2.json" "$OUT/hello-none.json" <<'PY' | tee "$OUT/report.txt"
import json
import math
import sys

first, second, none = (json.load(open(path)) for path in sys.argv[1:4])
tt, copper = first["too_thin"], first["copper"]
checks = tt["checks"]
failed = []


def check(name, passed, detail):
    print(f"{'pass' if passed else 'FAIL'}: {name}: {detail}")
    if not passed:
        failed.append(name)


def find(net, layer):
    found = [c for c in checks if c["net"] == net and c["layer"] == layer]
    return found[0] if len(found) == 1 else None


def sourced(source):
    return all(source.get(key) for key in ("kind", "title", "locator"))


# Brooks and Adam's outer fit (2015, Eq. 3-2, p. 11), solved for the width, as calc::CalculateTrackWidth does:
# W = (215.3 x I^2 x Th^-1.0 / dT)^(1/1.15), I in A, W and Th in mil, rounded up to the next nm.
thickness_mil = 35_000 / 25_400
width_mil = (215.3 * 2.0**2 * thickness_mil**-1.0 / 20.0) ** (1 / 1.15)
by_hand_nm = math.ceil(width_mil * 25_400)

check("1 the board loads with its own stackup, its copper KiCad's",
      copper["copper_mismatches"] == 0 and not copper["stackup_assumed"] and not tt["stackup_assumed"],
      f"copper_mismatches {copper['copper_mismatches']}, stackup assumed {copper['stackup_assumed']}")
check("2 exactly 2 too thin, 1 covered by its own copper, 1 wide enough, 1 not checked",
      (tt["too_thin_count"], tt["covered_count"], tt["wide_enough_count"], tt["not_checked_count"], len(checks))
      == (2, 1, 1, 1, 5),
      f"too thin {tt['too_thin_count']}, covered {tt['covered_count']}, wide enough {tt['wide_enough_count']}, "
      f"not checked {tt['not_checked_count']}, checks {len(checks)}")
pwr = find("PWR", "F.Cu")
thin = pwr["thin_tracks"] if pwr else []
check("3 PWR: too thin, needs 0.506634 mm (= the fit by hand to the nm), only its 0.25 mm track listed, 45.06 C",
      pwr is not None and pwr["verdict"] == "too thin" and pwr["needed_width_nm"] == 506_634 == by_hand_nm
      and checks[0] is pwr and pwr["narrowest"]["width_mm"] == 0.25 and pwr["thin_tracks_count"] == 1
      and len(thin) == 1 and thin[0]["width_mm"] == 0.25 and thin[0]["from_mm"] == [15, 15]
      and thin[0]["to_mm"] == [25, 15] and abs(pwr["rise_at_narrowest_c"] - 45.0607) <= 0.001,
      f"by hand {by_hand_nm} nm; " + (pwr["why"] if pwr else "none"))
low, high = find("EDGE_LO", "F.Cu"), find("EDGE_HI", "B.Cu")
check("4 the controls: 0.506 mm too thin, 0.507 mm wide enough",
      low is not None and low["verdict"] == "too thin" and high is not None and high["verdict"] == "wide enough"
      and high["outer"],
      f"EDGE_LO {low['verdict'] if low else None}, EDGE_HI {high['verdict'] if high else None}")
inner = find("INNER", "In1.Cu")
check("5 INNER on In1.Cu at 35 um: not checked (UNSUPPORTED_CASE, B225)",
      inner is not None and inner["verdict"] == "not checked" and "UNSUPPORTED_CASE" in inner["why"]
      and inner["needed_width_nm"] is None,
      inner["why"] if inner else "none")
check("6 named: NOCUR and SW with no current, IO1 with no tracks, NOSUCH not on the board",
      tt["nets_with_no_current"] == ["NOCUR", "SW"] and tt["nets_with_no_current_count"] == 2
      and tt["given_with_no_tracks"] == ["IO1"] and tt["given_not_on_board"] == ["NOSUCH"]
      and tt["given_twice"] == [] and tt["tracks_with_no_net"] == 0,
      f"no current {tt['nets_with_no_current']}, no tracks {tt['given_with_no_tracks']}, "
      f"not on the board {tt['given_not_on_board']}")
unsourced = [c["net"] for c in checks
             if not (sourced(c["current_ma"]["source"]) and sourced(c["temperature_rise_c"]["source"])
                     and sourced(c["copper_um"]["source"])
                     and (c["verdict"] == "not checked" or sourced(c["needed_width_source"])))]
check("7 every number has its source", not unsourced and tt["method"] and all(sourced(s) for s in tt["method"])
      and pwr is not None and pwr["needed_width_source"]["locator"] == "§3, Eq. 3-2, p. 11",
      f"unsourced: {unsourced}; method {[s['locator'] for s in tt['method']]}")
nodes = tt["switch_nodes"]
check("8 the switch node: U1's SW routed 7.000 mm, 2 tracks, 1 via; straight 8.000 mm",
      len(nodes) == 1 and nodes[0]["ic"] == "U1" and nodes[0]["net"] == "SW"
      and abs(nodes[0]["routed_mm"] - 7.0) <= 1e-6 and abs(nodes[0]["straight_mm"] - 8.0) <= 1e-6
      and nodes[0]["tracks"] == 2 and nodes[0]["vias"] == 1 and nodes[0]["narrowest_mm"] == 0.5,
      json.dumps(nodes))
nt = none["too_thin"]
check("9 no currents file: every net with tracks reads not checked",
      nt["checks"] == [] and nt["nets_given"] == 0 and nt["nets_with_no_current_count"] == 7
      and nt["currents_file"] is None,
      f"checks {len(nt['checks'])}, nets with no current {nt['nets_with_no_current']}")
neck = find("NECK", "F.Cu")
check("11 NECK inside J1's pad of its own net: covered by its own copper, not judged, no rise",
      neck is not None and neck["verdict"] == "covered by its own copper: not judged"
      and neck["rise_at_narrowest_c"] is None and neck["thin_tracks_count"] == 1
      and abs(neck["thin_length_mm"] - 1.0) <= 1e-6 and tt["pads_used_for_cover"] and tt["fills_used_for_cover"],
      neck["why"] if neck else "none")
strip = lambda block: {k: v for k, v in block.items() if k != "ms"}
check("10 the same block from a second process", strip(tt) == strip(second["too_thin"]),
      f"check {tt['ms']:.3f} ms and {second['too_thin']['ms']:.3f} ms")
print("too-thin: all checks pass" if not failed else f"too-thin: {len(failed)} check(s) failed")
sys.exit(1 if failed else 0)
PY
