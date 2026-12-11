# Changelog

## 1.0.2 · Portabilidad, CI/CD e integración Linux · 2026-12-11

Primera release publicada íntegramente por GitHub Actions
(`release.yml` desde la etiqueta). Sin cambios funcionales respecto a
1.0.1; consolida los arreglos posteriores a la etiqueta:

### Corregido (portabilidad)
- Compilación en headers anteriores a Arch: fallbacks UAPI de Landlock
  (`IOCTL_DEV`/`RESOLVE_UNIX`) y `g_sort_array`/`g_qsort_with_data` según
  versión de GLib. Destapados por la primera corrida real de CI.
- Tests de aislamiento: se omiten limpiamente donde seccomp bloquea
  Landlock (el producto ya deshabilita plugins aislados fail-closed);
  probe con la secuencia completa en un proceso hijo.
- `web_soak` se omite sin WebKit y `run.sh` tolera su log vacío.

### Empaquetado / CI/CD
- Repo en GitHub con CI (gcc/clang, release/debug, ASan/UBSan, sin
  WebKit, Xvfb), paquetes automáticos (.deb x86_64 y ARM64 nativo,
  Arch, Fedora 43) y release por etiqueta con `SHA256SUMS` y manifiesto.
- Fedora: spec verificada con rpmbuild local y en CI (dnf install +
  smoke); imagen fedora:43 (la 41 está EOL).
- `.desktop` listo para lanzadores: sin `MimeType` genérico ni `%U`,
  `StartupWMClass` coherente con el app-id, GenericName/Comment en
  inglés; validado con `desktop-file-validate`. Arranque sin
  argumentos verificado (bienvenida → última bóveda → fallback).

### Verificación
- Suites 19/19 en normal y ASan/UBSan, en local y en GitHub Actions.
- Primera release automática generada y comprobada desde la etiqueta
  v1.0.2 (activos: deb x86_64/ARM64, pkg Arch, rpm Fedora, sumas).


## 1.0.1 · Correcciones finales · 2026-12-11

### Añadido
- Enlaces y colores por span en el editor: botones Enlace y Color en la
  barra contextual (popover con URL y muestras de color), tags dinámicos
  `folio-link:`/`folio-color:` que sobreviven a la edición parcial, la
  inserción dentro de rangos estilados y el round-trip con Rust. Las
  partes no modificadas conservan estilos, enlaces, colores y metadatos.
- Duplicación de grupos completos: duplicar una selección que es un grupo
  entero crea un grupo nuevo e independiente (ids frescos, mismos
  offsets relativos); duplicados parciales siguen sin grupo.

### Corregido
- Cerrar la ventana con el editor abierto perdía lo tecleado sin
  confirmar: el cierre ahora confirma la edición antes de guardar.
- `load_buffer` sumaba offsets en bytes (las etiquetas se desplazaban con
  texto multibyte): ahora en caracteres.
- Renombrado de diarios: test de regresión espejo del original (la
  identidad es la fecha lógica; el título renombrado se conserva y
  backfill/crear no duplican).

### Verificación
- 19/19 suites normal y ASan/UBSan; `canvas_ops` aserta enlace+color+
  inserción y duplicación de grupos con undo/redo.
- Instalación real con pacman 1.0.1 (instalar, ejecutar como usuario
  ordinario, desinstalar con datos intactos). El `.deb` se verifica por
  extracción+ejecución (sin dpkg en el contenedor Arch).
- Junie acotado a texto enriquecido: sin defectos nuevos; dos notas
  medias de diseño aceptadas y documentadas.


## RC1 final: perfeccionamiento y certificación · 2026-12-10

Sobre RC1 (`19f35ab`), sin reconstruir subsistemas consolidados:

### Añadido
- **Grupos de bloques persistentes** (`groups` de primer nivel en la nota,
  D-022): selección conjunta, mover, redimensionar proporcional, Alt+clic
  individual, edición dentro del grupo, undo/redo; el Rust original los
  conserva vía `extra` (verificado con round-trip del oráculo).
