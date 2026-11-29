#!/usr/bin/env bash
# Fetch the KiCad submodule (shallow) and apply perfboard's patches. Safe to re-run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
git submodule update --init --depth 1 third_party/kicad
for p in patches/*.patch; do
  if git -C third_party/kicad apply --reverse --check "$ROOT/$p" 2>/dev/null; then
    echo "already applied: $p"
  else
    git -C third_party/kicad apply "$ROOT/$p"
    echo "applied:         $p"
  fi
done
