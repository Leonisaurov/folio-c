#include "plugin.h"

#include <math.h>
#include <sys/mman.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <string.h>

#include <pango/pangocairo.h>

#include "core/blake3.h"
#include "core/toml.h"
#include "plugins/isolate.h"
#include "plugins/wasm_host.h"
#include "render/theme.h"

#include <sodium.h>

#ifdef FOLIO_HAVE_LUA
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#define LUA_MEMORY_LIMIT ((gsize)32 * 1024 * 1024)
#define LUA_RENDER_INSTRUCTIONS 2000000
#define LUA_EVENT_INSTRUCTIONS 500000
#endif

struct FPluginRegistry {
  GPtrArray *plugins;      /* FLoadedPlugin* */
  GHashTable *by_id;       /* id -> FLoadedPlugin* (borrowed) */
  GHashTable *block_index; /* "id:type" -> FLoadedBlock* (borrowed) */
  GFunc changed;           /* UI repaint hook for async plugin renders */
  gpointer changed_data;
};

/* Current visual theme shared with every plugin backend (native ABI 2,
 * Lua block.theme, WASM imports and the isolated host over IPC). Set from
 * the window's light/dark state; NULL until the canvas first applies one. */
static FolioPluginTheme current_theme = {0};
static bool theme_ready = false;

static void theme_copy3(float dst[3], const double src[3]) {
  dst[0] = (float)src[0];
  dst[1] = (float)src[1];
  dst[2] = (float)src[2];
}

void f_plugins_set_theme_dark(bool dark) {
  float scale = current_theme.scale;
  FTheme theme = f_theme_for(dark);
  theme_copy3(current_theme.paper, theme.paper_bg);
  theme_copy3(current_theme.window_bg, theme.window_bg);
  theme_copy3(current_theme.text, theme.text);
  theme_copy3(current_theme.text_secondary, theme.text_secondary);
  theme_copy3(current_theme.accent, theme.accent);
  theme_copy3(current_theme.border, theme.border);
  current_theme.dark = dark ? 1 : 0;
  current_theme.scale = scale > 0 ? scale : 1.0f;
  theme_ready = true;
}

void f_plugins_set_scale(double scale) {
  current_theme.scale = (float)(scale > 0 ? scale : 1.0);
}

const FolioPluginTheme *f_plugins_theme(void) {
  return theme_ready ? &current_theme : NULL;
}

/* ------------------------------------------------------------ lifecycle */

static void loaded_block_free(FLoadedBlock *block) {
  g_free(block->type);
  g_free(block->name);
  g_free(block);
}

static void loaded_plugin_free(FLoadedPlugin *plugin) {
  f_wasm_plugin_unload(plugin);
  f_isolated_shutdown(plugin);
  g_clear_pointer(&plugin->entry_bytes, g_bytes_unref);
#ifdef FOLIO_HAVE_LUA
  if (plugin->lua_state != NULL) {
    lua_close((lua_State *)plugin->lua_state);
    plugin->lua_state = NULL;
  }
#endif
  if (plugin->module != NULL) {
    g_module_close(plugin->module);
  }
  g_free(plugin->id);
  g_free(plugin->name);
  g_free(plugin->version);
  g_free(plugin->entry);
  g_free(plugin->dir);
  g_free(plugin->error);
  g_ptr_array_unref(plugin->blocks);
  g_free(plugin);
}

bool f_plugins_lua_available(void) {
#ifdef FOLIO_HAVE_LUA
  return true;
#else
  return false;
#endif
}

/* ------------------------------------------------------------- manifest */

static const char *section_value(FToml *toml, const char *section,
                                 const char *key, const char *fallback) {
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (g_strcmp0(entry->section, section) == 0 &&
        strcmp(entry->key, key) == 0 && entry->kind == F_TOML_STRING) {
      return entry->text;
    }
  }
  return fallback;
}

static double section_double(FToml *toml, const char *section, const char *key,
                             double fallback) {
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (g_strcmp0(entry->section, section) == 0 &&
        strcmp(entry->key, key) == 0) {
      if (entry->kind == F_TOML_DOUBLE) return entry->real;
      if (entry->kind == F_TOML_INT) return (double)entry->integer;
    }
  }
  return fallback;
}

static bool safe_entry_path(const char *entry) {
  if (entry == NULL || *entry == '\0' || g_path_is_absolute(entry)) {
    return false;
  }
  char **parts = g_strsplit(entry, "/", -1);
  bool ok = true;
  for (char **part = parts; *part != NULL; part++) {
    if (strcmp(*part, "..") == 0) {
      ok = false;
      break;
    }
  }
  g_strfreev(parts);
  return ok;
}

/* Signature: Ed25519 over a canonical message that binds the entry file to
 * the manifest fields that grant permissions. Trusted public keys live in
 * $XDG_CONFIG_HOME/folio/trusted_keys.toml ([keys] id = "base64"), or in the
 * file named by FOLIO_TRUSTED_KEYS. */
