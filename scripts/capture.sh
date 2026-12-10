#!/usr/bin/env bash
# Runs Folio inside a private Xvfb display and captures a screenshot.
# Usage: scripts/capture.sh <vault> <output-dir> [scenario-commands.sh]
set -euo pipefail
ulimit -c 4096 # LOGS_PROBLEM: cap any core from the captured app instance

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VAULT="${1:?falta la bóveda}"
OUT="${2:?falta el directorio de salida}"
SCENARIO="${3:-}"

mkdir -p "$OUT"
DISPLAY_NUM=$((90 + RANDOM % 100))
RUNTIME_DIR="$(mktemp -d "$ROOT/build/xdg-runtime-XXXXXX")"

cleanup() {
  if [[ -n "${APP_PID:-}" ]]; then
    kill "$APP_PID" 2>/dev/null || true
    wait "$APP_PID" 2>/dev/null || true
  fi
  if [[ -n "${XVFB_PID:-}" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
  rm -rf "$RUNTIME_DIR"
}
trap cleanup EXIT

Xvfb ":$DISPLAY_NUM" -screen 0 1440x900x24 -nolisten tcp >"$OUT/xvfb.log" 2>&1 &
XVFB_PID=$!
export DISPLAY=":$DISPLAY_NUM"
export XDG_RUNTIME_DIR="$RUNTIME_DIR"
export XDG_STATE_HOME="$OUT/xdg-state"
# WebKit's bubblewrap sandbox cannot create namespaces inside this container.
# This only affects the test VM; the app itself does not set it.
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
export XDG_CONFIG_HOME="$OUT/xdg-config"
mkdir -p "$XDG_STATE_HOME" "$XDG_CONFIG_HOME"
chmod 700 "$RUNTIME_DIR"

for _ in $(seq 1 100); do
  if xdpyinfo >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

"$ROOT/build/src/folio" --vault "$VAULT" >"$OUT/app.log" 2>&1 &
APP_PID=$!

WINDOW_ID="$(timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' 2>/dev/null | head -1 || true)"
if [[ -z "$WINDOW_ID" ]]; then
  echo "la ventana no apareció" >&2
  cat "$OUT/app.log" >&2
  exit 1
fi
sleep 1
if grep -q "abierta por otro proceso" "$OUT/app.log" 2>/dev/null; then
  echo "la bóveda está bloqueada por otro proceso Folio" >&2
  exit 1
fi

if [[ -n "$SCENARIO" && -f "$SCENARIO" ]]; then
  # shellcheck source=/dev/null
  source "$SCENARIO"
fi

# A window can be mapped before its first frame is painted: retry until the
# capture is not a uniform black surface.
capture_once() {
  if [[ -n "$WINDOW_ID" ]]; then
    import -window "$WINDOW_ID" "$1" 2>/dev/null ||
      xwd -id "$WINDOW_ID" -silent | convert xwd:- "$1"
  else
    import -window root "$1" 2>/dev/null ||
      xwd -root -silent | convert xwd:- "$1"
  fi
}
capture_once "$OUT/screenshot.png"
for _ in $(seq 1 30); do
  MEAN=$(magick "$OUT/screenshot.png" -format '%[fx:mean]' info: 2>/dev/null || echo 1)
  if awk -v m="$MEAN" 'BEGIN { exit !(m > 0.01) }'; then
    break
  fi
  sleep 0.5
  capture_once "$OUT/screenshot.png"
done
MEAN=$(magick "$OUT/screenshot.png" -format '%[fx:mean]' info: 2>/dev/null || echo 0)
if awk -v m="$MEAN" 'BEGIN { exit !(m <= 0.01) }'; then
  echo "la captura sigue negra (media $MEAN)" >&2
  exit 1
fi

{
  echo "vault=$VAULT"
  echo "display=$DISPLAY"
  echo "window=$WINDOW_ID"
  echo "date=$(date -Iseconds)"
  echo "resolution=1440x900"
  if [[ -n "$WINDOW_ID" ]]; then
    xwininfo -id "$WINDOW_ID" | sed 's/^/xwininfo: /'
  fi
} >"$OUT/metadata.txt"

echo "captura en $OUT/screenshot.png"