- **Barra de formato contextual** en el editor: 8 marcas (super/subíndice
  incluidos) y estilos de párrafo, sin robar foco ni selección; atajos
  Ctrl+B/I/U/S/E/H conservados.
- **Tema visual para plugins (ABI 2)**: `FolioPluginTheme` por IPC a
  nativos aislados, `block.theme` en Lua, `folio_theme_*` en WASM;
  cambio claro/oscuro en vivo sin reiniciar (D-023).
- **Diarios completos**: fecha lógica civil por zona con corte DST-safe,
  `now` inyectable para tests, patrones de título en español
  (`daily.title_format`), `daily.enabled`, backfill sin duplicados por
  API y CLI (`folio daily backfill`).
- **WebKit con carga diferida**: sin `DT_NEEDED`; −15 MB RSS/PSS medidos
  sin abrir webs; degradación si falta la biblioteca.
- **Rendimiento por gestos**: log de frames `FOLIO_FRAME_LOG` y
  `frame_bench` (60 pasos pan/zoom por tamaño); ver `PERFORMANCE.md`.
- **Instalación verificada** como usuario ordinario (.deb extraído) y
  PKGBUILD validado con makepkg (dependencias Arch corregidas).
- **Auditoría visual final con Junie** y correcciones aplicadas
  (800×600, iconos fantasma): `artifacts/visual/rc1-final/`.

### Corregido
- Arrastrar bloques: `drag-begin` puede correr antes que `pressed` y el
  arrastre no arrancaba; ahora deriva la pulsación en ambos órdenes.
- `flush_save` actualizaba la fila equivocada (crítico Gtk repetido).
- Revisión adversarial (crítico, 2 rondas): poda de grupos acorde con el
  serializador, firma del editor con párrafo vacío final (no pierde
  link/color), validación previa de backfill, zona/patrón inválidos
  rechazados.

### Verificación
- 19/19 suites en build normal y con ASan/UBSan (baseline tibia en el
  soak de WebKit). Compatibilidad bidireccional re-verificada, incluida
  la supervivencia de `groups` a una reescritura del Rust original.


## Cierre de la migración · 2026-12-10

### Añadido
- Atajos de formato del editor (Ctrl+B/I/U/S) con persistencia real de las
  marcas en el JSON (la detección de cambios compara también las marcas).
- Validación definitiva: 18/18 suites en build normal y con ASan/UBSan;
  compatibilidad bidireccional re-verificada con el oráculo Rust
  recompilado (la C cifra y el Rust abre y lee).

## Tema oscuro, validación ASan y entrega · 2026-12-10

### Corregido
- Tema oscuro: el fondo «paper» de los dibujos sigue al tema y el host de
  plugins/WASM ya no precarga un fondo claro fijo (transparente sobre la
  tarjeta). Captura `dark-workspace` en la auditoría visual.
- Suite ASan en verde: `folio-plugin-host` no se estrangulaba con
  `RLIMIT_AS` bajo ASan (su sombra supera el límite; solo afecta a builds con
  sanitizador), el umbral RSS del soak se adapta a la cuarentena de ASan y el
  build-asan de referencia se reconfigura con WebKit activado.

## Rendimiento en uso real · 2026-12-10

### Añadido
- `tools/perf_measure.sh`: arranque hasta ventana, primer frame, RSS/PSS del
  árbol e CPU en reposo en Xvfb privado. Resultados en `docs/PERFORMANCE.md`
  (nota de 5000 bloques: +0,4 s hasta primer frame; reposo ~0 % con inotify).

## Journal, recuperación y cuarentena · 2026-12-10

### Añadido
- Journal de recuperación: cada edición escribe al instante una instantánea
  en `.folio/recovery/<nota>.json` (cifrada si la bóveda lo está); al guardar
  se limpia y, si el proceso muere antes, al reabrir la nota se ofrece la
  edición recuperada («Recuperada una edición no guardada») y se persiste.
