#!/usr/bin/env bash
# Runs INSIDE the build container (packaging/make-image.sh starts it; L1-F4, B495), with the checkout mounted at
# /srv/perfboard: builds the engine and the schematic worker (perfboard-schematic, ADR-0030; in the image since
# 0.2.0), then copies both programs, the KiCad libraries they need and KiCad's schemas into the image's staging
# folder. ldd runs here, because the libraries it finds are this container's.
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
# scripts/build.sh makes the engine and the client; the worker is one more target of the same build folder.
cmake --build "$PERFBOARD_BUILD_DIR" --target perfboard-schematic -j "${JOBS:-$(nproc)}"
mkdir -p "$STAGE/programs/bin" "$STAGE/programs/lib" "$STAGE/opt/perfboard/schemas"
for program in perfboard-engine perfboard-schematic; do
  binary="$PERFBOARD_BUILD_DIR/bin/$program"
  # Each writes its commit into the journal it saves (apps/engine/BuildStamp.hpp, apps/schematic/BuildStamp.hpp):
  # it must be this one.
  grep -aqF "$EXPECT_COMMIT" "$binary" || fail "$binary doesn't carry commit $EXPECT_COMMIT: was it built from another commit?"
  if grep -aqF -- "$EXPECT_COMMIT-dirty" "$binary"; then
    fail "$binary names $EXPECT_COMMIT-dirty: the tree had changes while building"
  fi
  cp "$binary" "$STAGE/programs/bin/"
  # KiCad's libraries: the ones ldd finds inside this build, each under the name the program asks for. The two
  # programs share most of them; one build makes each file once, so a name copied twice is the same file.
  libraries="$(ldd "$binary")"
  if grep -q "not found" <<< "$libraries"; then
    fail "ldd: $binary misses a library"
  fi
  awk -v build="$PERFBOARD_BUILD_DIR/" 'index($3, build) == 1 { print $1, $3 }' <<< "$libraries" |
    while read -r name path; do cp "$path" "$STAGE/programs/lib/$name"; done
  # The system libraries it needs, for the record (the image's package list must hold them all: check-image.sh
  # runs ldd on both programs inside the image).
  awk -v build="$PERFBOARD_BUILD_DIR/" '$3 != "" && index($3, build) != 1 { print $1 }' <<< "$libraries" |
    LC_ALL=C sort > "$STAGE/$program.system-libraries.txt"
done
[[ -n "$(ls "$STAGE/programs/lib")" ]] || fail "no KiCad library found by ldd under $PERFBOARD_BUILD_DIR/"
cp "$PERFBOARD_BUILD_DIR"/schemas/*.json "$STAGE/opt/perfboard/schemas/"
echo "container-build: engine, schematic worker and $(ls "$STAGE/programs/lib" | wc -l) libraries staged"
