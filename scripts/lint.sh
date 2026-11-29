#!/usr/bin/env bash
# Lint our proto files (buf lint, rules in buf.yaml), the MCP adapter's Python (ruff, mypy --strict; once
# scripts/mcp-setup.sh has made its venv) and our C++ (src/, apps/, bench/, tests/): clang-format check, then
# clang-tidy.
# Usage: scripts/lint.sh [--fix] [--changed] [--no-cache]
#   (no option)  check everything (exit 1 on any problem); the rule before every commit
#   --fix        reformat files in place first, then run clang-tidy
#   --changed    only the files changed since the last commit (and the .cpp files that include a changed
#                header): quick, for use while working on a task. Not enough before a commit.
#   --no-cache   check every .cpp again, even those whose inputs haven't changed since their last clean check
# clang-tidy skips a .cpp whose inputs (contents, compile command, .clang-tidy, the clang-tidy program, every
# header it includes, listed by Clang on each run) are the same as at its last clean check
# (scripts/lint-cache.py, build/lint-cache/). Needs clang-scan-deps-18 (clang-tools-18).
# Needs a configured build: clang-tidy reads build/Release/compile_commands.json.
# Rules: buf.yaml, .clang-format and .clang-tidy at the repo root (docs/CODING_STANDARD.md §8). The first
# run downloads the pinned buf into build/tools/ (scripts/get-buf.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DB="$ROOT/build/Release/compile_commands.json"
FIX=0
CHANGED=0
CACHE_ARGS=()
for arg in "$@"; do
  case "$arg" in
    --fix) FIX=1 ;;
    --changed) CHANGED=1; CACHE_ARGS+=(--changed) ;;
    --no-cache) CACHE_ARGS+=(--no-cache) ;;
    *) echo "usage: scripts/lint.sh [--fix] [--changed] [--no-cache]" >&2; exit 2 ;;
  esac
done
# Formatting output differs between clang-format versions; ours is 18 (as in the M1 notes).
for tool in clang-format run-clang-tidy clang-tidy; do
  command -v "$tool" > /dev/null || { echo "lint: $tool not found (install clang-format/clang-tidy 18)" >&2; exit 1; }
done
clang-format --version | grep -q 'version 18\.' \
  || { echo "lint: need clang-format 18, found: $(clang-format --version)" >&2; exit 1; }
if [ ! -f "$DB" ]; then
  echo "no $DB yet: run scripts/build.sh first" >&2
  exit 1
fi

cd "$ROOT"
# 0. Proto files.
BUF="$("$ROOT/scripts/get-buf.sh")"
if ! "$BUF" lint; then
  echo "lint: proto problems (rules: buf.yaml)" >&2
  exit 1
fi
echo "lint: proto clean"

