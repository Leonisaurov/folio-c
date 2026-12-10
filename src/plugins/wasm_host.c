#include "wasm_host.h"

#include <math.h>
#include <string.h>

#include <pango/pangocairo.h>
#include <wasm3.h>

#include <m3_env.h>

#define WASM_MEMORY_LIMIT (64u * 1024u * 1024u)
#define WASM_GAS_LIMIT (20ull * 1000ull * 1000ull)
#define WASM_STACK (64u * 1024u)

/* ------------------------------------------------------------ host imports */

static const void *host_http_allowed(IM3Runtime runtime,
                                    IM3ImportContext _ctx, uint64_t *_sp,
                                    void *_mem);
static const void *host_read_note_allowed(IM3Runtime runtime,
                                         IM3ImportContext _ctx, uint64_t *_sp,
                                         void *_mem);
static const void *host_storage_allowed(IM3Runtime runtime,
                                       IM3ImportContext _ctx, uint64_t *_sp,
                                       void *_mem);
static const void *host_theme_dark(IM3Runtime runtime,
                                   IM3ImportContext _ctx, uint64_t *_sp,
                                   void *_mem);
static const void *host_theme_rgba(IM3Runtime runtime,
                                   IM3ImportContext _ctx, uint64_t *_sp,
                                   void *_mem);

m3ApiRawFunction(host_http_allowed) {
  m3ApiReturnType(uint32_t)
  (void)_ctx;
  (void)_mem;
  FLoadedPlugin *plugin = m3_GetUserData(runtime);
  m3ApiReturn(plugin != NULL && plugin->perm_network ? 1u : 0u)
}

m3ApiRawFunction(host_read_note_allowed) {
  m3ApiReturnType(uint32_t)
  (void)_ctx;
  (void)_mem;
  FLoadedPlugin *plugin = m3_GetUserData(runtime);
  m3ApiReturn(plugin != NULL && plugin->perm_read_notes ? 1u : 0u)
}

m3ApiRawFunction(host_storage_allowed) {
  m3ApiReturnType(uint32_t)
  (void)_ctx;
  (void)_mem;
  FLoadedPlugin *plugin = m3_GetUserData(runtime);
  m3ApiReturn(plugin != NULL && plugin->perm_storage ? 1u : 0u)
}

m3ApiRawFunction(host_theme_dark) {
  m3ApiReturnType(uint32_t)
  (void)_ctx;
  (void)_mem;
  const FolioPluginTheme *theme = f_plugins_theme();
  m3ApiReturn(theme != NULL && theme->dark != 0 ? 1u : 0u)
}

/* Packed 0xAARRGGBB for idx: 0 paper, 1 window_bg, 2 text, 3 accent,
 * 4 border, 5 text_secondary. Light fallbacks when no theme is set. */
m3ApiRawFunction(host_theme_rgba) {
  m3ApiReturnType(uint32_t)
  (void)_ctx;
  (void)_mem;
  m3ApiGetArg(uint32_t, idx);
  static const double light[6][3] = {{1.0, 1.0, 1.0},
                                     {0.97, 0.97, 0.96},
                                     {0.12, 0.12, 0.12},
                                     {0.21, 0.52, 0.89},
                                     {0.85, 0.85, 0.84},
                                     {0.42, 0.42, 0.42}};
  const FolioPluginTheme *theme = f_plugins_theme();
  const float *src = NULL;
  if (theme != NULL) {
    switch (idx) {
      case 0: src = theme->paper; break;
      case 1: src = theme->window_bg; break;
      case 2: src = theme->text; break;
      case 3: src = theme->accent; break;
      case 4: src = theme->border; break;
      case 5: src = theme->text_secondary; break;
      default: src = NULL; break;
    }
  }
  uint32_t r = 0, g = 0, b = 0;
  if (src != NULL) {
    r = (uint32_t)(CLAMP(src[0], 0.0f, 1.0f) * 255.0f + 0.5f);
    g = (uint32_t)(CLAMP(src[1], 0.0f, 1.0f) * 255.0f + 0.5f);
    b = (uint32_t)(CLAMP(src[2], 0.0f, 1.0f) * 255.0f + 0.5f);
  } else if (idx < 6) {
    r = (uint32_t)(light[idx][0] * 255.0 + 0.5);
    g = (uint32_t)(light[idx][1] * 255.0 + 0.5);
    b = (uint32_t)(light[idx][2] * 255.0 + 0.5);
  }
  m3ApiReturn((255u << 24) | (r << 16) | (g << 8) | b)
}

