# Estado del proyecto (continuidad)

> Estado base documentado: 2026-12-11 (1.0.1: texto enriquecido completo,
> renombrado de diarios verificado, duplicación de grupos, instalación
> real con pacman).
> barra de formato, tema de plugins ABI 2, diarios DST/backfill, WebKit
> diferido, instalación verificada y auditoría Junie final).

## En una línea

Folio C 1.0.2 es la base estable protegida. En `develop/document-canvas` sigue
el trabajo experimental Folio 2.0; los cambios descritos abajo no demuestran
todavía compatibilidad funcional de estos campos nuevos con la versión Rust
antigua ni una experiencia completa de edición continua con objetos. La primera
región ya está conectada al canvas. El proyecto Rust en
`/root/Develop/Rust/Notas` permanece intacto.

## Continuación Folio 2.0 (desde `d6722973f2b88c4f5eef0f65e062f61330e0418b`)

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

Límites explícitos: las exclusiones no llegan aún desde objetos al compositor;
no hay inserción/anclaje de imagen en el cursor ni ajuste de texto alrededor,
ni soporte interactivo de múltiples regiones. La continuidad a través de
bloques/objetos, bidi mixto entre fragmentos, round-trip funcional Rust 1.0.2 y
LeakSanitizer siguen pendientes. No editar bóvedas personales con el esquema
experimental; usar únicamente fixtures sintéticos.
La cola completa y sus criterios de salida viven en
`docs/FOLIO_2_0_ROADMAP.md`.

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

## Pendiente menor conocido (no bloqueante)

Ver `KNOWN_ISSUES.md`: renombrar diarios sin duplicar; enlaces/colores por
span al editar texto; duplicar sin grupo espejo; flatpak no incluido.

## Cómo reanudar

1. Lee este archivo e `IMPLEMENTATION_STATUS.md`.
2. Lee `FOLIO_2_0_ROADMAP.md`, `DOCUMENT_CANVAS_AUDIT.md` y `FEATURE_PARITY.md`.
3. La base acordada es `develop/document-canvas` en `d672297`; no sobrescribas
   `v1.0.2` ni `build-asan`/`build-perf`.
4. Usa fixtures de prueba/copias; no pruebes migraciones con bóvedas personales.
5. No modifiques `/root/Develop/Rust/Notas`: es la referencia histórica.
