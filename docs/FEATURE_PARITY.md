# Paridad funcional: Folio Rust → Folio C

> **Nota:** las filas de estado anteriores a la fase II pueden estar
> desactualizadas; manda la sección «Actualización fase II» del final.

Inventario de referencia de la migración. **Auditado sobre el código real**
(`/root/Develop/Rust/Notas`, 22 101 líneas Rust en 11 crates) el 2026-12-08.

## Cómo leer esta tabla

Estado del original (clasificación pedida):

| Código | Significado |
|---|---|
| CI | Completamente implementada |
| PI | Parcialmente implementada |
| II | Implementada incorrectamente |
| SV | Simulada o meramente visual |
| DI | Documentada, pero inexistente |
| OI | Obsoleta o innecesaria |
| NR | Necesitada de rediseño |

Estado en C: **Hecho** (funciona y tiene prueba), **Parcial** (funciona con
alcance limitado), **Pendiente**, **Rediseñado** (equivalente distinto,
documentado).

## Núcleo, modelo y almacenamiento

| Funcionalidad | Original | En C | Evidencia / notas |
|---|---|---|---|
| Modelo de nota (JSON schema 1, bloques tipados, spans, marcas, párrafos) | CI | Hecho | `src/core/model.c`, `tests/unit/test_model.c` |
| Conservación de campos desconocidos al reescribir | CI | Hecho | `extra_fields()` por tipo; prueba de roundtrip |
| Bloque desconocido conservado como `Raw` | CI | Hecho | `F_BLOCK_RAW` |
| Validación de nota (schema, id, límite de bloques) | CI | Hecho | `f_note_validate` |
| Bóveda: estructura `vault.toml`, `books/`, `assets/`, `.folio/` | CI | Hecho | `src/store/vault.c` |
| Libros (`book.toml`) y nombres de carpeta `<base>_<slug>` | CI | Hecho | `f_book_folder_name` usa los últimos 6 hex del id |
| Notas `<clave>_<id>.json` con claves fraccionales base62 de 12 caracteres | CI | Hecho | `src/core/ordering.c` |
| Escritura atómica (tmp + fsync + rename + fsync dir) | CI | Hecho | `src/store/atomic.c` |
| Bloqueo exclusivo de la bóveda (`flock`) | CI | Hecho | `f_vault_lock`; prueba `/store/lock` |
| Índice SQLite/FTS5 reconstruible | CI | Hecho | `src/store/index.c`; el JSON es la fuente de verdad |
| Búsqueda FTS con snippets | CI | Hecho | `f_index_search` |
| Papelera (mover, no borrar) | CI | Hecho | `.folio/trash/<fecha>-<id>/meta.json` |
| Versiones por nota (últimas 20) | CI | Hecho | `.folio/versions/<id>/` |
| Backups por hardlink | CI | Hecho | `store/backup.c`; manifiesto con BLAKE3, verificación y restauración a carpeta nueva, política automática configurable |
| Watcher de cambios externos | CI | Hecho | `store/watcher.c`: inotify con reserva de sondeo; recarga/conflicto en la UI |
| Journal de operaciones multiarchivo y recuperación | CI | Hecho | Instantáneas `.folio/recovery/<id>.json` al editar, limpieza al guardar y recuperación al abrir si son más nuevas que el disco |
| Cuarentena de archivos corruptos | CI | Hecho | `folio doctor --repair` mueve corruptas a `.folio/quarantine` (nunca borra) |
| Cifrado de bóveda Argon2id + XChaCha20-Poly1305 | CI | Hecho | `store/crypto.c`; abre y escribe bóvedas cifradas del original (compatibilidad bidireccional probada) |
| Frase de recuperación BIP39 (24 palabras) | CI | Pendiente | El keyring ya guarda `recovery_hash`; falta la lista de palabras |
| Importar notas existentes de la bóveda original | CI | Hecho | El formato es el mismo; `test_store` lee y escribe JSON real |

## Libros diarios

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Día lógico con hora de corte | CI | Hecho | `f_time_logical_date`, ajuste `daily.cutoff_hour` |
| Zona horaria IANA por libro | CI | Hecho | `f_time_date_in_zone`; el libro guarda `daily_timezone` |
| Crear/abrir el libro de hoy sin duplicados | CI | Hecho | `f_vault_daily_book`; prueba `/store/daily` |
| Patrones de título en español | CI | Hecho | `daily.title_format` con renderizador `%Y %m %d %B %A %F %j…` en español, editable en Preferencias y validado al guardar |
| DST y backfill de días pasados | CI | Hecho | Fecha lógica civil por zona (corte por hora local, inmune a DST 23/25 h); backfill inclusivo sin duplicados por API y CLI (`folio daily backfill`); tests deterministas con now fijado (`test_time`) |
| Renombrar sin duplicar | CI | Hecho | La identidad del diario es su fecha lógica: renombrar el título (y reabrir/backfill) no duplica y conserva el título; test espejo del original (`/store/daily-rename`) |

