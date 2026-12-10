#pragma once

#include "plugins/plugin.h"

/* Native C plugins run in `folio-plugin-host`, a separate process with its
 * own sandbox (see src/plugin_host.c). These calls never let a plugin crash,
 * hang or exhaust the main process: each request has a timeout and a kill. */

bool f_isolation_available(void);
bool f_isolated_render(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       cairo_t *cr, FRect rect, char **error);
/* Non-blocking variant for the UI: paints from cache when the result of this
 * exact block/state/size is ready, otherwise starts the request and returns
 * false with *error untouched (the ready callback triggers a repaint). */
bool f_isolated_render_async(FLoadedPlugin *plugin, const char *block_type,
                            const char *block_id, const char *state_json,
                            cairo_t *cr, FRect rect, char **error);
void f_isolated_set_ready_callback(FLoadedPlugin *plugin, GFunc callback,
                                  gpointer data);
/* Async event: the callback runs on the main loop with the new state (or an
 * error); both strings are owned by the callback. */
typedef void (*FIsolateEventDone)(gpointer data, const char *block_id,
                                  char *state, char *error);
bool f_isolated_event_async(FLoadedPlugin *plugin, const char *block_type,
                            const char *block_id, const char *state_json,
                            const char *event_json, FIsolateEventDone done,
                            gpointer data, char **error);
void f_isolated_cancel(FLoadedPlugin *plugin);
void f_isolated_shutdown(FLoadedPlugin *plugin);
/* Loads the plugin once in a throwaway worker to report broken binaries at
 * startup (the worker that renders is started later and kept). */
bool f_isolated_check(FLoadedPlugin *plugin, char **error);
char *f_isolated_event(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       const char *event_json, char **error);
