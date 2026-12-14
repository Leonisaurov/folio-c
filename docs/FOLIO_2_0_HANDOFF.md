# Folio C 2.0 — handoff de continuidad

Actualizado: 2026-12-14. Este documento registra el estado comprobado para
reanudar el desarrollo; no marca Folio 2.0 como terminado.

## Objetivo

Crear una superficie nativa GTK/C donde se escribe en documentos continuos,
objetos heterogéneos participan en la composición Pango y múltiples regiones
pueden organizarse en un canvas espacial. La aceptación final pertenece al
usuario después de probar una versión aislada.

## Rama, commits y protección de datos

- Repositorio: `/root/Develop/C/Notas`; rama `develop/document-canvas`.
- Verificación al reanudar esta tarea: HEAD local y
  `origin/develop/document-canvas` coincidían en
  `847fbbd0d269de0c3ab1a15d9f0ab73740dcc1cf`. El código de contenedores de esta
  entrega aún estaba en el árbol de trabajo durante la validación.
- Checkpoint del motor común de layouts: `cbea21d` (`feat: add nested container
  layouts`), creado en `develop/document-canvas`; documentación de continuidad
  incorporada en el commit siguiente.
- HEAD al recuperar: `26dc47773c11fdf0ce94cfd24deb19019d1c8a73`. El checkpoint
  funcional de consolidación es `7e433fcdf3ba7f8313782774642d0f4ce5e0484c`
  (`feat: integrate image composition with continuous editing`).
- Al inicio había 29 archivos trackeados modificados y archivos de evidencia
  sin seguimiento. Se inspeccionaron y conservaron; no se limpió ni revirtió
  nada. No había stashes ni worktrees adicionales.
- Tras el checkpoint, el contenido trackeado está limpio; quedan directorios
  históricos de captura y `__pycache__` sin seguimiento, preservados y fuera
  del commit. No son cambios de código ni se borraron.
- La etiqueta anotada `v1.0.2` (`8bd5a38296cec87571c7f94b4a3da5652ae3df78`)
  apunta al commit estable `1c4204bad8c7a9049b64c99239b2474c58fda619`; no se
  modificó. `origin` solo tenía `master` en `1c4204b` al recuperar.
- `origin/develop/document-canvas` se creó con push normal y trackea la rama
  local; el HEAD remoto comprobado antes de este follow-up documental era
  `c1d96bb`. Este follow-up también se sube por fast-forward; nunca force-push
  ni integrar en `master`.
- HEAD real al iniciar el ciclo de regiones: `b41cf7836d70527d45052b67efbe24bdb699c632`
  en `develop/document-canvas`.
- Checkpoint espacial: `fd10ba92c1a746b2bf48e58407c85a923c430e45`
  (`feat: add interactive spatial document regions`), publicado en
  `origin/develop/document-canvas` mediante push normal fast-forward junto con
  la actualización de este handoff.
- `/root/Develop/Rust/Notas` no se inspeccionó ni modificó. Las pruebas usan
  bóvedas y contenido sintéticos, no bóvedas personales.

## Implementado y verificado

- Compositor Pango con exclusiones de imagen para medida, dibujo, caret,
  selección y hit-test; un `PangoLayout` compartido preserva líneas del fast
  path. Los contextos de medida/dibujo trabajan en coordenadas del documento;
  el zoom es una transformación de vista, no un reflow.
- El `GtkTextBuffer` único sigue siendo la fuente de escritura. El canvas
  convierte clicks a posiciones UTF-8 compuestas, traduce coordenadas de la
  ventana GTK al buffer y maneja `Ctrl+Home/End` (extensión con `Shift`).
- Las notas de prueba demuestran escritura directa, selección a ambos lados de
  un float, copia leída desde un segundo cliente GTK, pegado exacto, caret
  reanudado tras mover/redimensionar y round-trip.
- La E2E completa cubre los modos de imagen, reflujo, redimensionamiento,
  anchura de región y guardar/cerrar/reabrir. Un proveedor sintético publica
  bytes `image/png`; este GDK anuncia además `GDK_TYPE_TEXTURE`, y la imagen se
  inserta/ancla/recupera por la interfaz.
- La revisión visual acotada de Junie está en
  `artifacts/reviews/junie-folio-c-2-visual-focus-review-2026-12-14.json`.
  El manifiesto remite a ese JSON. La revisión describe el hueco de resaltado
  visual alrededor del objeto y sospecha clipping; el texto copiado y el PNG
  reabierto refutan pérdida de contenido, no cubren todos los casos bidi/IME.

## Seguimiento de regiones y navegación (2026-12-14)

- `FCanvas` construye layouts por membresía de `FDocumentRegion`, mide cada
  altura automáticamente y combina cajas para dibujo/hit-test. El caché conserva
  las regiones vecinas durante escritura, movimiento y cambio de ancho; los
  bloques libres siguen fuera de las membresías. `canvas_ops` cubre x/y
  negativos, ancho local, copia con IDs y referencias independientes, borrado
  undo/redo, alineación y texto libre.
