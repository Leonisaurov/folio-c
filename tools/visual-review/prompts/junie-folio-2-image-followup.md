Eres un auditor independiente de seguimiento para Folio C 2.0. No modifiques
archivos ni ejecutes comandos. Verifica las capturas nuevas; no repitas ni des
por válidas las conclusiones de una revisión previa sin contrastarlas.

## Capturas nuevas obligatorias

Lee cada imagen de este lote mediante la herramienta de imágenes:

- `artifacts/visual/runs/20261212T173205170567-folio-2-image-followup-final-653fe422/image-floating-left.png`
- `artifacts/visual/runs/20261212T173205779656-folio-2-image-followup-final-fff43c95/image-floating-right-moved.png`
- `artifacts/visual/runs/20261212T173206454313-folio-2-image-followup-final-7893a056/image-floating-right-restored.png`
- `artifacts/visual/runs/20261212T173206998603-folio-2-image-followup-final-f2c0290b/image-full-width.png`
- `artifacts/visual/runs/20261212T173207663171-folio-2-image-followup-final-d365fa1b/image-floating-right-editing.png`
- `artifacts/visual/runs/20261212T173208291283-folio-2-image-followup-final-ba630549/image-text-selection-through-float.png`
- `artifacts/visual/runs/20261212T173208890075-folio-2-image-followup-final-d4e3a80c/image-selected.png`
- `artifacts/visual/runs/20261212T173209360299-folio-2-image-followup-final-285d15f9/image-unselected.png`
- `artifacts/visual/runs/20261212T173209778621-folio-2-image-followup-final-9ef2af31/image-resized-left.png`
- `artifacts/visual/runs/20261212T173210262698-folio-2-image-followup-final-fe008856/image-moved-across-region.png`
- `artifacts/visual/runs/20261212T173210757310-folio-2-image-followup-final-09bd78d3/image-writing-caret-before.png`
- `artifacts/visual/runs/20261212T173211187082-folio-2-image-followup-final-3400be0f/image-writing-caret-middle.png`
- `artifacts/visual/runs/20261212T173211669718-folio-2-image-followup-final-54f87b7e/region-note-after-reopen.png`

Este lote usa controles de composición etiquetados en el encabezado, no la fila
anterior de iconos ni un popover. Comprueba que se distinguen al seleccionar,
desaparecen al deseleccionar, no desplazan el canvas y no ocultan foco/cursor.
Evalúa además que la imagen pegada no muestre un caption temporal artificial,
que tenga una etiqueta accesible útil y que la reapertura respete modo,
proporción, anchura de región y anclaje.

## Revisión de los hallazgos COD anteriores

Lee `artifacts/visual/reports/review-folio-2-image-final.md` y contrasta sus
hallazgos COD-01/02/03 con las revisiones posteriores en:

- `src/layout/layout.c`
- `src/render/text.c`
- `src/ui/canvas.c`
- `src/ui/editor.c`
- `src/ui/window.c`
- `tests/unit/test_layout.c`
- `tests/unit/test_composition.c`
- `tests/e2e/run.sh`

Busca en particular: límites Y/altura en regiones fijas; offsets de objetos
posteriores después de floats anteriores; cambios de caret que invaliden solo
el dibujo y no la composición; coherencia del hit-test con el objeto y el
caret; y controles contextuales accesibles sin clipping.

Distingue claramente lo comprobado de lo inferido. Para cada riesgo da archivo,
línea/símbolo, condición de reproducción, severidad y una prueba objetiva que
lo confirme/refute. No declares rendimiento interactivo satisfactorio: las
mediciones p95/p99 completas siguen excediendo 16.67 ms y no hay input-to-display.
No declares compatibilidad funcional con Rust 1.0.2.

Entrega un `result` final no vacío, en español, con hallazgos positivos,
negativos y pendientes concretos.