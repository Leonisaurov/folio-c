#include "settings.h"

#include <json-c/json.h>
#include <string.h>

#include "core/model.h"
#include "store/atomic.h"

FSettings *f_settings_load(GError **error) {
  FSettings *settings = g_new0(FSettings, 1);
  char *dir = g_build_filename(g_get_user_config_dir(), "folio", NULL);
  settings->path = g_build_filename(dir, "config.toml", NULL);
  g_free(dir);
  if (g_file_test(settings->path, G_FILE_TEST_EXISTS)) {
    settings->toml = f_toml_parse_file(settings->path, error);
    if (settings->toml == NULL) {
      g_free(settings->path);
      g_free(settings);
      return NULL;
    }
  } else {
    settings->toml = f_toml_new();
  }
  return settings;
}

bool f_settings_save(FSettings *settings, GError **error) {
  char *text = f_toml_to_string(settings->toml);
  bool ok = f_atomic_write_string(settings->path, text, error);
  g_free(text);
  return ok;
}

void f_settings_free(FSettings *settings) {
  if (settings == NULL) {
    return;
  }
  g_free(settings->path);
  f_toml_free(settings->toml);
  g_free(settings);
}

const char *f_settings_string(FSettings *settings, const char *key,
                              const char *fallback) {
  return f_toml_get_string(settings->toml, key, fallback);
}

bool f_settings_bool(FSettings *settings, const char *key, bool fallback) {
  return f_toml_get_bool(settings->toml, key, fallback);
}

int64_t f_settings_int(FSettings *settings, const char *key, int64_t fallback) {
  return f_toml_get_int(settings->toml, key, fallback);
}

void f_settings_set_string(FSettings *settings, const char *key,
                           const char *value) {
  f_toml_set_string(settings->toml, key, value);
}

void f_settings_set_bool(FSettings *settings, const char *key, bool value) {
  f_toml_set_bool(settings->toml, key, value);
}

void f_settings_set_int(FSettings *settings, const char *key, int64_t value) {
  f_toml_set_int(settings->toml, key, value);
}

/* ----------------------------------------------------------------- state */

FState *f_state_load(void) {
  FState *state = g_new0(FState, 1);
  char *dir = g_build_filename(g_get_user_state_dir(), "folio", NULL);
  state->path = g_build_filename(dir, "state.json", NULL);
  state->data_dir = g_build_filename(g_get_user_data_dir(), "folio", NULL);
  g_free(dir);
  gsize length = 0;
  char *bytes = NULL;
  if (g_file_test(state->path, G_FILE_TEST_EXISTS)) {
    GError *local = NULL;
    if (g_file_get_contents(state->path, &bytes, &length, &local)) {
      state->root = f_json_parse(bytes, (gssize)length, NULL);
      g_free(bytes);
    }
    g_clear_error(&local);
  }
  if (state->root == NULL) {
    state->root = json_object_new_object();
  }
  return state;
}

bool f_state_save(FState *state) {
  if (state == NULL) {
    return false;
  }
  char *text = f_json_to_pretty(state->root);
  GError *local = NULL;
  bool ok = f_atomic_write_string(state->path, text, &local);
  g_clear_error(&local);
  g_free(text);
  return ok;
}

void f_state_free(FState *state) {
  if (state == NULL) {
    return;
  }
  g_free(state->path);
  g_free(state->data_dir);
  json_object_put(state->root);
  g_free(state);
}

static json_object *state_get_object(FState *state, const char *key,
                                     bool create) {
  json_object *value = NULL;
  if (!json_object_object_get_ex(state->root, key, &value) || value == NULL) {
    if (!create) {
      return NULL;
    }
    value = json_object_new_object();
    json_object_object_add(state->root, key, value);
  }
  return value;
}

const char *f_state_string(FState *state, const char *key, const char *fallback) {
  json_object *value = NULL;
  if (!json_object_object_get_ex(state->root, key, &value) || value == NULL ||
      !json_object_is_type(value, json_type_string)) {
    return fallback;
  }
  return json_object_get_string(value);
}

void f_state_set_string(FState *state, const char *key, const char *value) {
  json_object_object_add(state->root, key,
                         value == NULL ? NULL : json_object_new_string(value));
}

const char *f_state_last_vault(FState *state) {
  return f_state_string(state, "last_vault", NULL);
}

void f_state_set_last_vault(FState *state, const char *path) {
  f_state_set_string(state, "last_vault", path);
}

void f_state_last_location(FState *state, const char **book_id,
                           const char **note_id) {
  json_object *location = state_get_object(state, "last_location", false);
  if (book_id != NULL) {
    *book_id = NULL;
    json_object *value = NULL;
    if (location != NULL &&
        json_object_object_get_ex(location, "book", &value) && value != NULL) {
      *book_id = json_object_get_string(value);
    }
  }
  if (note_id != NULL) {
    *note_id = NULL;
    json_object *value = NULL;
    if (location != NULL &&
        json_object_object_get_ex(location, "note", &value) && value != NULL) {
      *note_id = json_object_get_string(value);
    }
  }
}

