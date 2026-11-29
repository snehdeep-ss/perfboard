#!/usr/bin/env bash
# The licence files of the libraries KiCad bundles (its thirdparty/ folder), and the notices of others' code inside
# KiCad's own folders, for the image (B467's licence scan, 2026-11-29). The engine has many of them built in
# (nanosvg, Clipper2, Eigen, planegcs, nlohmann json, earcut and others); MIT, BSD, ISC and Apache-2.0 ask that the
# notice travels with a binary copy. KiCad's LICENSE.README names each library's licence. Each library's own files
# keep their path, thirdparty/<library>/..., so two LICENSE files never meet. packaging/kicad-thirdparty-licences.txt
# names what more is needed: the text for a library with no licence file, and notices kept in source files.
# Usage:
#   packaging/kicad-licences.sh copy KICAD_DIR COMMIT OUT_DIR
#     From KiCad's COMMIT in the git checkout KICAD_DIR (git's copy, never the working tree): KiCad's own LICENSE*
#     files into OUT_DIR, every licence file of thirdparty/*/ into OUT_DIR/thirdparty/, the notices the list names
#     (OUT_DIR/thirdparty/<library>/ and OUT_DIR/notices/<name>/), and OUT_DIR/thirdparty/INDEX.md (which file or
#     text covers what). Stops when a library has neither a licence file nor a line in the list, or the list is
#     wrong (see the list's header).
#   packaging/kicad-licences.sh check KICAD_DIR COMMIT LICENCES_DIR
#     Checks a copied folder (the image's /opt/perfboard/licenses/kicad) against KiCad's COMMIT, on rules of its
#     own: every library folder of thirdparty/ at COMMIT and every "kicad:" line of the list has a line in
#     INDEX.md, and each file or text that line names is in the folder; every LICENSE*/COPYING* file of thirdparty/
#     and KiCad's root LICENSE* files are there, byte for byte; no other file is there (only those, the licence files
#     copy takes, the notices INDEX.md names, and INDEX.md). Prints the folder's files. Exit 1 on any problem.
set -euo pipefail
shopt -s inherit_errexit # a failure inside $(...) stops the script too
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LIST="$ROOT/packaging/kicad-thirdparty-licences.txt"
SOURCE_FILE='\.(c|cc|cpp|cxx|h|hh|hpp|hxx|py|js|cmake|in)$'
PROBLEMS=0
FOLDERS=0

fail() {
  echo "kicad-licences: $*" >&2
  exit 1
}

# KiCad's library folders at the commit, one name a line.
libraries() {
  git -C "$1" ls-tree -d --name-only "$2" thirdparty/ | sed 's|^thirdparty/||'
}

# KiCad's root licence files at the commit.
root_files() {
  git -C "$1" ls-tree --name-only "$2" | grep '^LICENSE' || true
}

# The licence files of thirdparty/ at the commit: a name that holds licence (or license), copying, copyright or
# notice, and is not a source file.
licence_files() {
  git -C "$1" ls-tree -r --name-only "$2" thirdparty/ |
    grep -iE '^thirdparty/[^/]+/(.*/)?[^/]*(licen[cs]e|copying|copyright|notice)[^/]*$' |
    grep -viE "$SOURCE_FILE" || true
}

# The list's lines without comments: name|licence|texts|notices|source.
list_lines() {
  grep -v -e '^#' -e '^[[:space:]]*$' "$LIST"
}

# Every line has its five fields, no name has two lines, and each name is a library KiCad has or a "kicad:" one.
check_list() {
  local kicad="$1" commit="$2" libs name licence texts notices source
  local -A seen=()
  libs="$(libraries "$kicad" "$commit")"
  while IFS='|' read -r name licence texts notices source; do
    [[ -n "$name" && -n "$licence" && -n "$texts" && -n "$notices" && -n "$source" ]] ||
      fail "$LIST: a line without its five fields: $name|$licence|$texts|$notices|$source"
    [[ -z "${seen[$name]:-}" ]] || fail "$LIST: $name has two lines"
    seen[$name]=1
    [[ "$name" == kicad:* ]] || grep -qxF -- "$name" <<< "$libs" ||
      fail "$LIST names a library KiCad's thirdparty/ does not have: $name"
  done < <(list_lines)
}

