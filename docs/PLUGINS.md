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
- Un descriptor o ABI incompatible se rechaza sin cargar símbolos a ciegas.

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

## Limitaciones actuales

- Los plugins C son de confianza: corren en el proceso (D-006).
- No se verifica firma ni se aplican permisos.
- Los plugins WASM del Folio original no se ejecutan (D-004).
