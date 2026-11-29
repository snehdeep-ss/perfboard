#!/usr/bin/env bash
# Make sure the pinned Freerouting (ADR-0016) is in build/tools/, and print the path of its launcher.
# What: v2.5.0's Linux app bundle (its launcher and its own Java 25 runtime) with a jar (the Java program file) that
#   we build (D1c-T2b): the release's source commit, our patches in patches/freerouting/, a pinned JDK (the Java
#   compiler and runtime) and the source's own Gradle (the Java build tool). With FR-1 alone the jar is the
#   release's, byte for byte; FR-2 makes its routes the same on any machine (D1c-T2c).
# Checks: the release zip and the JDK by sha256 on download; Gradle by the sha256 the source pins; every library
#   and Gradle plugin by FR-1's list (Gradle refuses a changed one before running it); on every call the jar and
#   the whole bundle (one sha256 over the sorted list of every file's sha256 and path), so a changed file is refused.
#   The jar's sha256 is the one the route journal records (RouterRun::binarySha256).
# Cost: the first time about 6 minutes and 600 MB of downloads; about 620 MB stays in build/tools (the JDK and
#   Gradle's cache, needed only to build again: they may be deleted). After that 1 s: only checked. Never needs root.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="2.5.0"
ZIP_SHA256="e8ffca14914e5307a2fa9aea723fb93d11b99bebda20d126472da5460c03196e" # freerouting-2.5.0-linux-x64.zip
SOURCE_COMMIT="b647a2f824cfbc54bc4dcaee71b03b7cd945eb76"                      # tag v2.5.0
# The JDK: the release bundle's own runtime is 25.0.4.1, and the release jar was built by it.
JDK_VERSION="25.0.4.1+1"
JDK_SHA256="dbb698396d478e7fa2b1e50f4103324b2a99b90569ee27c33f2261f9215cf41e" # its .tar.gz
JAR_SHA256="fe18562b1ab85fa12d67ac04708b8b58ee490feb697182b7a5ee4483338efe04" # lib/app/...jar, FR-1 and FR-2
BUNDLE_SHA256="0fed0dd3d50806d75cd6553e339ed0c8a2161f4d72aa8d5605643e1c86c15b19" # all 128 files, see bundle_sha
TOOLS="$ROOT/build/tools"
NAME="freerouting-$VERSION-linux-x64"
DIR="$TOOLS/$NAME"
JAR="$DIR/lib/app/freerouting-executable.jar"
LAUNCHER="$DIR/bin/freerouting"
JDK_DIR="$TOOLS/jdk-$JDK_VERSION"
bundle_sha() {
  (cd "$1" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)
}
# (bundle_sha hashes files only, so a bundle holding a symbolic link is refused: the release has none.)
ok() {
  [ -x "$LAUNCHER" ] && [ "$(sha256sum "$JAR" | cut -d' ' -f1)" = "$JAR_SHA256" ] \
    && [ -z "$(find "$DIR" -type l)" ] && [ "$(bundle_sha "$DIR")" = "$BUNDLE_SHA256" ]
}
fail() { echo "get-freerouting: $*" >&2; exit 1; }
download() { # <url> <file> <sha256>
  curl -fsSL -o "$2" "$1" || fail "download failed: $1"
  local got
  got="$(sha256sum "$2" | cut -d' ' -f1)"
  [ "$got" = "$3" ] || fail "sha256 mismatch for $(basename "$2"): got $got, want $3: refusing it"
}
# A built jar or bundle that is not the pinned one: say what it is, and what to do.
not_pinned() { # <what> <got> <want>
  fail "the $1's sha256 is $2, not the pinned $3: refusing it. If you changed patches/freerouting/, put the new" \
    "values in JAR_SHA256 and BUNDLE_SHA256 here and in SpecctraRouterTest.cpp (k_jarSha256). If not, delete" \
    "$JDK_DIR and $TOOLS/gradle-home and run again."
}
# The pinned JDK, downloaded and unpacked once.
jdk() {
  [ -x "$JDK_DIR/bin/javac" ] && return
  local url="https://github.com/adoptium/temurin25-binaries/releases/download/jdk-${JDK_VERSION/+/%2B}"
  url+="/OpenJDK25U-jdk_x64_linux_hotspot_${JDK_VERSION/+/_}.tar.gz"
  download "$url" "$work/jdk.tar.gz" "$JDK_SHA256"
  mkdir -p "$work/jdk" && tar -xzf "$work/jdk.tar.gz" -C "$work/jdk" --strip-components=1
  rm -rf "$JDK_DIR" && mv "$work/jdk" "$JDK_DIR"
}
# The jar: the release's commit with our patches (in name order: FR-2 before FR-10), built by the pinned JDK only
# (Gradle may neither download nor pick up another JDK), in an environment of its own, so nothing in the caller's
# (a JAVA_TOOL_OPTIONS, a locale, a BUILD_REVISION) changes it. Java's temp files stay in the work folder.
build_jar() {
  local src="$work/src" p
  git init -q "$src"
  git -C "$src" fetch -q --depth 1 https://github.com/freerouting/freerouting.git "$SOURCE_COMMIT" \
    || fail "can't fetch Freerouting's source"
  git -C "$src" checkout -q FETCH_HEAD
  while read -r p; do
    git -C "$src" apply "$p" || fail "can't apply $(basename "$p")"
  done < <(printf '%s\n' "$ROOT"/patches/freerouting/FR-*.patch | sort -V)
  cp "$ROOT/patches/freerouting/FR-1-gradle-verification-metadata.xml" "$src/gradle/verification-metadata.xml"
  echo "get-freerouting: building Freerouting $VERSION with patches/freerouting/ (about 2 minutes)" >&2
  mkdir -p "$work/tmp"
  (cd "$src" && env -i PATH=/usr/bin:/bin HOME="$HOME" LANG=C.UTF-8 TZ=UTC TMPDIR="$work/tmp" \
    JAVA_TOOL_OPTIONS="-XX:-UsePerfData -Djava.io.tmpdir=$work/tmp" JAVA_HOME="$JDK_DIR" \
    GRADLE_USER_HOME="$TOOLS/gradle-home" BUILD_REVISION="$SOURCE_COMMIT" ./gradlew --no-daemon -q \
    -Dorg.gradle.java.installations.auto-download=false -Dorg.gradle.java.installations.auto-detect=false \
    -Dorg.gradle.java.installations.paths="$JDK_DIR" executableJar) >"$work/build.log" 2>&1 \
    || { tail -20 "$work/build.log" >&2; fail "the Freerouting build failed (log above)"; }
}
if ! ok; then
  [ "$(uname -sm)" = "Linux x86_64" ] || fail "only Linux x86_64 is pinned"
  mkdir -p "$TOOLS"
  # One build at a time (test.sh and smoke.sh may both call this on a fresh tree); a caller that waited finds the
  # bundle made.
  exec 9>"$TOOLS/freerouting.lock"
  flock 9
  if ! ok; then
    work="$(mktemp -d "$TOOLS/freerouting.XXXXXX")"
    trap 'rm -rf "$work"' EXIT
    download "https://github.com/freerouting/freerouting/releases/download/v$VERSION/$NAME.zip" \
      "$work/bundle.zip" "$ZIP_SHA256"
    unzip -q "$work/bundle.zip" -d "$work/unpacked"
    jdk
    build_jar
    built="$work/unpacked/$NAME/lib/app/freerouting-executable.jar"
    cp "$work/src/build/libs/freerouting-current-executable.jar" "$built"
    got="$(sha256sum "$built" | cut -d' ' -f1)"
    [ "$got" = "$JAR_SHA256" ] || not_pinned jar "$got" "$JAR_SHA256"
    got="$(bundle_sha "$work/unpacked/$NAME")"
    [ "$got" = "$BUNDLE_SHA256" ] || not_pinned bundle "$got" "$BUNDLE_SHA256"
    rm -rf "$DIR"
    mv "$work/unpacked/$NAME" "$DIR"
  fi
fi
ok || fail "$DIR is missing or wrong"
echo "$LAUNCHER"
