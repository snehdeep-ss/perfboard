#!/usr/bin/env bash
# Looks for strings in a container image (L1-F4, B495): the build machine's home folder and user name must be in no
# file of the image. For each string it counts the hits in
#   - every file's contents (`grep -a`, binaries too),
#   - every file's path and every link's target (`find -printf '%p -> %l'`: `grep -r` follows no link, and never
#     reads names), and
#   - the image's labels, environment and history (not `inspect`'s other fields: they name this machine's store).
# It fails closed: a string shorter than 3 characters, no string at all, a grep that could not read something (exit
# 2) or a find that failed is an error (exit 2), never "0 hits".
# Usage: packaging/scan-image.sh IMAGE STRING...    Out: one line per string (its length, never the string:
# it is a person's name). Exit 0: no hit; 1: hits; 2: an error.
#   CONTAINER_TOOL   podman (the default) or docker (then the files are read from `docker export`: contents, paths
#                    and link targets are in its tar, without a file list)
set -uo pipefail
TOOL="${CONTAINER_TOOL:-podman}"
IMAGE="${1:?usage: packaging/scan-image.sh IMAGE STRING...}"
shift

error() {
  echo "scan-image: $*" >&2
  exit 2
}

needles=()
for needle in "$@"; do
  [[ -n "${needle//[[:space:]]/}" ]] || continue # a blank line is no string
  [[ ${#needle} -ge 3 ]] || error "a string of ${#needle} characters is too short to look for"
  needles+=("$needle")
done
[[ ${#needles[@]} -gt 0 ]] || error "no string to look for (a blank list passes nothing)"

work="$(mktemp -d)" || error "no temporary folder"
trap 'rm -rf "$work"' EXIT

# Podman: the files, mounted in its user namespace. Prints "contents names" for one string, or exits 2.
scan_podman() {
  podman unshare sh -c '
    root=$(podman image mount "$1") || exit 2
    cd "$root" || exit 2
    err=$(mktemp)
    grep -raoF -e "$2" . > "$3/contents" 2> "$err"
    [ $? -le 1 ] || { cat "$err" >&2; exit 2; }
    find . -xdev -printf "%p -> %l\n" > "$3/names" 2> "$err" || { cat "$err" >&2; exit 2; }
    grep -aoF -e "$2" "$3/names" > "$3/name-hits"
    [ $? -le 1 ] || exit 2
    [ ! -s "$err" ] || { cat "$err" >&2; exit 2; }
    echo "$(wc -l < "$3/contents") $(wc -l < "$3/name-hits")"
    podman image umount "$1" > /dev/null
  ' sh "$IMAGE" "$1" "$work"
}

# Docker: one tar of the whole file system; its headers hold the paths and the link targets.
scan_docker() {
  if [[ ! -s "$work/export.tar" ]]; then
    local id
    id="$("$TOOL" create "$IMAGE")" || return 2
    "$TOOL" export "$id" > "$work/export.tar" || { "$TOOL" rm "$id" > /dev/null; return 2; }
    "$TOOL" rm "$id" > /dev/null
  fi
  local count
  count="$(grep -aoF -e "$1" "$work/export.tar" | wc -l; exit "${PIPESTATUS[0]}")"
  [[ $? -le 1 ]] || return 2
  echo "$count 0"
}

status=0
for needle in "${needles[@]}"; do
  if [[ "$TOOL" == podman ]]; then
    found="$(scan_podman "$needle")" || error "could not read the image's files"
  else
    found="$(scan_docker "$needle")" || error "could not read the image's files"
  fi
  contents="${found% *}"
  names="${found#* }"
  [[ "$contents" =~ ^[0-9]+$ && "$names" =~ ^[0-9]+$ ]] || error "unexpected answer '$found'"
  "$TOOL" image inspect --format '{{json .Config}} {{.Author}} {{.Comment}}' "$IMAGE" > "$work/meta" ||
    error "could not inspect the image"
  "$TOOL" history --no-trunc "$IMAGE" >> "$work/meta" || error "could not read the image's history"
  grep -aoF -e "$needle" "$work/meta" > "$work/meta-hits"
  [[ $? -le 1 ]] || error "grep failed on the image's labels"
  metadata="$(wc -l < "$work/meta-hits")"
  echo "string of ${#needle} characters: $contents hits in the files' contents, $names in file names and link targets, $metadata in the labels and history"
  if ((contents + names + metadata > 0)); then
    status=1
  fi
done
exit "$status"
