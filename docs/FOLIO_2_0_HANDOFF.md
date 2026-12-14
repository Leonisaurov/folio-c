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

- Solo existe una región de documento interactiva. No crear/mover/alinear varias
  regiones, duplicarlas ni navegar entre ellas.
- No está demostrada compatibilidad funcional de ida y vuelta con Folio Rust
  1.0.2 ni comportamiento seguro al abrir datos nuevos desde versiones antiguas.
- Selector de archivos/DnD de imagen, clipboard enriquecido, emoji, marcas
  combinantes, IME con floats y bidi mixto requieren más pruebas.
- Faltan layouts vertical/horizontal/libre/scroll reales, dibujo integrado,
  WebKit/multimedia/plugins dentro del flujo, fondos por región y política
  configurable de retención.
- Faltan benchmarks input-to-display y comparación homogénea con 1.0.2,
  optimización incremental, LSan en entorno permitido, revisión adversarial
  amplia y paquete preliminar instalable.
- Dos solicitudes amplias a Junie terminaron por `--max-steps=8`; no cuentan
  como auditorías adversariales completas.

## Cola completa y próximo paso

Próximo paso concreto: refactorizar `src/ui/canvas.c` para construir/combinar
layouts por membresía de región, medir cada altura por separado y añadir en la
interfaz una segunda región con texto propio. Después implementar hit-test y
arrastre del borde para mover conjuntamente la región y sus miembros. La E2E
de salida debe crear tres regiones, escribir, mover, cambiar anchura, encuadrar,
guardar, cerrar y reabrir.

Cola restante, en orden de dependencia:

1. Múltiples regiones independientes, handles gráficos, movimiento conjunto,
   duplicación con IDs nuevos, alineación, snapping, encuadre y viewport.
2. Auditar pan/zoom/trackpad/coordenadas negativas y resolver H9 de bloques
   libres recortados al abrir.
3. Selector de imágenes, pegado de proveedores adicionales y arrastrar/soltar.
4. Clipboard enriquecido, cursor/selección Unicode, IME y bidi mixto; probar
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