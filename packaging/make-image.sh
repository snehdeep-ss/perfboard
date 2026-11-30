#!/usr/bin/env bash
# Builds perfboard's container image in one go from the checked-out commit (L1-T5): builds the engine and the
# schematic worker in a build container, then puts that build's two programs and KiCad libraries, the MCP adapter
# with its locked packages and the licence files into one image. Runs on a build machine with rootless Podman: it starts a full build of the engine.
# The engine is built with the checkout mounted at /srv/perfboard (L1-F4, B495), so no file of the image holds the
# build machine's home folder or its user's name (packaging/README.md, "The build container").
# Usage: packaging/make-image.sh [--tag NAME] [--version LABEL] [--source TEXT] [--no-cache]
#   --tag      the local image name (default: localhost/perfboard:<short commit>)
#   --version  must equal the engine's own version (PERFBOARD_VERSION in CMakeLists.txt); the default is that one
#   --source   where the source of this commit is published (default: "not published yet": a commit of a private
#              checkout is not published). The release image is built from a checkout of the public repo with
#              --source set to that repo's https address. It goes into the engine's build (PERFBOARD_SOURCE_ADDRESS),
#              so `engine --version` prints it, and into the label org.opencontainers.image.source
#   --no-cache build every step again, the build container and the engine too, with no compiler cache (two builds compared: packaging/README.md)
# CONTAINER_TOOL picks podman (the default) or docker. Out: build/image/<short commit>/ with the build log, the
# image's size, build-machine.txt (this machine's home folder and user name, which check-image.sh looks for in the
# image), kicad-licences.txt (the licence files of KiCad and the libraries it bundles, as copied),
# <program>.system-libraries.txt (the system libraries each program links, as ldd found them in the build container)
# and, with podman, manifest.txt (every file in the image with its sha256, for comparing two builds).
# The network is used by two steps only: building the build container (its packages) and building the image (its
# packages). The engine's own build runs with --network none.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
TOOL="${CONTAINER_TOOL:-podman}"

fail() {
  echo "make-image: $*" >&2
  exit 1
}

tag=""
version=""
source_text="not published yet"
cache=()
fresh=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --tag) tag="$2"; shift 2 ;;
    --version) version="$2"; shift 2 ;;
    --source) source_text="$2"; shift 2 ;;
    --no-cache) cache=(--no-cache); fresh=1; shift ;;
    *) fail "unknown option $1 (see the top of $0)" ;;
  esac
done

