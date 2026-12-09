#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/toml.h"

/* User-editable configuration: $XDG_CONFIG_HOME/folio/config.toml.
 * Unknown keys are preserved on rewrite. */
typedef struct {
  char *path;
  FToml *toml;
} FSettings;

/* App-managed session state: $XDG_STATE_HOME/folio/state.json.
 * Window geometry, last vault/book/note, per-note viewport and recent colors. */
typedef struct {
  char *path;
  char *data_dir;
  struct json_object *root;
} FState;

FSettings *f_settings_load(GError **error);
bool f_settings_save(FSettings *settings, GError **error);
void f_settings_free(FSettings *settings);

const char *f_settings_string(FSettings *settings, const char *key,
                              const char *fallback);
bool f_settings_bool(FSettings *settings, const char *key, bool fallback);
int64_t f_settings_int(FSettings *settings, const char *key, int64_t fallback);
void f_settings_set_string(FSettings *settings, const char *key,
                           const char *value);
void f_settings_set_bool(FSettings *settings, const char *key, bool value);
void f_settings_set_int(FSettings *settings, const char *key, int64_t value);

FState *f_state_load(void);
bool f_state_save(FState *state);
void f_state_free(FState *state);

const char *f_state_last_vault(FState *state);
void f_state_set_last_vault(FState *state, const char *path);
void f_state_last_location(FState *state, const char **book_id,
                           const char **note_id);
void f_state_set_last_location(FState *state, const char *book_id,
                               const char *note_id);
void f_state_window(FState *state, int *width, int *height, bool *maximized);
void f_state_set_window(FState *state, int width, int height, bool maximized);
void f_state_view(FState *state, const char *note_id, double *zoom,
                  double *offset_x, double *offset_y, bool *known);
void f_state_set_view(FState *state, const char *note_id, double zoom,
                      double offset_x, double offset_y);
GPtrArray *f_state_recent_colors(FState *state);
void f_state_push_recent_color(FState *state, const char *color);
const char *f_state_string(FState *state, const char *key, const char *fallback);
void f_state_set_string(FState *state, const char *key, const char *value);