- `folio doctor --repair`: mueve las notas corruptas a
  `.folio/quarantine/<uuid>-<nombre>` (nunca las borra) e informa de
  temporales huérfanos conservados. Pruebas en `test_doctor`.

## Auditoría visual integral y correcciones · 2026-12-10

### Corregido
- Texto de flujo invisible: se pintaba con el color del papel tras
  `cairo_paint`; ahora se fija la tinta del tema antes de dibujar el texto.
- Bloques libres de texto: el layout crece su alto hasta el contenido medido
  (nunca recorta líneas); prueba `/layout/free-text-grows`.
- Preferencias: cuadrícula, guías y copias automáticas son ahora `GtkSwitch`
  con estado inequívoco.
- Imágenes con `external_path` se cargan cuando el asset no resuelve; la fila
  de cabecera de tabla se dibuja en negrita.

### Verificado
- Auditoría visual integral con Junie sobre capturas reales (workspace,
  selección, editor, preferencias) en `artifacts/visual/audit-2026-12-10/`;
  informe en `artifacts/reviews/junie-visual-2026-12-10.json` y detalle en
  `docs/VISUAL_REVIEW.md`.

## Empaquetado · 2026-12-10

### Añadido
- `tools/package.sh`: genera un `.deb` reproducible (instalación Meson limpia
  con prefijo `/usr`, manifiesto Debian, ensamblado determinista con/sin
  `dpkg-deb`); verificado (contenido: `folio`, `folio-plugin-host`,
  `.desktop`, icono, man).
- `packaging/arch/PKGBUILD` para Arch Linux.

## WASM interactivo, AT-SPI por bloque y fuzzing formal · 2026-12-10

### Añadido
- Interacción individual de widgets WASM: botón, checkbox y slider del árbol
  declarativo reciben el puntero y devuelven el evento al plugin
  (`{"type":"ui","id":...}`) por el pipeline asíncrono.
- AT-SPI por bloque: espejo accesible con una fila por bloque visible
  (etiqueta descriptiva, activación selecciona/edita), transparente a la
  entrada del ratón.
- Fuzzing formal: arnés `folio_fuzz` (targets de nota JSON, TOML, Markdown,
  nombre de archivo y BIP39) con corpus de semillas reales y campañas
  deterministas; `scripts/fuzz.sh`. 300 000 iteraciones con ASan/UBSan sin
  fallos.

### Corregido
- `gtk_accessible_announce` crasheaba sin backend de accesibilidad en el
  contenedor: se retira; la selección se comunica por señal, estado y las
  filas accesibles por bloque.
- El parser TOML podía fijar dos veces el mismo `GError` (destapado por el
  fuzz).

## Watcher, conflictos y backups · 2026-12-10

### Añadido
- Watcher de cambios externos de la bóveda con inotify y reserva de sondeo de
  metadatos cuando no hay instancias de inotify disponibles; debounce,
  vigilancia recursiva y exclusión de `.folio`/`.git`.
- Resolución segura de conflictos: si la nota abierta cambia en disco sin
  cambios locales se recarga; si hay cambios sin guardar se pregunta y la
  versión que no se conserva se guarda en `.folio/conflicts` (cifrada cuando la
  bóveda lo está).
- Copias de seguridad automáticas configurables (activación, número a
  conservar e intervalo), en hilo de trabajo, con manifiesto compatible con el
  original (BLAKE3 por archivo) y poda de las antiguas.
- Diálogo «Copias de seguridad…»: listar, crear ahora, verificar hashes y
  restaurar en una carpeta nueva (nunca in-place).
- Pruebas: `test_backup` (crear/verificar/corrupción/podar/restaurar),
  `test_watcher` (detección, subdirectorios, silencio de `.folio`) y la prueba
  gráfica e2e ampliada con backup automático y conflicto externo real.