/* Theme-aware default colors for declarative node rendering. */
static void wasm_theme_or(double dst[3], const float *src, double r, double g,
                          double b) {
  if (src != NULL) {
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
  } else {
    dst[0] = r;
    dst[1] = g;
    dst[2] = b;
  }
}

static void wasm_set_theme_rgb(cairo_t *cr, const float *src, double r,
                               double g, double b) {
  double rgb[3];
  wasm_theme_or(rgb, src, r, g, b);
  cairo_set_source_rgb(cr, rgb[0], rgb[1], rgb[2]);
}

/* 0 paper, 1 window_bg, 2 text, 3 accent, 4 border, 5 text_secondary. */
static const float *wasm_theme_field(int idx) {
  const FolioPluginTheme *theme = f_plugins_theme();
  if (theme == NULL) {
    return NULL;
  }
  switch (idx) {
    case 0: return theme->paper;
    case 1: return theme->window_bg;
    case 2: return theme->text;
    case 3: return theme->accent;
    case 4: return theme->border;
    case 5: return theme->text_secondary;
    default: return NULL;
  }
}

/* ------------------------------------------------------------- invocation */

static bool fail(char **error, const char *message) {
  if (error != NULL) {
    *error = g_strdup(message);
  }
  return false;
}

/* Runs one request in a fresh sandboxed runtime and returns the plugin's
 * response JSON (caller frees) or NULL. */
