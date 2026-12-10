#!/usr/bin/env python3
"""Generate a vault with N flow text blocks for performance measurement."""
import json
import os
import subprocess
import sys
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VAULT = sys.argv[1]
COUNT = int(sys.argv[2])
BIN = os.path.join(ROOT, "build", "src", "folio")

os.makedirs(VAULT, exist_ok=True)
subprocess.run([BIN, "vault", "init", VAULT, "--name", "Perf"],
               check=True, capture_output=True)

book_id = str(uuid.uuid4())
book = os.path.join(VAULT, "books", "2026-01-01_perf")
os.makedirs(os.path.join(book, "notes"), exist_ok=True)
open(os.path.join(book, "book.toml"), "w").write(f"""schema = 1
id = "{book_id}"
title = "Perf"
kind = "manual"
created_at = "2026-01-01T10:00:00+01:00"
updated_at = "2026-01-01T10:00:00+01:00"
sort = "manual"
""")


def para(text):
    return {"style": "body", "align": "left", "indent": 0, "checked": None,
            "lang": None, "spans": [{"text": text, "marks": []}]}


blocks = []
for i in range(COUNT):
    blocks.append({
        "id": str(uuid.uuid4()),
        "type": "text",
        "placement": {"kind": "flow"},
        "content": {"paragraphs": [
            para(f"Bloque de rendimiento {i} con texto suficiente para medir "
                 f"layout y pintado en el lienzo de Folio."),
            para("Segundo párrafo del bloque de medición."),
        ]},
    })

note = {
    "schema": 1,
    "id": str(uuid.uuid4()),
    "title": f"Perf {COUNT}",
    "created_at": "2026-01-01T10:00:00+01:00",
    "updated_at": "2026-01-01T10:00:00+01:00",
    "layout": {"mode": "flow", "flow_width": 720, "background": "paper",
               "show_grid": False},
    "blocks": blocks,
}
note_id = note["id"]
open(os.path.join(book, "notes", f"V00000000000_{note_id}.json"), "w").write(
    json.dumps(note))
print(f"vault {VAULT} with {COUNT} blocks")
