#!/usr/bin/env bash
# Prints the commit the engine names for a build made from this tree now (B825): 8 characters of HEAD, and "-dirty"
# after them when tracked files have changes. The same question cmake/WriteBuildStamp.cmake asks git; a test
# (adapters/mcp/tests/test_build_stamp.py) keeps the two equal. For the scripts that compare it with an engine's
# journal header or `--version`.
# Usage: scripts/build-commit.sh [REPO]   (default: the repo this script is in)
set -euo pipefail
ROOT="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
commit="$(git -C "$ROOT" rev-parse --short=8 HEAD)"
# --ignore-submodules=dirty: KiCad's working tree (our patches, the engine's own files) does not count. Assigned
# first, so a failed git stops the script (set -e) and never reads as clean.
changes="$(git -C "$ROOT" --no-optional-locks status --porcelain --untracked-files=no --ignore-submodules=dirty)"
if [[ -n "$changes" ]]; then
  commit+="-dirty"
fi
echo "$commit"