static bool verify_plugin_signature(FLoadedPlugin *plugin, FToml *manifest) {
  if (sodium_init() < 0) {
    return false;
  }
  const char *signature =
      section_value(manifest, "signature", "ed25519", NULL);
  if (signature == NULL) {
    return false;
  }
  const char *key_id = section_value(manifest, "signature", "key_id", "");
  const char *override = g_getenv("FOLIO_TRUSTED_KEYS");
  char *default_path =
      g_build_filename(g_get_user_config_dir(), "folio", "trusted_keys.toml",
                       NULL);
  const char *keys_path = override != NULL ? override : default_path;
  FToml *keys = f_toml_parse_file(keys_path, NULL);
  g_free(default_path);
  if (keys == NULL) {
    return false;
  }
  const char *public_key = section_value(keys, "keys", key_id, NULL);
  if (!safe_entry_path(plugin->entry)) {
    f_toml_free(keys);
    return false;
  }
  if (plugin->entry_bytes == NULL) {
    char *entry_path = g_build_filename(plugin->dir, plugin->entry, NULL);
    char *data = NULL;
    gsize length = 0;
    if (g_file_get_contents(entry_path, &data, &length, NULL)) {
      plugin->entry_bytes = g_bytes_new_take(data, length);
    }
    g_free(entry_path);
  }
  bool ok = false;
  if (public_key != NULL && plugin->entry_bytes != NULL) {
    gsize length = 0;
    const char *data = g_bytes_get_data(plugin->entry_bytes, &length);
    char *hash = f_blake3_hex(data, length);
    char *message = g_strdup_printf(
        "folio-plugin-v1\n%s\n%s\n%s\n%d%d%d\n%s", plugin->id,
        plugin->version, plugin->entry, plugin->perm_network,
        plugin->perm_read_notes, plugin->perm_storage, hash);
    g_free(hash);
    gsize signature_length = 0;
    gsize key_length = 0;
    guchar *signature_bytes = g_base64_decode(signature, &signature_length);
    guchar *key_bytes = g_base64_decode(public_key, &key_length);
    ok = signature_length == crypto_sign_BYTES &&
         key_length == crypto_sign_PUBLICKEYBYTES &&
         crypto_sign_verify_detached(signature_bytes, (unsigned char *)message,
                                    strlen(message), key_bytes) == 0;
    g_free(signature_bytes);
    g_free(key_bytes);
    g_free(message);
  }
  f_toml_free(keys);
  return ok;
}

static void collect_blocks(FToml *toml, FLoadedPlugin *plugin) {
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (!g_str_has_prefix(entry->section, "blocks.")) {
      continue;
    }
    const char *suffix = entry->section + strlen("blocks.");
    char *type = NULL;
    if (suffix[0] != '\0' && strspn(suffix, "0123456789") == strlen(suffix)) {
      type = g_strdup(section_value(toml, entry->section, "id", NULL));
    } else {
      type = g_strdup(suffix);
    }
    if (type == NULL || *type == '\0' || g_hash_table_contains(seen, type)) {
      g_free(type);
      continue;
    }
    g_hash_table_add(seen, g_strdup(type));
    FLoadedBlock *block = g_new0(FLoadedBlock, 1);
    block->type = type;
    block->name = g_strdup(section_value(toml, entry->section, "name", type));
    block->default_height =
        section_double(toml, entry->section, "default_height", 140.0);
    block->plugin = plugin;
    g_ptr_array_add(plugin->blocks, block);
  }
  g_hash_table_unref(seen);
}

/* --------------------------------------------------------------- C host */

/* Converting a gpointer to a function pointer is not allowed by ISO C;
 * reading the other member of a union is the idiom used by GLib itself. */
typedef union {
  gpointer object;
  FolioPluginDescriptor *(*descriptor)(void);
  size_t (*block_count)(void);
  FolioPluginBlockType *(*block_at)(size_t);
} FEntrySymbol;

static GModule *open_entry_module(FLoadedPlugin *plugin) {
#ifdef __linux__
  if (plugin->entry_bytes != NULL) {
    int fd = memfd_create("folio-plugin", MFD_CLOEXEC);
    if (fd >= 0) {
      gsize length = 0;
      const void *data = g_bytes_get_data(plugin->entry_bytes, &length);
      GModule *module = NULL;
      if (write(fd, data, length) == (gssize)length) {
        char *proc_path = g_strdup_printf("/proc/self/fd/%d", fd);
        module = g_module_open(proc_path, G_MODULE_BIND_LOCAL);
        g_free(proc_path);
      }
      g_close(fd, NULL);
      if (module != NULL) {
        return module;
      }
    }
  }
#endif
  char *entry_path = g_build_filename(plugin->dir, plugin->entry, NULL);
  GModule *module = g_module_open(entry_path, G_MODULE_BIND_LOCAL);
  g_free(entry_path);
  return module;
}

