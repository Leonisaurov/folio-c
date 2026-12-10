/* Adversarial native plugin used by the isolation tests. Its state selects
 * the behavior: normal, hang, crash, alloc, probe.<path>. */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "folio/plugin.h"

static void burn_ms(int milliseconds) {
  struct timespec start;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &start);
  volatile unsigned long counter = 0;
  for (;;) {
    for (int i = 0; i < 100000; i++) {
      counter += (unsigned long)i;
    }
    struct timespec now;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
    long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
                   (now.tv_nsec - start.tv_nsec) / 1000000L;
    if (elapsed >= milliseconds) {
      (void)counter;
      return;
    }
  }
}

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
  if (strstr(state, "burn5") != NULL) {
    burn_ms(5000);
  }
  if (strstr(state, "fork-burn") != NULL) {
    pid_t child = fork();
    if (child == 0) {
      burn_ms(60000);
      _exit(0);
    }
    if (child < 0) {
      *error = folio_plugin_error("fork DENEGADO");
      return false;
    }
    waitpid(child, NULL, 0);
  }
  if (strstr(state, "probe-udp") != NULL) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    *error = folio_plugin_error(fd < 0 ? "udp DENEGADO" : "udp PERMITIDO");
    if (fd >= 0) {
      close(fd);
    }
    return false;
  }
  if (strstr(state, "probe-unix") != NULL) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    *error = folio_plugin_error(fd < 0 ? "unix DENEGADO" : "unix PERMITIDO");
    if (fd >= 0) {
      close(fd);
    }
    return false;
  }
  if (strstr(state, "probe-signal") != NULL) {
    int rc = kill(getppid(), SIGUSR1);
    int saved = errno;
    *error = folio_plugin_error(rc != 0 && (saved == EPERM || saved == EACCES)
                                    ? "señal DENEGADA"
                                    : "señal PERMITIDA");
    return false;
  }
  if (strstr(state, "probe-exec") != NULL) {
    execl("/bin/sh", "sh", "-c", "exit 0", (char *)NULL);
    *error = folio_plugin_error(errno == EPERM ? "exec DENEGADO"
                                               : "exec PERMITIDO");
    return false;
  }
  if (strstr(state, "probe-x11") != NULL) {
    DIR *display_dir = opendir("/tmp/.X11-unix");
    const char *display = getenv("DISPLAY");
    *error = folio_plugin_error(
        display_dir == NULL && display == NULL ? "x11 DENEGADO" : "x11 ACCESIBLE");
    if (display_dir != NULL) {
      closedir(display_dir);
    }
    return false;
  }
  if (strstr(state, "probe-fds") != NULL) {
    int inherited = 0;
    for (int fd = 4; fd < 64; fd++) {
      if (fcntl(fd, F_GETFD) >= 0) {
        inherited++;
      }
    }
    *error = folio_plugin_error(inherited == 0 ? "fds DENEGADOS"
                                               : "fds HEREDADOS");
    return false;
  }
  if (strstr(state, "probe-proc") != NULL) {
    FILE *status = fopen("/proc/self/status", "r");
    *error = folio_plugin_error(status == NULL ? "proc DENEGADO"
                                               : "proc ACCESIBLE");
    if (status != NULL) {
      fclose(status);
    }
    return false;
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
