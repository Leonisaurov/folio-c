#!/usr/bin/env bash
# Campaña de fuzzing sobre los parsers de Folio.
#
#   scripts/fuzz.sh [iteraciones] [semilla] [build-dir]
#
# Por defecto: 200 000 iteraciones con semilla fija sobre el build normal.
# Para la campaña con sanitizadores:
#   meson setup build-asan -Dsanitizers=true
#   ASAN_OPTIONS=detect_leaks=0 scripts/fuzz.sh 200000 20261210 build-asan
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ITERATIONS="${1:-200000}"
SEED="${2:-20261210}"
BUILD="${3:-build}"
BIN="$ROOT/$BUILD/tests/fuzz/folio_fuzz"
CORPUS="$ROOT/tests/fixtures/fuzz-corpus"

if [[ ! -x "$BIN" ]]; then
  echo "falta $BIN: compila primero (meson setup $BUILD && ninja -C $BUILD)" >&2
  exit 1
fi

"$BIN" "$CORPUS" "$ITERATIONS" "$SEED"