static void load_c_plugin(FLoadedPlugin *plugin) {
  /* Native plugins run out of process unless explicitly disabled. */
  if (f_isolation_available() &&
      g_strcmp0(g_getenv("FOLIO_PLUGIN_INPROCESS"), "1") != 0) {
    plugin->isolated = true;
    char *check_error = NULL;
    if (!f_isolated_check(plugin, &check_error)) {
      plugin->error = check_error != NULL
                          ? check_error
                          : g_strdup("el plugin aislado no se pudo cargar");
    }
    return;
  }
  GModule *module = open_entry_module(plugin);
  if (module == NULL) {
    plugin->error = g_strdup_printf("no se pudo cargar: %s", g_module_error());
    return;
  }
  plugin->module = module;
  FEntrySymbol symbol = {0};
  if (!g_module_symbol(module, "folio_plugin_descriptor", &symbol.object)) {
    plugin->error = g_strdup("falta folio_plugin_descriptor");
    return;
  }
  FolioPluginDescriptor *descriptor = symbol.descriptor();
  if (descriptor == NULL || descriptor->abi_version < FOLIO_PLUGIN_ABI_MIN ||
      descriptor->abi_version > FOLIO_PLUGIN_ABI_VERSION) {
    plugin->error = g_strdup("ABI del descriptor incompatible");
    return;
  }
  if (descriptor->id != NULL && *descriptor->id != '\0' &&
      strcmp(descriptor->id, plugin->id) != 0) {
    plugin->error = g_strdup_printf(
        "id del manifiesto (%s) no coincide con el binario (%s)", plugin->id,
        descriptor->id);
    return;
  }
  if (!g_module_symbol(module, "folio_plugin_block_count", &symbol.object) ||
      symbol.block_count == NULL) {
    plugin->error = g_strdup("faltan símbolos de bloques");
    return;
  }
  size_t count = symbol.block_count();
  for (size_t i = 0; i < count; i++) {
    FEntrySymbol at_symbol = {0};
    if (!g_module_symbol(module, "folio_plugin_block_at", &at_symbol.object) ||
        at_symbol.block_at == NULL) {
      break;
    }
    FolioPluginBlockType *vt = at_symbol.block_at(i);
    if (vt == NULL || vt->abi_version < FOLIO_PLUGIN_ABI_MIN ||
        vt->abi_version > FOLIO_PLUGIN_ABI_VERSION ||
        vt->block_type == NULL || *vt->block_type == '\0') {
      continue;
    }
    FLoadedBlock *match = NULL;
    for (guint b = 0; b < plugin->blocks->len; b++) {
      FLoadedBlock *candidate = g_ptr_array_index(plugin->blocks, b);
      if (strcmp(candidate->type, vt->block_type) == 0) {
        match = candidate;
        break;
      }
    }
    if (match == NULL) {
      match = g_new0(FLoadedBlock, 1);
      match->type = g_strdup(vt->block_type);
      match->name =
          g_strdup(vt->display_name != NULL ? vt->display_name : vt->block_type);
      match->default_height = vt->default_height > 0 ? vt->default_height : 140.0;
      match->plugin = plugin;
      g_ptr_array_add(plugin->blocks, match);
    }
    match->vt = vt;
    if (match->default_height <= 0 && vt->default_height > 0) {
      match->default_height = vt->default_height;
    }
  }
}

/* -------------------------------------------------------------- Lua host */

#ifdef FOLIO_HAVE_LUA

static void lua_count_hook(lua_State *L, lua_Debug *ar) {
  (void)ar;
  luaL_error(L, "límite de instrucciones excedido");
}

static void *lua_alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
  FLoadedPlugin *plugin = ud;
  if (nsize == 0) {
    if (plugin->lua_memory_used >= osize) {
      plugin->lua_memory_used -= osize;
    } else {
      plugin->lua_memory_used = 0;
    }
    free(ptr);
    return NULL;
  }
  size_t old = ptr != NULL ? osize : 0;
  if (nsize > old &&
      plugin->lua_memory_used + (nsize - old) > plugin->lua_memory_limit) {
    return NULL;
  }
  void *next = realloc(ptr, nsize);
  if (next != NULL) {
    plugin->lua_memory_used = plugin->lua_memory_used - old + nsize;
  }
  return next;
}

static void open_safe_libraries(lua_State *L) {
  static const luaL_Reg libraries[] = {
      {"_G", luaopen_base},       {LUA_TABLIBNAME, luaopen_table},
      {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
      {LUA_UTF8LIBNAME, luaopen_utf8},   {LUA_COLIBNAME, luaopen_coroutine},
      {NULL, NULL}};
  for (const luaL_Reg *lib = libraries; lib->func != NULL; lib++) {
    luaL_requiref(L, lib->name, lib->func, 1);
    lua_pop(L, 1);
  }
  static const char *const removed[] = {"dofile", "loadfile", "load",
                                        "require", "collectgarbage", "print",
                                        NULL};
  for (const char *const *name = removed; *name != NULL; name++) {
    lua_pushnil(L);
    lua_setglobal(L, *name);
  }
}

static void push_json(lua_State *L, json_object *object) {
  if (object == NULL) {
    lua_pushnil(L);
    return;
  }
  switch (json_object_get_type(object)) {
    case json_type_null:
      lua_pushnil(L);
      break;
    case json_type_boolean:
      lua_pushboolean(L, json_object_get_boolean(object));
      break;
    case json_type_int:
      lua_pushinteger(L, (lua_Integer)json_object_get_int64(object));
      break;
    case json_type_double:
      lua_pushnumber(L, (lua_Number)json_object_get_double(object));
      break;
    case json_type_string:
      lua_pushstring(L, json_object_get_string(object));
      break;
    case json_type_array: {
      size_t length = json_object_array_length(object);
      lua_createtable(L, (int)length, 0);
      for (size_t i = 0; i < length; i++) {
        push_json(L, json_object_array_get_idx(object, i));
        lua_rawseti(L, -2, (lua_Integer)i + 1);
      }
      break;
    }
    case json_type_object:
      lua_newtable(L);
      json_object_object_foreach(object, key, value) {
        push_json(L, value);
        lua_setfield(L, -2, key);
      }
      break;
  }
}

static json_object *lua_to_json(lua_State *L, int index, int depth) {
  if (depth > 16 || !lua_checkstack(L, 4)) {
    return NULL;
  }
  index = lua_absindex(L, index);
  switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
      return json_object_new_boolean(lua_toboolean(L, index));
    case LUA_TNUMBER:
      if (lua_isinteger(L, index)) {
        return json_object_new_int64((int64_t)lua_tointeger(L, index));
      }
      return json_object_new_double((double)lua_tonumber(L, index));
    case LUA_TSTRING:
      return json_object_new_string(lua_tostring(L, index));
    case LUA_TTABLE: {
      lua_Integer length = (lua_Integer)lua_rawlen(L, index);
      bool is_array = length > 0;
      for (lua_Integer i = 1; i <= length && is_array; i++) {
        lua_rawgeti(L, index, i);
        if (lua_isnil(L, -1)) {
          is_array = false;
        }
        lua_pop(L, 1);
      }
      if (is_array) {
        json_object *array = json_object_new_array();
        for (lua_Integer i = 1; i <= length; i++) {
          lua_rawgeti(L, index, i);
          json_object *value = lua_to_json(L, -1, depth + 1);
          lua_pop(L, 1);
          if (value != NULL) {
            json_object_array_add(array, value);
          }
        }
        return array;
      }
      json_object *object = json_object_new_object();
      lua_pushnil(L);
      while (lua_next(L, index) != 0) {
        const char *key = lua_tostring(L, -2);
        json_object *value = lua_to_json(L, -1, depth + 1);
        if (key != NULL && value != NULL) {
          json_object_object_add(object, key, value);
        } else if (value != NULL) {
          json_object_put(value);
        }
        lua_pop(L, 1);
      }
      return object;
    }
    default:
      return NULL;
  }
}