static char *wasm_call(FLoadedPlugin *plugin, const char *request_json,
                       char **error) {
  if (plugin->wasm_bytes == NULL) {
    fail(error, "el plugin WASM no está cargado");
    return NULL;
  }
  gsize wasm_length = 0;
  const uint8_t *wasm_data =
      g_bytes_get_data(plugin->wasm_bytes, &wasm_length);
  IM3Environment env = m3_NewEnvironment();
  if (env == NULL) {
    fail(error, "sin memoria para el entorno WASM");
    return NULL;
  }
  IM3Runtime runtime = m3_NewRuntime(env, WASM_STACK, plugin);
  if (runtime == NULL) {
    m3_FreeEnvironment(env);
    fail(error, "sin memoria para el runtime WASM");
    return NULL;
  }
  m3_SetResourceLimit(runtime, c_m3Limit_MemoryBytes, WASM_MEMORY_LIMIT);
  m3_SetResourceLimit(runtime, c_m3Limit_GasUnits, WASM_GAS_LIMIT);

  IM3Module module = NULL;
  M3Result result =
      m3_ParseModule(env, &module, wasm_data, (uint32_t)wasm_length);
  if (result != NULL) {
    char *message = g_strdup_printf("WASM inválido: %s", result);
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    fail(error, message);
    g_free(message);
    return NULL;
  }
  result = m3_LoadModule(runtime, module);
  if (result != NULL) {
    char *message = g_strdup_printf("no se pudo instanciar: %s", result);
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    fail(error, message);
    g_free(message);
    return NULL;
  }
  m3_LinkRawFunction(module, "env", "folio_http_allowed", "i()",
                     &host_http_allowed);
  m3_LinkRawFunction(module, "env", "folio_read_note_allowed", "i()",
                     &host_read_note_allowed);
  m3_LinkRawFunction(module, "env", "folio_storage_allowed", "i()",
                     &host_storage_allowed);
  m3_LinkRawFunction(module, "env", "folio_theme_dark", "i()",
                     &host_theme_dark);
  m3_LinkRawFunction(module, "env", "folio_theme_rgba", "i(i)",
                     &host_theme_rgba);

  char *response = NULL;
  IM3Function function = NULL;
  uint32_t api_version = 0;
  result = m3_FindFunction(&function, runtime, "folio_api_version");
  if (result == NULL) {
    result = m3_CallV(function);
  }
  if (result == NULL) {
    result = m3_GetResultsV(function, &api_version);
  }
  if (result != NULL || api_version != 1) {
    char *message = result != NULL
                        ? g_strdup_printf("folio_api_version: %s", result)
                        : g_strdup_printf("API WASM %u no soportada", api_version);
    fail(error, message);
    g_free(message);
    goto out;
  }

  gsize request_length = strlen(request_json);
  uint32_t request_ptr = 0;
  result = m3_FindFunction(&function, runtime, "folio_alloc");
  if (result == NULL) {
    result = m3_CallV(function, (uint32_t)request_length);
  }
  if (result == NULL) {
    result = m3_GetResultsV(function, &request_ptr);
  }
  size_t memory_size = 0;
  uint8_t *memory = m3_GetMemory(module, &memory_size, 0);
  if (result != NULL || memory == NULL) {
    fail(error, result != NULL ? result : "el plugin no exporta memory");
    goto out;
  }
  if ((gsize)request_ptr + request_length > memory_size) {
    fail(error, "folio_alloc devolvió una dirección fuera de memoria");
    goto out;
  }
  memcpy(memory + request_ptr, request_json, request_length);

  uint32_t response_length = 0;
  result = m3_FindFunction(&function, runtime, "folio_handle");
  if (result == NULL) {
    result = m3_CallV(function, request_ptr, (uint32_t)request_length);
  }
  if (result == NULL) {
    result = m3_GetResultsV(function, &response_length);
  }
  if (result != NULL) {
    fail(error, result);
    goto out;
  }
  /* folio_handle may have grown the memory: re-read pointer and size. */
  memory = m3_GetMemory(module, &memory_size, 0);
  if (memory == NULL || response_length > memory_size) {
    fail(error, "longitud de respuesta WASM inválida");
    goto out;
  }
  uint32_t result_ptr = 0;
  result = m3_FindFunction(&function, runtime, "folio_result_ptr");
  if (result == NULL) {
    result = m3_CallV(function);
  }
  if (result == NULL) {
    result = m3_GetResultsV(function, &result_ptr);
  }
  if (result != NULL) {
    fail(error, result);
    goto out;
  }
  uint32_t result_length = response_length;
  IM3Function length_function = NULL;
  if (m3_FindFunction(&length_function, runtime, "folio_result_len") ==
          NULL &&
      m3_CallV(length_function) == NULL) {
    uint32_t declared = 0;
    if (m3_GetResultsV(length_function, &declared) == NULL) {
      result_length = MIN(declared, response_length);
    }
  }
  memory = m3_GetMemory(module, &memory_size, 0);
  if (memory == NULL || (gsize)result_ptr + result_length > memory_size) {
    fail(error, "folio_result_ptr fuera de memoria");
    goto out;
  }
  response = g_strndup((const char *)memory + result_ptr, result_length);

out:
  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
  return response;
}

/* ------------------------------------------------------------- lifecycle */

bool f_wasm_plugin_load(FLoadedPlugin *plugin) {
  if (plugin->entry_bytes != NULL) {
    /* Verified bytes, read once: no second read that could be swapped. */
    plugin->wasm_bytes = g_bytes_ref(plugin->entry_bytes);
  } else {
    char *path = g_build_filename(plugin->dir, plugin->entry, NULL);
    char *data = NULL;
    gsize length = 0;
    GError *error = NULL;
    bool ok = g_file_get_contents(path, &data, &length, &error);
    g_free(path);
    if (!ok) {
      plugin->error = g_strdup_printf(
          "no se pudo leer el WASM: %s",
          error == NULL ? "desconocido" : error->message);
      g_clear_error(&error);
      return false;
    }
    plugin->wasm_bytes = g_bytes_new_take(data, length);
  }

  IM3Environment env = m3_NewEnvironment();
  IM3Module module = NULL;
  M3Result result = m3_ParseModule(
      env, &module, g_bytes_get_data(plugin->wasm_bytes, NULL),
      (uint32_t)g_bytes_get_size(plugin->wasm_bytes));
  if (result == NULL) {
    m3_FreeModule(module);
  }
  m3_FreeEnvironment(env);
  if (result != NULL) {
    plugin->error = g_strdup_printf("WASM inválido: %s", result);
    g_clear_pointer(&plugin->wasm_bytes, g_bytes_unref);
    return false;
  }
  plugin->wasm_loaded = true;
  return true;
}

