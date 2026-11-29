#!/usr/bin/env bash
# Runs INSIDE the build container (packaging/make-image.sh starts it; L1-F4, B495), with the checkout mounted at
# /srv/perfboard: builds the engine, then copies the engine, the KiCad libraries it needs and KiCad's schemas into
# the image's staging folder. ldd runs here, because the libraries it finds are this container's.
# Environment (all set by make-image.sh): PERFBOARD_BUILD_DIR, PERFBOARD_SOURCE_ADDRESS (read by scripts/build.sh),
# SOURCE_DATE_EPOCH (the commit's time: KiCad puts __DATE__ and __TIME__ into libkicommon, and the compiler gives
# them this time instead of the clock's), EXPECT_COMMIT (8 characters), STAGE (the staging folder).
set -euo pipefail
cd /srv/perfboard
: "${PERFBOARD_BUILD_DIR:?}" "${EXPECT_COMMIT:?}" "${STAGE:?}" "${SOURCE_DATE_EPOCH:?}"
fail() {
  echo "container-build: $*" >&2
  exit 1
}
scripts/build.sh
engine="$PERFBOARD_BUILD_DIR/bin/perfboard-engine"
# The engine writes its commit into the journal it saves (apps/engine/BuildStamp.hpp): it must be this one.
grep -aqF "$EXPECT_COMMIT" "$engine" || fail "$engine doesn't carry commit $EXPECT_COMMIT: was it built from another commit?"
if grep -aqF -- "$EXPECT_COMMIT-dirty" "$engine"; then
  fail "$engine names $EXPECT_COMMIT-dirty: the tree had changes while building"
fi
mkdir -p "$STAGE/programs/bin" "$STAGE/programs/lib" "$STAGE/opt/perfboard/schemas"
cp "$engine" "$STAGE/programs/bin/"
# KiCad's libraries: the ones ldd finds inside this build, each under the name the engine asks for.
libraries="$(ldd "$engine")"
if grep -q "not found" <<< "$libraries"; then
  fail "ldd: $engine misses a library"
fi
awk -v build="$PERFBOARD_BUILD_DIR/" 'index($3, build) == 1 { print $1, $3 }' <<< "$libraries" |
  while read -r name path; do cp "$path" "$STAGE/programs/lib/$name"; done
[[ -n "$(ls "$STAGE/programs/lib")" ]] || fail "no KiCad library found by ldd under $PERFBOARD_BUILD_DIR/"
cp "$PERFBOARD_BUILD_DIR"/schemas/*.json "$STAGE/opt/perfboard/schemas/"
echo "container-build: engine and $(ls "$STAGE/programs/lib" | wc -l) libraries staged"