static char *lua_string_field(lua_State *L, int index, const char *field) {
  lua_getfield(L, index, field);
  char *value = NULL;
  if (lua_isstring(L, -1)) {
    value = g_strdup(lua_tostring(L, -1));
  }
  lua_pop(L, 1);
  return value;
}

static double lua_number_field(lua_State *L, int index, const char *field,
                               double fallback) {
  lua_getfield(L, index, field);
  double value = lua_isnumber(L, -1) ? (double)lua_tonumber(L, -1) : fallback;
  lua_pop(L, 1);
  return value;
}


static bool lua_color_field(lua_State *L, int index, const char *field,
                            double out[3]) {
  lua_getfield(L, index, field);
  bool ok = false;
  if (lua_isstring(L, -1)) {
    const char *text = lua_tostring(L, -1);
    if (text[0] == '#') {
      size_t length = strlen(text + 1);
      if (length == 3) {
        for (int i = 0; i < 3; i++) {
          char pair[3] = {text[1 + i], text[1 + i], 0};
          out[i] = (double)strtol(pair, NULL, 16) / 255.0;
        }
        ok = true;
      } else if (length >= 6) {
        for (int i = 0; i < 3; i++) {
          char pair[3] = {text[1 + i * 2], text[2 + i * 2], 0};
          out[i] = (double)strtol(pair, NULL, 16) / 255.0;
        }
        ok = true;
      }
    }
  } else if (lua_istable(L, -1)) {
    /* Numeric {r,g,b} components in [0,1] (e.g. block.theme.paper). */
    bool valid = true;
    for (int i = 0; i < 3; i++) {
      lua_rawgeti(L, -1, i + 1);
      if (lua_isnumber(L, -1)) {
        out[i] = CLAMP(lua_tonumber(L, -1), 0.0, 1.0);
      } else {
        valid = false;
      }
      lua_pop(L, 1);
    }
    ok = valid;
  }
  lua_pop(L, 1);
  return ok;
}

/* Theme-aware default color: plugin-specified colors still win via
 * lua_color_field afterwards; this only replaces the old fixed light
 * fallbacks so dark mode stays readable. */
static void theme_or(double dst[3], const float *theme_rgb, double r, double g,
                     double b) {
  if (theme_ready && theme_rgb != NULL) {
    dst[0] = theme_rgb[0];
    dst[1] = theme_rgb[1];
    dst[2] = theme_rgb[2];
  } else {
    dst[0] = r;
    dst[1] = g;
    dst[2] = b;
  }
}

static void draw_lua_text(lua_State *L, int index, cairo_t *cr) {
  char *text = lua_string_field(L, index, "text");
  if (text == NULL) {
    return;
  }
  double x = lua_number_field(L, index, "x", 0);
  double y = lua_number_field(L, index, "y", 0);
  double size = lua_number_field(L, index, "size", 12);
  char *weight = lua_string_field(L, index, "weight");
  double color[3];
  theme_or(color, theme_ready ? current_theme.text : NULL, 0.12, 0.12, 0.12);
  lua_color_field(L, index, "color", color);

  PangoLayout *layout = pango_cairo_create_layout(cr);
  pango_layout_set_text(layout, text, -1);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, "Sans");
  pango_font_description_set_size(font, (int)(size * PANGO_SCALE));
  if (weight != NULL && strcmp(weight, "bold") == 0) {
    pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
  }
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  cairo_move_to(cr, x, y);
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  g_free(text);
  g_free(weight);
}