void f_wasm_plugin_unload(FLoadedPlugin *plugin) {
  g_clear_pointer(&plugin->wasm_bytes, g_bytes_unref);
  if (plugin->ui_regions != NULL) {
    g_hash_table_destroy(plugin->ui_regions);
    plugin->ui_regions = NULL;
  }
  plugin->wasm_loaded = false;
}

/* --------------------------------------------------------------- drawing */

static void draw_text(cairo_t *cr, const char *text, double x, double y,
                      double size, bool bold, double color[3]) {
  if (text == NULL) {
    return;
  }
  PangoLayout *layout = pango_cairo_create_layout(cr);
  pango_layout_set_text(layout, text, -1);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, "Sans");
  pango_font_description_set_size(font, (int)(size * PANGO_SCALE));
  if (bold) {
    pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
  }
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  cairo_move_to(cr, x, y);
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

static const char *node_string(json_object *node, const char *field,
                               const char *fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(node, field, &value) && value != NULL &&
      json_object_is_type(value, json_type_string)) {
    return json_object_get_string(value);
  }
  return fallback;
}

static double node_number(json_object *node, const char *field,
                          double fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(node, field, &value) && value != NULL &&
      json_object_is_type(value, json_type_double)) {
    return json_object_get_double(value);
  }
  if (value != NULL && json_object_is_type(value, json_type_int)) {
    return (double)json_object_get_int64(value);
  }
  return fallback;
}

/* ------------------------------------------------------- hit regions */

typedef struct {
  char *id;
  char *kind; /* "button" | "checkbox" | "slider" */
  bool disabled;
  bool checked;
  double min;
  double max;
  double x;
  double y;
  double width;
  double height;
} FUiRegion;

static void ui_region_free(FUiRegion *region) {
  g_free(region->id);
  g_free(region->kind);
  g_free(region);
}

/* The node tree is rendered synchronously on the main thread, so the current
 * region list can travel in a file-static instead of through every helper. */
static GPtrArray *render_regions;

static void record_region(const char *kind, json_object *node, double x,
                          double y, double width, double height) {
  const char *id = node_string(node, "id", "");
  if (render_regions == NULL || *id == '\0') {
    return;
  }
  FUiRegion *region = g_new0(FUiRegion, 1);
  region->id = g_strdup(id);
  region->kind = g_strdup(kind);
  region->x = x;
  region->y = y;
  region->width = width;
  region->height = height;
  json_object *disabled = NULL;
  region->disabled = json_object_object_get_ex(node, "disabled", &disabled) &&
                     json_object_get_boolean(disabled);
  json_object *checked = NULL;
  region->checked = json_object_object_get_ex(node, "checked", &checked) &&
                    json_object_get_boolean(checked);
  region->min = node_number(node, "min", 0);
  region->max = node_number(node, "max", 1);
  g_ptr_array_add(render_regions, region);
}

