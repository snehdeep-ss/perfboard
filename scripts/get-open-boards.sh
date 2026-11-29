#!/usr/bin/env bash
# Fetch the open boards of tests/boards/open-boards.txt (L1-T8; M5-T12 adds more), each at its pinned commit,
# into build/open-boards/<name>/repo/. For a build machine (big downloads).
#   scripts/get-open-boards.sh [--list FILE] [NAME ...]      (no NAME: every board of the list)
# For each board:
#   - only a public https URL; git runs with no user or system settings, no credential helper and no prompt,
#     so it can't send a login, and nothing but the plain anonymous fetch goes out;
#   - one commit, shallow (--depth 1) and without file contents at first (--filter=blob:none); then only the
#     board's own folder, its parent folders' files and the repo's top-level files are checked out (sparse,
#     cone mode), so the licence and README files come with it and nothing else big does;
#   - the fetched commit must be the pinned one, in full, or the board fails;
#   - an existing folder at the same commit is kept as it is (no fetch).
# Writes build/open-boards/fetched.tsv: name, commit, the board file (found or MISSING), its file version, the
# listed licence file (found or MISSING), and every licence-like file found at the top and in the board's
# parent folders. A board file at the repo's top takes the whole top folder (cone mode's least). Exit 1 if any board failed or a listed file is missing.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LIST="$ROOT/tests/boards/open-boards.txt"
OUT="$ROOT/build/open-boards"

if [[ "${1:-}" == "--list" ]]; then
  [[ $# -ge 2 ]] || { echo "get-open-boards: --list needs a file" >&2; exit 2; }
  LIST="$(realpath -- "$2")"
  shift 2
fi
[[ -f "$LIST" ]] || { echo "get-open-boards: no list at $LIST" >&2; exit 2; }
wanted=("$@")

# git with nothing of this machine's settings: no credential helper, no prompt, no LFS download.
quiet_git() {
  GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null GIT_TERMINAL_PROMPT=0 GIT_ASKPASS=/bin/false \
    GIT_LFS_SKIP_SMUDGE=1 git -c credential.helper= -c core.askPass=/bin/false -c protocol.version=2 "$@"
}

is_wanted() {
  [[ ${#wanted[@]} -eq 0 ]] && return 0
  local one
  for one in "${wanted[@]}"; do [[ "$one" == "$1" ]] && return 0; done
  return 1
}

# The licence-like files at the repo's top and in each folder above the board, space-separated.
licence_files() {
  local repo="$1" dir="$2" found=() part path=""
  local dirs=("") parts=()
  IFS=/ read -r -a parts <<< "$dir"
  for part in "${parts[@]}"; do
    [[ -z "$part" || "$part" == . ]] && continue
    path="${path:+$path/}$part"
    dirs+=("$path")
  done
  local d f
  for d in "${dirs[@]}"; do
    for f in "$repo/${d:+$d/}"*; do
      [[ -f "$f" ]] || continue
      case "$(basename "$f" | tr '[:upper:]' '[:lower:]')" in
        licen[cs]e* | copying* | notice* | *ohl* ) found+=("${f#"$repo"/}") ;;
      esac
    done
  done
  echo "${found[*]:-none}"
}

fetch_one() {
  local name="$1" url="$2" commit="$3" board="$4" licence_file="$5" folder="$OUT/$1" repo="$OUT/$1/repo"
  if [[ ! "$name" =~ ^[a-z0-9][a-z0-9-]*$ ]]; then echo "bad name"; return 1; fi
  if [[ ! "$url" =~ ^https://[A-Za-z0-9.-]+/[A-Za-z0-9._/-]+$ ]]; then echo "not a plain public https URL"; return 1; fi
  if [[ ! "$commit" =~ ^[0-9a-f]{40}$ ]]; then echo "the commit must be 40 hex digits"; return 1; fi
  if [[ "$board" == /* || "$board" == *..* || "$board" != *.kicad_pcb ]]; then echo "bad board path"; return 1; fi
  if [[ "$licence_file" == /* || "$licence_file" == *..* ]]; then echo "bad licence file path"; return 1; fi
  if [[ -d "$repo/.git" ]] && [[ "$(quiet_git -C "$repo" rev-parse HEAD 2> /dev/null)" == "$commit" ]]; then
    echo "kept (already at the commit)"
    return 0
  fi
  rm -rf "$folder"
  mkdir -p "$repo"
  quiet_git -C "$repo" init --quiet
  quiet_git -C "$repo" remote add origin "$url"
  quiet_git -C "$repo" fetch --quiet --depth 1 --filter=blob:none --no-tags origin "$commit"
  local got
  got="$(quiet_git -C "$repo" rev-parse FETCH_HEAD)"
  if [[ "$got" != "$commit" ]]; then echo "fetched $got, not the pinned commit"; return 1; fi
  # The board's folder, and the licence file's folder when it is not the top (its files come with it).
  local dirs=() board_dir licence_dir
  board_dir="$(dirname "$board")"
  licence_dir="$(dirname "$licence_file")"
  [[ "$licence_dir" != . ]] && dirs+=("$licence_dir")
  if [[ "$board_dir" != . ]]; then
    quiet_git -C "$repo" sparse-checkout set --cone "$board_dir" "${dirs[@]}"
  fi
  quiet_git -C "$repo" checkout --quiet --detach "$commit"
  echo "fetched"
}

mkdir -p "$OUT"
table="$OUT/fetched.tsv"
printf 'name\tcommit\tboard\tfile_version\tlisted_licence_file\tlicence_files_found\n' > "$table"
failed=0
while read -r name url commit board layers licence licence_file reason; do
  [[ -z "$name" || "$name" == \#* ]] && continue
  is_wanted "$name" || continue
  if [[ -z "$reason" ]]; then
    echo "$name: the line has fewer than 8 fields" >&2
    failed=1
    continue
  fi
  echo "$name: $url at $commit ($layers layers, $licence)"
  if ! said="$(fetch_one "$name" "$url" "$commit" "$board" "$licence_file" 2>&1)"; then
    echo "  FAILED: $said" >&2
    printf '%s\t%s\tFAILED\t\t\t\n' "$name" "$commit" >> "$table"
    failed=1
    continue
  fi
  echo "  $said"
  repo="$OUT/$name/repo"
  board_state=MISSING version=""
  if [[ -f "$repo/$board" ]]; then
    board_state="$board"
    version="$(head -c 500 "$repo/$board" | grep -oE '\(version [0-9]{8}\)' | grep -oE '[0-9]{8}' || true)"
  fi
  licence_state=MISSING
  [[ -f "$repo/$licence_file" ]] && licence_state="$licence_file"
  found="$(licence_files "$repo" "$(dirname "$board")")"
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$name" "$commit" "$board_state" "$version" "$licence_state" "$found" >> "$table"
  echo "  board: $board_state (file version ${version:-unknown}); licence file: $licence_state; found: $found"
  [[ "$board_state" == MISSING || "$licence_state" == MISSING ]] && failed=1
done < "$LIST"
echo "get-open-boards: wrote $table"
exit "$failed"
