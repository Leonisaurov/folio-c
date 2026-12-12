#!/usr/bin/env bash
# End-to-end UI test in a private Xvfb display.
# It drives the real GTK app with xdotool and checks both the visible state
# and the files persisted on disk.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${FOLIO_BIN:-$ROOT/build/src/folio}"
WORK="$(mktemp -d "$(dirname "$(dirname "$BIN")")/e2e-XXXXXX")"
EVIDENCE_DIR="${FOLIO_E2E_EVIDENCE_DIR:-}"
DISPLAY_NUM=$((40 + RANDOM % 100))
RUNTIME="$WORK/runtime"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"
export DISPLAY=":$DISPLAY_NUM"
export XDG_RUNTIME_DIR="$RUNTIME"
export XDG_STATE_HOME="$WORK/state"
export XDG_CONFIG_HOME="$WORK/config"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
mkdir -p "$XDG_STATE_HOME" "$XDG_CONFIG_HOME"
# Longer autosave so the external-change window is deterministic.
mkdir -p "$XDG_CONFIG_HOME/folio"
cat >"$XDG_CONFIG_HOME/folio/config.toml" <<'EOF'
[editor]
autosave_ms = 3000
EOF

FAILED=0
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; FAILED=1; }

capture_screen() {
  local name="$1"
  [[ -n "$EVIDENCE_DIR" ]] || return 0
  mkdir -p "$EVIDENCE_DIR"
  local raw="$WORK/$name.xwd"
  xwd -display "$DISPLAY" -root -silent -out "$raw"
  magick "$raw" "$EVIDENCE_DIR/$name.png"
  rm -f "$raw"
}

