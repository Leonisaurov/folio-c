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
  bool signed_ok; /* entry file signed by a trusted Ed25519 key */
  bool isolated;  /* native C plugin running in folio-plugin-host */
  int host_fd;    /* socket to the isolated worker (-1 when none) */
  int host_pid;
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

/* Returns an allocated JSON state string or NULL. */
char *f_plugins_event(FPluginRegistry *registry, const char *plugin_id,
                      const char *block_type, const char *block_id,
                      const char *state_json, const char *event_json,
                      char **error);

bool f_plugins_lua_available(void);