static GHashTable *ensure_regions(FLoadedPlugin *plugin) {
  if (plugin->ui_regions == NULL) {
    plugin->ui_regions = g_hash_table_new_full(
        g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
  }
  return plugin->ui_regions;
}

bool f_wasm_plugin_hit(FLoadedPlugin *plugin, const char *block_id, double x,
                       double y, char **event_json) {
  if (plugin->ui_regions == NULL || block_id == NULL) {
    return false;
  }
  GPtrArray *regions = g_hash_table_lookup(plugin->ui_regions, block_id);
  if (regions == NULL) {
    return false;
  }
  /* Last drawn wins: the renderer walks the tree in order. */
  for (guint i = regions->len; i > 0; i--) {
    FUiRegion *region = g_ptr_array_index(regions, i - 1);
    if (region->disabled || x < region->x || x > region->x + region->width ||
        y < region->y || y > region->y + region->height) {
      continue;
    }
    json_object *event = json_object_new_object();
    json_object_object_add(event, "type", json_object_new_string("ui"));
    json_object_object_add(event, "id", json_object_new_string(region->id));
    if (strcmp(region->kind, "checkbox") == 0) {
      json_object *payload = json_object_new_object();
      json_object_object_add(payload, "checked",
                             json_object_new_boolean(!region->checked));
      json_object_object_add(event, "payload", payload);
    } else if (strcmp(region->kind, "slider") == 0) {
      double fraction = region->width > 0
                            ? CLAMP((x - region->x) / region->width, 0, 1)
                            : 0;
      json_object *payload = json_object_new_object();
      json_object_object_add(
          payload, "value",
          json_object_new_double(region->min +
                                 fraction * (region->max - region->min)));
      json_object_object_add(event, "payload", payload);
    } else {
      json_object_object_add(event, "payload", NULL); /* JSON null */
    }
    *event_json =
        g_strdup(json_object_to_json_string_ext(event,
                                               JSON_C_TO_STRING_PLAIN));
    json_object_put(event);
    return true;
  }
  return false;
}

static void render_node(json_object *node, cairo_t *cr, double x, double y,
                        double width, double *height);

static void render_children(json_object *node, cairo_t *cr, double x,
                            double y, double width, bool horizontal,
                            double *height) {
  json_object *children = NULL;
  double cursor = 0;
  double total = 0;
  if (!json_object_object_get_ex(node, "children", &children) ||
      children == NULL || !json_object_is_type(children, json_type_array)) {
    *height = 0;
    return;
  }
  gsize count = json_object_array_length(children);
  for (gsize i = 0; i < count; i++) {
    json_object *child = json_object_array_get_idx(children, i);
    double child_height = 0;
    if (horizontal) {
      double child_width = count > 0 ? width / (double)count : width;
      render_node(child, cr, x + cursor, y, child_width, &child_height);
      cursor += child_width;
    } else {
      render_node(child, cr, x, y + cursor, width, &child_height);
      cursor += child_height + 4;
    }
    total = MAX(total, cursor);
  }
  *height = total;
}

static void render_table(json_object *node, cairo_t *cr, double x, double y,
                         double width, double *height) {
  json_object *headers = NULL;
  json_object *rows = NULL;
  json_object_object_get_ex(node, "headers", &headers);
  json_object_object_get_ex(node, "rows", &rows);
  double cursor = y + 14;
  double color[3];
  {
    const FolioPluginTheme *theme = f_plugins_theme();
    wasm_theme_or(color, theme != NULL ? theme->text : NULL, 0.12, 0.12, 0.12);
  }
  if (headers != NULL && json_object_is_type(headers, json_type_array)) {
    GString *line = g_string_new(NULL);
    for (gsize i = 0; i < json_object_array_length(headers); i++) {
      if (i > 0) {
        g_string_append(line, "  ");
      }
      g_string_append(line, json_object_get_string(
                                json_object_array_get_idx(headers, i)));
    }
    draw_text(cr, line->str, x + 6, cursor, 12, true, color);
    g_string_free(line, TRUE);
    cursor += 18;
  }
  if (rows != NULL && json_object_is_type(rows, json_type_array)) {
    for (gsize r = 0; r < json_object_array_length(rows); r++) {
      json_object *row = json_object_array_get_idx(rows, r);
      GString *line = g_string_new(NULL);
      for (gsize c = 0; c < json_object_array_length(row); c++) {
        if (c > 0) {
          g_string_append(line, "  ");
        }
        json_object *cell = json_object_array_get_idx(row, c);
        g_string_append(line, json_object_get_string(cell));
      }
      draw_text(cr, line->str, x + 6, cursor, 12, false, color);
      g_string_free(line, TRUE);
      cursor += 16;
    }
  }
  wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.87, 0.87, 0.86);
  cairo_set_line_width(cr, 1);
  cairo_move_to(cr, x, y + 2);
  cairo_line_to(cr, x + width, y + 2);
  cairo_stroke(cr);
  *height = MAX(cursor - y + 4, 24);
}

