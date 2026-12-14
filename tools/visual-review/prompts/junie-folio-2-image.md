Actúa como auditor visual y técnico independiente de Folio C 2.0. No eres
coautor del cambio. No modifiques archivos, no ejecutes comandos y no presentes
como comprobado lo que solo infieras.

## Material visual obligatorio

Lee cada PNG de este lote Xvfb individual de una ventana Folio real de
1280×820 mediante la herramienta de imágenes; no deduzcas el estado de una
captura a partir de otra.

- `artifacts/visual/region-image-integration/image-floating-left.png`
- `artifacts/visual/region-image-integration/image-floating-right-moved.png`
- `artifacts/visual/region-image-integration/image-floating-right-restored.png`
- `artifacts/visual/region-image-integration/image-full-width.png`
- `artifacts/visual/region-image-integration/image-floating-right-editing.png`
- `artifacts/visual/region-image-integration/image-text-selection-through-float.png`
- `artifacts/visual/region-image-integration/image-selected.png`
- `artifacts/visual/region-image-integration/image-unselected.png`
- `artifacts/visual/region-image-integration/image-resized-left.png`
- `artifacts/visual/region-image-integration/image-moved-across-region.png`
- `artifacts/visual/region-image-integration/image-writing-caret-before.png`
- `artifacts/visual/region-image-integration/image-writing-caret-middle.png`
- `artifacts/visual/region-image-integration/region-note-after-reopen.png`

Compara flotante izquierdo, flotante derecho, ancho completo, edición activa,
texto seleccionado, seleccionado/deseleccionado y reapertura. Los GIFs reales están en
`artifacts/visual/region-image-integration/image-writing-selection.gif` y
`artifacts/visual/region-image-integration/image-resize-move-reflow.gif`.

Evalúa legibilidad, clipping, solapamiento, continuidad de línea, correspondencia
entre cursor/selección y el texto visible, consistencia al entrar/salir de
edición, ruido visual, ubicación de controles, foco y ergonomía. Indica si las
capturas muestran texto que continúa antes y después del objeto y si la imagen
no seleccionada presenta controles no pertinentes.

## Revisión adversarial del código

Lee las implementaciones concretas en:

- `src/layout/layout.c`
- `src/layout/text_composition.c`
- `src/render/text.c`
- `src/ui/canvas.c`
- `src/ui/editor.c`
- `src/ui/window.c`
- `tests/unit/test_layout.c`
- `tests/unit/test_composition.c`
- `tests/e2e/run.sh`

Intenta refutar estas garantías: la exclusión usa el mismo contenido y la misma
geometría que edición/render; Pango y GtkTextBuffer coinciden en offsets UTF‑8;
marcas GTK desplazan anclajes al editar; borrar el ancla no deja referencias
huérfanas; cambiar float↔ancho completo no conserva dimensiones incompatibles;
arrastrar/redimensionar no permite que el objeto reaparezca fuera de la región;
guardar/reabrir preserva el layout. Busca ciclos de layout, invalidación amplia,
índices espaciales incorrectos y callbacks GTK con firmas incompatibles.

Para cada hallazgo separa claramente: evidencia visible o de código, repro
concreto, gravedad, expectativa, observación y una prueba objetiva que pueda
confirmarlo o refutarlo. Distingue defectos comprobados de riesgos hipotéticos.
No declares compatibilidad funcional con Rust 1.0.2 ni rendimiento interactivo
completo: esos aspectos aún no tienen evidencia en este hito.

Entrega un informe conciso pero específico en español, incluyendo hallazgos
positivos y negativos y las limitaciones de lo que pudiste inspeccionar.