## Lienzo y geometría

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Coordenadas mundo/pantalla, viewport, zoom anclado al cursor | CI | Hecho | `src/layout/layout.c`; pruebas de ancla y fit |
| Zoom 25–400 % | CI | Hecho | `F_LAYOUT_MIN_ZOOM`/`MAX` |
| Flujo vertical + bloques anclados con z | CI | Hecho | `f_layout_note` |
| Hit-testing con orden Z | CI | Hecho | |
| Agrupación espacial (grid) para notas grandes | Ausente | Hecho | `FSpatialGrid`; culling en `f_layout_visible` |
| Culling de bloques fuera del viewport | CI | Hecho | |
| Guías inteligentes (snap) | CI | Hecho | `f_snap_rect`, opción `canvas.snap` |
| Recompone (orden visual → flujo) | CI | Hecho | `f_note_recompose` |
| Arrastrar, anclar y mover bloques | CI | Hecho | `canvas.c`: arrastre → `Placement::Free` |
| Redimensionar bloque libre | CI | Hecho | Asa inferior derecha |
| Selección múltiple + alineación | CI | Hecho | Marquee, Mayús/Ctrl, 6 alineaciones |
| Agrupación / desagrupación | Documentada | Hecho | Campo `groups` de primer nivel en la nota (D-022): selección conjunta, mover, redimensionar proporcional, Alt+clic individual, doble clic edita dentro, undo/redo; el Rust original lo conserva vía `extra` (round-trip del oráculo) |
| Cuadrícula opcional | CI | Hecho | Se dibuja y persiste |
| Restaurar posición y zoom por nota | CI | Hecho | `state.json` → `views` |

## Edición de texto

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Edición inline de cada bloque de texto | CI | Hecho | `GtkTextView` superpuesto (`src/ui/editor.c`) |
| Unicode, IME, portapapeles, saltos de línea | CI | Hecho | Lo aporta GTK; sin límite propio |
| Marcas: negrita, cursiva, subrayado, tachado, código, resaltado | CI | Hecho | Se mapean desde/hacia spans al confirmar |
| Superíndice/subíndice y enlaces conservados al no cambiar el texto | CI | Parcial | Si el texto no cambia se conserva el contenido original; si cambia, se reconstruye desde las marcas editables |
| Deshacer/rehacer de la nota | CI | Hecho | Snapshots en `canvas.c` (máx. 100) |
| Autoguardado y recuperación tras cierre súbito | CI | Hecho | Autosave + escritura atómica + versiones + journal `.folio/recovery` con recuperación al abrir |
| Barra de formato | CI | Hecho | Barra contextual: 8 marcas, estilos de párrafo, enlace (popover con URL) y color (muestras). Enlaces/colores por span se conservan al editar partes del párrafo (tags dinámicos en collect); verificado en Xvfb y en `canvas_ops` |
| Previsualización de solo lectura | CI | Pendiente | |
| Contador de palabras | CI | Hecho | Barra de estado |
| Atajos del editor (Ctrl+B…) | CI | Hecho | Ctrl+B/I/U/S alternan marcas sobre la selección o la palabra; al confirmar se reconstruyen los spans (verificado en Xvfb: la negrita llega al JSON) |

## Bloques y medios

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Texto | CI | Hecho | Render Pango con estilos y marcas |
| Tabla (render) | CI | Hecho | Rejilla + celdas |
| Tabla (edición) | CI | Parcial | Solo lectura en el lienzo; editor de tabla pendiente |
| Imagen: mostrar | CI | Hecho | Carga diferida, caché LRU con límite de 64 MB |
| Imagen: importar / pegar / arrastrar | CI | Parcial | Importación, Ctrl+V de textura/archivos y DnD llegan al canvas; falta validar el selector de archivos dentro de la E2E enriquecida |
| Audio/vídeo/file: tarjeta y apertura externa | CI | Parcial | Se dibujan y abren externamente; reproducción integrada pendiente |
| Tarjeta web | CI | Hecho | Título, URL, descripción, doble clic |
| Vista web viva | CI (feature `webkit`) | Hecho | WebKitGTK 6.0 embebido, se libera al cerrar/cambiar de nota |
| Dibujo vectorial: render | CI | Hecho | Trazos suavizados por cairo |
| Dibujo: editor (herramientas, color, grosor, borrador, undo) | CI | Hecho | `src/ui/drawing_editor.c` |
| Plugin | CI | Hecho | Bloques C y Lua |