## Aislamiento de plugins · 2026-12-10

### Añadido
- seccomp en `folio-plugin-host`: deniega señales a otros procesos, `ptrace`,
  `process_vm_*`, `pidfd_*`, `io_uring`, montajes, `execve`, `setsid`/`setpgid`
  y `socket()` sin permiso de red (cierra UDP y sockets Unix que Landlock no
  cubre).
- Vaciamiento de capacidades y bounding set en el auxiliar aunque corra como
  UID 0; señales, máscaras, `umask` y volcado depurable reseteados.
- Supervisión de CPU en vuelo: muestreo cada 100 ms del árbol de procesos,
  presupuestos por tipo (interactivo, inicialización, largo) y muerte del grupo
  de procesos; se conserva el deadline de pared para procesos bloqueados.
- Render asíncrono de plugins aislados en la UI (bucle principal, sin hilos):
  estado de carga, caché de píxeles acotada y repintado al llegar.
- Caché de fuentes del sistema accesible bajo Landlock: la primera pintura con
  texto baja de ~5 s a ~0,3 s (medido).
- Pruebas adversariales de IPC con un host falso: cabeceras truncadas,
  longitudes imposibles, JSON inválido, dimensiones negativas o desbordadas,
  blob que no cuadra, cierre a mitad de respuesta, error declarado y silencio.
- Pruebas del sandbox para UDP, sockets Unix, señales, `exec`, X11, `/proc` y
  descriptores heredados; y de CPU finita, de descendientes y de cancelación
  del render asíncrono.

### Corregido
- El padre podía morir con SIGPIPE al escribir a un worker muerto; ahora usa
  `MSG_NOSIGNAL` y trata el cierre como error.
- Lecturas bloqueantes tras `poll` (una respuesta parcial podía colgar la app
  indefinidamente): la E/S del padre es no bloqueante con deadline.
- `folio-plugin-host` leía un `json_object` ya liberado para decidir el warm-up
  de fuentes.
- Dimensiones de imagen sin cota superior antes de multiplicar.

## Fase II (continuación) · 2026-12-09

### Añadido
- Frase de recuperación BIP39 al cifrar, recuperación en la UI y CLI
  `folio vault recovery`.
- Papelera visible: listar, restaurar y purgar, con metadatos compatibles con
  Rust y purga segura frente a symlinks.
- Editor de tablas interactivo (rejilla, filas/columnas, encabezado).
- Pegado de imágenes desde el portapapeles (Ctrl+V), drop de texturas y
  archivos, y arrastrar/soltar notas para reordenar o moverlas entre libros.
- Reproductor interno de audio y vídeo.
- Plugins WASM con wasm3: ABI original, límites de memoria y gas, permisos del
  manifiesto y render de la UI declarativa.
- Firma Ed25519 de plugins, clave de confianza configurable, modo estricto y
  permisos efectivos solo con firma válida.
- Accesibilidad del lienzo: etiqueta, descripción y anuncios AT-SPI.
- Comparación perceptual (SSIM/PHASH/DSSIM) en el sistema de revisión visual.
- Benchmarks de 100 a 10 000 bloques, soak de 300 ciclos y soak de WebKit con
  medición del árbol de procesos.
- Prueba adversarial de kill -9 durante el guardado.

### Corregido
- La nota abierta ahora queda seleccionada en la lista (antes no se marcaba al
  arrancar).
- Los archivos soltados se importan directamente (antes reabrían un diálogo).
- Contraste del texto de código y del placeholder de búsqueda.
- Fecha de las notas en formato local corto y modo «flujo/libre» en la barra.
- Hallazgos adversarios de Junie: purga con symlinks, contención de rutas,
  `memory.grow` en WASM, TOCTOU de firma, días de purga, recuperación sin
  `recovery_hash` y celdas de tabla intactas.

## Fase II · 2026-12-09