# The engine's version is in CMakeLists.txt: the label is that one, and a --version that differs is refused (B823).
engine_version="$(sed -n 's/^set( PERFBOARD_VERSION "\([^"]*\)".*/\1/p' CMakeLists.txt)"
[[ -n "$engine_version" ]] || fail "no PERFBOARD_VERSION in CMakeLists.txt"
if [[ -z "$version" ]]; then
  version="$engine_version"
elif [[ "$version" != "$engine_version" ]]; then
  fail "--version $version differs from the engine's own version $engine_version (CMakeLists.txt): change that, not the label"
fi
if [[ "$source_text" == *[\"\\]* ]]; then
  fail "--source: no quote or backslash, please (it goes into the engine's C++ text)"
fi
# The build container and the image use one base and one day of Ubuntu's archive.
for arg in BASE UBUNTU_SNAPSHOT; do
  [[ "$(grep -m1 "^ARG $arg=" packaging/Dockerfile)" == "$(grep -m1 "^ARG $arg=" packaging/Dockerfile.build)" ]] ||
    fail "packaging/Dockerfile and Dockerfile.build name different $arg: make them equal"
done

# One commit: nothing changed in tracked files, KiCad at its pin, and KiCad's working tree changed by our patches
# only: each one applied whole (the check scripts/bootstrap.sh makes), and no file changed that no patch touches.
if [[ -n "$(git status --porcelain --untracked-files=no --ignore-submodules=dirty)" ]]; then
  fail "tracked files have changes: the image is made from a commit only (git status)"
fi
submodule="$(git submodule status third_party/kicad)"
if [[ "$submodule" == [-+U]* ]]; then
  fail "KiCad is not at its pinned commit: run scripts/bootstrap.sh"
fi
patched=""
for patch in patches/*.patch; do
  git -C third_party/kicad apply --reverse --check "$ROOT/$patch" 2> /dev/null ||
    fail "$patch is not applied whole in third_party/kicad: run scripts/bootstrap.sh"
  patched+="$(git -C third_party/kicad apply --numstat "$ROOT/$patch" | cut -f3)"$'\n'
done
# Tracked files only: KiCad's build writes generated headers into its source folder (pcb_calculator/*.h, and the
# build container does too), which git shows as new files; a patch that adds a file is checked whole above.
kicad_changes="$(git -C third_party/kicad status --porcelain --untracked-files=no | cut -c4-)"
stray="$(comm -23 <(LC_ALL=C sort -u <<< "$kicad_changes") <(LC_ALL=C sort -u <<< "$patched"))"
if [[ -n "$stray" ]]; then
  fail "third_party/kicad has changes no patch makes: $(tr '\n' ' ' <<< "$stray")"
fi
commit="$(git rev-parse HEAD)"
# 8 characters, as the engine's build stamp (cmake/WriteBuildStamp.cmake): check-image.sh compares the two.
short="$(git rev-parse --short=8 HEAD)"
kicad="$(git -C third_party/kicad rev-parse --short=8 HEAD)"
commit_time="$(git log -1 --format=%ct HEAD)"
tag="${tag:-localhost/perfboard:$short}"
out="build/image/$short"
mkdir -p "$out"

# This machine's names, for check-image.sh to look for in the image (they are never written into the repo).
printf '%s\n%s\n' "$HOME" "$(id -un)" > "$out/build-machine.txt"

# The build container: Podman keeps it, and a change to its Dockerfile or the package list makes a new one.
buildctx="build/image/buildctx"
rm -rf "$buildctx"
mkdir -p "$buildctx"
cp scripts/install-deps.sh "$buildctx/"
builder="localhost/perfboard-toolchain:$(cat packaging/Dockerfile.build scripts/install-deps.sh | sha256sum | cut -c1-12)"
echo "make-image: commit $short, KiCad $kicad; the build container $builder (network: its packages)"
"$TOOL" build "${cache[@]}" -f packaging/Dockerfile.build -t "$builder" "$buildctx" 2>&1 | tee "$out/build-container.log"

ctx="build/image/ctx"
rm -rf "$ctx"
mkdir -p "$ctx/programs/bin" "$ctx/programs/lib" "$ctx/opt/perfboard/bin" "$ctx/opt/perfboard/schemas" \
  "$ctx/opt/perfboard/adapters/mcp/src" "$ctx/opt/perfboard/adapters/mcp/build" \
  "$ctx/opt/perfboard/licenses/kicad" "$ctx/opt/perfboard/licenses/patches"

# The engine, built with the checkout at /srv/perfboard and no network. The build folder and the compiler cache are
# inside the checkout's build/ (ignored by git), so a second build is incremental; --no-cache removes both first.
if ((fresh)); then
  rm -rf build/image-release build/image-ccache
fi
mkdir -p build/image-release build/image-ccache
run_words=()
if [[ "$TOOL" != podman ]]; then
  run_words+=(--user "$(id -u):$(id -g)") # rootless Podman maps root to this user already; Docker needs it said
fi
if ((fresh)); then
  run_words+=(-e CCACHE_DISABLE=1) # a build from nothing: every file compiled again
fi
echo "make-image: building the engine in the container, the checkout at /srv/perfboard (network: none)"
"$TOOL" run --rm --network none "${run_words[@]}" -v "$ROOT":/srv/perfboard \
  -e PERFBOARD_BUILD_DIR=/srv/perfboard/build/image-release -e PERFBOARD_SOURCE_ADDRESS="$source_text" -e PERFBOARD_BUILD_TESTS=OFF \
  -e SOURCE_DATE_EPOCH="$commit_time" -e EXPECT_COMMIT="$short" -e STAGE=/srv/perfboard/$ctx \
  -e CCACHE_DIR=/srv/perfboard/build/image-ccache \
  -e HOME=/tmp -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0='*' \
  "$builder" packaging/container-build.sh 2>&1 | tee "$out/engine-build.log"
# The build container's record of each program's system libraries goes to the build's own folder, not the image.
mv "$ctx"/perfboard-engine.system-libraries.txt "$ctx"/perfboard-schematic.system-libraries.txt "$out/"
worker_only="$(LC_ALL=C comm -13 "$out/perfboard-engine.system-libraries.txt" "$out/perfboard-schematic.system-libraries.txt" | tr '\n' ' ')"
echo "make-image: system libraries the worker links and the engine does not: ${worker_only:-none}"
echo "make-image: building the adapter's code"
scripts/mcp-setup.sh
# The adapter in the repo's own layout under /opt/perfboard, so it finds the engine where it looks for it: its
# tracked files only (git archive), and the code made from proto/ by mcp-setup.sh just now.
git archive HEAD adapters/mcp/src/perfboard_mcp | tar -x -C "$ctx/opt/perfboard"
cp -r adapters/mcp/build/gen "$ctx/opt/perfboard/adapters/mcp/build/"
find "$ctx/opt/perfboard/adapters" -name __pycache__ -prune -exec rm -rf {} +
(cd adapters/mcp && uv export --frozen --no-dev --no-emit-project --format requirements-txt --quiet) \
  > "$ctx/requirements.txt"
cp packaging/perfboard-entry.sh "$ctx/opt/perfboard/bin/perfboard"
# The small demo board `perfboard doctor` opens and routes (L1-T6): KiCad's ecc83 demo (and its project file) as
# committed in KiCad's pin, in the repo's own layout, so the adapter's default demo path is the same as in the
# build tree.
mkdir -p "$ctx/opt/perfboard/third_party/kicad"
git -C third_party/kicad archive HEAD demos/ecc83/ecc83-pp.kicad_pcb demos/ecc83/ecc83-pp.kicad_pro |
  tar -x -C "$ctx/opt/perfboard/third_party/kicad"
# The 10-minute demo's board, which `perfboard demo` copies into the user's folder (B686): KiCad's multichannel
# demo, the same way (from the pin's commit, never from the working tree), the same layout. Only what a route, a
# DRC and a save read: the routed board, its project, its footprint library table and its footprint library. Not
# the schematics, their symbol library or the unrouted board: nothing reads them (adapters/mcp/.../demo.py).
git -C third_party/kicad archive HEAD demos/multichannel/multichannel_mixer.kicad_pcb \
  demos/multichannel/multichannel_mixer.kicad_pro demos/multichannel/fp-lib-table \
  demos/multichannel/multichannel_mixer.pretty |
  tar -x -C "$ctx/opt/perfboard/third_party/kicad"

# The licence files where L1-T11 puts them: the repo's own (LICENSE*, NOTICE*, THIRD-PARTY* at the root, and the
# Apache-2.0 texts of proto/ and adapters/mcp/ at their own paths), KiCad's, our patches to KiCad, each as committed
# (git archive). KiCad's are its root LICENSE* files, those of the libraries it bundles, which the engine has built
# in, and the notices of others' code inside KiCad's own folders (packaging/kicad-licences.sh; it stops when a
# library has no licence file and no line in packaging/kicad-thirdparty-licences.txt). Ubuntu's packages keep theirs in /usr/share/doc/*/copyright; the
# adapter's packages in the venv.
mapfile -t own_licences < <(git ls-files -- 'LICENSE*' 'NOTICE*' 'THIRD-PARTY*' proto/LICENSE adapters/mcp/LICENSE)
git archive HEAD "${own_licences[@]}" | tar -x -C "$ctx/opt/perfboard/licenses"
packaging/kicad-licences.sh copy third_party/kicad HEAD "$ctx/opt/perfboard/licenses/kicad"
packaging/kicad-licences.sh check third_party/kicad HEAD "$ctx/opt/perfboard/licenses/kicad" > "$out/kicad-licences.txt"
mapfile -t kicad_patches < <(git ls-files -- patches | grep -E '^patches/[^/]+\.patch$')
git archive HEAD "${kicad_patches[@]}" | tar -x -C "$ctx/opt/perfboard/licenses"
cat > "$ctx/opt/perfboard/licenses/SOURCE.md" << EOF
# The source of this image

perfboard's engine and its schematic worker (bin/perfboard-schematic, which the engine starts) are free software
under the GNU General Public License, version 3 or later (LICENSE), built on KiCad (licenses/kicad/,
GPL-3.0-or-later as a combined work; the libraries KiCad bundles, each with its licence file:
licenses/kicad/thirdparty/INDEX.md) with the patches in licenses/patches/. The API
definition and the MCP adapter are under the Apache License 2.0 (proto/LICENSE, adapters/mcp/LICENSE). Which part
has which licence, and the credits: NOTICE. What the image carries that others made: THIRD-PARTY.md.

- perfboard commit: $commit
- KiCad commit: $(git -C third_party/kicad rev-parse HEAD)
- Where the source is: $source_text
- The ecc83 and multichannel demo boards by the KiCad project, CC BY-SA 4.0, unchanged
  (licenses/kicad/LICENSE.CC-BY-SA-4.0): the ecc83 demo that \`perfboard doctor\` routes
  (/opt/perfboard/third_party/kicad/demos/ecc83/), and the multichannel demo that \`perfboard demo\` copies into
  the user's folder (/opt/perfboard/third_party/kicad/demos/multichannel/: the board, its project, its footprint
  library table and its footprint library; not the schematics).
EOF
cat > "$ctx/opt/perfboard/VERSION" << EOF
version: $version
engine_commit: $short
engine_commit_full: $commit
kicad_commit: $kicad
source: $source_text
EOF
# Same modes on every build, whatever the umask was.
chmod -R u=rwX,go=rX "$ctx"
chmod 755 "$ctx/programs/bin/perfboard-engine" "$ctx/programs/bin/perfboard-schematic" "$ctx/opt/perfboard/bin/perfboard"

echo "make-image: building $tag with $TOOL"
stamp=()
if [[ "$TOOL" == podman ]]; then
  stamp=(--timestamp "$commit_time") # the files' times and the image's date: the commit's, not the clock's
fi
"$TOOL" build "${cache[@]}" "${stamp[@]}" -f packaging/Dockerfile -t "$tag" \
  --build-arg PERFBOARD_VERSION="$version" --build-arg PERFBOARD_COMMIT="$commit" \
  --build-arg PERFBOARD_SOURCE="$source_text" "$ctx" 2>&1 | tee "$out/build.log"

# The engine's own words (B823): its version is the label's, and it names this commit, KiCad's pin and the source address.
said="$("$TOOL" run --rm --network none --entrypoint /opt/perfboard/bin/perfboard-engine "$tag" --version)" ||
  fail "the image's engine did not answer --version"
for line in "perfboard-engine $version" "engine commit: $short" "source: $source_text"; do
  grep -qxF -- "$line" <<< "$said" || fail "the image's engine --version has no line '$line': $said"
done
grep -qF -- "commit $kicad" <<< "$said" || fail "the image's engine --version names no KiCad commit $kicad: $said"

size="$("$TOOL" image inspect --format '{{.Size}}' "$tag")"
echo "$tag $size bytes" | tee "$out/size.txt"
if [[ "$TOOL" == podman ]]; then
  # Every file in the image: kind, mode, owner, size, sha256 (files) or target (links), sorted by path.
  podman unshare sh -c '
    set -e
    root=$(podman image mount "$1")
    cd "$root"
    find . -xdev -printf "%y %m %U:%G %s %p -> %l\n" | LC_ALL=C sort -k5 > "$2.list"
    find . -xdev -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > "$2.sha"
    podman image umount "$1" > /dev/null
  ' sh "$tag" "$ROOT/$out/manifest"
  cat "$out/manifest.list" "$out/manifest.sha" > "$out/manifest.txt"
  rm "$out/manifest.list" "$out/manifest.sha"
  echo "make-image: $out/manifest.txt ($(grep -c . "$out/manifest.txt") lines)"
fi
echo "make-image: done: $tag"
