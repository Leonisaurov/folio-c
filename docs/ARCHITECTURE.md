# Arquitectura de Folio C

## 1. Principio

Una aplicación de escritorio pequeña, no una plataforma empresarial. El código
se organiza por responsabilidad real, con interfaces mínimas entre módulos y
un único sentido de dependencia:

```text
core  ←  layout  ←  store  ←  render  ←  ui  ←  main
                         ↘  plugins  ↗
                         ↘  settings ↗
```

Reglas:

- `core` no conoce GTK ni el sistema de archivos (solo GLib, json-c, Pango
  para el layout de texto y libsodium/BLAKE3 para utilidades).
- `layout` depende de `core`, GLib y Pango; no depende de GTK ni de la UI.
- `store` depende de `core` (y de SQLite).
- `render` depende de `core` (Cairo/Pango/GdkPixbuf).
- `ui` depende de todo lo anterior y es el único que habla con GTK/X11.
- `plugins` define una ABI pública (`include/folio/plugin.h`) y un host que
  depende de `layout`/`store`.

## 2. Por qué GTK4 en C

El original es una app GTK4/Libadwaita. GTK4 es una biblioteca **escrita en C**
con interfaz C, backend X11 nativo y toda la pila de accesibilidad, IME,
portapapeles y diálogos del escritorio. Reescribir esos widgets a mano sobre
Xlib habría añadido miles de líneas de riesgo sin mejorar el producto. El
lienzo, que es lo específico de Folio, sí se dibuja a mano con Cairo/Pango
sobre un `GtkDrawingArea` y gestiona eventos, coordenadas, culling y cachés
propios. La decisión está registrada como D-001.

## 3. Módulos

### core (`src/core/`)

| Archivo | Responsabilidad |
|---|---|
| `model.[ch]` | Modelo de nota: `FNote`, `FBlock`, `FParagraph`, `FSpan`, media, dibujo, plugin, placement, contrato opcional `FComposition` y `FDocumentRegion`. Parseo/serialización JSON preservando campos desconocidos; validación de referencias, geometría, IDs y anclajes UTF-8. |
| `str.[ch]` | Utilidades de cadena, UTF-8, vectores de cadenas. |
| `time.[ch]` | RFC3339, día lógico con hora de corte, fechas ISO, zonas IANA. |
| `id.[ch]` | UUIDv7 desde `getrandom()`. |
| `ordering.[ch]` | Claves fraccionales base62 de 12 caracteres compatibles con el original. |
| `toml.[ch]` | Subconjunto TOML suficiente para bóveda, libros, configuración y manifiestos; conserva valores desconocidos como `RAW`. |
| `blake3.[ch]` | BLAKE3 en C puro, validado contra vectores de `b3sum`. |
| `import.[ch]` | Markdown saneado → nota. |

Propiedad de memoria: cada objeto tiene un `*_free` explícito; los objetos
JSON se gestionan con el refcount de json-c y toda estructura guarda su
propio `extra` con `json_object_get`.

### layout (`src/layout/`)

Geometría pura: `FRect`, `FPoint`, `FSize`, `FViewport` (mundo↔pantalla,
zoom anclado, pan, fit), `FLayout` con cajas por bloque, hit-testing con orden
Z, orden de recomposición, snapping a guías y `FSpatialGrid` (rejilla
uniforme hash) para consultar solo las celdas que caen en el viewport.
Complejidad de layout O(bloques); consultas O(celdas visibles).

`composition.[ch]` resta rectángulos de exclusión por banda de línea y fusiona
solapamientos; `text_composition.[ch]` usa Pango para fragmentar un párrafo,
aplicar atributos por rangos UTF-8 y mapear caret/selección. En la primera
integración de imagen, `layout.c`, `render/text.c` y `canvas.c` consumen esas
primitivas al medir/dibujar/hacer hit-test durante reposo y edición. El
`GtkTextView` sigue siendo la única fuente editable y se conserva para IME,
accesibilidad y clipboard; su superficie se oculta solo mientras el canvas
representa la composición fragmentada. La integración aún se limita a imagen:
secuencias bidi mixtas que cruzan fragmentos, cache/reflow incremental y los
demás tipos de objeto no están conectados.

### store (`src/store/`)