### Añadido
- Integración real con Junie (JetBrains) y sistema de revisión visual con
  manifiesto, deduplicación, comparación de píxeles y adaptador configurable.
- Prueba gráfica end-to-end sobre Xvfb dentro de `meson test`.
- Endurecimiento de la vista web y liberación real del motor al cerrar.
- Empaquetado instalable: `.desktop`, icono SVG, página man e instalación
  verificada.
- Atajos Ctrl+Q (salir) y Escape para cerrar diálogos.

### Corregido
- Capturas negras por esperar a una ventana auxiliar de 1×1 y capturar la raíz;
  ahora se captura la ventana y se verifica que la imagen tenga contenido.
- Contraste de textos secundarios y subtítulos.
- Estado vacío del editor y acciones deshabilitadas cuando no hay nota.
- Indicador inequívoco del libro activo y fecha duplicada en la lista.
- Recorte percibido en el encuadre inicial del lienzo: ajuste `fit` diferido a
  la asignación real y verificación geométrica.

## 1.0.0-c1 · 2026-12-09 · primera entrega de la migración a C

### Añadido

- Proyecto C11 con Meson/Ninja, sin Rust ni Cargo, advertencias estrictas y
  opción de sanitizadores.
- Modelo de nota JSON compatible, con conservación de campos desconocidos,
  validación y round-trip probado.
- Bóveda y libros del formato Folio; bloqueo `flock`; escritura atómica;
  papelera; versiones por nota; índice SQLite/FTS5 reconstruible; búsqueda.
- Claves de orden fraccional base62 compatibles; UUIDv7; día lógico con hora
  de corte y zonas IANA.
- BLAKE3 propio validado contra vectores independientes; importación de
  assets deduplicada por contenido.
- Importación de Markdown.
- Geometría del lienzo con viewport, zoom anclado, fit, snapping, hit-test
  Z, recomposición e índice espacial uniforme.
- Lienzo GTK4: texto enriquecido, tablas, imágenes, dibujo, tarjetas web y
  plugins; zoom 25–400 %; pan; marquee; selección múltiple; arrastre;
  anclaje; redimensionado; alineación; undo/redo por snapshots; caché de
  medidas y de imágenes con límite; culling.
- Editor inline de texto enriquecido y editor modal de dibujo.
- Vista web viva con WebKitGTK 6.0, opcional y liberada al cerrar.
- Plugins: ABI C versionada y Lua sandbox con límites; ejemplos funcionales;
  contención de plugins defectuosos.
- Ventana de tres paneles, búsqueda, preferencias y persistencia XDG
  (config.toml + state.json por nota).
- Exportación Markdown/HTML/PDF y CLI (vault init, doctor, index, search,
  export, vault encrypt/decrypt).
- Cifrado de bóveda compatible (Argon2id + XChaCha20-Poly1305, keyring del
  original), desbloqueo con contraseña y lectura/escritura transparente.
- Documentación de auditoría, arquitectura, paridad, estado, decisiones,
  rendimiento, pruebas, revisión visual y adversarial.
- Herramientas de revisión visual con manifiesto, deduplicación por hash,
  comparación de píxeles y adaptador de agente con visión.
- Banco de mediciones reproducible y comparación medida con la línea base
  Rust.

### Corregido durante el desarrollo

- Doble liberación del `extra` de dibujo y del `mode`/`title`/`description` de web.
- Fuga del `extra` de contenido de texto y de las celdas de tabla recién creadas.
- Fuga de claves en el conjunto de assets referenciados.
- Fuga de la ruta canónica al reabrir una bóveda existente.
- Desplazamiento UB de valor negativo en la clave del índice espacial
  (detectado por UBSan).

### Limitaciones conocidas

Ver `KNOWN_ISSUES.md`: frase de recuperación, WASM, firma de plugins,
reproducción multimedia, editor de tablas, pegado de imágenes, DnD de notas en
la lista, papelera visible y accesibilidad del lienzo.
