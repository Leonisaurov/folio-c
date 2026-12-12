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

`FPlacementKind` legado sigue valiendo `FLOW|FREE`; `layout.c` aún apila una
columna midiendo cada bloque independientemente. En esta continuación se
añadió el contrato opcional `FComposition` común a los bloques y una primitiva
Pango (`src/layout/text_composition.c`) que crea fragmentos con rangos UTF-8,
atributos, cursor y rectángulos de selección, además de calcular intervalos
contra varias exclusiones. Esto **todavía no produce ajuste en la aplicación**:
el canvas, `render/text.c` y `GtkTextView` no consumen el nuevo compositor y
no existe paridad visual mientras se edita.

**Parcial (Etapa 1/3)**: contrato/serialización/validación y el compositor
Pango tienen pruebas unitarias sintéticas. Pendiente conectar el árbol y el
reflujo incremental al render/editor existentes, validar selección/IME y
escritura continua con interacciones gráficas, e integrar imágenes como
primer objeto real. No se simula el ajuste con cuadros de texto separados.

### H3 · No hay regiones de documento (alta)

La nota todavía se dibuja como una sola columna. Ahora el modelo C puede
persistir `FDocumentRegion` (posición/tamaño, auto-altura, márgenes, padding,
miembros por ID, fondo, bloqueo y orden) y valida IDs/referencias únicas. No
hay aún render, movimiento conjunto, reflujo por ancho, duplicación ni
navegación de múltiples regiones en la app. El round-trip sintético C está
probado; compatibilidad funcional de edición con Rust antiguo no está
demostrada. **Parcial (Etapa 1); interacción y navegación pendientes (Etapa 4).**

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

### H10 · Compatibilidad de bóvedas

`composition` (dentro de cada bloque) y `regions` (top-level) son campos
aditivos experimentales en notas schema 1. Las pruebas actuales demuestran
round-trip y rechazo de referencias inválidas **en C**, no que Rust 1.0.2
pueda abrir, editar y reescribirlos preservándolos coherentemente. No se
declara compatibilidad funcional bidireccional ni se modifica el Rust original.
Hasta ejecutar ese oráculo con notas sintéticas, no usar las nuevas
estructuras en bóvedas personales ni guardar esas notas desde un lector
antiguo; la recuperación segura de los campos desconocidos sigue siendo una
puerta obligatoria de entrega.

## Estado por etapas del encargo

| Etapa | Contenido | Estado |
|---|---|---|
| 0 | Auditoría crítica + línea base visual + Junie | **Hecha** (este documento) |
| 1 | Fundamentos: regiones/modelo de composición | **Parcial**: modelo, validación y round-trip C; compatibilidad antigua pendiente |
| 2 | Escritura natural sin crear bloques a mano | Base `d672297`; avance de escritura inmediata ya verificado, no equivale a documento continuo |
| 3 | Composición enriquecida y ajuste de texto real | **Parcial**: geometría + Pango fragmentado probado; integración UI/editor pendiente |
| 4 | Libertad espacial: multi-región, encuadre, guías | Pendiente (H9) |
| 5 | Layouts y plugins como ciudadanos | Pendiente (H4) |
| 6 | Interfaz contextual y fondos | Pendiente (H5) |
| 7 | Optimización y validación completa | **Parcial**: suites 20/20 normal y ASan/UBSan; línea base de rendimiento, auditoría visual y validación de entrega pendientes |

## Evidencia del hito de fundamentos (2026-12-11)

`tests/unit/test_model` (26/26) y `tests/unit/test_composition` (9/9) pasan
con ASan/UBSan activos y `ASAN_OPTIONS=detect_leaks=0`, según D-014. Las suites
completas Meson pasan 20/20 tanto en `build-perf` (release) como en
`build-asan`. Incluyen serialización regional, referencias inválidas, anclajes
en límites UTF-8/grafema, tablas/celdas y schemas sobredimensionados,
intervalos múltiples, texto enriquecido, Pango RTL, caret/selección y avance
cuando una exclusión bloquea una línea completa. `test_store` comprueba además
que el rechazo por referencias inválidas, tamaño excedido o fallo de I/O no
altera bytes, timestamp ni el número de snapshots, y que 22 revisiones
sintéticas sobreviven al guardado sin poda automática. Si no puede prepararse
el snapshot previo, el guardado se aborta antes de reemplazar la nota; un fallo
de escritura retira el snapshot no confirmado.

La revisión adversarial de Junie está archivada en
`artifacts/reviews/junie-folio-2-composition-2026-12-11.json`,
`artifacts/reviews/junie-folio-2-followup-2026-12-11.json`,
`artifacts/reviews/junie-folio-2-followup-postfix-2026-12-11.json` y
`artifacts/reviews/junie-folio-2-postfix-2026-12-11.json`. Los tests
sintéticos reprodujeron y se usaron para corregir truncamiento de bloques y
schema, límites de regiones/tablas/celdas, fuga de ownership de región, schema
de plugin, graphemes, glifos anchos y byte limit. Sigue sin resolverse el
contexto bidi cuando una secuencia mixta cruza fragmentos. LeakSanitizer no
pudo evaluar fugas por incompatibilidad con `ptrace`; ASan/UBSan sí pasaron.
Son pruebas de motor/modelo, no de la aplicación: no hay nuevas capturas,
vídeos ni auditoría visual porque el compositor aún no está conectado al
canvas/editor.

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