static void render_chart(json_object *node, cairo_t *cr, double x, double y,
                         double width, double height, double *out_height) {
  json_object *series = NULL;
  json_object_object_get_ex(node, "series", &series);
  double bars = 0;
  if (series != NULL && json_object_is_type(series, json_type_array)) {
    for (gsize i = 0; i < json_object_array_length(series); i++) {
      json_object *item = json_object_array_get_idx(series, i);
      json_object *values = NULL;
      json_object_object_get_ex(item, "values", &values);
      if (values != NULL && json_object_is_type(values, json_type_array)) {
        bars = MAX(bars, (double)json_object_array_length(values));
      }
    }
  }
  double chart_height = MAX(height, 80);
  double bar_width =
      bars > 0 ? (width - 12) / bars : width;
  double max_value = 1;
  if (series != NULL && json_object_is_type(series, json_type_array) &&
      json_object_array_length(series) > 0) {
    json_object *values = NULL;
    json_object_object_get_ex(json_object_array_get_idx(series, 0), "values",
                              &values);
    if (values != NULL) {
      for (gsize i = 0; i < json_object_array_length(values); i++) {
        max_value = MAX(max_value,
                        json_object_get_double(json_object_array_get_idx(values, i)));
      }
    }
  }
  if (series != NULL && json_object_is_type(series, json_type_array)) {
    for (gsize s = 0; s < json_object_array_length(series); s++) {
      json_object *values = NULL;
      json_object_object_get_ex(json_object_array_get_idx(series, s),
                                "values", &values);
      if (values == NULL) {
        continue;
      }
      for (gsize i = 0; i < json_object_array_length(values); i++) {
        double value = json_object_get_double(json_object_array_get_idx(values, i));
        double h = (chart_height - 16) * value / max_value;
        if (s == 0) {
          wasm_set_theme_rgb(cr, wasm_theme_field(3), 0.21, 0.52, 0.89);
        } else {
          cairo_set_source_rgb(cr, 0.55, 0.65, 0.75);
        }
        cairo_rectangle(cr, x + 6 + (double)i * bar_width + s * 3,
                        y + chart_height - h - 4, MAX(bar_width - 6, 3), h);
        cairo_fill(cr);
      }
    }
  }
  *out_height = chart_height;
}

