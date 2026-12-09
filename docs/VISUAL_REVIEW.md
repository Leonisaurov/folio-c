# Revisión visual

## Método

1. `scripts/capture.sh <bóveda> <salida> [escenario.sh]` arranca un **Xvfb
   privado** (nunca el DISPLAY del usuario), ejecuta la app, automatiza la
   interacción con `xdotool` y guarda `screenshot.png`, `app.log` y
   `metadata.txt` (resolución, ventana, fecha, `xwininfo`).
2. `tools/visual-review/visual_review.py record` copia la captura a
   `artifacts/visual/runs/<id>/`, calcula SHA-256, la deduplica contra el
   manifiesto y registra escenario, acciones, estado, resultado esperado,
   versión y resolución.
3. `visual_review.py compare --a antes.png --b despues.png` usa ImageMagick
   para obtener RMSE, píxeles distintos y una imagen de diferencia.
4. `visual_review.py review --scenario X` construye el lote con las capturas
   pendientes y lo envía a un agente con visión si está configurado.

## Estructura

```text
artifacts/visual/
├── manifest.json        # una entrada por captura registrada
├── runs/<fecha>-<esc>/  # capturas inmutables
├── latest/<esc>.png     # última captura de cada escenario
├── reports/             # comparaciones, prompts y respuestas del agente
└── baseline/            # referencias que se quieran conservar
```

Cada entrada del manifiesto asocia: fecha, versión del proyecto, escenario,
resolución, estado de la app, acciones realizadas, resultado esperado, hash de
la imagen, estado de revisión y, si existe, informe del agente.

## Agente de revisión (Juni)

En este entorno **no existe** ningún binario `juni` ni CLI de agente con
visión (`command -v juni` no devuelve nada). No se inventa su interfaz.

La plantilla de revisión está lista en
`tools/visual-review/prompts/juni-review.md` (y la adversarial en
`juni-adversarial.md`). Cuando el agente esté disponible, se configura:

```sh
FOLIO_VISUAL_REVIEW_CMD='juni --prompt {prompt} --image {image}' \
  tools/visual-review/visual_review.py review --scenario canvas
```

El comando exacto deberá ajustarse a la CLI real cuando se conozca; el
adaptador no asume nada más.

## Comprobaciones objetivas realizadas

- La ventana existe y está `IsViewable` a 1280×820 (según `xwininfo`).
- La captura no está en blanco: histograma con fondo de papel, acento
  `#3584E4`, gris de texto y el rojo del trazo de dibujo.
- Interacciones verificadas: edición de título (autosave comprobado en el
  JSON), Ctrl+N, Ctrl+, (diálogo en el árbol X11), doble clic en web (procesos
  WebKit vivos).
- Capturas registradas con hash; las idénticas quedan marcadas como
  duplicadas para no revisarlas dos veces.

## Pendiente

- Revisión estética por un agente con visión cuando exista.
- Comparaciones antes/después con umbral perceptual para cada componente nuevo.
- Capturas de estados vacíos, errores, zoom extremo y modo oscuro.
