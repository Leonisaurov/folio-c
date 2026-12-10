# Plugins de Folio C

Folio admite dos tipos de plugin. Ambos viven en
`<bóveda>/plugins/<id>/manifest.toml` y se cargan de forma tolerante: un plugin
roto nunca impide arrancar ni bloquea a los demás.

## Manifiesto

```toml
schema = 1
id = "org.ejemplo.contador"      # inverso, estable
name = "Contador"
version = "1.0.0"
api = 1                         # FOLIO_PLUGIN_ABI_VERSION
entry = "contador.so"            # o "plugin.lua"
enabled = true                  # hay que activarlo explícitamente
description = "..."
author = "..."
license = "MIT"

[[blocks]]                      # también vale [blocks.contador]
id = "contador"
name = "Contador"
default_height = 120
```

`entry` es relativo al directorio del plugin; se rechazan rutas absolutas y
`..`. Si `api` no coincide con el host o `enabled = false`, el plugin aparece
con un error legible y no se carga.

## Plugins C

ABI en `include/folio/plugin.h` (versionada con
`FOLIO_PLUGIN_ABI_VERSION`). Un `.so` exporta:

```c
FolioPluginDescriptor *folio_plugin_descriptor(void);
size_t folio_plugin_block_count(void);
FolioPluginBlockType *folio_plugin_block_at(size_t index);
```

Cada bloque declara `block_type`, `display_name`, `default_height` y las
funciones opcionales:

```c
bool render(const FolioPluginBlock *block, cairo_t *cr,
            double width, double height, char **error);
char *handle_event(const FolioPluginBlock *block, const char *event_json,
                   char **error);
```

- El host hace `cairo_save`, traslada al origen del bloque, recorta y
  restaura después: el plugin no puede pintar fuera de su bloque.
- `block->state_json` es el estado JSON actual del bloque.
- `handle_event` devuelve un estado JSON nuevo (con `malloc`) o `NULL` si no
  cambia. El doble clic envía `{"type":"activate"}`.
- Un descriptor o ABI incompatible se rechaza sin cargar símbolos a ciegas:
  se aceptan ABI 1 y 2 (el manifiesto declara `api = 1` o `api = 2`).

### Tema visual (ABI 2)

`block->theme` apunta a un `FolioPluginTheme` (papel, fondo de ventana,
texto, texto secundario, acento y borde en RGB [0,1], más `dark` y `scale`)
o es `NULL` en bloques ABI 1. Solo se entrega a plugins cuyo descriptor
declara `abi_version >= 2`. El puntero solo es válido durante la llamada a
`render`/`handle_event`. Al cambiar el tema claro/oscuro, Folio repinta sin
reiniciar y la caché de renders aislados usa una clave distinta por tema.
En Lua el mismo tema llega como `block.theme` (tablas `{r,g,b}` numéricas,
aceptadas como color en cualquier campo de color) y en WASM mediante los
imports `folio_theme_dark()` y `folio_theme_rgba(idx)`.

Ejemplos funcionales en `plugins/examples/`: `counter`, `progress`, `clock`.

## Plugins Lua

Un `plugin.lua` se ejecuta en un `lua_State` propio. El host abre solo
`base`, `table`, `string`, `math`, `utf8` y `coroutine`; elimina `dofile`,
`loadfile`, `load`, `require`, `collectgarbage` y `print`. Límites: 32 MB de
memoria y 2 000 000 de instrucciones por render (500 000 por evento); un bucle
infinito se aborta con error en vez de congelar la aplicación.

El script define:

```lua
plugin = { id = "org.ejemplo.saludo", name = "Saludo", version = "1.0.0" }

function render(block)
  -- block = { plugin_id, block_type, block_id, width, height, state }
  return {
    { kind = "rect", x = 0, y = 0, w = block.width, h = block.height,
      color = "#fbfbfb", stroke = "#deddda", radius = 8 },
    { kind = "text", x = 14, y = 12, size = 16, weight = "bold",
      text = "Hola desde Lua" },
    { kind = "progress", x = 14, y = 40, w = block.width - 28, h = 10,
      value = block.state.count or 0, color = "#3584e4" },
  }
end

function handle_event(block, event)
  if event.type == "activate" then
    block.state.count = (block.state.count or 0) + 1
    return block.state   -- nuevo estado JSON
  end
end
```

Nodos de dibujo soportados:

| `kind` | Campos |
|---|---|
| `rect` | `x,y,w,h,radius,color,stroke,line_width` |
| `text` | `x,y,size,weight ("bold"),color,text` |
| `line` | `x1,y1,x2,y2,color,line_width` |
| `progress` | `x,y,w,h,value (0..1),color,background` |

