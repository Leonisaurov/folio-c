#!/usr/bin/env bash
# Medición reproducible de rendimiento en uso real (Xvfb privado):
# arranque hasta ventana visible, huella del árbol de procesos (RSS/PSS),
# CPU en reposo y tiempo hasta el primer frame (FOLIO_STARTUP_LOG) para
# notas de distinto tamaño. Uso:
#   tools/perf_measure.sh [vault] [repeticiones]
set -euo pipefail
ulimit -c 4096 # LOGS_PROBLEM: cap any core from the measured app

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VAULT="${1:-$ROOT/artifacts/visual/audit-vault}"
REPS="${2:-3}"
BIN="$ROOT/build/src/folio"
DISPLAY_NUM=$((60 + RANDOM % 30))

WORK="$(mktemp -d -p "$ROOT/build" perf-XXXXXX)"
RUNTIME="$WORK/runtime"
mkdir -p "$RUNTIME" "$WORK/state" "$WORK/config"
chmod 700 "$RUNTIME"
export DISPLAY=":$DISPLAY_NUM"
export XDG_RUNTIME_DIR="$RUNTIME"
export XDG_STATE_HOME="$WORK/state"
export XDG_CONFIG_HOME="$WORK/config"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1

cleanup() {
  [[ -n "${APP_PID:-}" ]] && kill "$APP_PID" 2>/dev/null || true
  [[ -n "${XVFB_PID:-}" ]] && kill "$XVFB_PID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT

Xvfb ":$DISPLAY_NUM" -screen 0 1440x900x24 -nolisten tcp >"$WORK/xvfb.log" 2>&1 &
XVFB_PID=$!
for _ in $(seq 1 100); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.05; done

tree_stat() {
  # RSS/PSS del árbol completo (app + hijos, p. ej. folio-plugin-host).
  local root_pid=$1
  local pids="$root_pid"
  local frontier="$root_pid"
  while [[ -n "$frontier" ]]; do
    local next=""
    for pid in $frontier; do
      local kids
      kids=$(pgrep -P "$pid" 2>/dev/null || true)
      next="$next $kids"
    done
    frontier="${next# }"
    [[ -z "$frontier" ]] && break
    pids="$pids $frontier"
  done
  local rss=0 pss=0 pid r p
  for pid in $pids; do
    r=$(awk '/^VmRSS:/{print $2}' "/proc/$pid/status" 2>/dev/null || echo 0)
    p=$(awk '/^Pss:/{print $2}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
    rss=$((rss + ${r:-0}))
    pss=$((pss + ${p:-0}))
  done
  echo "$rss $pss"
}

cpu_ticks() {
  awk '{print $14+$15}' "/proc/$1/stat" 2>/dev/null || echo 0
}

for i in $(seq 1 "$REPS"); do
  START=$(date +%s%N)
  FOLIO_STARTUP_LOG=1 "$BIN" --vault "$VAULT" >"$WORK/app-$i.log" 2>&1 &
  APP_PID=$!
  if ! timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' >/dev/null 2>&1; then
    echo "rep $i: la ventana no apareció" >&2
    exit 1
  fi
  END=$(date +%s%N)
  WINDOW_MS=$(( (END - START) / 1000000 ))
  sleep 2
  read -r RSS PSS < <(tree_stat "$APP_PID")
  T0=$(cpu_ticks "$APP_PID")
  sleep 5
  T1=$(cpu_ticks "$APP_PID")
  IDLE_PCT=$(awk -v a="$T0" -v b="$T1" 'BEGIN{printf "%.2f", (b-a)*100.0/(5*100)}')
  FIRST_FRAME=$(grep 'first-frame' "$WORK/app-$i.log" | awk '{print $3}' || echo "?")
  echo "rep $i: ventana=${WINDOW_MS}ms primer-frame=${FIRST_FRAME}ms rss=${RSS}KB pss=${PSS}KB cpu-reposo=${IDLE_PCT}%"
  # Cierre ordenado y liberación del árbol.
  xdotool key ctrl+q 2>/dev/null || kill "$APP_PID"
  for _ in $(seq 1 100); do kill -0 "$APP_PID" 2>/dev/null || break; sleep 0.05; done
  kill -9 "$APP_PID" 2>/dev/null || true
  wait "$APP_PID" 2>/dev/null || true
  APP_PID=""
done
