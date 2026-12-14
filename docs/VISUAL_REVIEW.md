# Revisión visual

## Método

1. `scripts/capture.sh <bóveda> <salida> [escenario.sh]` arranca un **Xvfb
   privado** (nunca el DISPLAY del usuario), ejecuta la app, automatiza la
   interacción con `xdotool` y captura **la ventana** (no la raíz, para no
   incluir escritorio negro). Rechaza capturas negras: reintenta hasta que la
   imagen tenga contenido y falla si no lo consigue. Guarda `screenshot.png`,
   `app.log` y `metadata.txt`.
2. `tools/visual-review/visual_review.py record` copia la captura a
   `artifacts/visual/runs/<id>/`, calcula SHA-256, la deduplica contra el
   manifiesto y registra escenario, acciones, estado, resultado esperado,
   versión y resolución.
3. `visual_review.py compare --a antes.png --b despues.png` mide RMSE y
   píxeles distintos con ImageMagick y guarda la imagen de diferencia.
4. `visual_review.py review --scenario X` agrupa las capturas pendientes y las
   envía a Junie (o al comando configurado en `FOLIO_VISUAL_REVIEW_CMD`).

## Junie (JetBrains)

Junie **sí está disponible** en este entorno:

- Binario: `/root/.local/bin/junie` (fuera del `PATH` por defecto; se añade
  con `export PATH="$HOME/.local/bin:$PATH"`).
- Versión: **26.12.1 (4289.3)**, instalada por el propio entorno.
- Credenciales: ya configuradas en `~/.junie` (no se leen ni se muestran).
- Modelo usado en las pruebas: `junie-lite` (coste reportado 0 en
  esta cuenta).

### Uso no interactivo verificado

```sh
junie --task "Analiza la captura artifacts/visual/workspace/screenshot.png ..." \
  --model junie-lite --max-steps=8 --output-format=json --json-output-file=salida.json \
  --skip-update-check
```

El JSON devuelve `sessionId`, `taskName`, `result` (la respuesta en texto),
`changes` y `llmUsage` (modelo, llamadas, tokens, coste). También existen
`--input-format=json`, `--output-format=json-stream`, `--session-id`/`--resume`
para continuar una revisión, `--allowed-tools` y `--system-prompt`.

El adaptador marca `revisada` solo si el proceso devuelve cero y el JSON tiene
un `result` no vacío. Los IDs nuevos combinan microsegundos y sufijo aleatorio;
duplicados cuyo original está en `error` no se aceptan como revisión y pueden
volver a entrar en una sesión nueva.

### Capacidad de imágenes: comprobada experimentalmente

Se le pidió identificar una imagen con un rectángulo rojo a la izquierda y uno
azul a la derecha: respondió correctamente «rojo y azul, en ese orden». Por
tanto **puede analizar imágenes** abriéndolas con su herramienta de lectura.

Salvedad medida: en otra prueba con un PNG que contenía el texto
«VISION-42», afirmó que la imagen estaba en blanco. En una segunda revisión de
la pantalla de bienvenida sí describió correctamente los textos y botones.
Conclusión: es útil como revisor independiente, pero sus afirmaciones sobre
detalles finos deben contrastarse con comprobaciones objetivas (histogramas,
geometría, metadatos) y no se acepta un «no veo nada» como prueba de que la
captura esté mal sin verificar la imagen.

### Advertencia encontrada por Junie

En la primera revisión detectó que una captura era completamente negra. La
comprobación con ImageMagick lo confirmó (`mean=0`, un solo color): el script
esperaba a una ventana auxiliar de 1×1 y capturaba antes del primer fotograma.
Se corrigió el script; es un ejemplo real de por qué una revisión visual no
sustituye a la verificación objetiva, y viceversa.

### Límites

- No se ha verificado que el binario pueda recibir imágenes por otra vía que
  la lectura de archivos del proyecto.
- El coste reportado es 0 en esta cuenta, pero no se asume que lo sea siempre:
  las consultas se agrupan y se limitan con `--max-steps`.
- Solo se envían bóvedas de prueba y contenido sintético; nunca notas
  privadas ni credenciales.

## Estructura

```text
artifacts/visual/
├── manifest.json        # una entrada por captura registrada
├── runs/<fecha>-<esc>/  # capturas inmutables
├── latest/<esc>.png     # última captura de cada escenario
├── reports/             # comparaciones, prompts y respuestas del agente
└── baseline/            # referencias conservadas
```