| Archivo | Responsabilidad |
|---|---|
| `atomic.[ch]` | Escritura atómica (tmp en el mismo directorio, fsync, rename, fsync del directorio), copia atómica, hardlink-o-copia, borrado recursivo. |
| `vault.[ch]` | `FVault` (vault.toml, lock flock), `FBook` (book.toml), creación/apertura de bóvedas y libros diarios. |
| `repository.[ch]` | CRUD de notas, listado ordenado, guardado con versiones, movimiento entre libros, reordenación fraccional, papelera, búsqueda, assets. |
| `index.[ch]` | Índice SQLite + FTS5 reconstruible con snippets. |
| `assets.[ch]` | Direccionamiento por contenido: `<hash>.<ext>`, importación BLAKE3 deduplicada. |

### render (`src/render/`)

- `theme`: tokens visuales claros/oscuros del sistema de diseño del original.
- `text`: layout y dibujo de párrafos con Pango, marcas de span (negrita,
  cursiva, código, resaltado, super/subíndice, color, enlace) y estilos de
  párrafo. Expone primitivas por párrafo para reutilizar en PDF y recibe
  fragmentos/exclusiones para la primera composición de imagen.
- `image`: carga/reescalado con GdkPixbuf y conversión a superficie Cairo
  ARGB32 premultiplicada.

### ui (`src/ui/`)

- `app`: `AdwApplication`, carga de configuración/estado, activación.
- `window`: ventana de tres paneles, acciones, menú, preferencias, diálogos,
  exportación, autosave y persistencia de estado.
- `canvas`: widget compuesto (`GtkBox` → `GtkOverlay` → `GtkDrawingArea`),
  dibujo de todos los tipos de bloque, interacción (zoom, pan, selección,
  marquee, arrastre, anclaje, redimensionado, alineación), undo por snapshots,
  caches (medidas de texto y superficies de imagen con límite), editor inline,
  composiciones ancladas de imagen (floats, ancho completo, drag/resize y
  hit-testing), vista web y bloques de plugin.
- `editor`: `GtkTextView` superpuesto que mapea párrafos/spans ↔ tags y
  reconstruye el contenido al confirmar; durante floats el canvas dibuja su
  representación Pango/cursor/selección mientras se conserva el buffer GTK. Si
  el texto no cambió mantiene el contenido original (enlaces, colores); las
  marcas GTK siguen offsets de objetos y se sincronizan al confirmar.
- `drawing_editor`: ventana modal de dibujo con color, grosor, borrador,
  deshacer y limpiar.
- `export`: Markdown, HTML autónomo y PDF A4 paginado; copia los assets junto
  al archivo exportado.

### plugins (`src/plugins/`)

Host `FPluginRegistry` que descubre `plugins/<id>/manifest.toml` en la bóveda.
Soporta dos lenguajes:

- **C nativo**: `.so` con ABI versionada (`FOLIO_PLUGIN_ABI_VERSION`),
  descriptor, bloques con `render`/`handle_event`. Carga con `GModule`, un
  plugin roto no impide cargar los demás.
- **Lua**: `.lua` ejecutado en un `lua_State` propio por plugin, con
  bibliotecas seguras (base, table, string, math, utf8, coroutine; sin
  io/os/debug/package), límite de memoria (32 MB) y de instrucciones por
  llamada. Devuelve una UI declarativa (rect, text, line, progress) que el
  host dibuja con Cairo.

### settings (`src/settings/`)

- `FSettings`: `$XDG_CONFIG_HOME/folio/config.toml`, editable, conserva claves
  desconocidas.
- `FState`: `$XDG_STATE_HOME/folio/state.json` para geometría de ventana,
  última bóveda/libro/nota, viewport por nota y colores recientes.

### diagnostics (`src/diagnostics/`)

Instrumentación opcional de arranque (`FOLIO_STARTUP_LOG=1`) y volcado del
canvas (`FOLIO_DEBUG_CANVAS=1`). Silenciosa por defecto.

## 4. Modelo de ejecución

- Un solo hilo principal para GTK/X11. No se toca X11 desde otros hilos.
- El trabajo pesado que podría bloquear la UI (reconstrucción del índice) se
  ejecuta de forma síncrona con estado visible; la migración a un pool de
  trabajadores está registrada como pendiente (D-010), porque la medición
  actual no muestra un beneficio claro en 1 vCPU.
- La app es dirigida por eventos: no hay bucle de renderizado continuo. En
  reposo el consumo medido es 0,00 % de CPU.

## 5. Renderizado del lienzo