## Plugins

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Descubrimiento por manifiesto | CI | Hecho | `plugins/<id>/manifest.toml` |
| Permisos declarados | CI | Pendiente | Se documentan en el manifiesto pero no se aplican |
| Firma Ed25519 | CI | Pendiente | |
| Runtime WASM de terceros | CI | Pendiente | Ver D-004: se sustituye por ABI C + Lua |
| Aislamiento de fallos | CI | Parcial | Un `.so` defectuoso no impide cargar los demás; un `.so` que hace `abort()` tumba el proceso (documentado) |
| Plugin nativo C con ABI versionada | Ausente | Rediseñado | `include/folio/plugin.h` |
| Plugin Lua con UI declarativa | Ausente | Rediseñado | Sandbox: base/table/string/math/utf8/coroutine; sin io/os/debug; límite de 32 MB y de instrucciones |
| Ejemplos funcionales | 5 (WASM) | 4 | Contador, Progreso, Reloj (C) y Saludo (Lua) |
| SDK/documentación | CI | Parcial | `docs/PLUGINS.md` |

## Exportación e importación

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Exportar Markdown | CI | Hecho | Con assets copiados junto al archivo |
| Exportar HTML autónomo | CI | Hecho | CSS incluido, imágenes relativas |
| Exportar PDF A4 paginado | CI | Hecho | Cairo/Pango |
| Importar Markdown saneado | CI | Pendiente | |

## Configuración y preferencias

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Esquema único GUI/TOML/CLI | CI | Parcial | `config.toml` editable; subconjunto de claves |
| Precedencia y recarga en caliente | CI | Pendiente | Se aplica al guardar preferencias |
| Persistencia de tema, cuadrícula, snap, autosave | CI | Hecho | `~/.config/folio/config.toml` |
| Persistencia de ventana, última bóveda/nota, zoom y colores | CI | Hecho | `~/.local/state/folio/state.json` |
| Diálogo de preferencias | CI | Hecho | Tema, cuadrícula, guías, hora de corte, zona, autosave |

## Interfaz

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| Ventana de tres paneles (libros, notas, editor) | CI | Hecho | |
| Crear/abrir bóveda | CI | Hecho | Diálogos de carpeta |
| Crear libro / libro de hoy | CI | Hecho | |
| Crear/eliminar nota (papelera) | CI | Hecho | Confirmación |
| Renombrar nota por título | CI | Hecho | Entrada de título |
| Búsqueda global | CI | Hecho | FTS5 |
| Reordenar notas | CI | Parcial | Motor y renombrado en C; el arrastre en la lista no está conectado |
| Mover notas entre libros | CI | Parcial | API del repositorio; DnD/«Mover a…» en UI pendiente |
| Papelera visible / restaurar | CI | Pendiente | |
| Estados vacíos y mensajes de error | CI | Parcial | Bienvenida y avisos; faltan estados por libro/búsqueda |
| Accesibilidad del lienzo | PI | Parcial | Widgets GTK nativos accesibles; el canvas dibujado no expone aún semántica AT-SPI |
| Atajos globales | CI | Parcial | Ctrl+N, Ctrl+O, Ctrl+, Ctrl+E, Ctrl+F5 |

## Plataforma, build y calidad