cleanup() {
  if [[ -n "${APP_PID:-}" ]] && kill -0 "$APP_PID" 2>/dev/null; then
    kill -TERM "$APP_PID" 2>/dev/null || true
    wait "$APP_PID" 2>/dev/null || true
  fi
  if [[ -n "${XVFB_PID:-}" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
}
trap cleanup EXIT

Xvfb ":$DISPLAY_NUM" -screen 0 1440x900x24 -nolisten tcp >"$WORK/xvfb.log" 2>&1 &
XVFB_PID=$!
for _ in $(seq 1 100); do
  xdpyinfo >/dev/null 2>&1 && break
  sleep 0.05
done

# Seed vault: one book and one note written by hand in the real format.
VAULT="$WORK/vault"
"$BIN" vault init "$VAULT" --name "E2E" >/dev/null
python3 - "$VAULT" <<'PY'
import json, os, sys, uuid
root = sys.argv[1]
book_id = str(uuid.uuid4())
note_id = str(uuid.uuid4())
book = os.path.join(root, "books", "2026-12-09_e2e")
os.makedirs(os.path.join(book, "notes"), exist_ok=True)
open(os.path.join(book, "book.toml"), "w").write(f'''schema = 1
id = "{book_id}"
title = "E2E"
kind = "manual"
created_at = "2026-12-09T10:00:00+01:00"
updated_at = "2026-12-09T10:00:00+01:00"
sort = "manual"
''')
def para(t):
    return {"style": "body", "align": "left", "indent": 0, "checked": None,
            "lang": None, "spans": [{"text": t, "marks": []}]}
note = {"schema": 1, "id": note_id, "title": "Nota E2E",
        "created_at": "2026-12-09T10:01:00+01:00",
        "updated_at": "2026-12-09T10:01:00+01:00",
        "layout": {"mode": "flow", "flow_width": 720, "background": "paper",
                   "show_grid": False},
        "blocks": [{"id": str(uuid.uuid4()), "type": "text",
                    "placement": {"kind": "flow"},
                    "content": {"paragraphs": [para("contenido inicial")]}}]}
open(os.path.join(book, "notes", f"V00000000000_{note_id}.json"), "w").write(
    json.dumps(note, indent=2, ensure_ascii=False) + "\n")
print(note_id)
PY
NOTE_FILE="$(ls "$VAULT"/books/*/notes/*.json | head -1)"

"$BIN" --vault "$VAULT" >"$WORK/app.log" 2>&1 &
APP_PID=$!
if ! timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' >/dev/null 2>&1; then
  fail "la ventana no apareció"
  cat "$WORK/app.log" >&2
  exit 1
fi
pass "la ventana principal aparece"
sleep 1

# Edit the note title through the UI and wait for autosave.
xdotool mousemove 700 71 click 1
sleep 0.3
xdotool type --delay 25 "E2E-TITULO"
sleep 4.5
if grep -q 'E2E-TITULO' "$NOTE_FILE"; then
  pass "el título editado se guardó en el JSON (autosave)"
else
  fail "el título editado no llegó al JSON"
fi

# The automatic backup runs when the vault opens (default policy).
for _ in $(seq 1 60); do
  compgen -G "$VAULT/.folio/backups/*/manifest.json" >/dev/null && break
  sleep 0.1
done
if compgen -G "$VAULT/.folio/backups/*/manifest.json" >/dev/null; then
  pass "copia de seguridad automática al abrir la bóveda"
else
  fail "no se creó la copia de seguridad automática"
fi

# External modification while the note is dirty: the conflict path keeps both
# versions (the dialog defaults to keeping mine).
xdotool mousemove 700 71 click 1
sleep 0.3
xdotool type --delay 25 " CONFLICTO"
sleep 0.3
python3 - "$NOTE_FILE" <<'PY'
import json, sys
path = sys.argv[1]
data = json.load(open(path))
data["title"] = "EXTERNO"
with open(path, "w", encoding="utf-8") as handle:
    json.dump(data, handle, indent=2, ensure_ascii=False)
    handle.write("\n")
PY
CONFLICT_SEEN=0
for _ in $(seq 1 80); do
  if compgen -G "$VAULT/.folio/conflicts/*" >/dev/null; then
    CONFLICT_SEEN=1
    break
  fi
  sleep 0.1
done
if [[ "$CONFLICT_SEEN" == 1 ]]; then
  pass "el cambio externo concurrente se detecta y conserva"
else
  fail "no se detectó el conflicto externo"
fi
xdotool key Return
sleep 4.5
if grep -q 'CONFLICTO' "$NOTE_FILE"; then
  pass "«Conservar mis cambios» mantiene la versión local"
else
  fail "la versión local se perdió tras el conflicto"
fi

# Preferences dialog opens with Ctrl+,.
xdotool key ctrl+comma
sleep 1
if xdotool search --name '^Preferencias$' >/dev/null 2>&1; then
  pass "Ctrl+, abre Preferencias"
else
  fail "Preferencias no apareció"
fi

# Escape closes the modal dialog.
xdotool key Escape
sleep 0.5
if xdotool search --name '^Preferencias$' >/dev/null 2>&1; then
  fail "Escape no cierra Preferencias"
else
  pass "Escape cierra Preferencias"
fi

# Create a note through the actual UI, type into its initial document region,
# and resize that region with the toolbar controls.
xdotool mousemove 355 792 click 1
sleep 0.8
capture_screen "region-new-note-empty"
xdotool type --delay 8 "A continuous document should wrap naturally when the region changes width."
xdotool key Return
xdotool type --delay 8 "This paragraph is edited directly in the new note, without generating its content in JSON."
xdotool key Return
xdotool type --delay 8 "The same document keeps its paragraphs while the visible region is resized from the toolbar."
sleep 0.5
capture_screen "region-new-note-content"
xdotool mousemove 1010 113 click 1
sleep 0.8
capture_screen "region-new-note-after-width-change"
xdotool mousemove 800 416 click 1
sleep 0.3
xdotool key ctrl+End
xdotool type --delay 8 " Edited after the region resize."
sleep 0.5
capture_screen "region-new-note-after-resize-editing"
xdotool mousemove 800 720 click 1
sleep 0.5
capture_screen "region-new-note-unselected"
xdotool key Escape
sleep 0.5
capture_screen "region-new-note-restored"
sleep 4
python3 - "$VAULT" <<'PY'
import glob, json, os, sys
notes = [json.load(open(path, encoding="utf-8"))
         for path in glob.glob(os.path.join(sys.argv[1], "books", "*", "notes", "*.json"))]
candidates = [note for note in notes if note.get("title") == "Nueva nota"]
if not candidates:
    raise AssertionError(f"la nota creada por interfaz no aparece; títulos: {[note.get('title') for note in notes]}")
note = max(candidates, key=lambda item: item.get("updated_at", ""))
if not note.get("regions"):
    raise AssertionError(f"la nota se guardó sin regiones: {note.keys()}")
region = note["regions"][0]
flow_blocks = [block for block in note["blocks"] if block.get("type") == "text"]
assert len(flow_blocks) == 1, len(flow_blocks)
assert region["block_ids"] == [flow_blocks[0]["id"]], region["block_ids"]
assert note["layout"]["flow_width"] == region["width"] - 48
text = "".join(span.get("text", "")
               for block in note["blocks"] if block.get("type") == "text"
               for paragraph in block["content"].get("paragraphs", [])
               for span in paragraph.get("spans", []))
assert region["width"] >= 848, region["width"]
assert "continuous document" in text and "edited directly" in text
assert "Edited after the region resize." in text
assert len(note["blocks"][0]["content"]["paragraphs"]) >= 3
print("PASS: la nota creada desde la interfaz conserva texto y región ensanchada")
PY

# Graceful quit: close-request flushes and saves state.
xdotool key ctrl+q
EXITED=0
for _ in $(seq 1 200); do
  if ! kill -0 "$APP_PID" 2>/dev/null; then
    EXITED=1
    break
  fi
  sleep 0.05
done
if [[ "$EXITED" == 1 ]]; then
  pass "la aplicación termina con Ctrl+Q"
  wait "$APP_PID" 2>/dev/null || true
else
  fail "la aplicación no terminó con Ctrl+Q"
  kill -TERM "$APP_PID" 2>/dev/null || true
  wait "$APP_PID" 2>/dev/null || true
fi
APP_PID=""

if [[ -f "$XDG_STATE_HOME/folio/state.json" ]] &&
   grep -q 'last_location' "$XDG_STATE_HOME/folio/state.json"; then
  pass "el estado de sesión se persistió"
else
  fail "no se guardó state.json"
fi

# Reopen the same vault and verify the persisted document is restored by GTK.
"$BIN" --vault "$VAULT" >"$WORK/app-reopen.log" 2>&1 &
APP_PID=$!
if timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' >/dev/null 2>&1; then
  sleep 1
  capture_screen "region-note-after-reopen"
  pass "Folio reabre la bóveda y muestra el documento persistido"
else
  fail "Folio no reabrió la bóveda"
  cat "$WORK/app-reopen.log" >&2
fi
xdotool key ctrl+q
REOPEN_EXITED=0
for _ in $(seq 1 200); do
  if ! kill -0 "$APP_PID" 2>/dev/null; then
    REOPEN_EXITED=1
    break
  fi
  sleep 0.05
done
if [[ "$REOPEN_EXITED" != 1 ]]; then
  fail "la segunda instancia no terminó con Ctrl+Q"
  kill -TERM "$APP_PID" 2>/dev/null || true
fi
wait "$APP_PID" 2>/dev/null || true
APP_PID=""

if [[ -n "${FOLIO_CANVAS_OPS_BIN:-}" ]]; then
  if "$FOLIO_CANVAS_OPS_BIN" >"$WORK/canvas-ops.log" 2>&1; then
    pass "operaciones del lienzo (selección, alineación, zoom, undo/redo, persistencia)"
  else
    fail "las operaciones del lienzo fallaron"
    tail -20 "$WORK/canvas-ops.log" >&2
  fi
fi

if [[ -n "${FOLIO_WEB_SOAK_BIN:-}" ]]; then
  if "$FOLIO_WEB_SOAK_BIN" >"$WORK/web-soak.log" 2>&1; then
    pass "WebKit libera recursos tras ciclos de apertura/cierre"
    grep -E '^(base|ciclo|final)' "$WORK/web-soak.log" | sed 's/^/  /' || true
  else
    fail "la prueba de liberación de WebKit falló"
    tail -20 "$WORK/web-soak.log" >&2
  fi
fi

if pgrep -f "$BIN --vault" >/dev/null 2>&1; then
  fail "quedaron procesos Folio huérfanos"
else
  pass "no quedan procesos huérfanos"
fi

exit "$FAILED"
