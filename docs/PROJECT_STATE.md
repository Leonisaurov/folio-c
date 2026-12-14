# Estado del proyecto (continuidad)

> Estado base documentado: 2026-12-11 (1.0.1: texto enriquecido completo,
> renombrado de diarios verificado, duplicación de grupos, instalación
> real con pacman).
> barra de formato, tema de plugins ABI 2, diarios DST/backfill, WebKit
> diferido, instalación verificada y auditoría Junie final).
> Última actualización de continuidad: 2026-12-14 (motor inicial de layouts
> anidados y persistencia; entrega parcial, no aceptación de Folio 2.0).

## En una línea

Folio C 1.0.2 sigue siendo la base estable protegida. En `develop/document-canvas`
Folio 2.0 permite regiones documentales independientes, edición continua con
imágenes flotantes y contenido libre, navegación/encuadre, snapping y guardado
tras reabrir; el primer motor vertical/horizontal/libre/scroll compone miembros
anidados y clips desde `FLayout`. Persisten extracción/reordenamiento de miembros,
objetos heterogéneos, compatibilidad funcional Rust, H9 de apertura fría y
auditorías independientes. El árbol `/root/Develop/Rust/Notas` no se modificó.

## Hito actual Folio 2.0 (2026-12-14)

- Recuperación: rama `develop/document-canvas`, HEAD recuperado
  `26dc47773c11fdf0ce94cfd24deb19019d1c8a73`; checkpoint funcional
  `7e433fcdf3ba7f8313782774642d0f4ce5e0484c`. Al iniciar había 29 archivos
  trackeados modificados, sin stashes ni worktrees adicionales. Tag `v1.0.2`
  anotado `8bd5a382…` apunta al commit estable `1c4204b…`; no fue modificado.
- HEAD real al comenzar la fase espacial: `b41cf7836d70527d45052b67efbe24bdb699c632`.
  Checkpoint: `fd10ba92c1a746b2bf48e58407c85a923c430e45` en
  `develop/document-canvas`, publicado en `origin/develop/document-canvas` por
  push normal fast-forward. No se publicó versión estable.
- Al continuar la fase de layouts, HEAD local y remoto coincidían en
  `847fbbd0d269de0c3ab1a15d9f0ab73740dcc1cf`; la rama permanece
  `develop/document-canvas`.
- Checkpoint del motor común de layouts: `cbea21d` (`feat: add nested
  container layouts`); hito parcial, release/ASan/UBSan `22/22`.
- `origin/develop/document-canvas` se creó con push normal y trackea la rama
  local; no integrar en `master` ni forzar pushes.
- Las exclusiones de imagen se usan en medida, dibujo, caret, selección e
  hit-test. `GtkTextBuffer` sigue siendo el buffer único; el E2E copia una
  selección completa que atraviesa el float, la pega y compara el texto exacto
  con el sufijo persistido.
- El contexto Pango de composición usa coordenadas del documento, no la matriz
  de zoom de Cairo. Una regresión verifica paridad de líneas medidas/dibujadas
  al reabrir; el texto original y la copia se ven completos en la captura final.
- Un proveedor externo sintético publica solo bytes `image/png`; la E2E crea la
  imagen desde la interfaz, comprueba su anclaje y la conserva al cerrar/reabrir.
  La E2E de textura GDK se mantiene como caso independiente.
- Regiones: creación junto a la activa o bajo el puntero, edición directa,
  movimiento de región con sus miembros, resize con reflujo, duplicación con
  IDs/remapeo independientes, borrado undoable, alineación por borde y snapping
  con guías; texto libre y detección visual de solapamiento.
- E2E Xvfb con eventos gráficos: tres regiones, imagen flotante, texto libre,
  movimiento, resize, alineación, copia, `fit_all`, guardado y reapertura. El
  resultado persiste cuatro regiones porque incluye el duplicado; evidencia y
  métricas están en `artifacts/visual/folio2-spatial/iteration-11/`.
- H9 está parcialmente cubierto: `fit_all` incluye bloques libres fuera de
  regiones y un test GTK verifica límites visibles con coordenadas negativas y
  positivas. Sigue pendiente una captura de apertura fría sin viewport guardado.
- Suite completa release: `22/22`; ASan/UBSan: `22/22`. `ASAN_OPTIONS=detect_leaks=0`
  por la limitación ptrace; LeakSanitizer no se reporta como ejecutado. El
  `build-asan` enlaza `libasan.so.8` y `libubsan.so.1`.
- Capturas reales, logs y texto copiado: `artifacts/visual/folio-c-2-e2e-full-selection-2026-12-14/`.
  La auditoría acotada de Junie no halló defectos comprobados; dos solicitudes
  amplias terminaron por límite de pasos y no cuentan como auditorías completas.
- Hito parcial de contenedores: modelo con cuatro flujos y flex, módulo de layout
  separado, anidamiento, clipping/hit-test, menú GTK para crear/wrap/cambiar
  tipo, duplicación profunda y undo/redo probados. Release y ASan/UBSan pasan
  `22/22`; LeakSanitizer no se ejecutó y no hay evidencia visual de la demo
  heterogénea obligatoria.
- Siguiente: extraer/mover/reordenar miembros y configurar restricciones con
  controles contextuales; luego integrar dibujo, tablas, web, multimedia y
  plugins. Continuar H9, rendimiento, compatibilidad y auditorías; no publicar
  ni integrar en `master`.

## Fundamentos y región inicial (checkpoint histórico desde `d6722973f2b88c4f5eef0f65e062f61330e0418b`)

Estado de este hito: modelo/primitivas y una primera región de documento
interactiva en desarrollo, sin publicar una versión estable. Implementado y
probado en el modelo C:

- `FComposition` opcional y común a tipos de bloque: modos de flujo, inline,
  ancho completo, floats, libre y overlay; posición, capa, dimensiones,
  límites, margen de exclusión y anclaje por bloque/párrafo/byte UTF-8.
- `FDocumentRegion` persistente con ID, coordenadas mundiales, anchura/altura,
  auto-altura, márgenes, padding, miembros, fondo, bloqueo y orden.
- Validación de IDs/referencias únicas, dimensiones finitas, pertenencia única,
  anclajes a texto y límites UTF-8; estructuras regionales malformadas quedan
  preservadas sin poder guardarse como modelo válido.
- Geometría de línea contra múltiples exclusiones y un compositor Pango que
  genera fragmentos/rangos de bytes, atributos, caret y selección con orden RTL.
- Rechazo seguro de notas con schema/arrays fuera de límite y preservación raw
  de tablas, regiones y schemas anidados no interpretables; 20/20 suites
  normales y 20/20 ASan/UBSan.
- El guardado valida y aplica el límite serializado antes de versionar; crea el
  snapshot previo antes de reemplazar la nota, no elimina revisiones
  automáticamente y restaura timestamps si falla el guardado. Un fallo al
  preparar la copia previa impide sobrescribir el documento.

- Integración visible: las notas nuevas tienen una región persistente; canvas y
  layout la dibujan, encuadran y refluye texto al ajustar su anchura. El editor
  GTK mantiene la entrada nativa y usa la misma escala tipográfica; la ruta de
  medida Pango consume el compositor sin exclusiones y el dibujo usa la misma
  configuración Pango/Cairo sin reconstruir fragmentos en cada frame.
- Prueba Xvfb por interacción real: crear nota, escribir tres párrafos, ampliar
  región de 768 a 848 px, seguir editando, guardar/cerrar/reabrir y verificar
  texto/ancho. Las capturas están en
  `artifacts/visual/region-integration/`.

Límites de aquel checkpoint, superados parcialmente por el hito actual: las
exclusiones no llegaban desde objetos al compositor ni había imagen anclada.
Siguen pendientes el bidi mixto entre fragmentos, compatibilidad funcional con
Rust 1.0.2 y LeakSanitizer. No editar bóvedas personales con el esquema
experimental; usar únicamente fixtures sintéticos. La cola completa y sus
criterios de salida viven en `docs/FOLIO_2_0_ROADMAP.md`.

## Hecho y verificado (resumen)

- Núcleo y almacén: modelo completo con conservación de campos desconocidos,
  escritura atómica, bloqueo, papelera, versiones, índice FTS5, cifrado
  Argon2id/XChaCha20-Poly1305 compatible y frase BIP39 en ambos sentidos.
- Continuidad de datos: watcher inotify (con reserva de sondeo), resolución
  segura de conflictos con copias en `.folio/conflicts`, journal de
  recuperación de autosaves, backups automáticos configurables con
  restauración verificada y `doctor --repair` con cuarentena.
- Lienzo: flujo + libres, zoom anclado, selección múltiple, arrastre, guías,
  alineación, redimensionado, undo/redo, grid; texto siempre legible (tinta
  del tema), bloques libres de texto que crecen a su contenido, imágenes
  `external_path` y cabecera de tabla destacada.
- Editor inline con marcas (Ctrl+B/I/U/S persistentes), editor de dibujo y de
  tablas, portapapeles/DnD, multimedia y vista web endurecida.
- Plugins: C aislados en `folio-plugin-host` (Landlock + seccomp +
  capacidades, CPU en vuelo por árbol de procesos, IPC adversarial, render y
  eventos asíncronos sin bloquear la UI), Lua con límites, WASM con wasm3
  (memoria/gas, widgets interactivos), firma Ed25519 y permisos efectivos.
- Accesibilidad: una fila AT-SPI por bloque visible, activable por teclado.
- Calidad: 18 suites (unitarias, integración, adversariales, fuzz, soak,
  gráficas Xvfb), ASan/UBSan 18/18, fuzz de 300 000 iteraciones con ASan,
  auditoría visual y adversarial de Junie con hallazgos corregidos.
- Empaquetado: `tools/package.sh` (.deb determinista verificado) y
  `packaging/arch/PKGBUILD`; instalación Meson con prefijo `/usr`.

- RC1 final: grupos persistentes compatibles con Rust (round-trip del
  oráculo), barra de formato contextual, tema ABI 2 para plugins
  (C/Lua/WASM, en vivo), diarios con DST/backfill/patrones, WebKit con
  carga diferida (−15 MB medidos), frames por gesto medidos
  (`FOLIO_FRAME_LOG`, `frame_bench`), instalación real como usuario
  ordinario y PKGBUILD validado con makepkg. Dos rondas de crítico
  adversarial con correcciones aplicadas.

## Pendiente conocido (no bloqueante para esta entrega experimental)

Ver `KNOWN_ISSUES.md` y `FOLIO_2_0_ROADMAP.md`: compatibilidad funcional con
Rust, bidi mixto, H9 de apertura fría, layouts heterogéneos, fondos y auditoría
independiente de regiones/transformaciones/edición/persistencia/seguridad.

## Cómo reanudar

1. Lee este archivo e `IMPLEMENTATION_STATUS.md`.
2. Lee `FOLIO_2_0_ROADMAP.md`, `DOCUMENT_CANVAS_AUDIT.md` y `FEATURE_PARITY.md`.
3. La rama de desarrollo es `develop/document-canvas`; conserva `v1.0.2` y no
   modifiques el repositorio Rust.
4. Usa fixtures de prueba/copias; no pruebes migraciones con bóvedas personales.
5. No modifiques `/root/Develop/Rust/Notas`: es la referencia histórica.
