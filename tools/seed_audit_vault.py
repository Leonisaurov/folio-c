#!/usr/bin/env python3
"""Seed a rich audit vault: every block kind coexisting in one note."""
import json
import os
import subprocess
import sys
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VAULT = sys.argv[1]
BIN = os.path.join(ROOT, "build", "src", "folio")

os.makedirs(VAULT, exist_ok=True)
subprocess.run([BIN, "vault", "init", VAULT, "--name", "Auditoría"],
               check=True, capture_output=True)
subprocess.run(["bash", os.path.join(ROOT, "scripts",
                                     "install-example-plugins.sh"), VAULT],
               check=True, capture_output=True)

# A real PNG asset (external_path is enough for the canvas to draw it).
assets = os.path.join(VAULT, "assets")
os.makedirs(assets, exist_ok=True)
png = os.path.join(assets, "audit.png")
subprocess.run(["convert", "-size", "640x400", "gradient:#3584e4-#26a269",
                "-fill", "white", "-stroke", "none",
                "-draw", "circle 320,200 320,60",
                "-font", "DejaVu-Sans-Bold", "-pointsize", "42",
                "-gravity", "center", "-annotate", "0", "FOLIO",
                png], check=True)


def para(text, marks=None, style="body"):
    return {"style": style, "align": "left", "indent": 0, "checked": None,
            "lang": None,
            "spans": [{"text": text, "marks": marks or []}]}


def cell(text):
    return {"paragraphs": [para(text)]}


def text_block(block_id, text, free=None, marks=None):
    placement = {"kind": "flow"}
    if free:
        placement = {"kind": "free", "x": free[0], "y": free[1],
                     "w": free[2], "h": free[3], "z": 1}
    return {"id": block_id, "type": "text", "placement": placement,
            "content": {"paragraphs": [para(text, marks),
                                        para("Segundo párrafo de la nota "
                                             "de auditoría, con algo de "
                                             "longitud para el ajuste.")]}}


book_id = str(uuid.uuid4())
book = os.path.join(VAULT, "books", "2026-12-10_auditoria")
os.makedirs(os.path.join(book, "notes"), exist_ok=True)
open(os.path.join(book, "book.toml"), "w").write(f"""schema = 1
id = "{book_id}"
title = "Auditoría"
kind = "manual"
created_at = "2026-12-10T10:00:00+01:00"
updated_at = "2026-12-10T10:00:00+01:00"
sort = "manual"
""")

note_id = str(uuid.uuid4())
blocks = [
    text_block(str(uuid.uuid4()), "Nota de auditoría visual",
               marks=None),
    {"id": str(uuid.uuid4()), "type": "table",
     "placement": {"kind": "flow"},
     "content": {"rows": 4, "cols": 3, "header": True, "widths": [],
                 "cells": [{"row": r, "col": c,
                            "paragraphs": [para(text)]}
                           for r, texts in enumerate(
                               [["Día", "Hecho", "Estado"],
                                ["Lunes", "Diseño", "Hecho"],
                                ["Martes", "Implementación", "En curso"],
                                ["Miércoles", "Revisión", "Pendiente"]])
                           for c, text in enumerate(texts)]}},
    {"id": str(uuid.uuid4()), "type": "drawing",
     "placement": {"kind": "free", "x": 760, "y": 30, "w": 320,
                   "h": 180, "z": 2},
     "content": {"version": 1, "width": 320, "height": 180,
                 "background": "paper",
                 "strokes": [{"tool": "pen", "color": "#3584e4",
                              "width": 3,
                              "points": [[10, 150, 1, 0, 3],
                                           [80, 60, 1, 16, 3],
                                           [170, 110, 1, 32, 3],
                                           [260, 30, 1, 48, 3],
                                           [310, 90, 1, 64, 3]]}]}},
    {"id": str(uuid.uuid4()), "type": "image",
     "placement": {"kind": "free", "x": 760, "y": 230, "w": 320,
                   "h": 200, "z": 1},
     "content": {"asset": "", "alt": "Figura de auditoría",
                 "external_path": png, "width": 320, "height": 200}},
    {"id": str(uuid.uuid4()), "type": "web",
     "placement": {"kind": "flow"},
     "content": {"url": "https://example.org", "mode": "card",
                 "title": "Example Domain",
                 "description": "Ejemplo para filas de verificación."}},
    {"id": str(uuid.uuid4()), "type": "plugin",
     "placement": {"kind": "flow", "height": 120},
     "content": {"plugin": "org.folio.counter", "block": "counter",
                 "schema": 1, "state": {"count": 3, "title": "Contador"}}},
    {"id": str(uuid.uuid4()), "type": "audio",
     "placement": {"kind": "flow"},
     "content": {"asset": "", "title": "Entrevista (audio)", "duration_ms": 242000}},
    text_block(str(uuid.uuid4()), "Bloque libre superpuesto",
               free=(430, 230, 280, 110)),
]
note = {"schema": 1, "id": note_id, "title": "Auditoría integral",
        "created_at": "2026-12-10T10:00:00+01:00",
        "updated_at": "2026-12-10T10:00:00+01:00",
        "layout": {"mode": "flow", "flow_width": 720, "background": "paper",
                   "show_grid": False},
        "blocks": blocks}
path = os.path.join(book, "notes", f"V00000000000_{note_id}.json")
with open(path, "w") as handle:
    json.dump(note, handle, indent=2, ensure_ascii=False)
    handle.write("\n")
print(path)