| Funcionalidad | Original | En C | Notas |
|---|---|---|---|
| App nativa Linux X11 | CI | Hecho | GTK4 sobre el backend X11 (probado en Xvfb privado) |
| Build sin Rust/Cargo | No aplica | Hecho | Meson + Ninja; `rust` no participa |
| Compilación incremental y paralela | Cargo | Hecho | Ninja; límites de jobs configurables |
| Perfiles desarrollo/release | Cargo | Hecho | `meson --buildtype` |
| Advertencias estrictas | clippy | Hecho | `-Wall -Wextra -Wpedantic -Wshadow -Wformat=2…` |
| ASan/UBSan | Rust Miri/otros | Hecho | `-Dsanitizers=true` |
| Valgrind | No | Hecho | Disponible en el entorno de pruebas |
| Fuzzing de parsers | `fuzz_import` | Pendiente | |
| Pruebas unitarias | CI | Hecho | 5 suites, GLib `g_test` |
| Pruebas de integración | CI | Hecho | Bóveda, cifrado compatible, plugins C/Lua |
| Pruebas gráficas end-to-end | CI | Hecho | `tests/e2e/run.sh` sobre Xvfb: edición, autosave, preferencias, cierre ordenado |
| Pruebas visuales automatizadas | CI | Parcial | Capturas Xvfb individuales, hashes y GIFs reales; comparación perceptual de este hito pendiente |
| Revisión visual por agente con visión (Junie) | No existía | Parcial | Informe independiente `artifacts/reviews/junie-folio-2-image-final-2026-12-12.json`; COD-01/02/03 se contrastaron/corrigieron después, falta re-auditar esos cambios y probar multi-float |
| Pruebas adversariales | `chaos.sh`, `security.sh` | Parcial | Mutaciones JSON, entradas hostiles, plugins rotos, Lua infinito; pendiente kill -9 durante guardado |
| Empaquetado (deb/pacman/flatpak) | PI | Hecho | `meson install` (binario, host, .desktop, icono, man); `tools/package.sh` genera el `.deb` (verificado) y `packaging/arch/PKGBUILD` el de Arch |

## Funcionalidades del original no migradas todavía (resumen honesto)

Cifrado de bóveda, importación de Markdown, reproducción de audio/vídeo,
editor de tablas, pegado de imágenes desde el portapapeles, watcher de archivos,
journal y backups, reordenar/mover notas con arrastre, papelera visible,
firma/permisos/WASM de plugins, barra de formato y previsualización del editor,
accesibilidad del lienzo y empaquetado. El detalle vive en
`IMPLEMENTATION_STATUS.md` y `KNOWN_ISSUES.md`.

## Actualización fase II (2026-12-09)

Esta sección sustituye el estado de las filas anteriores que entren en
conflicto. Todo lo listado como hecho tiene prueba ejecutada.

| Funcionalidad | Original Rust | Estado C | Evidencia |
|---|---|---|---|
| Frase de recuperación BIP39 (24 palabras) | Sí | Hecho | `tests/unit/test_bip39` (vectores oficiales) + cruce C→Rust y Rust→C con `tools/rust-oracle`; UI, CLI `vault recovery` |
| Recuperación de bóveda con la frase | Sí | Hecho | Diálogo de desbloqueo + `FOLIO_RECOVERY`; fixture Rust `tests/fixtures/recovery-vault` |
| Papelera: listar, restaurar, purgar | Sí | Hecho | Diálogo «Papelera…», `f_repository_trash_*`, prueba de integración con purga y symlink |
| Editor de tablas | Sí | Hecho (texto por celda) | `src/ui/table_editor.c`; celdas no tocadas intactas |
| Pegado de imágenes | Sí | Hecho | Ctrl+V en el lienzo (textura o archivos) |
| Arrastrar y soltar imágenes | Sí | Hecho | Drop de archivos y de texturas en el lienzo |
| Arrastrar y soltar notas / reordenar | Sí | Hecho | Filas arrastrables; reordenar y mover entre libros |
| Reproducción multimedia | Sí | Hecho | Reproductor interno GtkMediaFile (audio/vídeo) |
| Plugins WASM | Sí (wasmi) | Hecho | wasm3 + ABI original; `tests/unit/test_wasm` (render, evento, gas, registro) |
| Firma de plugins | Sí | Hecho | Ed25519; `tests/unit/test_plugin_signature` |
| Permisos efectivos de plugins | Sí | Hecho | Solo con firma válida; modo estricto opcional |
| Aislamiento de plugins | WASM sandbox | Hecho | WASM: sin WASI, memoria/gas limitados; nativos C: `folio-plugin-host` con Landlock + seccomp, capacidades vaciadas, supervisión de CPU en vuelo y render asíncrono (D-020, D-021) |
| Accesibilidad AT-SPI del lienzo | Parcial | Hecho | Espejo accesible con una fila por bloque visible (etiqueta por tipo/contenido, activación selecciona y edita); el lienzo conserva etiqueta, descripción y navegación por teclado |
| Comparación perceptual de capturas | No existía | Hecho | SSIM/PHASH/DSSIM en `tools/visual-review/visual_review.py` |
| Benchmarks de 100–10 000 elementos | No existía | Hecho | `tests/performance/layout_bench` |
| Pruebas de larga duración | No existía | Hecho | `tests/longrun/test_soak` (300 ciclos) + soak de WebKit |
| kill -9 durante el guardado | No existía | Hecho | `tests/adversarial/test_adversarial` |

