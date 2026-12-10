# Estado del proyecto (continuidad)

> Última actualización: 2026-12-10 (cierre de la migración: aislamiento,
> watcher/conflictos, backups, WASM interactivo, AT-SPI, fuzzing, empaquetado,
> auditoría visual, rendimiento y validación definitiva).

## En una línea

Folio C está completo en `/root/Develop/C/Notas`: app nativa de notas sobre
lienzo en C11 + GTK4/X11, bóveda JSON compatible bidireccionalmente con el
original Rust (verificado hoy con el oráculo recompilado), plugins nativos
aislados por proceso y 18/18 suites en verde en build normal y con
ASan/UBSan. El proyecto Rust en `/root/Develop/Rust/Notas` queda intacto.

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

## Pendiente menor conocido (no bloqueante)

Ver `KNOWN_ISSUES.md`: DST/backfill de libros diarios y patrones de título
configurables; agrupación de bloques (decisión D-003, requiere campo de
esquema); barra de formato visual del editor (existen atajos); RSS de
WebKit enlazado (~36 MB); plugins sin información de tema en modo oscuro.

## Cómo reanudar

1. Lee este archivo e `IMPLEMENTATION_STATUS.md`.
2. `FEATURE_PARITY.md` dice qué existe y en qué estado.
3. `meson setup build && ninja -C build && meson test -C build`.
4. No modifiques `/root/Develop/Rust/Notas`: es la referencia histórica.