Cada entrada del manifiesto asocia: fecha, versión del proyecto, escenario,
resolución, estado de la app, acciones realizadas, resultado esperado, hash de
la imagen, estado de revisión e informe del agente.

## Adaptador configurable

`FOLIO_VISUAL_REVIEW_CMD` permite usar Junie u otro proveedor sin cambiar el
sistema. Admite `{prompt}` (archivo con el prompt generado) y `{image}`
(ruta de la primera captura del lote). Ejemplo con Junie:

```sh
FOLIO_VISUAL_REVIEW_CMD='junie --task "$(cat {prompt})" --max-steps=8 \
  --output-format=json --json-output-file=/tmp/review.json --skip-update-check' \
  tools/visual-review/visual_review.py review --scenario workspace
```

## Revisiones realizadas (2026-12-09)

Junie revisó la pantalla de bienvenida y la ventana de trabajo. Hallazgos
objetivos y su estado:

| Hallazgo | Gravedad | Estado |
|---|---|---|
| Subtítulo de bienvenida con contraste insuficiente | media | Corregido (se quita `dim-label`, se usa texto normal) |
| Metadatos y textos secundarios demasiado pálidos | media | Corregido (clase `caption` sin `dim-label`) |
| Estado vacío del editor no explica qué hacer y deja activas acciones sin nota | media | Corregido (pila editor/vacío + controles deshabilitados) |
| Selección de libro no inequívoca | media | Corregido (clase `folio-active` persistente en la fila activa) |
| Fecha repetida en dos formatos bajo el libro diario | baja | Corregido (subtítulo «Diario») |
| Mensaje de lista vacía pegado al botón «Nueva nota» | baja | Corregido (fila de estado dentro de la lista) |
| Barra de herramientas con iconos ambiguos sin etiqueta accesible | media | Corregido parcialmente (tooltips + etiquetas accesibles) |

Las capturas posteriores a las correcciones se registran de nuevo para
verificar la evolución.

## Fase II (2026-12-09): Junie real

Junie 26.12.1 (JetBrains) revisó capturas reales. Hallazgos corregidos:
contraste de subtítulos y metadatos, estado vacío del editor, selección de
libro y de nota, fecha duplicada, mensaje de lista vacía y etiquetas
accesibles de la barra. Además se corrigieron el contraste del texto de código
y del placeholder de búsqueda, y la nota abierta ahora queda seleccionada en la
lista al arrancar (verificado por muestreo de píxeles: fondo azul claro
`rgb(195,217,245)` en la fila activa frente a `rgb(250,250,251)` del resto).

Falsos positivos comprobados con geometría del layout, no «arreglados» a
ciegas:

- «Recorte inferior del lienzo»: con `FOLIO_DEBUG_CANVAS=1` el último bloque
  termina en la pantalla y=609 sobre un viewport de 657 px; queda un margen de
  48 px. La captura no muestra recorte.
- «Título concatenado con metadatos»: el JSON de la bóveda de demostración
  contiene literalmente `"title": "Nota de bienvenidaEditadoPorXdotool"`; es
  dato de una prueba anterior, no un defecto de la UI.

Junie sigue siendo una fuente de hallazgos, no una certificación: en la misma
sesión afirmó que una imagen con texto estaba en blanco.

## Auditoría integral (2026-12-10)

Capturas nuevas en `artifacts/visual/audit-2026-12-10/` (workspace, selected,
editor, preferences) sobre una nota sintética con todos los tipos de bloque
(`tools/seed_audit_vault.py`, escenarios en `tools/visual-review/scenarios/`).
Informe de Junie: `artifacts/reviews/junie-visual-2026-12-10.json`.

Hallazgos y resolución:

- **Texto de flujo invisible (defecto propio, grave).** Al preparar la
  auditoría se confirmó que el texto de los bloques de flujo se pintaba con el
  color del papel (ningún código fijaba la tinta tras `cairo_paint`): en las
  capturas antiguas solo se veía el texto con marcas de código. Corregido
  fijando `theme.text` en `draw_text_block` antes de `f_text_draw`.
- **P2 Texto recortado en bloques libres (Junie).** Un bloque libre de texto
  con altura almacenada menor que su contenido recortaba la última línea.
  Corregido: el layout crece el alto libre de texto hasta el contenido medido
  (prueba `/layout/free-text-grows`); verificado en `selected/` nueva captura.
