#!/usr/bin/env bash
# End-to-end UI test in a private Xvfb display.
# It drives the real GTK app with xdotool and checks both the visible state
# and the files persisted on disk.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${FOLIO_BIN:-$ROOT/build/src/folio}"
WORK="$(mktemp -d "$(dirname "$(dirname "$BIN")")/e2e-XXXXXX")"
EVIDENCE_DIR="${FOLIO_E2E_EVIDENCE_DIR:-}"
E2E_IMAGE="${FOLIO_E2E_IMAGE:-$ROOT/artifacts/visual/document-canvas/baseline/03-nota-rica.png}"
CLIPBOARD_BIN="${FOLIO_E2E_CLIPBOARD_BIN:-}"
CLIPBOARD_MODE="${FOLIO_E2E_CLIPBOARD_MODE:-texture}"
MIME_ONLY="${FOLIO_E2E_MIME_ONLY:-0}"
if [[ -n "$EVIDENCE_DIR" && "$EVIDENCE_DIR" != /* ]]; then
  EVIDENCE_DIR="$ROOT/$EVIDENCE_DIR"
fi
[[ -f "$E2E_IMAGE" ]] || { printf 'Missing E2E image: %s\n' "$E2E_IMAGE" >&2; exit 1; }
DISPLAY_NUM=$((40 + RANDOM % 100))
RUNTIME="$WORK/runtime"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"
export DISPLAY=":$DISPLAY_NUM"
export XDG_RUNTIME_DIR="$RUNTIME"
export XDG_STATE_HOME="$WORK/state"
export XDG_CONFIG_HOME="$WORK/config"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
if [[ -n "$EVIDENCE_DIR" ]]; then
  export FOLIO_FRAME_LOG="$WORK/frame.log"
  : >"$FOLIO_FRAME_LOG"
fi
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
  local window_id
  window_id="$(xdotool search --onlyvisible --name '^Folio$' 2>/dev/null | head -n 1 || true)"
  if [[ -z "$window_id" ]]; then
    fail "no se encontró la ventana Folio para capturar $name"
    return 1
  fi
  xwd -display "$DISPLAY" -id "$window_id" -silent -out "$raw"
  magick "$raw" "$EVIDENCE_DIR/$name.png"
  rm -f "$raw"
}

cleanup() {
  if [[ -n "${CLIPBOARD_PID:-}" ]] && kill -0 "$CLIPBOARD_PID" 2>/dev/null; then
    kill -TERM "$CLIPBOARD_PID" 2>/dev/null || true
    wait "$CLIPBOARD_PID" 2>/dev/null || true
  fi
  if [[ -n "${APP_PID:-}" ]] && kill -0 "$APP_PID" 2>/dev/null; then
    kill -TERM "$APP_PID" 2>/dev/null || true
    wait "$APP_PID" 2>/dev/null || true
  fi
  if [[ -n "${XVFB_PID:-}" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/app.log" ]]; then
    cp "$WORK/app.log" "$EVIDENCE_DIR/e2e-app.log"
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/app-reopen.log" ]]; then
    cp "$WORK/app-reopen.log" "$EVIDENCE_DIR/e2e-app-reopen.log"
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/app-mime-reopen.log" ]]; then
    cp "$WORK/app-mime-reopen.log" "$EVIDENCE_DIR/e2e-app-mime-reopen.log"
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/clipboard.log" ]]; then
    cp "$WORK/clipboard.log" "$EVIDENCE_DIR/clipboard.log"
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/frame.log" ]]; then
    cp "$WORK/frame.log" "$EVIDENCE_DIR/e2e-frame.log"
  fi
  if [[ -n "$EVIDENCE_DIR" && -f "$WORK/copied-selection.txt" ]]; then
    cp "$WORK/copied-selection.txt" "$EVIDENCE_DIR/copied-selection.txt"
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

assert_saved_image_width() {
  python3 - "$VAULT" "$1" <<'PY'
import glob, json, os, sys, time
root, stage = sys.argv[1:]
deadline = time.monotonic() + 3.0
width = None
while time.monotonic() < deadline:
    notes = [json.load(open(path, encoding="utf-8"))
             for path in glob.glob(os.path.join(root, "books", "*", "notes", "*.json"))]
    candidates = [note for note in notes if note.get("title") == "Nueva nota"]
    if candidates:
        note = max(candidates, key=lambda item: item.get("updated_at", ""))
        images = [block for block in note.get("blocks", [])
                  if block.get("type") == "image"]
        if images:
            width = images[0].get("composition", {}).get("width")
            if width is not None and width > 240:
                break
    time.sleep(0.1)
if width is None or width <= 240:
    raise AssertionError(f"image width after {stage}: {width}")
print(f"PASS: image width {width:g} after {stage}")
PY
}

assert_mime_image_saved() {
  python3 - "$VAULT" "$1" <<'PY'
import glob, json, os, sys, time
root, stage = sys.argv[1:]
deadline = time.monotonic() + 3.0
image = None
while time.monotonic() < deadline:
    notes = [json.load(open(path, encoding="utf-8"))
             for path in glob.glob(os.path.join(root, "books", "*", "notes", "*.json"))]
    candidates = [note for note in notes if note.get("title") == "Nueva nota"]
    if candidates:
        note = max(candidates, key=lambda item: item.get("updated_at", ""))
        images = [block for block in note.get("blocks", [])
                  if block.get("type") == "image"]
        if images:
            image = images[0]
            break
    time.sleep(0.1)
if image is None:
    raise AssertionError(f"no image block persisted after {stage}")
text_blocks = [block for block in note.get("blocks", [])
               if block.get("type") == "text"]
anchor = image.get("composition", {}).get("anchor", {})
assert text_blocks and anchor.get("block_id") == text_blocks[0].get("id"), image
print(f"PASS: MIME-only image anchored and persisted after {stage}")
PY
}

assert_render_measurement_match() {
  python3 - "$WORK/app-reopen.log" <<'PY'
import re, sys
measurements, draws = {}, {}
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    match = re.search(r"text-(measure|draw) p=(\d+) lines=(\d+)", line)
    if not match:
        continue
    phase, paragraph, lines = match.group(1), int(match.group(2)), int(match.group(3))
    if phase == "measure":
        measurements.setdefault(paragraph, lines)
    else:
        draws.setdefault(paragraph, []).append(lines)
assert set(range(6)).issubset(measurements), measurements
for paragraph in range(6):
    assert draws.get(paragraph), (paragraph, draws)
    assert all(lines == measurements[paragraph] for lines in draws[paragraph]), (
        paragraph, measurements[paragraph], draws[paragraph])
print("PASS: Pango measurement and drawing line counts match after reopen")
PY
}

FOLIO_DEBUG_CANVAS=1 "$BIN" --vault "$VAULT" >"$WORK/app.log" 2>&1 &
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
# Paste a real screenshot through GDK while editing; the image must anchor at
# the text caret and the editor must remain live around its exclusion.
if [[ -z "$CLIPBOARD_BIN" || ! -x "$CLIPBOARD_BIN" ]]; then
  fail "no se configuró el proveedor GDK de imágenes para el portapapeles"
  exit 1
fi
if [[ "$CLIPBOARD_MODE" == "mime" ]]; then
  "$CLIPBOARD_BIN" --mime-image "$E2E_IMAGE" >"$WORK/clipboard.log" 2>&1 &
  CLIPBOARD_READY="clipboard MIME image/png ready"
else
  "$CLIPBOARD_BIN" "$E2E_IMAGE" >"$WORK/clipboard.log" 2>&1 &
  CLIPBOARD_READY="clipboard texture ready"
fi
CLIPBOARD_PID=$!
for _ in $(seq 1 50); do
  if grep -q "$CLIPBOARD_READY" "$WORK/clipboard.log"; then
    break
  fi
  sleep 0.1
done
grep -q "$CLIPBOARD_READY" "$WORK/clipboard.log" || {
  fail "el proveedor de imagen no publicó el contenido"
  exit 1
}
if [[ "$CLIPBOARD_MODE" == "mime" ]]; then
  printf 'MIME provider: %s\n' \
    "$(grep -m1 'clipboard MIME image/png ready' "$WORK/clipboard.log")"
fi
xdotool mousemove 850 555 click 1
xdotool key End
xdotool key ctrl+v
sleep 2
capture_screen "image-writing-caret-before"
if [[ "$MIME_ONLY" == 1 ]]; then
  assert_mime_image_saved "clipboard paste"
  xdotool key ctrl+q
  for _ in $(seq 1 200); do
    if ! kill -0 "$APP_PID" 2>/dev/null; then
      break
    fi
    sleep 0.05
  done
  wait "$APP_PID" 2>/dev/null || true
  APP_PID=""
  assert_mime_image_saved "close and save"
  "$BIN" --vault "$VAULT" >"$WORK/app-mime-reopen.log" 2>&1 &
  APP_PID=$!
  if ! timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' >/dev/null 2>&1; then
    fail "Folio no reabrió la imagen publicada como image/png"
    cat "$WORK/app-mime-reopen.log" >&2
    exit 1
  fi
  sleep 1
  capture_screen "mime-image-after-reopen"
  assert_mime_image_saved "reopen"
  xdotool key ctrl+q
  for _ in $(seq 1 200); do
    if ! kill -0 "$APP_PID" 2>/dev/null; then
      break
    fi
    sleep 0.05
  done
  wait "$APP_PID" 2>/dev/null || true
  APP_PID=""
  exit 0
fi
xdotool type --delay 8 " Writing continues "
sleep 0.3
capture_screen "image-writing-caret-middle"
xdotool type --delay 8 "while the image is floating."
sleep 0.5
capture_screen "image-floating-right-editing"
# Drag-select continuously from text before the object to text after it.
xdotool mousemove 590 460 mousedown 1
sleep 0.2
xdotool mousemove 950 620
sleep 0.3
xdotool mouseup 1
sleep 0.3
capture_screen "image-text-selection-through-float"
xdotool key ctrl+c
sleep 0.3
COPY_TEXT=""
if COPY_TEXT=$("$CLIPBOARD_BIN" --read-text 2>"$WORK/clipboard-read.log"); then
  if [[ "$COPY_TEXT" == *"continuous document should wrap naturally"* &&
        "$COPY_TEXT" == *"Writing continues while the image is floating."* &&
        "$COPY_TEXT" == *"resized from the toolbar."* ]]; then
    pass "Ctrl+C copia la selección continua antes y después de la imagen"
  else
    fail "Ctrl+C no conservó la selección a ambos lados de la imagen"
    printf 'clipboard text: %s\n' "$COPY_TEXT" >&2
  fi
else
  fail "no se pudo leer el texto copiado desde el portapapeles"
  cat "$WORK/clipboard-read.log" >&2
fi
printf '%s' "$COPY_TEXT" >"$WORK/copied-selection.txt"
# Select the image and exercise its contextual composition controls.
xdotool mousemove 1080 630 click 1
sleep 0.5
capture_screen "image-selected"
xdotool mousemove 765 75 click 1
sleep 0.7
capture_screen "image-floating-left"
xdotool mousemove 779 659 mousedown 1
sleep 0.5
xdotool mousemove 791 671
sleep 0.3
capture_screen "image-resize-frame-01"
xdotool mousemove 806 685
sleep 0.3
capture_screen "image-resize-frame-02"
xdotool mousemove 820 699
sleep 0.5
xdotool mouseup 1
sleep 0.5
capture_screen "image-resized-left"
assert_saved_image_width "resize"
xdotool mousemove 650 590 mousedown 1
sleep 0.2
xdotool mousemove 725 600
sleep 0.2
capture_screen "image-move-frame-01"
xdotool mousemove 810 610
sleep 0.2
capture_screen "image-move-frame-02"
xdotool mousemove 885 620
sleep 0.2
capture_screen "image-move-frame-03"
xdotool mousemove 950 630
sleep 0.4
xdotool mouseup 1
sleep 0.5
capture_screen "image-moved-across-region"
assert_saved_image_width "move"
xdotool mousemove 865 75 click 1
sleep 0.7
capture_screen "image-floating-right-moved"
capture_screen "image-floating-right-selected"
xdotool mousemove 985 75 click 1
sleep 0.7
capture_screen "image-full-width"
xdotool mousemove 865 75 click 1
sleep 0.7
capture_screen "image-floating-right-restored"
# Resize before returning to text so the click uses the current composition.
xdotool mousemove 558 114 click 1
sleep 0.8
capture_screen "region-new-note-after-width-change"
# Paste at the document end while the image is floating. This point is inside
# the visible text block after the width change, not on the overlapping image.
xdotool mousemove 600 500 click 1
sleep 0.3
xdotool key ctrl+End
sleep 0.2
xdotool key Return
sleep 0.2
xdotool key ctrl+v
sleep 0.5
capture_screen "image-text-paste-after-float"
xdotool key ctrl+Home
xdotool type --delay 8 "CARET-START "
sleep 0.5
capture_screen "caret-resumed-after-float"
xdotool mousemove 1240 750 click 1
sleep 0.5
capture_screen "image-unselected"
xdotool key Escape
sleep 0.5
capture_screen "region-new-note-restored"
sleep 4
python3 - "$VAULT" "$WORK/app.log" "$WORK/clipboard.log" \
    "$WORK/copied-selection.txt" "$EVIDENCE_DIR" <<'PY'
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
assert region.get("auto_height") is True, region
text_blocks = [block for block in note["blocks"] if block.get("type") == "text"]
image_blocks = [block for block in note["blocks"] if block.get("type") == "image"]
if len(text_blocks) != 1:
    print("--- text block diagnostic ---")
    for block in text_blocks:
        paragraphs = block.get("content", {}).get("paragraphs", [])
        print(block["id"], block.get("placement"),
              ["".join(span.get("text", "") for span in paragraph.get("spans", []))
               for paragraph in paragraphs])
assert len(text_blocks) == 1, len(text_blocks)
if len(image_blocks) != 1:
    for path in sys.argv[2:]:
        print(f"--- {path} ---")
        try:
            print("".join(open(path, encoding="utf-8", errors="replace").readlines()[-80:]))
        except OSError as error:
            print(error)
assert len(image_blocks) == 1, len(image_blocks)
assert not (image_blocks[0]["content"].get("caption") or "").strip()
flow_blocks = [block for block in note["blocks"]
               if block.get("placement", {}).get("kind") == "flow"]
flow_ids = {block["id"] for block in flow_blocks}
region_ids = set(region["block_ids"])
note_ids = {block["id"] for block in note["blocks"]}
if (not flow_ids.issubset(region_ids) or
        text_blocks[0]["id"] not in region_ids or
        image_blocks[0]["id"] not in region_ids or
        not region_ids.issubset(note_ids)):
    print("--- region membership diagnostic ---")
    print("region:", region["block_ids"])
    print("flow:", sorted(flow_ids))
    print("text placement:", text_blocks[0].get("placement"))
    print("image:", json.dumps(image_blocks[0], indent=2, ensure_ascii=False))
assert flow_ids.issubset(region_ids)
assert text_blocks[0]["id"] in region_ids
assert image_blocks[0]["id"] in region_ids
assert region_ids.issubset(note_ids)
assert note["layout"]["flow_width"] == region["width"] - 48
composition = image_blocks[0]["composition"]
if composition["mode"] != "float_right":
    print("--- selected-object/mode diagnostics ---")
    print("".join(open(sys.argv[2], encoding="utf-8", errors="replace").readlines()[-100:]))
assert composition["mode"] == "float_right", composition
assert composition["width"] < note["layout"]["flow_width"], composition
if composition["width"] <= 240:
    print("--- resize diagnostics ---")
    print("".join(open(sys.argv[2], encoding="utf-8", errors="replace").readlines()[-100:]))
assert composition["width"] > 240, composition
if (image_blocks[0].get("placement", {}).get("kind") != "flow" or
        composition.get("position") != "relative"):
    print("--- persisted image block ---")
    print(json.dumps(image_blocks[0], indent=2, ensure_ascii=False))
assert image_blocks[0].get("placement", {}).get("kind") == "flow"
assert composition.get("position") == "relative"
assert composition["anchor"]["block_id"] == text_blocks[0]["id"]
assert composition["anchor"]["after"] is False
assert composition["anchor"]["paragraph"] < len(
    text_blocks[0]["content"]["paragraphs"])
anchor_paragraph = text_blocks[0]["content"]["paragraphs"][
    composition["anchor"]["paragraph"]]
anchor_text = "".join(span.get("text", "")
                       for span in anchor_paragraph.get("spans", [])).encode()
anchor_offset = composition["anchor"]["byte_offset"]
inserted = " Writing continues while the image is floating.".encode()
assert anchor_text[anchor_offset:anchor_offset + len(inserted)] == inserted
text = "\n".join("".join(span.get("text", "")
                        for span in paragraph.get("spans", []))
                  for block in note["blocks"] if block.get("type") == "text"
                  for paragraph in block["content"].get("paragraphs", []))
if region["width"] < 848:
    print("--- app log (composition/selection diagnostics) ---")
    print("".join(open(sys.argv[2], encoding="utf-8", errors="replace").readlines()[-100:]))
assert region["width"] >= 848, region["width"]
assert "A continuous" in text and "edited directly" in text and "The same document" in text, text
assert text.count("A continuous document") == 1, text
assert text.count("This paragraph is edited directly") == 2, text
assert text.count("continuous document should wrap naturally") == 2, text
assert text.count("Writing continues while the image is floating.") == 2, text
assert text.count(
    "The same document keeps its paragraphs while the visible region is resized "
    "from the toolbar.") == 2, text
paragraph_text = text.splitlines()
assert paragraph_text[0].startswith("CARET-START A continuous document"), paragraph_text
print("PASS: el clic en texto reubica el caret tras mover y redimensionar el float")
assert paragraph_text[2].endswith("toolbar."), paragraph_text
assert paragraph_text[3].startswith(
    "continuous document should wrap naturally"), paragraph_text
copied_selection = open(sys.argv[4], encoding="utf-8").read()
assert copied_selection, "clipboard selection is empty"
assert copied_selection.endswith("resized from the toolbar."), copied_selection
assert text.endswith(copied_selection), (
    text[-len(copied_selection) - 30:], copied_selection)
assert "Writing continues while the image is floating." in text
assert len(note["blocks"][0]["content"]["paragraphs"]) >= 6
if sys.argv[5]:
    os.makedirs(sys.argv[5], exist_ok=True)
    with open(os.path.join(sys.argv[5], "note-state.json"), "w",
              encoding="utf-8") as state_file:
        json.dump(note, state_file, ensure_ascii=False, indent=2)
print("PASS: la nota conserva texto, anclaje flotante, imagen y región ensanchada")
PY

# Real UI interaction: add two independent document regions and free text.
xdotool mousemove 600 500 click 1
sleep 0.3
xdotool key ctrl+alt+n
sleep 0.6
capture_screen "spatial-region-02-created"
xdotool type --clearmodifiers --delay 12 \
  "SEGUNDO DOCUMENTO ESPACIAL. Texto independiente con contenido propio."
xdotool key Return
xdotool type --clearmodifiers --delay 12 \
  "La segunda región conserva su membresía y ancho propios."
sleep 0.6
capture_screen "spatial-region-02-written"
xdotool mousemove 1222 519 mousedown 1
sleep 0.2
for i in $(seq 1 12); do
  xdotool mousemove $((1222 - i * 24)) $((519 + i * 2))
  sleep 0.02
done
xdotool mousemove 928 540
sleep 0.2
xdotool mouseup 1
sleep 0.5
capture_screen "spatial-region-02-resized-reflow"
xdotool mousemove 600 460 click 1
sleep 0.3

xdotool mousemove 580 750
sleep 0.2
xdotool key ctrl+alt+shift+n
sleep 0.6
capture_screen "spatial-region-03-created-below"
xdotool type --clearmodifiers --delay 12 \
  "TERCER DOCUMENTO ESPACIAL. Este texto no repite los anteriores."
xdotool key Return
xdotool type --clearmodifiers --delay 12 \
  "La tercera región se crea bajo el puntero después de desplazar la vista."
sleep 0.4
xdotool mousemove 660 428 mousedown 1
sleep 0.2
for i in $(seq 1 9); do
  xdotool mousemove $((660 - i * 5)) $((428 + i * 3))
  sleep 0.025
done
xdotool mousemove 615 458
sleep 0.15
capture_screen "spatial-region-03-snap-guide"
xdotool mouseup 1
sleep 0.5
capture_screen "spatial-region-03-moved-with-members"
xdotool mousemove 660 480 click 1
sleep 0.3
xdotool mousemove 1235 740
sleep 0.2
xdotool key ctrl+alt+t
sleep 0.4
xdotool type --clearmodifiers --delay 12 \
  "CONTENIDO LIBRE FUERA DE LAS TRES REGIONES."
sleep 0.5
xdotool key ctrl+alt+d
sleep 0.6
capture_screen "spatial-region-03-duplicated"
capture_screen "spatial-three-regions-and-free-content"
xdotool mousemove 900 500 click 1
sleep 0.3
xdotool key ctrl+alt+f
sleep 0.7
capture_screen "spatial-fit-all-content"
xdotool mousemove 830 500 mousedown 2
sleep 0.1
for i in $(seq 1 20); do
  xdotool mousemove $((830 + i * 2)) $((500 + i))
  sleep 0.02
done
sleep 0.2
xdotool mouseup 2
sleep 0.4
capture_screen "spatial-pan-mouse"
xdotool mousemove 800 500 keydown ctrl
for i in $(seq 1 8); do
  xdotool click 4
  sleep 0.02
done
for i in $(seq 1 8); do
  xdotool click 5
  sleep 0.02
done
xdotool keyup ctrl
sleep 0.5
capture_screen "spatial-zoom-anchored-pointer"
xdotool key ctrl+s
sleep 4
python3 - "$VAULT" "$EVIDENCE_DIR" <<'PY'
import glob, json, os, sys
notes = [json.load(open(path, encoding="utf-8"))
         for path in glob.glob(os.path.join(sys.argv[1], "books", "*", "notes", "*.json"))]
note = max((item for item in notes if item.get("title") == "Nueva nota"),
           key=lambda item: item.get("updated_at", ""))
regions = note.get("regions", [])
blocks = {block["id"]: block for block in note.get("blocks", [])}
assert len(regions) == 4, [region.get("id") for region in regions]
assert len({region["id"] for region in regions}) == 4
members = [block_id for region in regions for block_id in region["block_ids"]]
assert len(set(members)) == len(members), members
assert all(block_id in blocks for block_id in members)
def plain(block):
    paragraphs = block.get("content", {}).get("paragraphs", [])
    return "\n".join("".join(span.get("text", "")
                           for span in paragraph.get("spans", []))
                     for paragraph in paragraphs)
region_text = [[plain(blocks[block_id]) for block_id in region["block_ids"]
                if blocks[block_id].get("type") == "text"]
               for region in regions]
assert any("A continuous" in text for text in region_text[0]), region_text
assert any("SEGUNDO DOCUMENTO ESPACIAL" in text for text in region_text[1]), region_text
assert any("TERCER DOCUMENTO ESPACIAL" in text for text in region_text[2]), region_text
assert region_text[3] == region_text[2], (region_text[2], region_text[3])
assert regions[3]["id"] != regions[2]["id"]
assert regions[3]["block_ids"] != regions[2]["block_ids"]
assert regions[3]["x"] >= regions[2]["x"] + regions[2]["width"] + 96
assert regions[3]["y"] == regions[2]["y"]
assert regions[2]["x"] == regions[1]["x"], (regions[1], regions[2])
assert regions[1]["width"] < 600, regions[1]["width"]
free = [block for block in blocks.values()
        if block.get("type") == "text" and
        block.get("placement", {}).get("kind") == "free" and
        "CONTENIDO LIBRE FUERA" in plain(block)]
assert len(free) == 1, [plain(block) for block in free]
region_members = set(members)
assert free[0]["id"] not in region_members
assert all(region.get("width", 0) >= 208 and
           isinstance(region.get("x"), (int, float)) and
           isinstance(region.get("y"), (int, float)) for region in regions)
images = [block for block in blocks.values() if block.get("type") == "image"]
assert len(images) == 1 and images[0]["id"] in regions[0]["block_ids"]
if sys.argv[2]:
    with open(os.path.join(sys.argv[2], "spatial-note-state-before-reopen.json"),
              "w", encoding="utf-8") as state_file:
        json.dump(note, state_file, ensure_ascii=False, indent=2)
print("PASS: cuatro regiones, membresías, imagen y texto libre persistidos")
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
FOLIO_DEBUG_CANVAS=1 "$BIN" --vault "$VAULT" >"$WORK/app-reopen.log" 2>&1 &
APP_PID=$!
if timeout 60 xdotool search --sync --onlyvisible --name '^Folio$' >/dev/null 2>&1; then
  sleep 1
  capture_screen "region-note-after-reopen"
  xdotool mousemove 900 500 click 1
  sleep 0.3
  xdotool key ctrl+Page_Up
  sleep 0.6
  capture_screen "spatial-region-03-after-reopen"
  xdotool key ctrl+Page_Up
  sleep 0.6
  capture_screen "spatial-region-02-after-reopen"
  xdotool key ctrl+Page_Up
  sleep 0.6
  capture_screen "spatial-main-region-after-reopen"
  assert_render_measurement_match
  python3 - "$VAULT" "$EVIDENCE_DIR" <<'PY'
import glob, json, os, sys
notes = [json.load(open(path, encoding="utf-8"))
         for path in glob.glob(os.path.join(sys.argv[1], "books", "*", "notes", "*.json"))]
note = max((item for item in notes if item.get("title") == "Nueva nota"),
           key=lambda item: item.get("updated_at", ""))
assert len(note.get("regions", [])) == 4
if sys.argv[2]:
    before = json.load(open(os.path.join(sys.argv[2],
                                         "spatial-note-state-before-reopen.json"),
                            encoding="utf-8"))
    assert [region["id"] for region in note["regions"]] == [
        region["id"] for region in before["regions"]]
    for current, saved in zip(note["regions"], before["regions"]):
        for key in ("x", "y", "width", "height", "block_ids"):
            assert current[key] == saved[key], (key, current, saved)
print("PASS: geometría y membresías sobreviven cierre y reapertura")
PY
  pass "Folio restaura el viewport y dibuja las regiones persistidas"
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

if [[ -n "$EVIDENCE_DIR" ]]; then
  magick -delay 30 \
    "$EVIDENCE_DIR/image-writing-caret-before.png" \
    "$EVIDENCE_DIR/image-writing-caret-middle.png" \
    "$EVIDENCE_DIR/image-floating-right-editing.png" \
    "$EVIDENCE_DIR/image-text-selection-through-float.png" \
    -loop 0 "$EVIDENCE_DIR/image-writing-selection.gif"
  magick -delay 24 \
    "$EVIDENCE_DIR/image-resize-frame-01.png" \
    "$EVIDENCE_DIR/image-resize-frame-02.png" \
    "$EVIDENCE_DIR/image-resized-left.png" \
    "$EVIDENCE_DIR/image-move-frame-01.png" \
    "$EVIDENCE_DIR/image-move-frame-02.png" \
    "$EVIDENCE_DIR/image-move-frame-03.png" \
    "$EVIDENCE_DIR/image-moved-across-region.png" \
    -loop 0 "$EVIDENCE_DIR/image-resize-move-reflow.gif"
  magick -delay 70 \
    "$EVIDENCE_DIR/spatial-region-02-created.png" \
    "$EVIDENCE_DIR/spatial-region-02-written.png" \
    "$EVIDENCE_DIR/spatial-region-02-resized-reflow.png" \
    "$EVIDENCE_DIR/spatial-region-03-created-below.png" \
    "$EVIDENCE_DIR/spatial-region-03-snap-guide.png" \
    "$EVIDENCE_DIR/spatial-region-03-moved-with-members.png" \
    "$EVIDENCE_DIR/spatial-three-regions-and-free-content.png" \
    "$EVIDENCE_DIR/spatial-region-03-duplicated.png" \
    -loop 0 "$EVIDENCE_DIR/spatial-region-workflow.gif"
  magick -delay 80 \
    "$EVIDENCE_DIR/region-note-after-reopen.png" \
    "$EVIDENCE_DIR/spatial-region-03-after-reopen.png" \
    "$EVIDENCE_DIR/spatial-region-02-after-reopen.png" \
    "$EVIDENCE_DIR/spatial-main-region-after-reopen.png" \
    -loop 0 "$EVIDENCE_DIR/spatial-navigation-after-reopen.gif"
  cp "$FOLIO_FRAME_LOG" "$EVIDENCE_DIR/frame-timing.log"
  python3 - "$FOLIO_FRAME_LOG" "$EVIDENCE_DIR/timing-summary.txt" <<'PY'
import math, sys

frames = []
with open(sys.argv[1], encoding="utf-8") as source:
    for line in source:
        fields = line.split()
        if len(fields) != 13 or fields[0] != "frame":
            continue
        frames.append({
            "total": int(fields[2]),
            "layout": int(fields[3]),
            "draw": int(fields[4]),
            "composition": int(fields[5]),
            "event": int(fields[6]),
            "kind": fields[7],
            "activity": fields[8],
            "recomposed": int(fields[9]),
            "cached": int(fields[10]),
        })

def percentile(values, percentile):
    values = sorted(values)
    return values[max(0, math.ceil(percentile * len(values)) - 1)]

def summary(values):
    if not values:
        return "n=0"
    return "n={} p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms".format(
        len(values), *(percentile(values, p) / 1000.0
                       for p in (0.50, 0.95, 0.99)))

lines = [f"frames={len(frames)}",
         "Durations are CPU time in the GTK draw callback; compositor/presentation is not measured."]
for name, key, predicate in (
    ("initial-composition", "composition", lambda f: f["kind"] == "initial"),
    ("incremental-composition", "composition", lambda f: f["kind"] == "incremental"),
    ("layout", "layout", lambda f: True),
    ("draw", "draw", lambda f: True),
    ("frame-total", "total", lambda f: True),
):
    values = [frame[key] for frame in frames
              if predicate(frame) and (key != "composition" or frame[key] > 0)]
    lines.append(f"{name}: {summary(values)}")
for activity in ("write", "region-move", "region-resize", "pan", "zoom"):
    selected = [frame for frame in frames if frame["activity"] == activity]
    lines.append(f"{activity}.frame-total: " +
                 summary([frame["total"] for frame in selected]))
    lines.append(f"{activity}.event-to-draw: " +
                 summary([frame["event"] for frame in selected
                          if frame["event"] >= 0]))
    composition = [frame["composition"] for frame in selected
                   if frame["composition"] > 0]
    if composition:
        lines.append(f"{activity}.composition: {summary(composition)}")
with open(sys.argv[2], "w", encoding="utf-8") as output:
    output.write("\n".join(lines) + "\n")
print("\n".join(lines))
PY
fi

exit "$FAILED"
