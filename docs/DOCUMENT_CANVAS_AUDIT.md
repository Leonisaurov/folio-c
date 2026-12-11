# Folio C 2.0 — Auditoría crítica del paradigma de notas libres

> Rama: `develop/document-canvas` (desde `v1.0.2`, etiqueta intacta).
> Fecha: 2026-12-11. Este documento contrasta cada afirmación con código,
> capturas reales (Xvfb privado) o eventos `xdotool`. Lo no implementado se
> dice pendiente: **no** se declara ninguna capacidad por la presencia de un
> botón o un documento de paridad anterior.

## Método (Etapa 0)

1. **Uso real**: `scripts/capture.sh` sobre bóvedas sintéticas (nota nueva
   vacía y nota rica con todos los tipos), con escenarios `xdotool`.
   Capturas base en `artifacts/visual/document-canvas/baseline/`.
2. **Código**: lectura de `src/ui/canvas.c`, `editor.c`, `window.c`,
   `src/layout/layout.c`, `src/core/model.h`, `src/store/repository.c`.
3. **Junie** (auditor independiente, `~/.local/bin/junie --task … --max-steps=8
   --output-format=json`): informe en `baseline/junie-baseline.json`. Sus
   afirmaciones se verificaron con evidencia propia antes de aceptarlas.
4. **Crítico adversarial modo A** sobre la propuesta de escritura inmediata:
   veredicto RECHAZAR tal como estaba; las condiciones se incorporaron al
   diseño (suelta sin arrastre en vez de pulsación, Escape que confirma solo
   en edición directa, bypass con modificadores, foco/selección al salir,
   cursor en el punto clicado).

## Hallazgos

### H1 · Escribir no es inmediato (crítica)

Una nota nueva nace con un bloque de texto en flujo **vacío e invisible**
(`src/store/repository.c:414` siembra el bloque; el texto en flujo no se
dibuja como tarjeta). La captura base `01-nota-nueva-vacia.png` es papel en
blanco: sin cursor, sin pista.

El clic simple (`src/ui/canvas.c:click_pressed`) selecciona o inicia
arrastre/marquee; **solo el doble clic** abre el editor de texto, y el doble
clic en vacío crea un bloque **libre** desconectado del documento. Verificado
con eventos reales: clic simple en el área principal + tecleo
(`02-nota-nueva-clic-y-tecleo.png`) ⇒ **0 caracteres en el JSON** de la nota.

Junie (P1, verificado con grep del JSON): «en (1), una persona nueva no
puede saber con confianza dónde ni cómo empezar a escribir».

**Corrección (Etapa 2, esta entrega)**: soltada sin arrastre y sin
modificadores sobre texto en flujo ⇒ editar en el punto; soltada bajo la
columna ⇒ editar el último texto (o crear uno en flujo); nota recién creada
⇒ abre ya en edición; placeholder «Empieza a escribir…» en el texto vacío en
flujo. Bloques libres conservan clic=seleccionar, doble=c editar.

### H2 · Composición binaria FLOW/FREE; sin ajuste de texto real (crítica)

`FPlacementKind` solo vale `FLOW|FREE` (`src/core/model.h:181`); el layout
apila una única columna midiendo cada bloque de forma independiente
(`src/layout/layout.c:255-303`). No existen flotante izquierda/derecha,
en línea, ancho completo como modo de participación ni incrustado con ajuste
alrededor, y el motor actual **no puede** producir reflujo de líneas
alrededor de un objeto: medir por bloque no fragmenta líneas. Simularlo con
cajas alrededor queda descartado por el encargo.

**Pendiente (Etapa 3)**: motor de texto con fragmentación de líneas por
intervalos libres (obstáculos rectangulares), anclajes y modalidades de
participación persistidas sin romper el esquema 1 (miembros en campos
top-level, precedente `groups`, `src/core/model.h:259-269`; nunca en
`placement` de un FLOW, que Rust puede reescribir perdiéndolo). Es el cambio
profundo del proyecto; esta entrega no lo toca y no lo afirma hecho.

### H3 · No hay regiones de documento (alta)

La nota tiene una sola columna (`layout.flow_width`); no hay marcos con
posición/tamaño/fondo propios, ni mover una región con su contenido, ni
múltiples documentos por canvas. La columna en flujo es el embrión (región
implícita 0). **Pendiente (Etapa 3–4)** con el mismo constraint de
persistencia de H2; prueba de compatibilidad añadida en `test_model`
(las claves top-level desconocidas `regions`/`groups` sobreviven al
round-trip, como ya ocurría con `groups`).

