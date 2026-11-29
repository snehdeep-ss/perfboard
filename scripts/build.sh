#!/usr/bin/env bash
# Configure (once) and build the perfboard-engine and perfboard-client programs. Usage: scripts/build.sh [Release|Debug]
# Three settings, all optional (L1-F4, the release image: packaging/make-image.sh sets them):
#   PERFBOARD_BUILD_DIR       the build folder (default: build/<type> in the repo)
#   PERFBOARD_SOURCE_ADDRESS  where the source is published, printed by `perfboard-engine --version` (default: the
#                             one in CMakeLists.txt); set in the build folder's cache, also when it exists already
#   PERFBOARD_BUILD_TESTS     OFF: configure without the tests, which need a download (the image's build has no
#                             network); sets the build folder's cache like the one above
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TYPE="${1:-Release}"
BUILD="${PERFBOARD_BUILD_DIR:-$ROOT/build/$TYPE}"
JOBS="${JOBS:-$(nproc)}"
CONFIG_ARGS=()
if [ -n "${PERFBOARD_SOURCE_ADDRESS:-}" ]; then
  CONFIG_ARGS+=(-DPERFBOARD_SOURCE_ADDRESS="$PERFBOARD_SOURCE_ADDRESS")
fi
if [ -n "${PERFBOARD_BUILD_TESTS:-}" ]; then
  CONFIG_ARGS+=(-DPERFBOARD_BUILD_TESTS="$PERFBOARD_BUILD_TESTS")
fi
if [ -f "$BUILD/build.ninja" ]; then
  if [ ${#CONFIG_ARGS[@]} -gt 0 ]; then
    cmake "${CONFIG_ARGS[@]}" "$BUILD" > /dev/null
  fi
else
  cmake -S "$ROOT/third_party/kicad" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE="$TYPE" \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    -DPERFBOARD_ROOT_DIR="$ROOT" \
    -DKICAD_BUILD_QA_TESTS=OFF -DKICAD_BUILD_I18N=OFF -DKICAD_UPDATE_CHECK=OFF \
    -DKICAD_USE_SENTRY=OFF -DKICAD_SPICE_QA=OFF -DKICAD_INSTALL_DEMOS=OFF \
    -DKICAD_USE_PCH=ON "${CONFIG_ARGS[@]}"
fi
time cmake --build "$BUILD" --target perfboard-engine perfboard-client -j "$JOBS"
echo "binary: $BUILD/bin/perfboard-engine (and perfboard-client)"
