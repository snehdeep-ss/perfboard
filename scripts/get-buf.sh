#!/usr/bin/env bash
# Make sure the pinned `buf` (the proto linter, M3-Q10) is in build/tools/, and print its path.
# Downloads it from buf's GitHub release only if it is missing or its sha256 is wrong; never needs root.
# The checksum is pinned here (taken from the release's own sha256.txt): a changed file is refused.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="v1.47.2"
SHA256="3a0c4da8d46eea8136affa63db202c76a44f8112384160b73c3fffb1cf14b5d8"   # buf-Linux-x86_64
BUF="$ROOT/build/tools/buf"
ok() { [ -x "$BUF" ] && [ "$(sha256sum "$BUF" | cut -d' ' -f1)" = "$SHA256" ]; }
if ! ok; then
  [ "$(uname -sm)" = "Linux x86_64" ] || { echo "get-buf: only Linux x86_64 is pinned" >&2; exit 1; }
  mkdir -p "$ROOT/build/tools"
  tmp="$(mktemp "$ROOT/build/tools/buf.XXXXXX")"
  trap 'rm -f "$tmp"' EXIT
  curl -fsSL -o "$tmp" "https://github.com/bufbuild/buf/releases/download/$VERSION/buf-Linux-x86_64" \
    || { echo "get-buf: download failed" >&2; exit 1; }
  [ "$(sha256sum "$tmp" | cut -d' ' -f1)" = "$SHA256" ] \
    || { echo "get-buf: sha256 mismatch for buf $VERSION: refusing it" >&2; exit 1; }
  chmod +x "$tmp"
  mv "$tmp" "$BUF"
fi
ok || { echo "get-buf: $BUF is missing or wrong" >&2; exit 1; }
echo "$BUF"