### H4 · No hay layouts contenedores (alta)

No existen contenedores vertical/horizontal/con scroll ni anidamiento; los
«grupos» mueven/redimensionan en conjunto pero no organizan. **Pendiente
(Etapa 5)** sobre el árbol de composición de la Etapa 3.

### H5 · Ruido visual (media)

Junie (P2/P3, confirmado en capturas): toolbar permanente de iconos sin
etiqueta visible compite con el lienzo vacío; la tarjeta de plugin dice
«Cargando plugin…» sin indicar estado final; bloques con bordes de tarjeta
conviven con texto en flujo sin marco. Mitigado en esta entrega solo el
placeholder de escritura (H1). La limpieza contextual completa (controles
solo al seleccionar/editar, por tipo) es **Etapa 6**, con auditoría Junie
propia; no se toca la toolbar en esta entrega.

### H6 · Arbitraje de gestos frágil y sin tests de gestos (alta)

Click y drag son gestos simultáneos sin exclusión; el orden entre ellos no
está garantizado (el propio código lo documenta en `canvas.c:1449,1526` y
deriva el press en `drag_begin`). `drag_update` ni siquiera comprobaba
`editor_active`. No hay ningún test con gestos reales sobre el canvas en
`tests/` (solo API directa y señales). `space_down` se escribe y nunca se
lee. Mitigado en esta entrega: decisión en la soltada reutilizando el umbral
de arrastre existente, guarda `editor_active` en `drag_update`, y escenarios
`xdotool` versionados en `tools/visual-review/scenarios/` (integrarlos a la
suite `tests/e2e/run.sh` queda como trabajo de Etapa 7).

### H7 · Escape perdía el texto y el foco quedaba atrapado (alta)

Escape cancelaba descartando lo tecleado (`editor.c:402-404`), y ni commit
ni cancel devolvían foco al canvas — en bucle con H1, Supr/flechas quedaban
muertos tras editar. **Corregido en esta entrega**: en edición directa
Escape confirma, selecciona el bloque y devuelve el foco al dibujo; la
edición clásica (doble clic) conserva Escape=cancelar; confirmado por
Ctrl+Enter/foco en ambos casos.

### H8 · El cursor ignoraba el punto de clic (media)

`f_editor_begin` colocaba siempre el cursor al final (`editor.c:906-908`).
**Corregido en esta entrega**: el editor traduce el punto de soltada a un
`GtkTextIter` (`iter_at_location` en idle, a salvo de la asignación aún no
resuelta); si falla, se conserva el comportamiento anterior (final).

### H9 · Contenido recortado al abrir (media)

Junie (P2, confirmado en `03-nota-rica.png`): al abrir, bloques libres
quedan cortados por el borde derecho (se abre a 100 % sin encuadre), y el
bloque libre seed se solapa sobre tarjetas en flujo. El solape es semántica
del modelo (libre puede superponerse, z ordena); el encuadre inicial es
defecto de navegación. **Pendiente (Etapa 4)**: encuadrar/centrar región y
navegación entre regiones; no se toca en esta entrega.

### H10 · Compatibilidad de bóvedas (sin cambios en esta entrega)

Ningún campo nuevo en esta entrega: el JSON resultante conserva
`placement.kind="flow"` para el texto del documento y ningún campo extra.
Las bóvedas anteriores abren igual; las notas nuevas de 1.0.2 ya traían el
bloque sembrado. Para las fases futuras rige la regla de H2/H3 (top-level
versionado tipo `groups`, degradación documentada en Rust 1.0.2: preserva
lo desconocido, lo ignora).

## Estado por etapas del encargo

| Etapa | Contenido | Estado |
|---|---|---|
| 0 | Auditoría crítica + línea base visual + Junie | **Hecha** (este documento) |
| 1 | Fundamentos: regiones/modelo de composición | Diseño y compatibilidad probada; motor pendiente (H2/H3) |
| 2 | Escritura natural sin crear bloques a mano | **Esta entrega** (verificar §Evidencia) |
| 3 | Composición enriquecida y ajuste de texto real | Pendiente |
| 4 | Libertad espacial: multi-región, encuadre, guías | Pendiente (H9) |
| 5 | Layouts y plugins como ciudadanos | Pendiente (H4) |
| 6 | Interfaz contextual y fondos | Pendiente (H5) |
| 7 | Optimización y validación completa | Pendiente; tests del módulo tocado en esta entrega |

## Evidencia (Etapa 2 verificada)

