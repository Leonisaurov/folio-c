#!/usr/bin/env bash
# Runs a UI binary inside a private Xvfb display (never the user's DISPLAY).
# Usage: scripts/test-ui.sh <binary> [args...]
set -euo pipefail

BINARY="${1:?falta el binario}"
shift
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DISPLAY_NUM=$((30 + RANDOM % 100))
RUNTIME_DIR="$(mktemp -d "$ROOT/build/xdg-runtime-XXXXXX")"
chmod 700 "$RUNTIME_DIR"

cleanup() {
  if [[ -n "${XVFB_PID:-}" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
  rm -rf "$RUNTIME_DIR"
}
trap cleanup EXIT

Xvfb ":$DISPLAY_NUM" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB_PID=$!
export DISPLAY=":$DISPLAY_NUM"
export XDG_RUNTIME_DIR="$RUNTIME_DIR"
# Inside containers bubblewrap cannot create namespaces; never set this on a
# real desktop.
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1

for _ in $(seq 1 100); do
  if xdpyinfo >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

"$BINARY" "$@"