# 0b. The MCP adapter (D1-T16), once it has its venv: its code made from the proto again (so it never lags the
# proto), then ruff (format and rules) and mypy --strict (adapters/mcp/pyproject.toml); the same for the image's
# check script in packaging/ (L1-T5; its own files, not the spikes), with the adapter's settings.
MCP="$ROOT/adapters/mcp"
if [ -x "$MCP/.venv/bin/python" ]; then
  "$ROOT/scripts/mcp-setup.sh" --gen-only > /dev/null
  if [ "$FIX" -eq 1 ]; then
    (cd "$MCP" && .venv/bin/ruff format --quiet src tests && .venv/bin/ruff format --quiet --config pyproject.toml ../../packaging/*.py)
  fi
  if ! (cd "$MCP" && .venv/bin/ruff format --check --quiet src tests && .venv/bin/ruff check --quiet src tests &&
    .venv/bin/ruff format --check --quiet --config pyproject.toml ../../packaging/*.py &&
    .venv/bin/ruff check --quiet --config pyproject.toml ../../packaging/*.py); then
    echo "lint: MCP adapter problems (ruff; scripts/lint.sh --fix reformats)" >&2
    exit 1
  fi
  if ! out="$(cd "$MCP" && .venv/bin/mypy 2>&1 && .venv/bin/mypy ../../packaging/*.py 2>&1)"; then
    echo "$out" >&2
    echo "lint: MCP adapter type problems (mypy --strict)" >&2
    exit 1
  fi
  echo "lint: MCP adapter clean (ruff, mypy --strict)"
else
  echo "lint: MCP adapter skipped (no venv: scripts/mcp-setup.sh)"
fi

# Our C++ files, committed or not (new files must be linted before their first commit).
# (-z: names exactly as they are; files deleted but not yet `git rm`-ed are skipped.)
FILES=()
while IFS= read -r -d '' f; do
  case "$f" in *.cpp|*.hpp) [ -f "$f" ] && FILES+=("$f") ;; esac
done < <(git ls-files -z --cached --others --exclude-standard -- src apps bench tests)
SOURCES=()
for f in "${FILES[@]}"; do
  case "$f" in *.cpp) SOURCES+=("$f") ;; esac
done
if [ "${#SOURCES[@]}" -eq 0 ]; then
  echo "lint: found no .cpp files under src apps bench tests (is this the repo?)" >&2
  exit 1
fi
echo "lint: ${#FILES[@]} files (${#SOURCES[@]} .cpp)"

# 1. Format (with --changed: only the changed files).
FORMAT=("${FILES[@]}")
if [ "$CHANGED" -eq 1 ]; then
  FORMAT=()
  CHANGED_LIST="$( { git diff --name-only HEAD; git ls-files --others --exclude-standard; } | sort -u)"
  for f in "${FILES[@]}"; do
    grep -qxF "$f" <<< "$CHANGED_LIST" && FORMAT+=("$f")
  done
fi
if [ "$FIX" -eq 1 ] && [ "${#FORMAT[@]}" -gt 0 ]; then
  clang-format -i "${FORMAT[@]}"
fi
if [ "${#FORMAT[@]}" -gt 0 ] && ! clang-format --dry-run --Werror "${FORMAT[@]}"; then
  echo "lint: format problems (scripts/lint.sh --fix reformats)" >&2
  exit 1
fi
echo "lint: format clean"

# 2. clang-tidy. It silently skips files missing from the compile database, so check first:
# every .cpp must have been configured (a new file needs a build to get into the database).
python3 -I - "$DB" "$ROOT" "${SOURCES[@]}" <<'PY'
import json, os, sys
db, root, sources = sys.argv[1], sys.argv[2], sys.argv[3:]
known = {os.path.realpath(e["file"]) for e in json.load(open(db))}
missing = [s for s in sources if os.path.realpath(os.path.join(root, s)) not in known]
if missing:
    sys.exit("lint: not in the compile database (run scripts/build.sh and scripts/test.sh): " + ", ".join(missing))
PY
# Headers are checked through the .cpp files that include them, so warn about any header that
# no .cpp includes: clang-tidy would never look at it.
for f in "${FILES[@]}"; do
  case "$f" in
    *.hpp) grep -rqF --include='*.cpp' --include='*.hpp' "$(basename "$f")\"" src apps bench tests \
             || echo "lint: warning: $f is included by nothing, so clang-tidy doesn't check it" >&2 ;;
  esac
done
# Only OUR headers: an exact filter from this checkout's path (works whatever the folder is called).
HEADER_FILTER="^$(printf '%s' "$ROOT" | sed 's/[][\.*^$+?(){}|]/\\&/g')/(src|apps|bench|tests)/"
CACHE="$ROOT/build/lint-cache"
mkdir -p "$CACHE"
PENDING="$(mktemp "$CACHE/pending.XXXXXX")"   # one per run: two lint runs at once never mix their keys
LIST="$(mktemp)"
trap 'rm -f "$PENDING" "$LIST"' EXIT
if ! python3 -I "$ROOT/scripts/lint-cache.py" select "$ROOT/build/Release" "$CACHE" "$PENDING" "$HEADER_FILTER" \
       "${CACHE_ARGS[@]}" "${FILES[@]}" > "$LIST"; then
  echo "lint: the lint cache failed (scripts/lint-cache.py); nothing was checked" >&2
  exit 1
fi
mapfile -t CHECK < "$LIST"
if [ "${#CHECK[@]}" -eq 0 ]; then
  if [ "$CHANGED" -eq 1 ]; then
    echo "lint: clang-tidy clean (nothing to check: no changed .cpp, or each unchanged since its last clean check)"
  else
    echo "lint: clang-tidy clean (nothing to check: every .cpp unchanged since its last clean check)"
  fi
  exit 0
fi
echo "lint: clang-tidy on ${#CHECK[@]} of ${#SOURCES[@]} .cpp"
if ! run-clang-tidy -p "$ROOT/build/Release" -quiet -header-filter "$HEADER_FILTER" "${CHECK[@]/#/$ROOT/}" \
     > "$ROOT/build/lint-tidy.log" 2>&1; then
  grep -E '(warning|error): ' "$ROOT/build/lint-tidy.log" | sed "s|$ROOT/||" | sort -u >&2 || true
  echo "lint: clang-tidy problems (full log: build/lint-tidy.log)" >&2
  exit 1
fi
python3 -I "$ROOT/scripts/lint-cache.py" store "$CACHE" "$PENDING"
echo "lint: clang-tidy clean"