void f_state_set_last_location(FState *state, const char *book_id,
                               const char *note_id) {
  json_object *location = state_get_object(state, "last_location", true);
  if (book_id != NULL) {
    json_object_object_add(location, "book", json_object_new_string(book_id));
  }
  if (note_id != NULL) {
    json_object_object_add(location, "note", json_object_new_string(note_id));
  }
}

void f_state_window(FState *state, int *width, int *height, bool *maximized) {
  json_object *window = state_get_object(state, "window", false);
  json_object *value = NULL;
  if (width != NULL) {
    *width = 1280;
    if (window != NULL &&
        json_object_object_get_ex(window, "width", &value) && value != NULL) {
      *width = json_object_get_int(value);
    }
  }
  if (height != NULL) {
    *height = 820;
    if (window != NULL &&
        json_object_object_get_ex(window, "height", &value) && value != NULL) {
      *height = json_object_get_int(value);
    }
  }
  if (maximized != NULL) {
    *maximized = false;
    if (window != NULL &&
        json_object_object_get_ex(window, "maximized", &value) && value != NULL) {
      *maximized = json_object_get_boolean(value) != 0;
    }
  }
}

void f_state_set_window(FState *state, int width, int height, bool maximized) {
  json_object *window = state_get_object(state, "window", true);
  json_object_object_add(window, "width", json_object_new_int(width));
  json_object_object_add(window, "height", json_object_new_int(height));
  json_object_object_add(window, "maximized", json_object_new_boolean(maximized));
}

void f_state_view(FState *state, const char *note_id, double *zoom,
                  double *offset_x, double *offset_y, bool *known) {
  json_object *views = state_get_object(state, "views", false);
  json_object *view = NULL;
  bool found = views != NULL &&
               json_object_object_get_ex(views, note_id, &view) && view != NULL;
  if (known != NULL) {
    *known = found;
  }
  json_object *value = NULL;
  if (zoom != NULL) {
    *zoom = 1.0;
    if (found && json_object_object_get_ex(view, "zoom", &value) && value != NULL) {
      *zoom = json_object_get_double(value);
    }
  }
  if (offset_x != NULL) {
    *offset_x = 0;
    if (found && json_object_object_get_ex(view, "x", &value) && value != NULL) {
      *offset_x = json_object_get_double(value);
    }
  }
  if (offset_y != NULL) {
    *offset_y = 0;
    if (found && json_object_object_get_ex(view, "y", &value) && value != NULL) {
      *offset_y = json_object_get_double(value);
    }
  }
}

void f_state_set_view(FState *state, const char *note_id, double zoom,
                      double offset_x, double offset_y) {
  json_object *views = state_get_object(state, "views", true);
  json_object *view = json_object_new_object();
  json_object_object_add(view, "zoom", json_object_new_double(zoom));
  json_object_object_add(view, "x", json_object_new_double(offset_x));
  json_object_object_add(view, "y", json_object_new_double(offset_y));
  json_object_object_add(views, note_id, view);
  /* Bound the map so it cannot grow forever. */
  if (json_object_object_length(views) > 200) {
    json_object_object_foreach(views, key, value) {
      (void)value;
      json_object_object_del(views, key);
      break;
    }
  }
}

GPtrArray *f_state_recent_colors(FState *state) {
  GPtrArray *colors = g_ptr_array_new_with_free_func(g_free);
  json_object *array = NULL;
  if (json_object_object_get_ex(state->root, "recent_colors", &array) &&
      array != NULL && json_object_is_type(array, json_type_array)) {
    size_t length = json_object_array_length(array);
    for (size_t i = 0; i < length; i++) {
      json_object *item = json_object_array_get_idx(array, i);
      if (item != NULL && json_object_is_type(item, json_type_string)) {
        g_ptr_array_add(colors, g_strdup(json_object_get_string(item)));
      }
    }
  }
  return colors;
}

void f_state_push_recent_color(FState *state, const char *color) {
  if (color == NULL || *color == '\0') {
    return;
  }
  GPtrArray *colors = f_state_recent_colors(state);
  GPtrArray *unique = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(unique, g_strdup(color));
  for (guint i = 0; i < colors->len && unique->len < 8; i++) {
    const char *candidate = g_ptr_array_index(colors, i);
    if (strcmp(candidate, color) != 0) {
      g_ptr_array_add(unique, g_strdup(candidate));
    }
  }
  json_object *array = json_object_new_array();
  for (guint i = 0; i < unique->len; i++) {
    json_object_array_add(array,
                          json_object_new_string(g_ptr_array_index(unique, i)));
  }
  json_object_object_add(state->root, "recent_colors", array);
  g_ptr_array_unref(unique);
  g_ptr_array_unref(colors);
}