- Acciones visibles y atajos: crear junto a la activa (`Ctrl+Alt+N`) o bajo el
  puntero (`Ctrl+Alt+Shift+N`), crear texto libre (`Ctrl+Alt+T`), duplicar
  (`Ctrl+Alt+D`), navegar con `Ctrl+PageUp/PageDown`, alinear bordes y encuadrar
  selección/viewport. La cabecera arrastra la región y sus miembros; el asa
  inferior derecha refluye al redimensionar. El snapping muestra guías, el
  solapamiento deliberado sigue permitido y los cruces se marcan en rojo.
- La E2E crea regiones mediante eventos gráficos reales, escribe en tres,
  redimensiona, mueve/alinea con snapping, crea texto libre e imagen, duplica
  una región sin solapamiento predeterminado, encuadra, guarda, cierra/reabre y
  comprueba texto, IDs, posiciones, dimensiones, membresías y viewport. La copia
  final hace cuatro regiones porque la cuarta es el duplicado independiente.
- Evidencia nueva: `artifacts/visual/folio2-spatial/iteration-11/`, con PNGs
  individuales, `spatial-region-workflow.gif`,
  `spatial-navigation-after-reopen.gif`, `spatial-note-state-before-reopen.json`,
  `frame-timing.log` y `timing-summary.txt`.
- En 562 frames release, composición inicial p50/p95/p99 fue
  `1.672/8.661/8.661 ms`; incremental `0.202/2.842/8.264 ms`. Frame total fue
  `0.357/5.115/19.751 ms`; dibujo `0.169/2.494/9.098 ms`. Por acción,
  evento→fin de draw: escritura `2.953/17.521/35.332 ms`, movimiento de región
  `0.489/1.164/1.164 ms`, resize `1.260/16.147/16.147 ms`, pan
  `1.777/4.620/7.681 ms` y zoom `9.119/85.464/85.464 ms` (p50/p95/p99).
  El outlier de zoom tiene 17 muestras y una composición de `0.206 ms`; no se
  atribuye a Pango. El frame total p99 supera `16.67 ms`. Son tiempos de
  callback GTK/Cairo; compositor/presentación y trackpad físico no medidos. No
  hay corrida equivalente de `v1.0.2` con la misma E2E; no se comparan estos datos.
- Suites completas release y ASan/UBSan pasan `21/21`; `e2e_ui` tomó `128.63 s`
  release y `129.71 s` ASan/UBSan. Esta última usa `detect_leaks=0`; LSan sigue
  pendiente y no se afirma ausencia de fugas.

## Motor inicial de contenedores (2026-12-14, parcial)

- `FBlock` persiste contenedores verticales, horizontales, libres y con scroll,
  alineación, ejes de desplazamiento, padding, gap, clip y miembros ordenados;
  `FComposition.flex` distribuye espacio disponible con mínimos y máximos.
- El módulo separado `src/layout/container_layout.c` mide tamaños preferidos,
  resuelve anidamiento, flujo/flex, scroll horizontal/vertical, clipping, cajas,
  hit-test y culling. El modelo rechaza IDs/miembros inválidos, múltiples
  padres, ciclos, dimensiones no finitas y profundidad mayor que 32.
- `FLayout` integra las cajas de contenedores con el índice espacial común.
  Las regiones expanden raíces a sus descendientes; Cairo, hit-test, culling,
  marquee y snapping respetan el clip. En la UI existe un menú para crear los
  cuatro tipos, envolver selección compatible o cambiar el tipo del contenedor
  seleccionado. La duplicación clona el árbol con IDs nuevos y remapea
  referencias internas.
- `canvas_ops` verifica crear/wrap, cambiar layout, duplicar sin referencias
  compartidas, membresía regional, undo/redo y round-trip JSON. Release y
  ASan/UBSan pasan `22/22`; la E2E UI tarda `129.02 s` release y `129.75 s`
  sanitizada (`detect_leaks=0`). Se ejecutó sin `tcr`, que no está disponible.
- No se generaron capturas/GIF de la demostración solicitada ni se probó
  interacción física con el menú/gestos; las pruebas cubren el widget/canvas y
  la operación API, no la demostración completa de Folio 2.0.

## Evidencia y pruebas

- E2E de edición/imagen: `artifacts/visual/folio-c-2-e2e-boundary-nav-2026-12-14/`.
  Incluye 35 artefactos, PNG individuales `1280×820`, `note-state.json`,
  `copied-selection.txt`, logs y GIFs reales. `continuous-editing.gif` tiene
  7 frames, `image-reflow.gif` 10; `image-resize-move-reflow.gif` 7 e
  `image-writing-selection.gif` 4.
- E2E MIME-only: `artifacts/visual/folio-c-2-mime-only-2026-12-14/`, con
  `clipboard.log` (`typed texture=yes`) y `mime-image-after-reopen.png`.
- Suites completas finales: release `21/21`; ASan/UBSan `21/21`. Las E2E de
  Meson se serializan para reducir la flakiness de gestos temporizados. Leak
  Sanitizer no se ejecutó (`detect_leaks=0`) por la limitación conocida de
  `ptrace`; no se presenta como verificado.