- **P2 Estado de interruptores en Preferencias (Junie).** Cuadrícula, guías y
  copias se mostraban como botones grises ambiguos. Ahora son `GtkSwitch`
  (activado en azul), verificado en la captura de preferencias.
- **P2 Editor inline «más pequeño» (Junie, no confirmado).** El editor fija su
  fuente a `15px × zoom` vía CSS (`editor.c:set_zoom`), igual que el lienzo a
  esa escala; la diferencia percibida en la captura está dentro de la
  medición. Se deja constancia y no se toca.
- **P3 Barra de herramientas densa (Junie).** Todos los botones tienen tooltip
  y etiqueta accesible en código (`build_toolbar_button`, `set_tooltip_text`);
  no confirmable desde una captura estática. Sin cambio.
- **P1 Bloque libre que tapa contenido (Junie).** Es la semántica del modelo
  (los bloques libres pueden solaparse y el usuario los mueve/apila por z);
  la nota de auditoría lo provoca a propósito. Sin cambio de producto.

Además, la auditoría destapó en la preparación dos defectos reales ya
corregidos: las imágenes con `external_path` no se cargaban (ahora se usan
como respaldo si el asset no resuelve) y la fila de cabecera de tabla no se
distinguía (ahora en negrita cuando `header=true`).

## Comparación perceptual

`visual_review.py compare` calcula RMSE, píxeles cambiados, SSIM, PHASH y
DSSIM. Ejemplo real antes/después del ajuste de selección: 1513 píxeles
cambiados, SSIM 0.0038, PHASH 0.094 → «perceptualmente igual» pero con cambios
localizados; la captura posterior (workspace12) confirma el fondo de selección.

## Auditoría final RC1 (2026-12-10)

Informe: `artifacts/reviews/junie-visual-rc1final.json`. Capturas:
`artifacts/visual/rc1-final/` (workspace, editor con barra de formato,
selección, preferencias, grupo, oscuro, 800×600 y `sequence.gif`).

Junie no encontró defectos altos. Hallazgos y resolución:

- **Media (resuelto)**: a 800×600 la barra de herramientas se recortaba por
  la derecha y el panel del editor desbordaba la ventana. Causas: toolbar
  sin desplazar, etiquetas de estado sin elipsar (un UUID de error fijaba
  el ancho mínimo) y la página vacía del stack (320 px). Corrección:
  toolbar en `GtkScrolledWindow` horizontal con contenido mínimo 0,
  etiquetas de estado y de la página vacía elipsadas/acotadas y
  `width-chars=4` en la entrada de título. Verificado con captura a
  800×600 posterior: papelera visible, toolbar desplazable y lienzo
  encuadrado por fit.
- **Baja (resuelto en parte)**: iconos fantasma de agrupación. El botón
  «Desagrupar» ahora solo existe visible cuando la selección es un grupo;
  «Agrupar»/«Alinear» quedan deshabilitados con el aspecto estándar de
  Adwaita (decisión: no ocultar comandos descubribles de la barra).
- **Baja (artefacto de entorno, sin cambio)**: en Preferencias Junie echó
  en falta título visible y separación. El diálogo sí tiene título
  («Preferencias»), márgenes de 18 px y es modal; en Xvfb sin window
  manager no hay barra de título que lo muestre. En un escritorio real el
  título se ve. Sin cambio de código.

Confirmados correctos por Junie: barra de formato legible sin solapes,
contorno y asa del grupo, tema oscuro coherente.

## Texto enriquecido 1.0.1 (Junie acotado)

Informe: `artifacts/reviews/junie-richtext-101.json`. Capturas:
`artifacts/visual/rc1-final/richtext/` (barra con Enlace/Color, popover
de colores y de enlace). Junie: etiquetas legibles, sin controles
cortados ni fantasma. Dos observaciones medias aceptadas como inherentes
al diseño (sin cambio de código): la barra ensancha el editor por encima
del bloque mientras se edita (cubre temporalmente contenido vecino, que
reaparece al confirmar) y los popovers tapan parte del texto mientras
están abiertos (patrón estándar, se cierran al aplicar).

## Hitos de fundamentos e integración de región Folio 2.0 (2026-12-11/12)