static void render_node(json_object *node, cairo_t *cr, double x, double y,
                        double width, double *height) {
  *height = 0;
  if (node == NULL || !json_object_is_type(node, json_type_object)) {
    return;
  }
  const char *type = node_string(node, "type", "");
  double color[3];
  {
    const FolioPluginTheme *theme = f_plugins_theme();
    wasm_theme_or(color, theme != NULL ? theme->text : NULL, 0.12, 0.12, 0.12);
  }
  if (strcmp(type, "column") == 0 || strcmp(type, "row") == 0) {
    render_children(node, cr, x, y, width, strcmp(type, "row") == 0, height);
  } else if (strcmp(type, "label") == 0) {
    const char *style = node_string(node, "style", "body");
    double size = strcmp(style, "title") == 0     ? 18
                  : strcmp(style, "caption") == 0 ? 11
                  : strcmp(style, "monospace") == 0 ? 12
                                                   : 13;
    draw_text(cr, node_string(node, "text", ""), x, y + size, size,
              strcmp(style, "title") == 0, color);
    *height = size + 8;
  } else if (strcmp(type, "heading") == 0) {
    draw_text(cr, node_string(node, "text", ""), x, y + 16, 16, true, color);
    *height = 24;
  } else if (strcmp(type, "button") == 0 || strcmp(type, "checkbox") == 0) {
    const char *label = node_string(node, "label", "");
    GString *text = g_string_new(NULL);
    if (strcmp(type, "checkbox") == 0) {
      json_object *checked = NULL;
      json_object_object_get_ex(node, "checked", &checked);
      g_string_append(text, checked != NULL &&
                                     json_object_get_boolean(checked)
                                 ? "☑ " : "☐ ");
    }
    g_string_append(text, label);
    wasm_set_theme_rgb(cr, wasm_theme_field(0), 0.93, 0.93, 0.92);
    cairo_rectangle(cr, x, y, MIN(width, 220), 28);
    cairo_fill_preserve(cr);
    wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.85, 0.85, 0.84);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    draw_text(cr, text->str, x + 8, y + 18, 13, false, color);
    g_string_free(text, TRUE);
    record_region(strcmp(type, "checkbox") == 0 ? "checkbox" : "button", node,
                  x, y, MIN(width, 220), 28);
    *height = 32;
  } else if (strcmp(type, "slider") == 0) {
    double value = node_number(node, "value", 0);
    double min = node_number(node, "min", 0);
    double max = node_number(node, "max", 1);
    double fraction = max > min ? CLAMP((value - min) / (max - min), 0, 1) : 0;
    wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.85, 0.85, 0.84);
    cairo_rectangle(cr, x, y + 10, width, 6);
    cairo_fill(cr);
    wasm_set_theme_rgb(cr, wasm_theme_field(3), 0.21, 0.52, 0.89);
    cairo_rectangle(cr, x, y + 10, width * fraction, 6);
    cairo_fill(cr);
    record_region("slider", node, x, y, width, 28);
    *height = 28;
  } else if (strcmp(type, "progress") == 0) {
    double value = node_number(node, "value", 0);
    double max = node_number(node, "max", 1);
    double fraction = max > 0 ? CLAMP(value / max, 0, 1) : 0;
    const char *label = node_string(node, "label", "");
    if (*label != '\0') {
      draw_text(cr, label, x, y + 12, 12, false, color);
    }
    wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.90, 0.90, 0.89);
    cairo_rectangle(cr, x, y + 18, width, 10);
    cairo_fill(cr);
    wasm_set_theme_rgb(cr, wasm_theme_field(3), 0.21, 0.52, 0.89);
    cairo_rectangle(cr, x, y + 18, width * fraction, 10);
    cairo_fill(cr);
    *height = 34;
  } else if (strcmp(type, "separator") == 0) {
    wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.87, 0.87, 0.86);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, x, y + 2);
    cairo_line_to(cr, x + width, y + 2);
    cairo_stroke(cr);
    *height = 8;
  } else if (strcmp(type, "spacer") == 0) {
    *height = node_number(node, "height", 12);
  } else if (strcmp(type, "table") == 0) {
    render_table(node, cr, x, y, width, height);
  } else if (strcmp(type, "chart") == 0) {
    const char *title = node_string(node, "title", "");
    if (*title != '\0') {
      draw_text(cr, title, x, y + 14, 13, true, color);
    }
    double chart_height = 0;
    render_chart(node, cr, x, y + (*title != '\0' ? 4 : 0), width, 90,
                 &chart_height);
    *height = chart_height + (*title != '\0' ? 18 : 0);
  } else if (strcmp(type, "diagram") == 0) {
    json_object *nodes = NULL;
    json_object_object_get_ex(node, "nodes", &nodes);
    double cursor = 0;
    if (nodes != NULL && json_object_is_type(nodes, json_type_array)) {
      for (gsize i = 0; i < json_object_array_length(nodes); i++) {
        json_object *item = json_object_array_get_idx(nodes, i);
        const char *label = node_string(item, "label", "");
        wasm_set_theme_rgb(cr, wasm_theme_field(0), 0.93, 0.95, 0.99);
        cairo_rectangle(cr, x, y + cursor, MIN(width, 200), 26);
        cairo_fill_preserve(cr);
        wasm_set_theme_rgb(cr, wasm_theme_field(4), 0.60, 0.70, 0.85);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        draw_text(cr, label, x + 8, y + cursor + 17, 12, false, color);
        cursor += 32;
      }
    }
    *height = cursor;
  } else {
    draw_text(cr, node_string(node, "text", ""), x, y + 14, 13, false, color);
    *height = 22;
  }
}

