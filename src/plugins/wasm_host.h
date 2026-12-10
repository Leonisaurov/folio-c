#pragma once

#include "plugins/plugin.h"

/* WASM plugin host: core WebAssembly (no WASI) with the original Folio ABI:
 *   folio_api_version() -> i32
 *   folio_alloc(len: i32) -> i32
 *   folio_handle(req_ptr: i32, req_len: i32) -> i32
 *   folio_result_ptr() -> i32, folio_result_len() -> i32
 * plus the exported linear `memory` and the env imports
 * folio_http_allowed / folio_read_note_allowed / folio_storage_allowed.
 * Each call gets a fresh runtime with memory and gas limits. */

bool f_wasm_plugin_load(FLoadedPlugin *plugin);
void f_wasm_plugin_unload(FLoadedPlugin *plugin);
bool f_wasm_plugin_render(FLoadedPlugin *plugin, const char *block_id,
                         const char *state_json, cairo_t *cr, FRect rect,
                         char **error);
char *f_wasm_plugin_event(FLoadedPlugin *plugin, const char *block_id,
                         const char *state_json, const char *event_json,
                         char **error);
/* Hit-tests the widgets of the last render of `block_id`; on a hit returns an
 * allocated event JSON ({"type":"ui","id":...,"payload":...}). */
bool f_wasm_plugin_hit(FLoadedPlugin *plugin, const char *block_id, double x,
                       double y, char **event_json);