## Actualización RC1 final (2026-12-10)

Sustituye el estado de las filas anteriores que entren en conflicto.

| Funcionalidad | Estado C | Evidencia |
|---|---|---|
| Grupos de bloques persistentes | Hecho | `test_model/groups`, round-trip con el Rust original (`note-roundtrip`), interacción real Xvfb (marquesina → agrupar → arrastrar → undo/redo → JSON) |
| Barra de formato contextual | Hecho | Xvfb: negrita por botón y estilo H1 por dropdown persisten en JSON; gestos en captura sin robar foco |
| Tema visual en plugins (ABI 2) | Hecho | `FolioPluginTheme` aditivo (ABI 1 sigue válido, `theme=NULL`); IPC al host aislado, `block.theme` en Lua, `folio_theme_*` en WASM; `test_plugins/theme` por píxel claro/oscuro; `notify::dark` en vivo |
| Diarios DST / backfill / patrones | Hecho | `test_time` (DST Madrid/NY, corte, patrones ES, fechas inválidas), `test_store/daily-backfill`, CLI `folio daily backfill` |
| WebKit con carga diferida | Hecho | Sin `DT_NEEDED` (verificado con readelf); −15 MB RSS/PSS medidos sin abrir webs; vista web funcional tras `dlopen`; degradación si falta la biblioteca |
| Arrastrar bloques (arreglo) | Hecho | `drag-begin` deriva la pulsación si corre antes que `pressed`; verificado con XTest (grupo movido y persistido) |
| Ventana 800×600 | Hecho | Toolbar desplazable, etiquetas elipsadas; auditoría Junie con correcciones verificadas por captura |
| Rendimiento por gestos | Hecho | `FOLIO_FRAME_LOG` + `frame_bench`: mediana de dibujo 0,02–0,24 ms (100–5000 bloques), layout solo en la primera pasada (~300 ms a 5000) |

## Actualización 1.0.1 (2026-12-11)

| Funcionalidad | Estado C | Evidencia |
|---|---|---|
| Enlaces/colores por span en edición | Hecho | `canvas_ops` (color+link+inserción asertados), Xvfb (muestras y persistencia), round-trip Rust conserva link/color |
| Renombrar diarios sin duplicar | Hecho | `/store/daily-rename` (espejo del test Rust `rename_book_does_not_create_duplicate`) |
| Duplicar grupo completo | Hecho | `canvas_ops`: grupo espejo con ids nuevos, undo/redo y desagrupación por grupo |
| Cierre con editor abierto | Hecho | El cierre confirma la edición antes de guardar (verificado: 60 caracteres tecleados persisten tras Ctrl+Q) |

## Continuación Folio 2.0 (2026-12-11, desarrollo experimental)

Esta tabla prevalece sobre las filas anteriores solo para el nuevo motor; no
implica que las capacidades pendientes existan en la aplicación.

| Capacidad Folio 2.0 | Estado | Evidencia y límite |
|---|---|---|
| Contrato común de composición por bloque | Parcial | `FComposition` gobierna imágenes ancladas en flujo, ancho completo, floats laterales y libre; dibujos/web/plugins aún no usan el mismo motor |
| Región inicial interactiva | Parcial | Nota nueva con región persistente; se renderiza/encuadra y `Ancho −/+` provoca reflujo y sobrevive a reabrir; falta multi-región |
| Geometría de línea frente a objetos | Parcial | Las exclusiones de imagen se consumen al medir y dibujar; hit-test y fragmentos también se usan durante la edición |
| Texto Unicode/Pango en fragmentos | Parcial | `GtkTextView` conserva Unicode/IME; Pango dibuja la vista compuesta; bidi mixto entre fragmentos sigue pendiente |
| Mapeo caret/selección | Parcial | Caret, selección visual y clicks usan offsets UTF-8 de fragmentos; `GtkTextMark` mantiene anclajes al editar; faltan escenarios bidi/IME extremos |
| Ajuste real de imagen en el documento | Parcial | E2E Xvfb: pegar en caret, izquierda/derecha, ancho completo, resize/move y persistencia con reflujo visible |
| Continuidad teclado/portapapeles/deshacer | Parcial | El buffer GTK permanece único; texto antes/después, selección y edición durante el float probados; falta cobertura amplia de undo/redo y selección entre bloques |
| Compatibilidad Rust 1.0.2 con campos nuevos | Pendiente | Aún no se ejecutó lector-escritor Rust sobre copias de fixtures sintéticos |
| Capturas/interacciones de Folio 2.0 | Parcial | `artifacts/visual/region-integration/`: floats, ancho completo, selección, resize/move, persistencia y GIFs reales; quedan demos heterogéneas y auditoría adversarial independiente |