static bool draw_lua_node(lua_State *L, int index, cairo_t *cr) {
  char *kind = lua_string_field(L, index, "kind");
  if (kind == NULL) {
    return true;
  }
  bool ok = true;
  if (strcmp(kind, "rect") == 0) {
    double x = lua_number_field(L, index, "x", 0);
    double y = lua_number_field(L, index, "y", 0);
    double w = lua_number_field(L, index, "w", 0);
    double h = lua_number_field(L, index, "h", 0);
    double radius = lua_number_field(L, index, "radius", 0);
    double color[3] = {1, 1, 1};
    bool filled = lua_color_field(L, index, "color", color);
    double stroke[3] = {0, 0, 0};
    bool stroked = lua_color_field(L, index, "stroke", stroke);
    double line_width = lua_number_field(L, index, "line_width", 1.0);
    double r = MIN(radius, MIN(w / 2, h / 2));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
    if (filled) {
      cairo_set_source_rgb(cr, color[0], color[1], color[2]);
      if (stroked) {
        cairo_fill_preserve(cr);
      } else {
        cairo_fill(cr);
      }
    }
    if (stroked) {
      cairo_set_source_rgb(cr, stroke[0], stroke[1], stroke[2]);
      cairo_set_line_width(cr, line_width);
      cairo_stroke(cr);
    }
  } else if (strcmp(kind, "text") == 0) {
    draw_lua_text(L, index, cr);
  } else if (strcmp(kind, "line") == 0) {
    double x1 = lua_number_field(L, index, "x1", 0);
    double y1 = lua_number_field(L, index, "y1", 0);
    double x2 = lua_number_field(L, index, "x2", 0);
    double y2 = lua_number_field(L, index, "y2", 0);
    double color[3];
  theme_or(color, theme_ready ? current_theme.text : NULL, 0.12, 0.12, 0.12);
    lua_color_field(L, index, "color", color);
    double line_width = lua_number_field(L, index, "line_width", 1.0);
    cairo_set_source_rgb(cr, color[0], color[1], color[2]);
    cairo_set_line_width(cr, line_width);
    cairo_move_to(cr, x1, y1);
    cairo_line_to(cr, x2, y2);
    cairo_stroke(cr);
  } else if (strcmp(kind, "progress") == 0) {
    double x = lua_number_field(L, index, "x", 0);
    double y = lua_number_field(L, index, "y", 0);
    double w = lua_number_field(L, index, "w", 100);
    double h = lua_number_field(L, index, "h", 10);
    double value = CLAMP(lua_number_field(L, index, "value", 0), 0.0, 1.0);
    double color[3];
    theme_or(color, theme_ready ? current_theme.accent : NULL, 0.21, 0.52,
             0.89);
    lua_color_field(L, index, "color", color);
    double background[3];
    theme_or(background, theme_ready ? current_theme.border : NULL, 0.88, 0.88,
             0.86);
    lua_color_field(L, index, "background", background);
    cairo_set_source_rgb(cr, background[0], background[1], background[2]);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, color[0], color[1], color[2]);
    cairo_rectangle(cr, x, y, w * value, h);
    cairo_fill(cr);
  } else {
    ok = false;
  }
  g_free(kind);
  return ok;
}

static bool draw_lua_nodes(lua_State *L, int index, cairo_t *cr,
                           char **error) {
  if (!lua_istable(L, index)) {
    return true;
  }
  int count = (int)lua_rawlen(L, index);
  for (int i = 1; i <= count; i++) {
    lua_rawgeti(L, index, i);
    if (!draw_lua_node(L, -1, cr)) {
      if (error != NULL && *error == NULL) {
        *error = g_strdup_printf("nodo Lua desconocido en la posición %d", i);
      }
    }
    lua_pop(L, 1);
  }
  return true;
}

static bool lua_setup(FLoadedPlugin *plugin) {
  plugin->lua_memory_limit = LUA_MEMORY_LIMIT;
#if LUA_VERSION_NUM >= 505
  lua_State *L = lua_newstate(lua_alloc, plugin, 0);
#else
  lua_State *L = lua_newstate(lua_alloc, plugin);
#endif
  if (L == NULL) {
    plugin->error = g_strdup("no se pudo crear el estado Lua");
    return false;
  }
  plugin->lua_state = L;
  open_safe_libraries(L);
  int status;
  if (plugin->entry_bytes != NULL) {
    gsize length = 0;
    const char *data = g_bytes_get_data(plugin->entry_bytes, &length);
    status = luaL_loadbuffer(L, data, length, plugin->entry);
  } else {
    char *path = g_build_filename(plugin->dir, plugin->entry, NULL);
    status = luaL_loadfile(L, path);
    g_free(path);
  }
  if (status == LUA_OK) {
    status = lua_pcall(L, 0, 0, 0);
  }
  if (status != LUA_OK) {
    plugin->error = g_strdup_printf("error Lua: %s", lua_tostring(L, -1));
    lua_settop(L, 0);
    return false;
  }
  lua_getglobal(L, "plugin");
  if (lua_istable(L, -1)) {
    char *name = lua_string_field(L, -1, "name");
    if (name != NULL) {
      g_free(plugin->name);
      plugin->name = name;
    }
    char *version = lua_string_field(L, -1, "version");
    if (version != NULL) {
      g_free(plugin->version);
      plugin->version = version;
    }
  }
  lua_settop(L, 0);
  return true;
}

static void push_block_table(lua_State *L, const char *plugin_id,
                             const char *block_type, const char *block_id,
                             const char *state_json, double width,
                             double height) {
  lua_createtable(L, 0, 6);
  lua_pushstring(L, plugin_id);
  lua_setfield(L, -2, "plugin_id");
  lua_pushstring(L, block_type);
  lua_setfield(L, -2, "block_type");
  lua_pushstring(L, block_id);
  lua_setfield(L, -2, "block_id");
  lua_pushnumber(L, width);
  lua_setfield(L, -2, "width");
  lua_pushnumber(L, height);
  lua_setfield(L, -2, "height");
  json_object *state =
      json_tokener_parse(state_json == NULL ? "{}" : state_json);
  if (state == NULL) {
    state = json_object_new_object();
  }
  push_json(L, state);
  json_object_put(state);
  lua_setfield(L, -2, "state");
  if (theme_ready) {
    lua_createtable(L, 0, 8);
    lua_pushboolean(L, current_theme.dark != 0);
    lua_setfield(L, -2, "dark");
    lua_pushnumber(L, current_theme.scale);
    lua_setfield(L, -2, "scale");
    struct {
      const char *name;
      const float *rgb;
    } fields[] = {{"paper", current_theme.paper},
                  {"window_bg", current_theme.window_bg},
                  {"text", current_theme.text},
                  {"text_secondary", current_theme.text_secondary},
                  {"accent", current_theme.accent},
                  {"border", current_theme.border}};
    for (guint i = 0; i < G_N_ELEMENTS(fields); i++) {
      lua_createtable(L, 3, 0);
      for (int c = 0; c < 3; c++) {
        lua_pushnumber(L, fields[i].rgb[c]);
        lua_rawseti(L, -2, c + 1);
      }
      lua_setfield(L, -2, fields[i].name);
    }
    lua_setfield(L, -2, "theme");
  }
}