Capturas en `artifacts/visual/document-canvas/` (Xvfb privado, 1280×820):

| Captura | Qué prueba | Contraste objetivo |
|---|---|---|
| `baseline/01-nota-nueva-vacia.png` | Antes: nota vacía = papel en blanco | — |
| `baseline/02-nota-nueva-clic-y-tecleo.png` | Antes: clic simple + tecleo | grep del JSON: 0 coincidencias |
| `baseline/03-nota-rica.png` | Antes: nota con todos los tipos | — |
| `after-placeholder/screenshot.png` | Después: nota existente vacía muestra «Empieza a escribir…» | lectura directa de la captura |
| `after-write/screenshot.png` | Después: clic simple + tecleo + Enter + Escape | grep: `"HolaDesdeElClick"` y `"Segundo parrafo tras Enter"` en el JSON, `placement.kind="flow"`, «Guardado» |
| `after-newnote/screenshot.png` | Después: botón «Nueva nota» + tecleo sin clic en el lienzo | grep: `"NotaNuevaDirecta"` en JSON flow |
| `after-selected/screenshot.png` | No-regresión: bloque libre sigue seleccionando con clic simple | sin editor abierto en la captura |
| `after-above/screenshot.png` | No-regresión: clic sobre el documento (lejos del texto FLOW) no abre editor ni crea bloques | marcador tecleado ausente del JSON (grep: 0), documento intacto |

Tests ejecutados (salidas reales): `ninja -C build` limpio;
`meson test -C build test_layout test_model` OK (incluye el nuevo
`/model/regions-groups`: `regions` top-level desconocido y `groups`
sobreviven dos round-trips); `meson test -C build e2e_ui` OK (77 s,
re-ejecutado tras el cierre del builder). `tcr` no existe en este entorno
(verificado: binario ausente), por lo que se usó ninja/meson directos.

Junie después (`junie-after.json`): sin P0/P1. P2 «contorno azul ambiguo»:
contrastado — es el estado *seleccionado* tras Escape (confirmar selecciona
el bloque y devuelve el foco al canvas); no hay caret porque ya no se está
editando, y un nuevo clic reabre. Se acepta como semántica documentada, no
como defecto nuevo, y se anota mejora posible para Etapa 6 (distinguir
selección de foco). P3 «la pista y el texto no coinciden verticalmente»:
contrastado — el placeholder está en la posición del bloque (arriba en la
nota reabierta); en `after-write` el fit centró la columna corta. Es el
comportamiento de encuadre preexistente (H9), no introducido aquí.

Desviaciones respecto al diseño inicial, declaradas por el builder y
contrastadas: (1) el camino «clic en la columna sin bloque» edita el texto
en flujo **más cercano en Y** solo dentro de una banda
(`max(48px/en pantalla, 32)` mundo) y crear texto nuevo exige columna sin
ningún bloque en flujo — revisión del crítico modo B: sin cota, un clic
sobre un documento largo editaba el último bloque o creaba uno
(`after-above/`). El clic de referencia de la línea base (mundo `(322,-46)`,
bloque `0..42`, escala 0.94 ⇒ banda ≈51) sigue dentro. (2) Los
escenarios terminan con Escape para confirmar antes de que `capture.sh`
cierre el proceso; sin él el texto vive solo en el buffer del editor.
Semántica de Escape resultante (determinista): en texto **en flujo**
Escape confirma al salir (entrada simple, doble o nota nueva); en texto
**libre** se conserva el cancelar clásico, que además restaura la
selección previa.
(3) Fix de un UAF preexistente en `open_note` (`window.c`): se duplicaban
`book_id`/`note_id` tras liberar los campos que los llamantes pasaban como
`self->book_id` — lo destapó la primera captura de nota nueva («libro …
no existe», nada persistido) y quedó corregido antes de verificar.

Veredicto del crítico modo B (ronda 2): **APROBAR CON CONDICIONES**, sin
hallazgos CONFIRMADO nuevos. Deuda aceptada y registrada: la banda de
«cercanía» del clic crece en pantalla por encima de ×1.5 (128 px a ×4) por
la fórmula acordada; el empate entre dos textos equidistantes se resuelve
por orden documental; en texto en flujo Escape siempre confirma (no hay
cancelar en ese modo); dos sospechas `incierto` preexistentes quedan
abiertas para una ronda futura — `delete_selection` durante una edición no
commitea antes de borrar, y un cursor pendiente de una sesión anterior no
se limpia al empezar otra sin punto (inocuo por la guarda de bloque).
