#!/usr/bin/env bash
# Build and test the KiCad-free libraries alone (BACKLOG B144): core, model, solvers, analysis, calc and the
# kernel library with their unit tests, without KiCad's build (cmake/kicad-free/). Needs only the KiCad submodule's
# source (scripts/bootstrap.sh), CMake, Ninja and a C++20 compiler; the first run downloads GoogleTest.
# Usage: scripts/test-kicad-free.sh [--build-only] [extra ctest options]. Output in build/kicad-free/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/kicad-free"
JOBS="${JOBS:-$(nproc)}"
BUILD_ONLY=0
if [ "${1:-}" = "--build-only" ]; then
  BUILD_ONLY=1
  shift
fi
if [ ! -f "$BUILD/build.ninja" ]; then
  launcher=()
  if command -v ccache > /dev/null; then
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
  fi
  cmake -S "$ROOT/cmake/kicad-free" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release "${launcher[@]}"
fi
cmake --build "$BUILD" --target perfboard-tests -j "$JOBS"
if [ "$BUILD_ONLY" = 1 ]; then
  exit 0
fi
ctest --test-dir "$BUILD" -R '^perfboard\.' --output-on-failure --no-tests=error -j "$JOBS" "$@"