static bool lua_render(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       cairo_t *cr, FRect rect, char **error) {
  lua_State *L = plugin->lua_state;
  if (L == NULL) {
    if (error != NULL) *error = g_strdup("plugin Lua no cargado");
    return false;
  }
  lua_settop(L, 0);
  lua_getglobal(L, "render");
  if (!lua_isfunction(L, -1)) {
    if (error != NULL) *error = g_strdup("el plugin Lua no define render()");
    lua_settop(L, 0);
    return false;
  }
  push_block_table(L, plugin->id, block_type, block_id, state_json, rect.w,
                   rect.h);
  lua_sethook(L, lua_count_hook, LUA_MASKCOUNT, LUA_RENDER_INSTRUCTIONS);
  int status = lua_pcall(L, 1, 1, 0);
  lua_sethook(L, NULL, 0, 0);
  if (status != LUA_OK) {
    if (error != NULL) {
      *error = g_strdup_printf("error Lua: %s", lua_tostring(L, -1));
    }
    lua_settop(L, 0);
    return false;
  }
  cairo_save(cr);
  cairo_translate(cr, rect.x, rect.y);
  cairo_rectangle(cr, 0, 0, rect.w, rect.h);
  cairo_clip(cr);
  bool ok = draw_lua_nodes(L, -1, cr, error);
  cairo_restore(cr);
  lua_settop(L, 0);
  return ok;
}

static char *lua_event(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       const char *event_json, char **error) {
  lua_State *L = plugin->lua_state;
  if (L == NULL) {
    return NULL;
  }
  lua_settop(L, 0);
  lua_getglobal(L, "handle_event");
  if (!lua_isfunction(L, -1)) {
    lua_settop(L, 0);
    return NULL;
  }
  push_block_table(L, plugin->id, block_type, block_id, state_json, 0, 0);
  json_object *event =
      json_tokener_parse(event_json == NULL ? "{}" : event_json);
  if (event == NULL) {
    event = json_object_new_object();
  }
  push_json(L, event);
  json_object_put(event);
  lua_sethook(L, lua_count_hook, LUA_MASKCOUNT, LUA_EVENT_INSTRUCTIONS);
  int status = lua_pcall(L, 2, 1, 0);
  lua_sethook(L, NULL, 0, 0);
  char *result = NULL;
  if (status != LUA_OK) {
    if (error != NULL) {
      *error = g_strdup_printf("error Lua: %s", lua_tostring(L, -1));
    }
  } else if (lua_istable(L, -1)) {
    json_object *state = lua_to_json(L, -1, 0);
    if (state != NULL) {
      result = g_strdup(
          json_object_to_json_string_ext(state, JSON_C_TO_STRING_PLAIN));
      json_object_put(state);
    }
  }
  lua_settop(L, 0);
  return result;
}

#else /* !FOLIO_HAVE_LUA */

static void load_lua_plugin(FLoadedPlugin *plugin) {
  plugin->error = g_strdup("soporte Lua no compilado en este binario");
}

static bool lua_render(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       cairo_t *cr, FRect rect, char **error) {
  (void)plugin; (void)block_type; (void)block_id; (void)state_json; (void)cr;
  (void)rect;
  if (error != NULL) *error = g_strdup("soporte Lua no compilado");
  return false;
}

static char *lua_event(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       const char *event_json, char **error) {
  (void)plugin; (void)block_type; (void)block_id; (void)state_json;
  (void)event_json;
  if (error != NULL) *error = g_strdup("soporte Lua no compilado");
  return NULL;
}

#endif /* FOLIO_HAVE_LUA */

#ifdef FOLIO_HAVE_LUA
static void load_lua_plugin(FLoadedPlugin *plugin) {
  if (!lua_setup(plugin)) {
    return;
  }
}
#endif

/* -------------------------------------------------------------- registry */

