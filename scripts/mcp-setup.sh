#!/usr/bin/env bash
# Sets up the MCP adapter (D1-T16, adapters/mcp/) without sudo: its venv with the packages pinned in uv.lock,
# then its Python code made from proto/ into adapters/mcp/build/gen/ (never written by hand, CODING_STANDARD §5).
# Usage: scripts/mcp-setup.sh [--gen-only]   (--gen-only: only make the code from proto/ again; lint and test
# do that each run, so the adapter never lags the proto)
# Needs uv (https://docs.astral.sh/uv/; no sudo: curl -LsSf https://astral.sh/uv/install.sh | sh). After it,
# add the adapter to Claude Code: claude mcp add perfboard -- <repo>/adapters/mcp/run.sh (adapters/mcp/README.md).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
cd "$MCP"
if [[ "${1:-}" != "--gen-only" ]]; then
  command -v uv > /dev/null || { echo "mcp-setup: needs uv: curl -LsSf https://astral.sh/uv/install.sh | sh" >&2; exit 1; }
  uv sync --frozen --quiet
fi
[[ -x .venv/bin/python ]] || { echo "mcp-setup: no venv yet: run scripts/mcp-setup.sh" >&2; exit 1; }
# Made in a fresh folder, then swapped in, so a run that reads build/gen never sees it half-made.
mkdir -p "$MCP/build"
NEW="$(mktemp -d "$MCP/build/gen.XXXXXX")"
trap 'rm -rf "$NEW"' EXIT
# protoc-gen-mypy (the type stubs mypy --strict reads) is found on PATH. Quiet unless it fails.
if ! out="$(PATH="$MCP/.venv/bin:$PATH" .venv/bin/python -m grpc_tools.protoc --proto_path="$ROOT/proto" \
    --python_out="$NEW" --grpc_python_out="$NEW" --mypy_out="$NEW" --mypy_grpc_out="$NEW" \
    perfboard/engine/v2/perfboard_engine.proto 2>&1)"; then
  echo "$out" >&2
  exit 1
fi
touch "$NEW/perfboard/__init__.py" "$NEW/perfboard/engine/__init__.py" "$NEW/perfboard/engine/v2/__init__.py"
chmod 755 "$NEW"
GEN="$MCP/build/gen"
OLD="$GEN.old.$$"
[[ -d "$GEN" ]] && mv "$GEN" "$OLD"
mv "$NEW" "$GEN"
rm -rf "$OLD"
echo "mcp-setup: ready (adapters/mcp/run.sh)"
