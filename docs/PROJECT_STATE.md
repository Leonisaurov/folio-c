# Estado del proyecto (continuidad)

> Última actualización: 2026-12-09

## En una línea

Folio migrado a C11 + GTK4/X11 en `/root/Develop/C/Notas`: bóveda compatible,
lienzo propio, editor, web incrustada y plugins C/Lua funcionando. El
proyecto Rust original queda intacto como referencia.

## Hecho

- Auditoría del original (22 101 líneas Rust, 11 crates) e inventario de
  paridad con clasificación funcional.
- Entorno preparado (toolchain C, GTK4, X11/Xvfb, sanitizadores, Valgrind).
- Núcleo: modelo JSON completo, BLAKE3 validado, claves de orden, TOML,
  importación Markdown.
- Almacenamiento: bóveda, libros, notas, escritura atómica, bloqueo,
  papelera, versiones, índice FTS5, búsqueda, assets.
- Lienzo: geometría con índice espacial, render Cairo/Pango, interacción
  completa (zoom, pan, selección, arrastre, anclaje, guías, alineación,
  redimensionado), undo/redo y autosave.
- UI: tres paneles, editor inline enriquecido, dibujo, web WebKitGTK, plugins
  C y Lua, preferencias, exportación y CLI.
- Calidad: 7 suites (unitarias, integración, adversariales) en verde; ASan y
  UBSan limpios; Valgrind sin fugas propias; mediciones C vs Rust.
- Documentación: auditoría, arquitectura, paridad, decisiones, rendimiento,
  pruebas, revisión visual/adversarial y changelog.

## En curso (fase II)

- Reauditoría de paridad y cierre de carencias: BIP39, multimedia, editor de
  tablas, portapapeles/DnD, papelera visible, WASM, firma/aislamiento de
  plugins, accesibilidad del lienzo.
- Revisión visual con Junie integrada y verificada.

## Siguiente paso concreto

`IMPLEMENTATION_STATUS.md` § «Siguiente paso»: implementar el cifrado de
bóveda (Argon2id + XChaCha20-Poly1305) con prueba de compatibilidad, o el
pegado de imágenes si se prioriza antes.

## Cómo reanudar

1. Lee este archivo e `IMPLEMENTATION_STATUS.md`.
2. `FEATURE_PARITY.md` dice qué existe y en qué estado.
3. `meson setup build && ninja -C build && meson test -C build`.
4. No modifiques `/root/Develop/Rust/Notas`: es la referencia histórica.