static void load_plugin(FPluginRegistry *registry, FVault *vault,
                        const char *folder, bool enabled_global) {
  char *dir = g_build_filename(f_vault_root(vault), "plugins", folder, NULL);
  char *manifest_path = g_build_filename(dir, "manifest.toml", NULL);
  if (!g_file_test(manifest_path, G_FILE_TEST_EXISTS)) {
    g_free(manifest_path);
    g_free(dir);
    return;
  }
  GError *error = NULL;
  FToml *manifest = f_toml_parse_file(manifest_path, &error);
  g_free(manifest_path);
  if (manifest == NULL) {
    g_clear_error(&error);
    g_free(dir);
    return;
  }
  FLoadedPlugin *plugin = g_new0(FLoadedPlugin, 1);
  plugin->host_fd = -1;
  plugin->dir = dir;
  plugin->id = g_strdup(f_toml_get_string(manifest, "id", folder));
  plugin->name = g_strdup(f_toml_get_string(manifest, "name", plugin->id));
  plugin->version = g_strdup(f_toml_get_string(manifest, "version", "0"));
  plugin->entry = g_strdup(f_toml_get_string(manifest, "entry", "plugin.so"));
  plugin->enabled = enabled_global && f_toml_get_bool(manifest, "enabled", true);
  plugin->blocks =
      g_ptr_array_new_with_free_func((GDestroyNotify)loaded_block_free);
  collect_blocks(manifest, plugin);

  const char *language = f_toml_get_string(manifest, "language", NULL);
  bool wasm = (language != NULL && strcmp(language, "wasm") == 0) ||
              g_str_has_suffix(plugin->entry, ".wasm");
  bool lua = !wasm && ((language != NULL && strcmp(language, "lua") == 0) ||
                       g_str_has_suffix(plugin->entry, ".lua"));
  plugin->language = wasm  ? F_PLUGIN_LANGUAGE_WASM
                     : lua ? F_PLUGIN_LANGUAGE_LUA
                           : F_PLUGIN_LANGUAGE_C;
  plugin->perm_network =
      f_toml_get_bool(manifest, "permissions.network", false);
  plugin->perm_read_notes =
      f_toml_get_bool(manifest, "permissions.read_notes", false);
  plugin->perm_storage =
      f_toml_get_bool(manifest, "permissions.storage", false);
  /* Declared permissions only take effect when the plugin is signed by a
   * trusted key; an unsigned plugin gets none of them. */
  plugin->signed_ok = verify_plugin_signature(plugin, manifest);
  if (!plugin->signed_ok) {
    plugin->perm_network = false;
    plugin->perm_read_notes = false;
    plugin->perm_storage = false;
  }

  int64_t api = f_toml_get_int(manifest, "api", 1);
  if (api < (int64_t)FOLIO_PLUGIN_ABI_MIN ||
      api > (int64_t)FOLIO_PLUGIN_ABI_VERSION) {
    plugin->error = g_strdup_printf(
        "API %" G_GINT64_FORMAT " no soportada (host: %u)", api,
        FOLIO_PLUGIN_ABI_VERSION);
  } else if (!plugin->enabled) {
    plugin->error = g_strdup("desactivado");
  } else if (!plugin->signed_ok &&
             g_strcmp0(g_getenv("FOLIO_REQUIRE_SIGNED_PLUGINS"), "1") == 0) {
    plugin->error = g_strdup("plugin sin firma válida (modo estricto)");
  } else if (!safe_entry_path(plugin->entry)) {
    plugin->error = g_strdup("entrada inválida en el manifiesto");
  } else if (wasm) {
    f_wasm_plugin_load(plugin);
  } else if (lua) {
    load_lua_plugin(plugin);
  } else {
    load_c_plugin(plugin);
  }

  f_toml_free(manifest);
  g_ptr_array_add(registry->plugins, plugin);
  g_hash_table_insert(registry->by_id, g_strdup(plugin->id), plugin);
  if (plugin->error == NULL) {
    for (guint b = 0; b < plugin->blocks->len; b++) {
      FLoadedBlock *block = g_ptr_array_index(plugin->blocks, b);
      if (block->vt != NULL || plugin->isolated ||
          plugin->language == F_PLUGIN_LANGUAGE_LUA ||
          plugin->language == F_PLUGIN_LANGUAGE_WASM) {
        char *key = g_strdup_printf("%s:%s", plugin->id, block->type);
        g_hash_table_insert(registry->block_index, key, block);
      }
    }
  }
}

FPluginRegistry *f_plugins_load(FVault *vault, bool enabled, GError **error) {
  FPluginRegistry *registry = g_new0(FPluginRegistry, 1);
  registry->plugins = g_ptr_array_new_with_free_func(
      (GDestroyNotify)loaded_plugin_free);
  registry->by_id = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  registry->block_index =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  if (vault == NULL) {
    return registry;
  }
  char *plugins_dir = g_build_filename(f_vault_root(vault), "plugins", NULL);
  GDir *dir = g_dir_open(plugins_dir, 0, NULL);
  if (dir != NULL) {
    const char *folder = NULL;
    while ((folder = g_dir_read_name(dir)) != NULL) {
      if (folder[0] == '.') {
        continue;
      }
      load_plugin(registry, vault, folder, enabled);
    }
    g_dir_close(dir);
  }
  g_free(plugins_dir);
  return registry;
}

void f_plugins_free(FPluginRegistry *registry) {
  if (registry == NULL) {
    return;
  }
  g_ptr_array_unref(registry->plugins);
  g_hash_table_unref(registry->by_id);
  g_hash_table_unref(registry->block_index);
  g_free(registry);
}

GPtrArray *f_plugins_plugins(FPluginRegistry *registry) {
  return registry == NULL ? NULL : registry->plugins;
}

FLoadedPlugin *f_plugins_find(FPluginRegistry *registry, const char *plugin_id) {
  if (registry == NULL || plugin_id == NULL) {
    return NULL;
  }
  return g_hash_table_lookup(registry->by_id, plugin_id);
}

FLoadedBlock *f_plugins_block(FPluginRegistry *registry, const char *plugin_id,
                              const char *block_type) {
  if (registry == NULL || plugin_id == NULL || block_type == NULL) {
    return NULL;
  }
  char *key = g_strdup_printf("%s:%s", plugin_id, block_type);
  FLoadedBlock *block = g_hash_table_lookup(registry->block_index, key);
  g_free(key);
  return block;
}

static void registry_ready(gpointer data, gpointer user_data) {
  (void)user_data;
  FPluginRegistry *registry = data;
  if (registry->changed != NULL) {
    registry->changed(registry->changed_data, NULL);
  }
}

void f_plugins_set_changed_callback(FPluginRegistry *registry, GFunc callback,
                                    gpointer data) {
  if (registry == NULL) {
    return;
  }
  registry->changed = callback;
  registry->changed_data = data;
}

/* UI path: isolated native plugins render without blocking the GTK loop.
 * Every other plugin backend keeps the synchronous call (bounded by its own
 * instruction or gas limits). */
bool f_plugins_render_async(FPluginRegistry *registry, const char *plugin_id,
                            const char *block_type, const char *block_id,
                            const char *state_json, cairo_t *cr, FRect rect,
                            char **error) {
  FLoadedBlock *block = f_plugins_block(registry, plugin_id, block_type);
  if (block == NULL) {
    if (error != NULL) {
      *error = g_strdup("plugin o bloque no disponible");
    }
    return false;
  }
  if (block->plugin->isolated) {
    f_isolated_set_ready_callback(block->plugin, registry_ready, registry);
    return f_isolated_render_async(block->plugin, block_type, block_id,
                                  state_json, cr, rect, error);
  }
  return f_plugins_render(registry, plugin_id, block_type, block_id,
                          state_json, cr, rect, error);
}