bool f_wasm_plugin_render(FLoadedPlugin *plugin, const char *block_id,
                         const char *state_json, cairo_t *cr, FRect rect,
                         char **error) {
  json_object *request = json_object_new_object();
  json_object_object_add(request, "command", json_object_new_string("render"));
  json_object *state =
      state_json != NULL && *state_json != '\0'
          ? json_tokener_parse(state_json)
          : NULL;
  json_object_object_add(request, "block_state", state);
  json_object_object_add(request, "payload", json_object_new_object());
  char *request_text = g_strdup(
      json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN));
  json_object_put(request);
  char *response_text = wasm_call(plugin, request_text, error);
  g_free(request_text);
  if (response_text == NULL) {
    return false;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  json_object *ui = NULL;
  bool ok = response != NULL &&
            json_object_object_get_ex(response, "ui", &ui) && ui != NULL;
  if (!ok) {
    fail(error, "respuesta WASM sin ui");
  } else {
    cairo_save(cr);
    cairo_translate(cr, rect.x, rect.y);
    cairo_rectangle(cr, 0, 0, rect.w, rect.h);
    cairo_clip(cr);
    /* No fixed light fill: the card behind the block provides the bg. */
    GPtrArray *regions =
        g_ptr_array_new_with_free_func((GDestroyNotify)ui_region_free);
    GPtrArray *previous = render_regions;
    render_regions = regions;
    double height = 0;
    render_node(ui, cr, 10, 8, MAX(rect.w - 20, 10), &height);
    render_regions = previous;
    if (block_id != NULL) {
      g_hash_table_replace(ensure_regions(plugin), g_strdup(block_id),
                           regions);
    } else {
      g_ptr_array_unref(regions);
    }
    cairo_restore(cr);
  }
  if (response != NULL) {
    json_object_put(response);
  }
  return ok;
}

char *f_wasm_plugin_event(FLoadedPlugin *plugin, const char *block_id,
                         const char *state_json, const char *event_json,
                         char **error) {
  (void)block_id;
  json_object *event =
      json_tokener_parse(event_json != NULL && *event_json != '\0' ? event_json
                                                                   : "{}");
  const char *command = "event";
  json_object *payload = event;
  if (event != NULL && strcmp(node_string(event, "type", ""), "ui") == 0) {
    command = node_string(event, "id", "event");
    payload = NULL;
    json_object_object_get_ex(event, "payload", &payload);
  }
  json_object *request = json_object_new_object();
  json_object_object_add(request, "command", json_object_new_string(command));
  json_object *block_state =
      state_json != NULL && *state_json != '\0'
          ? json_tokener_parse(state_json)
          : NULL;
  json_object_object_add(request, "block_state", block_state);
  json_object_object_add(request, "payload",
                         payload != NULL ? json_object_get(payload) : NULL);
  char *request_text = g_strdup(
      json_object_to_json_string_ext(request, JSON_C_TO_STRING_PLAIN));
  json_object_put(request);
  if (event != NULL) {
    json_object_put(event);
  }
  char *response_text = wasm_call(plugin, request_text, error);
  g_free(request_text);
  if (response_text == NULL) {
    return NULL;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  char *state_out = NULL;
  json_object *value = NULL;
  if (response != NULL &&
      json_object_object_get_ex(response, "state", &value)) {
    state_out = g_strdup(json_object_to_json_string_ext(
        value, JSON_C_TO_STRING_PLAIN));
  } else {
    fail(error, "respuesta WASM sin state");
  }
  if (response != NULL) {
    json_object_put(response);
  }
  return state_out;
}
