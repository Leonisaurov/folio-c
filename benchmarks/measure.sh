#!/usr/bin/env bash
# Measures startup, resident memory, idle CPU and graceful close time of a
# Folio binary inside a private Xvfb display.
# Usage: benchmarks/measure.sh <binary> <vault> [runs] [label]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${1:?falta el binario}"
VAULT="${2:?falta la bóveda}"
RUNS="${3:-3}"
LABEL="${4:-$(basename "$BIN")}"
OUT_DIR="$ROOT/benchmarks/results"
mkdir -p "$OUT_DIR"

if [[ ! -x "$BIN" ]]; then
  echo "el binario no existe o no es ejecutable: $BIN" >&2
  exit 2
fi

HZ=$(getconf CLK_TCK)
rows=()

for run in $(seq 1 "$RUNS"); do
  DISPLAY_NUM=$((150 + RANDOM % 100))
  RUNTIME_DIR="$(mktemp -d "$ROOT/build/bench-runtime-XXXXXX")"
  chmod 700 "$RUNTIME_DIR"
  Xvfb ":$DISPLAY_NUM" -screen 0 1440x900x24 -nolisten tcp >"$OUT_DIR/xvfb-$LABEL.log" 2>&1 &
  XVFB_PID=$!
  export DISPLAY=":$DISPLAY_NUM"
  export XDG_RUNTIME_DIR="$RUNTIME_DIR"
  export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
  for _ in $(seq 1 100); do
    xdpyinfo >/dev/null 2>&1 && break
    sleep 0.05
  done

  START_NS=$(date +%s%N)
  "$BIN" --vault "$VAULT" >"$OUT_DIR/app-$LABEL-$run.log" 2>&1 &
  APP_PID=$!
  WINDOW="$(timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' 2>/dev/null | head -1 || true)"
  END_NS=$(date +%s%N)
  if [[ -z "$WINDOW" ]]; then
    echo "la ventana no apareció (run $run); ver $OUT_DIR/app-$LABEL-$run.log" >&2
    kill "$APP_PID" 2>/dev/null || true
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
    rm -rf "$RUNTIME_DIR"
    exit 1
  fi
  STARTUP_MS=$(( (END_NS - START_NS) / 1000000 ))
  sleep 1
  RSS_KB=$(ps -o rss= -p "$APP_PID" | tr -d ' ')
  T1=$(awk '{print $14 + $15}' "/proc/$APP_PID/stat")
  sleep 5
  T2=$(awk '{print $14 + $15}' "/proc/$APP_PID/stat")
  IDLE_CPU=$(awk -v a="$T1" -v b="$T2" -v hz="$HZ" 'BEGIN { printf "%.2f", (b - a) / hz / 5 * 100 }')
  CLOSE_START_NS=$(date +%s%N)
  xdotool windowclose "$WINDOW" 2>/dev/null || true
  for _ in $(seq 1 500); do
    if ! kill -0 "$APP_PID" 2>/dev/null; then
      break
    fi
    sleep 0.01
  done
  if kill -0 "$APP_PID" 2>/dev/null; then
    echo "el cierre no terminó; se envía SIGTERM" >&2
    kill -TERM "$APP_PID" 2>/dev/null || true
    sleep 0.5
    kill -KILL "$APP_PID" 2>/dev/null || true
  fi
  wait "$APP_PID" 2>/dev/null || true
  CLOSE_END_NS=$(date +%s%N)
  CLOSE_MS=$(( (CLOSE_END_NS - CLOSE_START_NS) / 1000000 ))

  rows+=("$STARTUP_MS $RSS_KB $IDLE_CPU $CLOSE_MS")
  echo "run $run: arranque=${STARTUP_MS}ms rss=${RSS_KB}kB cpu_reposo=${IDLE_CPU}% cierre=${CLOSE_MS}ms"

  kill "$XVFB_PID" 2>/dev/null || true
  wait "$XVFB_PID" 2>/dev/null || true
  rm -rf "$RUNTIME_DIR"
done

median() {
  printf '%s\n' "$@" | sort -n | awk '{a[NR]=$1} END {print (NR % 2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}'
}
STARTUPS=$(for row in "${rows[@]}"; do echo "$row" | cut -d' ' -f1; done)
RSSS=$(for row in "${rows[@]}"; do echo "$row" | cut -d' ' -f2; done)
CPUS=$(for row in "${rows[@]}"; do echo "$row" | cut -d' ' -f3; done)
CLOSES=$(for row in "${rows[@]}"; do echo "$row" | cut -d' ' -f4; done)
STARTUP_MEDIAN=$(median $STARTUPS)
RSS_MEDIAN=$(median $RSSS)
CPU_MEDIAN=$(median $CPUS)
CLOSE_MEDIAN=$(median $CLOSES)

JSON="$OUT_DIR/$LABEL.json"
cat > "$JSON" <<EOF
{
  "label": "$LABEL",
  "binary": "$BIN",
  "vault": "$VAULT",
  "runs": $RUNS,
  "resolution": "1440x900",
  "startup_ms_median": $STARTUP_MEDIAN,
  "rss_kb_median": $RSS_MEDIAN,
  "idle_cpu_percent_median": $CPU_MEDIAN,
  "close_ms_median": $CLOSE_MEDIAN,
  "date": "$(date -Iseconds)"
}
EOF
echo "mediana: arranque=${STARTUP_MEDIAN}ms rss=${RSS_MEDIAN}kB cpu_reposo=${CPU_MEDIAN}% cierre=${CLOSE_MEDIAN}ms"
echo "resultado en $JSON"
