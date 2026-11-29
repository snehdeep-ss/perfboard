#!/usr/bin/env bash
# Build and run the unit and integration tests (tests/unit, tests/integration), all except those labelled `long`,
# so the normal run stays under 2 minutes (BACKLOG B197).
# Usage: scripts/test.sh [--long] [Release|Debug] [extra ctest options, e.g. -R Units]
# (to pass ctest options, give the build type first). Needs a configured build: scripts/build.sh.
# --long: run only the tests labelled `long` (the slowest, about 15 minutes; scripts/smoke.sh runs them). The label
# comes from `LONG <filter>` where a test program is added, or from the e2e list (tests/integration/api/CMakeLists.txt).
set -euo pipefail
# A kept engine copy named for a count sheet or a route bar (scripts/loom-count.sh) must never stand in for
# the build under test.
unset PERFBOARD_ENGINE
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LONG=0
if [ "${1:-}" = "--long" ]; then
  LONG=1
  shift
fi
TYPE="${1:-Release}"
case "$TYPE" in
  Release|Debug) ;;
  *) echo "first argument must be Release or Debug, got '$TYPE'" >&2; exit 2 ;;
esac
BUILD="$ROOT/build/$TYPE"
JOBS="${JOBS:-$(nproc)}"
if [ ! -f "$BUILD/build.ninja" ]; then
  echo "no build in $BUILD yet: run scripts/build.sh $TYPE first" >&2
  exit 1
fi
cmake --build "$BUILD" --target perfboard-tests -j "$JOBS"
# The route step's tests run the pinned Freerouting (D1-T13): fetched into build/tools/ once, checked every time.
"$ROOT/scripts/get-freerouting.sh" > /dev/null
if [ "$LONG" = 1 ]; then
  ctest --test-dir "$BUILD" -R '^perfboard\.' -L '^long$' --output-on-failure --no-tests=error -j "$JOBS" "${@:2}"
  exit 0
fi
ctest --test-dir "$BUILD" -R '^perfboard\.' -LE '^long$' --output-on-failure --no-tests=error -j "$JOBS" "${@:2}"
# The MCP adapter's unit tests (D1-T16), once scripts/mcp-setup.sh has made its venv; its session test needs the
# engine and runs in scripts/smoke.sh.
if [ -x "$ROOT/adapters/mcp/.venv/bin/python" ]; then
  "$ROOT/scripts/mcp-setup.sh" --gen-only > /dev/null
  (cd "$ROOT/adapters/mcp" && .venv/bin/pytest -q -m "not engine")
fi