# Copies the notices of one list line; prints the copied paths (relative to OUT). $1 KiCad, $2 commit, $3 out,
# $4 the line's name, $5 its notices field.
copy_notices() {
  local kicad="$1" commit="$2" out="$3" name="$4" notices="$5"
  local base="thirdparty/$name/" folder="thirdparty/$name"
  if [[ "$name" == kicad:* ]]; then
    base=""
    folder="notices/${name#kicad:}"
  fi
  local notice
  for notice in $notices; do
    local file="${notice%%#*}" rest="${notice#*#}"
    local range="${rest%%#*}" word="${rest#*#}"
    [[ "$range" =~ ^[0-9]+-[0-9]+$ && -n "$word" && "$word" != "$rest" ]] ||
      fail "$LIST: $name's notice $notice is not FILE#FIRST-LAST#WORD"
    local target="$folder/notice-from-${file##*/}"
    mkdir -p "$out/$folder"
    git -C "$kicad" show "$commit:$base$file" 2> /dev/null | sed -n "${range%-*},${range#*-}p" > "$out/$target" ||
      fail "$LIST: $name's notice: no file $base$file at $commit"
    grep -qF -- "$word" "$out/$target" ||
      fail "$LIST: $name's notice: lines $range of $file do not hold \"$word\": the file changed, look again"
    echo "$target"
  done
}

# The words a list line adds to its INDEX.md line (copies its notices too). $1 KiCad, $2 commit, $3 out, $4 line.
line_words() {
  local kicad="$1" commit="$2" out="$3" name licence texts notices source
  IFS='|' read -r name licence texts notices source <<< "$4"
  local words=" $licence ($source)."
  if [[ "$texts" != - ]]; then
    local text
    for text in $texts; do
      [[ -f "$out/$text" ]] || fail "$LIST: $name's text $text is not among the copied files"
    done
    words+=" Text: $texts."
  fi
  if [[ "$notices" != - ]]; then
    local made
    made="$(copy_notices "$kicad" "$commit" "$out" "$name" "$notices" | tr '\n' ' ')"
    words+=" Notice, copied from its files: ${made% }."
  fi
  echo "$words"
}

# INDEX.md's first lines. $1 KiCad, $2 commit.
index_header() {
  echo "# The libraries KiCad bundles, and their licence files"
  echo
  echo "KiCad's source at commit $(git -C "$1" rev-parse "$2") has these library folders in"
  echo "thirdparty/. KiCad's LICENSE.README (beside this folder) names each one's licence. The paths below are"
  echo "inside this folder's parent, licenses/kicad/. KiCad's common texts (LICENSE.MIT, LICENSE.GPLv3 and the"
  echo "others) are there too."
  echo
}

# One INDEX.md line for each library folder. $1 KiCad, $2 commit, $3 out, $4 the copied licence files (a line each).
index_libraries() {
  local kicad="$1" commit="$2" out="$3" files="$4" library
  while read -r library; do
    local own line words="$library:"
    own="$(grep "^thirdparty/$library/" <<< "$files" | tr '\n' ' ' || true)"
    line="$(list_lines | grep "^$library|" || true)"
    [[ -n "$own" || -n "$line" ]] ||
      fail "thirdparty/$library has no licence file and no line in $LIST: read its files and add one"
    if [[ -n "$own" ]]; then words+=" its own files: ${own% }."; else words+=" no licence file of its own."; fi
    [[ -z "$line" ]] || words+="$(line_words "$kicad" "$commit" "$out" "$line")"
    echo "- $words"
  done < <(libraries "$kicad" "$commit")
}

# The INDEX.md lines of the "kicad:" list lines. $1 KiCad, $2 commit, $3 out.
index_kicad_code() {
  echo
  echo "## Code from others inside KiCad's own folders"
  echo
  echo "Its notice is in a source file only; the lines below copy it."
  echo
  local line
  while read -r line; do
    echo "- ${line%%|*}:$(line_words "$1" "$2" "$3" "$line")"
  done < <(list_lines | grep '^kicad:' || true)
}

copy() {
  local kicad="$1" commit="$2" out="$3"
  git -C "$kicad" rev-parse --verify --quiet "$commit^{commit}" > /dev/null || fail "no commit $commit in $kicad"
  check_list "$kicad" "$commit"
  mkdir -p "$out/thirdparty"
  local roots=() files=()
  mapfile -t roots < <(root_files "$kicad" "$commit")
  mapfile -t files < <(licence_files "$kicad" "$commit")
  git -C "$kicad" archive "$commit" -- "${roots[@]}" "${files[@]}" | tar -x -C "$out"
  local body
  # Made first and then written: a failure inside stops the copy before INDEX.md exists.
  body="$(index_libraries "$kicad" "$commit" "$out" "$(printf '%s\n' "${files[@]}")")"
  body+=$'\n'"$(index_kicad_code "$kicad" "$commit" "$out")"
  { index_header "$kicad" "$commit"; echo "$body"; } > "$out/thirdparty/INDEX.md"
}

problem() {
  echo "kicad-licences check: $*" >&2
  PROBLEMS=$((PROBLEMS + 1))
}