bool f_plugins_render(FPluginRegistry *registry, const char *plugin_id,
                      const char *block_type, const char *block_id,
                      const char *state_json, cairo_t *cr, FRect rect,
                      char **error) {
  FLoadedBlock *block = f_plugins_block(registry, plugin_id, block_type);
  if (block == NULL) {
    if (error != NULL) {
      *error = g_strdup("plugin o bloque no disponible");
    }
    return false;
  }
  if (block->plugin->isolated) {
    return f_isolated_render(block->plugin, block_type, block_id, state_json, cr,
                            rect, error);
  }
  if (block->plugin->language == F_PLUGIN_LANGUAGE_WASM) {
    return f_wasm_plugin_render(block->plugin, block_id, state_json, cr, rect,
                               error);
  }
  if (block->plugin->language == F_PLUGIN_LANGUAGE_LUA || block->vt == NULL) {
    return lua_render(block->plugin, block_type, block_id, state_json, cr, rect,
                      error);
  }
  if (block->vt->render == NULL) {
    if (error != NULL) {
      *error = g_strdup("el bloque no implementa render");
    }
    return false;
  }
  FolioPluginBlock info = {FOLIO_PLUGIN_ABI_VERSION, block_id, plugin_id,
                           block_type, state_json, rect.w, rect.h};
  info.abi_version = block->vt->abi_version;
  info.theme = (block->vt->abi_version >= 2 && theme_ready) ? &current_theme
                                                           : NULL;
  cairo_save(cr);
  cairo_translate(cr, rect.x, rect.y);
  cairo_rectangle(cr, 0, 0, rect.w, rect.h);
  cairo_clip(cr);
  char *plugin_error = NULL;
  bool ok = block->vt->render(&info, cr, rect.w, rect.h, &plugin_error);
  cairo_restore(cr);
  if (!ok && error != NULL) {
    *error = plugin_error != NULL ? g_strdup(plugin_error)
                                  : g_strdup("el plugin falló al dibujar");
  }
  if (plugin_error != NULL) {
    folio_plugin_error_free(plugin_error);
  }
  return ok;
}

char *f_plugins_event(FPluginRegistry *registry, const char *plugin_id,
                      const char *block_type, const char *block_id,
                      const char *state_json, const char *event_json,
                      char **error) {
  FLoadedBlock *block = f_plugins_block(registry, plugin_id, block_type);
  if (block == NULL) {
    if (error != NULL) {
      *error = g_strdup("plugin o bloque no disponible");
    }
    return NULL;
  }
  if (block->plugin->isolated) {
    return f_isolated_event(block->plugin, block_type, block_id, state_json,
                            event_json, error);
  }
  if (block->plugin->language == F_PLUGIN_LANGUAGE_WASM) {
    return f_wasm_plugin_event(block->plugin, block_id, state_json, event_json,
                               error);
  }
  if (block->plugin->language == F_PLUGIN_LANGUAGE_LUA || block->vt == NULL) {
    return lua_event(block->plugin, block_type, block_id, state_json, event_json,
                     error);
  }
  if (block->vt->handle_event == NULL) {
    if (error != NULL) {
      *error = g_strdup("el bloque no admite eventos");
    }
    return NULL;
  }
  FolioPluginBlock info = {FOLIO_PLUGIN_ABI_VERSION, block_id, plugin_id,
                           block_type, state_json, 0, 0};
  info.abi_version = block->vt->abi_version;
  info.theme = (block->vt->abi_version >= 2 && theme_ready) ? &current_theme
                                                           : NULL;
  char *plugin_error = NULL;
  char *state = block->vt->handle_event(&info, event_json, &plugin_error);
  if (plugin_error != NULL) {
    if (error != NULL) {
      *error = g_strdup(plugin_error);
    }
    folio_plugin_error_free(plugin_error);
  }
  return state;
}

void f_plugins_event_async(FPluginRegistry *registry, const char *plugin_id,
                           const char *block_type, const char *block_id,
                           const char *state_json, const char *event_json,
                           FPluginEventDone done, gpointer data,
                           char **error) {  FLoadedBlock *block = f_plugins_block(registry, plugin_id, block_type);
  if (block == NULL) {
    if (error != NULL) {
      *error = g_strdup("plugin o bloque no disponible");
    }
    if (done != NULL) {
      done(data, block_id, NULL, g_strdup("plugin o bloque no disponible"));
    }
    return;
  }
  if (block->plugin->isolated) {
    if (!f_isolated_event_async(block->plugin, block_type, block_id,
                               state_json, event_json, done, data, error) &&
        error != NULL && *error == NULL) {
      *error = g_strdup("el plugin está ocupado");
    }
    return;
  }
  char *event_error = NULL;
  char *state = f_plugins_event(registry, plugin_id, block_type, block_id,
                                state_json, event_json, &event_error);
  if (done != NULL) {
    done(data, block_id, state, event_error);
  } else {
    g_free(state);
    g_free(event_error);
  }
}

bool f_plugins_hit(FPluginRegistry *registry, const char *plugin_id,
                   const char *block_type, const char *block_id,
                   const char *state_json, double x, double y,
                   char **event_json) {
  (void)state_json;
  FLoadedBlock *block = f_plugins_block(registry, plugin_id, block_type);
  if (block == NULL || block_id == NULL) {
    return false;
  }
  if (block->plugin->language == F_PLUGIN_LANGUAGE_WASM) {
    return f_wasm_plugin_hit(block->plugin, block_id, x, y, event_json);
  }
  return false;
}