Colores en `#rgb` o `#rrggbb`. El ejemplo está en
`plugins/examples/lua-hello/`.

## Instalar los ejemplos

```sh
ninja -C build
scripts/install-example-plugins.sh <bóveda>
```

Luego se insertan desde el botón de plugins de la barra de herramientas.
Doble clic en un bloque de plugin envía el evento `activate`.

## Plugins WASM

`entry = "plugin.wasm"` (o `language = "wasm"`). Se ejecuta el ABI original
sobre wasm3, sin WASI: `folio_api_version`, `folio_alloc`, `folio_handle`,
`folio_result_ptr`, `folio_result_len` y `memory` exportada; los imports
`env.folio_http_allowed`, `env.folio_read_note_allowed` y
`env.folio_storage_allowed` devuelven 1 solo con el permiso correspondiente.
Cada llamada usa un runtime nuevo con 64 MB de memoria y 20 M de gas como
máximo. La respuesta `{"state":..., "ui":...}` se dibuja con el renderizador
declarativo del host.

## Aislamiento de plugins nativos

Cada plugin nativo C se ejecuta en `folio-plugin-host`, un proceso auxiliar
propio (socketpair con tramas JSON + blob binario). El auxiliar aplica, en este
orden:

- Cierre de descriptores heredados, `chdir("/")`, señales y máscaras
  restablecidas, `umask 0077`, `PR_SET_DUMPABLE 0` y `PR_SET_PDEATHSIG`.
- Límites: AS 256 MB, NOFILE 32, NPROC 16, FSIZE 8 MB, CORE 0 y un backstop de
  CPU de 1 h (el presupuesto real se vigila por petición).
- Entorno limpio y Landlock: lectura/ejecución de librerías y del directorio del
  plugin, lectura de `/etc/fonts`, caché de fuentes del sistema y del usuario;
  escritura denegada; TCP denegado salvo permiso `network`.
- Capacidades vaciadas (aunque el proceso corra como UID 0) y bounding set
  reducido cuando el entorno lo permite.
- seccomp: deniega `ptrace`, `process_vm_*`, `pidfd_*`, `io_uring`, montajes,
  `execve`, `kill`/`tkill`/`tgkill`, `setsid`/`setpgid`, `keyctl`, `bpf`… y
  `socket()` completo cuando no hay permiso de red (Landlock solo cubre TCP;
  esto cierra UDP y sockets Unix). `clone` sigue permitido, limitado por NPROC.

El padre vigila cada petición: presupuesto de CPU por tipo (2 s interactivo,
10 s inicialización, 60 s para operaciones largas con
`FOLIO_PLUGIN_LONG_OP=1`) muestreado cada 100 ms sobre el árbol de procesos y
deadline de pared (15 s; 120 s para operaciones largas). Si se excede, se mata
el grupo de procesos entero aunque la petición siga en curso; si el plugin está
bloqueado sin consumir CPU, lo corta el deadline.

En la interfaz el render de plugins aislados es asíncrono: el lienzo dibuja un
estado de carga y se repinta cuando llega el resultado (caché de píxeles
acotada por plugin), así que escribir, desplazarse o cambiar de nota nunca
espera al plugin.

## Firma y permisos

```toml
[permissions]
network = false
read_notes = false
storage = false

[signature]
key_id = "mi-clave"
ed25519 = "base64..."
```

La firma (Ed25519) cubre el mensaje canónico:

```text
folio-plugin-v1
<id>
<version>
<entry>
<network><read_notes><storage>   (1/0 cada uno)
<blake3-hex de los bytes de entry>
```

Las claves públicas se declaran en
`$XDG_CONFIG_HOME/folio/trusted_keys.toml`:

```toml
[keys]
mi-clave = "base64..."
```

Sin firma válida no se conceden permisos; con
`FOLIO_REQUIRE_SIGNED_PLUGINS=1` el plugin ni se carga. Los bytes verificados
se cargan una sola vez (memfd para `.so`) para evitar sustituirlos entre la
verificación y la ejecución. `FOLIO_TRUSTED_KEYS` permite usar otro archivo de
claves (pruebas).

## Limitaciones actuales

- Los plugins nativos C corren aislados en `folio-plugin-host` (Landlock,
  seccomp, capacidades vaciadas, límites y supervisión), pero el `.so` se carga
  dentro de ese auxiliar: un plugin malicioso puede atacar a su propio host. La
  firma acredita procedencia, no comportamiento. WASM sigue siendo el backend
  más contenido.
- El renderizador WASM dibuja los nodos declarativos; botón, checkbox y slider
  son interactivos (el clic devuelve `{"type":"ui","id":...}` al plugin).
