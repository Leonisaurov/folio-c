/* Folio plugin ABI (C).
 *
 * A plugin is a shared object exporting:
 *   FolioPluginDescriptor *folio_plugin_descriptor(void);
 *   size_t folio_plugin_block_count(void);
 *   FolioPluginBlockType *folio_plugin_block_at(size_t index);
 *
 * The ABI is versioned: the host refuses plugins built for a different
 * major version instead of crashing on an incompatible struct layout.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cairo.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FOLIO_PLUGIN_ABI_VERSION 1u

typedef struct {
  uint32_t abi_version;
  const char *id;      /* reverse-DNS, stable across versions */
  const char *name;
  const char *version;
  const char *description;
  const char *author;
} FolioPluginDescriptor;

typedef struct {
  uint32_t abi_version;
  const char *block_id;
  const char *plugin_id;
  const char *block_type;
  const char *state_json; /* current block state as JSON text */
  double width;
  double height;
} FolioPluginBlock;

typedef struct {
  uint32_t abi_version;
  const char *block_type;
  const char *display_name;
  double default_height;

  /* Draws the block into the cairo context. The origin is the top-left corner
   * of the block and the context is clipped to `width` x `height`.
   * On failure returns false and, optionally, an allocated message in *error
   * (free with folio_plugin_error_free). */
  bool (*render)(const FolioPluginBlock *block, cairo_t *cr, double width,
                 double height, char **error);

  /* Handles an event (for example "activate"). Returns a newly allocated JSON
   * state string, or NULL when the state does not change. */
  char *(*handle_event)(const FolioPluginBlock *block, const char *event_json,
                        char **error);
} FolioPluginBlockType;

/* Every plugin shared object exports these three symbols. */
FolioPluginDescriptor *folio_plugin_descriptor(void);
size_t folio_plugin_block_count(void);
FolioPluginBlockType *folio_plugin_block_at(size_t index);

/* Helpers for plugin code. Inline so a plugin shared object has no link-time
 * dependency on the host executable's symbol table. */
static inline void folio_plugin_error_free(char *error) {
  free(error);
}

static inline char *folio_plugin_error(const char *message) {
  return message == NULL ? NULL : strdup(message);
}

#ifdef __cplusplus
}
#endif
