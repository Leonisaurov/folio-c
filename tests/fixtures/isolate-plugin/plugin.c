/* Adversarial native plugin used by the isolation tests. Its state selects
 * the behavior: normal, hang, crash, alloc, probe.<path>. */

#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "folio/plugin.h"

static bool render(const FolioPluginBlock *block, cairo_t *cr, double width,
                   double height, char **error) {
  const char *state = block->state_json;
  if (strstr(state, "hang") != NULL) {
    volatile unsigned long counter = 0;
    while (1) {
      counter++;
      if (counter == 0) {
        break;
      }
    }
  }
  if (strstr(state, "crash") != NULL) {
    *(volatile int *)0 = 1;
  }
  if (strstr(state, "alloc") != NULL) {
    while (1) {
      void *block_bytes = malloc(1u << 20);
      if (block_bytes == NULL) {
        break;
      }
      memset(block_bytes, 0xA5, 1u << 20);
    }
  }
  if (strstr(state, "probe-file") != NULL) {
    const char *path = strstr(state, "\"path\":\"");
    if (path != NULL) {
      path += strlen("\"path\":\"");
      const char *end = strchr(path, '"');
      char *copy = strndup(path, end != NULL ? (size_t)(end - path) : strlen(path));
      FILE *file = fopen(copy, "r");
      *error = folio_plugin_error(
          file != NULL ? "archivo LEÍDO" : "archivo DENEGADO");
      if (file != NULL) {
        fclose(file);
      }
      free(copy);
      return false;
    }
  }
  if (strstr(state, "probe-net") != NULL) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    bool denied = fd < 0;
    if (fd >= 0) {
      struct sockaddr_in address = {0};
      address.sin_family = AF_INET;
      address.sin_port = htons(1);
      address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      int rc = connect(fd, (struct sockaddr *)&address, sizeof address);
      int saved = errno;
      denied = rc != 0 && (saved == EACCES || saved == EPERM);
      close(fd);
      char message[64];
      snprintf(message, sizeof message, "red %s (errno=%d)",
               denied ? "DENEGADA" : "PERMITIDA", saved);
      *error = folio_plugin_error(message);
      return false;
    }
    *error = folio_plugin_error(denied ? "red DENEGADA" : "red PERMITIDA");
    return false;
  }
  cairo_set_source_rgb(cr, 0.2, 0.5, 0.9);
  cairo_rectangle(cr, 4, 4, width - 8, height - 8);
  cairo_fill(cr);
  return true;
}

static char *handle_event(const FolioPluginBlock *block, const char *event_json,
                          char **error) {
  (void)block;
  (void)event_json;
  (void)error;
  return strdup("{\"count\":2}");
}

FolioPluginDescriptor *folio_plugin_descriptor(void) {
  static FolioPluginDescriptor descriptor = {
      FOLIO_PLUGIN_ABI_VERSION, "org.test.isolate", "Plugin aislado",
      "1.0.0", "prueba de aislamiento", "Folio"};
  return &descriptor;
}

size_t folio_plugin_block_count(void) {
  return 1;
}

FolioPluginBlockType *folio_plugin_block_at(size_t index) {
  static FolioPluginBlockType block = {
      FOLIO_PLUGIN_ABI_VERSION, "aislado", "Aislado", 120, render, handle_event};
  return index == 0 ? &block : NULL;
}