Capturas gráficas reales, generadas por `tests/e2e/run.sh` con Xvfb, en
`artifacts/visual/region-integration/`: nota creada desde la interfaz, editor
activo con cursor, región tras cambiar ancho, estado sin overlay y reapertura.
`region-width-reflow.gif` se compuso con esos frames reales antes/después.
La secuencia crea y escribe texto mediante eventos GTK, amplía la región de 768
a 848 px, continúa escribiendo, guarda, cierra y vuelve a abrir; el E2E comprueba
los datos guardados.
No se modificó manualmente el JSON de esa nota.

Observaciones propias contrastadas:

- El cambio de ancho invalida y recalcula el flujo; las capturas muestran los
  párrafos y el caret antes/después, pero no se ejecutó una comparación
  pixel-perfect ni se probó composición con exclusiones. El editor permanece
  GTK nativo para IME/portapapeles y el overlay crece durante edición sin
  cambiar la altura persistida de la región.
- La región se ve limpia sin el editor contextual; los controles de anchura
  están en la barra general y no se dibujan sobre cada bloque.
- En ese conjunto de capturas de la región inicial no había aún ajuste de
  imágenes; el hito posterior se documenta a continuación.
- Esa entrega tampoco incluía una revisión gráfica independiente de Junie.

## Composición enriquecida con imagen (2026-12-12)

Capturas recortadas a la ventana Folio real (1280×820), GIFs y metadatos
individuales en `artifacts/visual/region-image-integration/`. El lote incluye
float a ambos lados, ancho completo, edición activa, selección, movimiento,
resize y reapertura.

Junie Lite devolvió un resultado final de 6768 caracteres en
`artifacts/reviews/junie-folio-2-image-final-2026-12-12.json`; los 13 PNG del
lote están `revisada` en el manifiesto. El informe
`artifacts/visual/reports/review-folio-2-image-final.md` contiene la evaluación
visual positiva y tres hallazgos COD (Y/altura de floats en regiones fijas,
anclaje posterior a otros floats e invalidación por cambios de caret). El
auditor solo pudo abrir un fotograma por GIF y no ejecutó tests.

Después del informe se añadieron límites verticales para regiones de altura
fija, cálculo secuencial de anclajes con exclusiones previas y un callback de
caret que solo redibuja. Hay regresiones unitarias para el clamp y la Y del
cursor, pero esos cambios posteriores todavía no tienen una segunda auditoría
independiente; falta una E2E con dos floats en el mismo párrafo y otra con
región fija.

## Edición continua y composición tras reabrir (2026-12-14)

Capturas grandes (1280×820), logs y JSON sintético en
`artifacts/visual/folio-c-2-e2e-boundary-nav-2026-12-14/`; los dos GIFs reales
son `continuous-editing.gif` (7 frames) e `image-reflow.gif` (10 frames), ambos
a 960×615. Las tres capturas finales se registraron con hash en
`artifacts/visual/manifest.json` bajo `folio-c-2-final-edit-2026-12-14`.

Junie 26.12.1 revisó ese lote; el resultado disponible está en
`artifacts/reviews/junie-folio-c-2-visual-focus-review-2026-12-14.json`.
El registro original del manifiesto apuntaba a un `.md` que ya no existe; sus
referencias se actualizaron al informe JSON conservado. La revisión observó
que el resaltado no atraviesa la imagen, que el paste empieza en otro párrafo
y que la frase final parecía recortada. Contraste con evidencia:

- **Selección**: la imagen no es texto y no recibe resaltado; sí hay fragmentos
  resaltados antes y después. La E2E lee el clipboard desde un segundo cliente
  GTK y compara el rango exacto con el sufijo pegado y guardado, confirmando una
  única selección lógica a través del float.
- **Párrafo separado**: es intencional. La E2E envía `Return` antes de pegar y
  comprueba tanto el límite de párrafo como la identidad del texto copiado.
- **Recorte P1 informado por Junie**: no se reproduce en
  `region-note-after-reopen.png`; `toolbar.` está completo con margen visible.
  `note-state.json` conserva el mismo texto y la E2E lo verifica después de
  guardar/cerrar/reabrir.

La revisión es visual, y sus observaciones se contrastaron con el clipboard, el
JSON sintético y la E2E. No demuestra funcionamiento de regiones múltiples,
formatos enriquecidos de clipboard, bidi/IME extremos ni otros tipos de
objeto. La revisión adversarial amplia de 2026-12-14 agotó `--max-steps=8` y
quedó sin resultado; no se cuenta como auditoría terminada.
