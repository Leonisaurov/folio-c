#pragma once

#include <glib.h>
#include <gmodule.h>
#include <stdbool.h>

#include "folio/plugin.h"
#include "layout/layout.h"
#include "store/vault.h"

typedef enum {
  F_PLUGIN_LANGUAGE_C = 0,
  F_PLUGIN_LANGUAGE_LUA,
  F_PLUGIN_LANGUAGE_WASM,
} FPluginLanguage;

typedef struct FLoadedPlugin FLoadedPlugin;
typedef struct FLoadedBlock FLoadedBlock;

struct FLoadedBlock {
  char *type;
  char *name;
  double default_height;
  FolioPluginBlockType *vt; /* NULL for Lua blocks */
  FLoadedPlugin *plugin;    /* borrowed owner */
};

struct FLoadedPlugin {
  char *id;
  char *name;
  char *version;
  char *entry;
  char *dir;
  char *error; /* non-NULL when the plugin failed to load */
  bool enabled;
  FPluginLanguage language;
  GModule *module;      /* C plugins */
  void *lua_state;      /* Lua plugins (lua_State*) */
  GBytes *entry_bytes; /* verified bytes of the entry file, read once */
  GBytes *wasm_bytes;  /* WASM plugins */
  bool wasm_loaded;
  gpointer ui_regions; /* WASM widget hit regions (wasm_host.c) */
  bool signed_ok; /* entry file signed by a trusted Ed25519 key */
  bool isolated;  /* native C plugin running in folio-plugin-host */
  int host_fd;    /* socket to the isolated worker (-1 when none) */
  int host_pid;
  guint host_requests; /* completed requests on the current worker */
  gpointer async_state; /* non-blocking render state (isolate.c) */
  bool perm_network;
  bool perm_read_notes;
  bool perm_storage;
  gsize lua_memory_used;
  gsize lua_memory_limit;
  GPtrArray *blocks;    /* FLoadedBlock* */
};

typedef struct FPluginRegistry FPluginRegistry;

FPluginRegistry *f_plugins_load(FVault *vault, bool enabled, GError **error);
void f_plugins_free(FPluginRegistry *registry);

GPtrArray *f_plugins_plugins(FPluginRegistry *registry); /* FLoadedPlugin* */
FLoadedPlugin *f_plugins_find(FPluginRegistry *registry, const char *plugin_id);
FLoadedBlock *f_plugins_block(FPluginRegistry *registry, const char *plugin_id,
                             const char *block_type);

bool f_plugins_render(FPluginRegistry *registry, const char *plugin_id,
                      const char *block_type, const char *block_id,
                      const char *state_json, cairo_t *cr, FRect rect,
                      char **error);

/* Non-blocking render for the UI. Returns true when the block was painted;
 * false with *error untouched means "still loading" (a repaint is requested
 * through the changed callback when it is ready). */
bool f_plugins_render_async(FPluginRegistry *registry, const char *plugin_id,
                            const char *block_type, const char *block_id,
                            const char *state_json, cairo_t *cr, FRect rect,
                            char **error);
void f_plugins_set_changed_callback(FPluginRegistry *registry, GFunc callback,
                                    gpointer data);

/* Shared visual theme for plugin backends (see FolioPluginTheme). */
void f_plugins_set_theme_dark(bool dark);
void f_plugins_set_scale(double scale);
const FolioPluginTheme *f_plugins_theme(void);

/* Returns an allocated JSON state string or NULL. */
char *f_plugins_event(FPluginRegistry *registry, const char *plugin_id,
                      const char *block_type, const char *block_id,
                      const char *state_json, const char *event_json,
                      char **error);

/* Non-blocking event for the UI: `done` receives the new state and/or an
 * error (both owned by the callback) on the main loop. Isolated plugins use
 * the worker pipeline; other backends answer synchronously. */
typedef void (*FPluginEventDone)(gpointer data, const char *block_id,
                                 char *state, char *error);
void f_plugins_event_async(FPluginRegistry *registry, const char *plugin_id,
                           const char *block_type, const char *block_id,
                           const char *state_json, const char *event_json,
                           FPluginEventDone done, gpointer data,
                           char **error);

/* Hit-tests a declarative plugin widget at block-local coordinates. On a hit
 * returns an allocated event JSON to feed back into the event path. */
bool f_plugins_hit(FPluginRegistry *registry, const char *plugin_id,
                   const char *block_type, const char *block_id,
                   const char *state_json, double x, double y,
                   char **event_json);

bool f_plugins_lua_available(void);