La cola completa y sus puertas de aceptación se conserva en
`docs/FOLIO_2_0_ROADMAP.md`.

## Actualización Folio 2.0: imagen y edición continua (2026-12-12)

Esta sección prevalece sobre la actualización del 2026-12-11 para los
componentes de composición y edición.

| Capacidad | Estado | Evidencia y límite |
|---|---|---|
| Imagen pegada en caret de texto | Parcial | Ctrl+V desde GDK crea bloque con referencia a bloque/párrafo/offset; el `GtkTextMark` sigue inserciones y saltos de línea |
| Reflujo al editar | Parcial | Pango comparte exclusiones entre medición, dibujo, caret, selección y hit-test; texto sigue fluyendo mientras el objeto se mueve |
| Modos de imagen | Parcial | UI contextual con flujo, ancho completo, flotante a ambos lados y libre; el ancho de región refluye |
| Persistencia de geometría/anclaje | Hecho en C | E2E real guarda/cierra/reabre; referencias de anclaje se actualizan antes de commit y se convierten en libres al borrar el ancla |
| Validación de suites | Hecho | `20/20` release y `20/20` ASan/UBSan; `detect_leaks=0` por bloqueo conocido de LeakSanitizer/`ptrace` |
| Rendimiento de composición | Parcial / no cumple objetivo interactivo | Para `6000 B` y dos exclusiones (30 reconstrucciones aisladas), p50/p95/p99: `111/209/320 ms` release y `140/481/655 ms` ASan/UBSan; frames hacia Cairo p95 `7.479 ms` (222 muestras). No se midió input-to-display ni comparación equivalente con `v1.0.2` |
| Revisión adversarial Junie de imagen | Parcial | Resultado final válido y 13 capturas inspeccionadas; informe identifica límites de región fija, anclajes previos y coste de mover caret. Follow-up local documentado; falta re-auditar fixes y multi-float E2E |

## Actualización Folio 2.0 (2026-12-14)

Prevalece sobre las filas anteriores solo en las funcionalidades indicadas; no
convierte el motor experimental en equivalente completo del original.

| Capacidad | Estado actual | Evidencia y límite |
|---|---|---|
| Composición Pango estable al zoom | Hecho en la ruta probada | Draw/measure usan la misma métrica en coordenadas del documento; `test_composition` compara líneas y fast path de layout compartido a zoom 80.4%; faltan bidi mixto, otros DPI y benchmark comparable |
| Edición/selección continua alrededor de imagen | Parcial | Un GtkTextBuffer, selección real, copy externo y paste; el texto copiado se compara con el sufijo persistido. Falta rich clipboard, emoji/combining, IME extremo y varios objetos |
| Copia y navegación al mover imagen | Hecho en E2E sintética | Click reubica cursor compuesto, `Ctrl+Home/End` funciona en el buffer y se persiste un sentinel antes del párrafo; no sustituye pruebas de accesibilidad/AT-SPI |
| Portapapeles de imágenes | Hecho en proveedor probado | Textura GDK y bytes `image/png` MIME insertan imagen anclada y sobreviven a reopen; en este GDK el MIME se presenta también como `GDK_TYPE_TEXTURE`; DnD y selector de archivos no se probaron en la misma demo |
| Geometría y round-trip de imagen | Hecho en la demo de imagen | Mover, redimensionar, floats laterales, full-width, anchura de región y cierre/reapertura; el formato sigue siendo experimental |
| Auditoría visual de la demo | Parcial | Junie revisó 3 capturas finales; clipping y duplicación se refutaron con evidencia, y el posible solapamiento se contrastó con la caja/exclusión. No es auditoría completa de ergonomía ni de seguridad |
| Múltiples regiones, layouts heterogéneos y plugins dentro del flujo | Pendiente | Solo hay una región interactiva; ver `FOLIO_2_0_ROADMAP.md` y `FOLIO_2_0_HANDOFF.md` |
| Suites | Hecho para builds probados | Release `21/21`, ASan/UBSan `21/21`; LeakSanitizer no ejecutado por `ptrace` |