- El soak del repositorio de 300 ciclos creció `+2808 KB` en release. En ASan
  fue `+385504 KB`, dentro del límite de `512 MB` de ese test y compatible con
  retención de cuarentena; no es una medición de memoria de producción.
- La medición actual de composición completa de `6 KB` con dos exclusiones,
  30 ejecuciones, da p50/p95/p99 `131/307/315 ms` release y `160/484/507 ms`
  ASan/UBSan; no cumple el presupuesto interactivo de `16.67 ms`.
- `docs/TEST_RESULTS.md`, `docs/PERFORMANCE.md`, `docs/VISUAL_REVIEW.md`,
  `docs/ADVERSARIAL_REVIEW.md`, `docs/FEATURE_PARITY.md` y
  `docs/KNOWN_ISSUES.md` contienen los resultados y límites detallados.

Comandos de validación:

```sh
meson test -C build-perf --print-errorlogs
ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  meson test -C build-asan --print-errorlogs
```

Para capturar una E2E directamente, define `FOLIO_BIN`, los tres helpers de
`build-perf/tests/e2e/` y un `FOLIO_E2E_EVIDENCE_DIR` nuevo antes de ejecutar
`tests/e2e/run.sh`. No reutilices una carpeta existente.

## Límites conocidos

- El motor de contenedores es parcial: faltan extraer/mover/reordenar miembros
  desde la UI, editar padding/gap/tamaños con controles contextuales y completar
  todos los casos de scroll/gestos. Siguen pendientes distribución espacial,
  trackpad físico, validación visual completa de H9 y auditoría de conflictos.
- No está demostrada compatibilidad funcional de ida y vuelta con Folio Rust
  1.0.2 ni comportamiento seguro al abrir datos nuevos desde versiones antiguas.
- Selector de archivos/DnD de imagen, clipboard enriquecido, emoji, marcas
  combinantes, IME con floats y bidi mixto requieren más pruebas.
- Faltan composición común para todos los tipos, dibujo integrado, WebKit/
  multimedia/plugins dentro del flujo, fondos por región y política configurable
  de retención.
- Faltan feedback de presentación/input-to-display real, comparación homogénea
  con 1.0.2, validación de rendimiento de larga duración, LSan en entorno
  permitido, revisión adversarial amplia y paquete preliminar instalable.
- Dos solicitudes amplias a Junie terminaron por `--max-steps=8`; no cuentan
  como auditorías adversariales completas.

## Cola completa y próximo paso

Próximo paso concreto: completar las operaciones contextuales de extracción,
movimiento y reordenamiento de miembros, más edición sencilla de restricciones
y tamaños; luego ampliar el contrato común a dibujo, tablas, web, multimedia y
plugins. En paralelo, seguir cerrando H9, distribución espacial, clipboard
enriquecido, IME/bidi y herramientas/fondos; no cerrar Folio 2.0 tras este hito.

Cola restante, en orden de dependencia:

1. Revisión independiente de geometría/membresías, navegación/transforms,
   edición/exclusiones e interacción visual; reproducir H9 en casos de viewport.
2. Completar distribución espacial, guías, hit-testing de solapamiento y
   navegación/viewport con mouse y trackpad físicos.
3. Selector de imágenes, pegado de proveedores adicionales y arrastrar/soltar.
4. Clipboard enriquecido, cursor/selección Unicode, emoji/marcas combinantes,
   IME y bidi mixto; probar
   anclajes al borrar/dividir/combinar párrafos, duplicar y deshacer.
5. Contrato común de composición para texto, imágenes, dibujo, tablas, web,
   multimedia, contenedores y plugins con adaptadores ABI compatibles.
6. Layouts vertical/horizontal con flex, scroll con clipping real, libre,
   anidamiento, límites de recursos, hit-test y persistencia.
7. Dibujo inline y libre con clipping, zoom, historial y persistencia.
8. Web/multimedia con foco/scroll/visibilidad/lazy-load/liberación y seguridad
   sin relajar Landlock, seccomp, firmas o límites.
9. Herramientas contextuales para todos los objetos; fondos de canvas/regiones.
10. Compatibilidad con fixtures Rust 1.0.2, migración reversible y protección
    explícita frente a lectores/escritores antiguos.
11. Política configurable de snapshots sin podar versiones sin permiso; fallos
    de disco, recuperación y transacciones de undo/redo.
12. Reflujo incremental/cachés limitadas; medir composición, input-to-display,
    CPU, memoria, frames y cierre con p50/p95/p99; comparar con 1.0.2.
13. Revisiones Junie visual/adversarial amplias, ASan/UBSan/LSan autorizado,
    fuzzing y regresiones para cada hito.
14. Preparar un paquete preliminar instalable en perfil/vault aislados; no
    integrar en `master`, no publicar release estable ni tocar notas personales.

La cola normativa sigue en `docs/FOLIO_2_0_ROADMAP.md`; este handoff debe
actualizarse después de cada checkpoint/commit y anotar el SHA exacto.