- `GtkDrawingArea` con `draw_func` Cairo.
- Transformación mundo→pantalla aplicada con `cairo_scale`/`cairo_translate`;
  el texto se rasteriza a la resolución efectiva (nítido en cualquier zoom).
- Culling por `FSpatialGrid` + intersección del viewport.
- Orden de pintado estable por z y orden de inserción.
- Caché de medidas de texto por bloque+ancho, invalidada al cambiar el
  contenido.
- Caché LRU de superficies de imagen limitada a 64 MB.
- Repintado solo por `gtk_widget_queue_draw` cuando algo cambia.

## 6. Datos y compatibilidad

La bóveda es exactamente la del original: `vault.toml`, `books/*/book.toml`,
`books/*/notes/<clave>_<uuid>.json`, `assets/<aa>/<bb>/<blake3>.<ext>` y
`.folio/`. Los campos desconocidos de notas, bloques, spans y metadatos se
conservan al reescribir, de modo que una nota abierta y guardada por la
versión C mantiene todo lo que la versión Rust pudo haber escrito. Los campos
experimentales `composition` y `regions` hacen round-trip en el modelo C, pero
todavía no se ha probado que la versión Rust anterior pueda editarlos y
reescribirlos sin pérdida ni contradicción; no se consideran compatibles en
modo bidireccional hasta ejecutar ese oráculo con copias sintéticas.

## 7. Flujo de una edición

```text
doble clic en bloque de texto
  → GtkTextView superpuesto (tags ↔ spans)
  → Escape / pérdida de foco
  → f_editor_collect() reconstruye FTextContent
  → snapshot para undo
  → mark_changed(): invalida layout y caches, redibuja, emite «changed»
  → ventana: autosave con retardo
  → repositorio: versión anterior a .folio/versions, escritura atómica, índice
```

## 8. Errores

`GError` en las fronteras de módulo (store, plugins, exportación). La UI
muestra el mensaje en la barra de estado o en un diálogo, nunca aborta por un
archivo corrupto o un plugin defectuoso. Las funciones de dominio devuelven
`bool`/NULL con un `GError` opcional.

## 9. Fase II: nuevos subsistemas

- **`src/store/bip39.c`**: mnemónica inglesa de 2048 palabras; entropía ↔ 24
  palabras con checksum SHA-256. `crypto.c` la usa para crear y recuperar
  claves de bóveda (compatible con `bip39` de Rust).
- **`src/plugins/wasm_host.c`**: host WASM sobre wasm3 vendorizado en
  `third_party/wasm3`. Runtime nuevo por llamada, memoria y gas limitados,
  imports de permisos, lectura/escritura de la memoria lineal del invitado y
  renderizador de los nodos `UiNode` a Cairo.
- **`src/ui/table_editor.c`**: editor modal de tablas; escribe sobre la
  estructura existente para conservar celdas no editadas.
- **Papelera (`repository.c`)**: `f_repository_trash_list/restore/purge`, con
  metadatos compatibles con Rust y borrado que no sigue symlinks.
- **Firma de plugins (`plugin.c`)**: verificación Ed25519 (libsodium) de un
  mensaje canónico; los bytes verificados se cargan una vez (memfd para `.so`
  y `luaL_loadbuffer`/WASM en memoria).
- **Pruebas**: `tests/e2e/canvas_ops.c`, `tests/e2e/web_soak.c`,
  `tests/longrun/test_soak.c`, `tests/unit/test_{bip39,wasm,plugin_signature}.c`
  y la comparación perceptual en `tools/visual-review/visual_review.py`.

## 10. Continuación Folio 2.0: estado del motor de composición

`FComposition` es un contrato común opcional por bloque (modalidad, posición,
capa, dimensiones/restricciones, margen de exclusión y anclaje por bloque,
párrafo y byte UTF-8); no se añade una rama exclusiva para imágenes. Las
regiones persistidas guardan coordenadas de mundo, dimensiones, márgenes,
padding, IDs miembros, fondo, bloqueo y orden. El esquema sigue siendo
experimental y no cambia `F_SCHEMA_VERSION` en este hito.

El compositor Pango produce líneas y fragmentos consultables para caret y
selección, y evita ciclos ante una línea completamente bloqueada. Pendiente:
conectar su árbol de composición y mediciones al render y al editor existente,
mantener un único layout al editar, integrar inserción/undo y objetos reales,
y comprobar round-trip con lectores antiguos. La cola completa se mantiene en
`docs/FOLIO_2_0_ROADMAP.md`; sus primitivas no son aún una función de producto.