# Each path an INDEX.md line names must be a file here. $1 the folder, $2 the line's label, $3 the line.
check_named_paths() {
  local dir="$1" label="$2" paths path
  paths="$(grep -oE '(thirdparty/[^ ;,()]+|notices/[^ ;,()]+|LICENSE[^ ;,()]*)' <<< "${3#*: }" | sed 's/\.$//' || true)"
  [[ -n "$paths" ]] || problem "$label: its line names no file or text"
  while read -r path; do
    [[ -z "$path" || -f "$dir/$path" ]] || problem "$label: $path is named but missing"
  done <<< "$paths"
}

# Every library folder and every "kicad:" line of the list has its INDEX.md line; counts the folders in FOLDERS.
check_index() {
  local kicad="$1" commit="$2" dir="$3" index="$3/thirdparty/INDEX.md" name line
  while read -r name; do
    FOLDERS=$((FOLDERS + 1))
    line="$(grep -m1 -- "^- $name: " "$index" || true)"
    if [[ -z "$line" ]]; then problem "thirdparty/$name has no line in INDEX.md"; else
      check_named_paths "$dir" "thirdparty/$name" "$line"
    fi
  done < <(libraries "$kicad" "$commit")
  [[ $FOLDERS -gt 0 ]] || problem "KiCad's commit $commit has no thirdparty/ folders"
  while read -r name; do
    line="$(grep -m1 -- "^- $name: " "$index" || true)"
    if [[ -z "$line" ]]; then problem "$name has no line in INDEX.md"; else
      check_named_paths "$dir" "$name" "$line"
    fi
  done < <(list_lines | cut -d'|' -f1 | grep '^kicad:' || true)
}

# KiCad's root LICENSE* files and every LICENSE*/COPYING* file of thirdparty/ are here, byte for byte.
check_required() {
  local kicad="$1" commit="$2" dir="$3" want
  while read -r want; do
    [[ -n "$want" ]] || continue
    if [[ ! -f "$dir/$want" ]]; then
      problem "$want is missing"
    elif ! cmp -s <(git -C "$kicad" show "$commit:$want") "$dir/$want"; then
      problem "$want differs from KiCad's file"
    fi
  done < <(
    root_files "$kicad" "$commit"
    git -C "$kicad" ls-tree -r --name-only "$commit" thirdparty/ | grep -iE '/[^/]*(licen[cs]e|copying)[^/]*$' |
      grep -viE "$SOURCE_FILE"
  )
}

# No other file: each file here is INDEX.md, a notice INDEX.md names, or one of KiCad's licence files that copy
# takes, present in KiCad at the commit and equal to it.
check_no_other_file() {
  local kicad="$1" commit="$2" dir="$3" index="$3/thirdparty/INDEX.md" allowed file
  allowed="$(root_files "$kicad" "$commit"; licence_files "$kicad" "$commit")"
  while read -r file; do
    file="${file#./}"
    case "$file" in
      thirdparty/INDEX.md) ;;
      thirdparty/*/notice-from-* | notices/*/notice-from-*)
        grep -qF -- " $file" "$index" || problem "$file is not named in INDEX.md"
        [[ -s "$dir/$file" ]] || problem "$file is empty"
        ;;
      *)
        if ! grep -qxF -- "$file" <<< "$allowed"; then
          problem "$file is not a licence file this script takes"
        elif ! git -C "$kicad" cat-file -e "$commit:$file" 2> /dev/null; then
          problem "$file is not in KiCad at $commit"
        elif ! cmp -s <(git -C "$kicad" show "$commit:$file") "$dir/$file"; then
          problem "$file is not KiCad's file at $commit"
        fi
        ;;
    esac
  done < <(cd "$dir" && find . -type f | LC_ALL=C sort)
}

check() {
  local kicad="$1" commit="$2" dir="$3"
  git -C "$kicad" rev-parse --verify --quiet "$commit^{commit}" > /dev/null ||
    fail "no commit $commit in $kicad: the check needs KiCad's checkout at the image's pin"
  [[ -f "$dir/thirdparty/INDEX.md" ]] || fail "no thirdparty/INDEX.md in $dir"
  check_index "$kicad" "$commit" "$dir"
  check_required "$kicad" "$commit" "$dir"
  check_no_other_file "$kicad" "$commit" "$dir"
  echo "KiCad's licence files ($(cd "$dir" && find . -type f | wc -l) files, $FOLDERS library folders in thirdparty/):"
  (cd "$dir" && find . -type f | LC_ALL=C sort | sed 's|^\./|  |')
  [[ $PROBLEMS -eq 0 ]] || fail "problems found in $dir: $PROBLEMS"
  echo "kicad-licences check: ok"
}

case "${1:-}" in
  copy) [[ $# -eq 4 ]] || fail "usage: $0 copy KICAD_DIR COMMIT OUT_DIR"; copy "$2" "$3" "$4" ;;
  check) [[ $# -eq 4 ]] || fail "usage: $0 check KICAD_DIR COMMIT LICENCES_DIR"; check "$2" "$3" "$4" ;;
  *) fail "usage: $0 copy|check KICAD_DIR COMMIT DIR (see the top of $0)" ;;
esac
