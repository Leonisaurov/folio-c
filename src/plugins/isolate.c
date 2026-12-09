#include "isolate.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cairo.h>
#include <json-c/json.h>

#define ISOLATE_TIMEOUT_MS 15000
/* CPU consumed by a single request; a plugin that burns more is killed. */
#define ISOLATE_CPU_BUDGET_MS 2000

static char *plugin_host_path(void) {
  const char *override = g_getenv("FOLIO_PLUGIN_HOST");
  if (override != NULL && *override != '\0') {
    return g_strdup(override);
  }
  char *executable = g_file_read_link("/proc/self/exe", NULL);
  if (executable == NULL) {
    return NULL;
  }
  char *directory = g_path_get_dirname(executable);
  char *path = g_build_filename(directory, "folio-plugin-host", NULL);
  g_free(directory);
  g_free(executable);
  return path;
}

bool f_isolation_available(void) {
  char *path = plugin_host_path();
  bool available = path != NULL && g_file_test(path, G_FILE_TEST_IS_EXECUTABLE);
  g_free(path);
  return available;
}

static gboolean read_full(int fd, void *buffer, gsize length) {
  unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t got = read(fd, bytes, length);
    if (got <= 0) {
      return FALSE;
    }
    bytes += got;
    length -= (gsize)got;
  }
  return TRUE;
}

static gboolean write_full(int fd, const void *buffer, gsize length) {
  const unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t written = write(fd, bytes, length);
    if (written <= 0) {
      return FALSE;
    }
    bytes += written;
    length -= (gsize)written;
  }
  return TRUE;
}

static guint32 read_u32(const unsigned char *bytes) {
  return ((guint32)bytes[0] << 24) | ((guint32)bytes[1] << 16) |
         ((guint32)bytes[2] << 8) | (guint32)bytes[3];
}

static void write_u32(unsigned char *bytes, guint32 value) {
  bytes[0] = (unsigned char)(value >> 24);
  bytes[1] = (unsigned char)(value >> 16);
  bytes[2] = (unsigned char)(value >> 8);
  bytes[3] = (unsigned char)value;
}

static gboolean write_frame(int fd, const char *json) {
  gsize length = strlen(json);
  unsigned char header[8];
  write_u32(header, (guint32)length);
  write_u32(header + 4, 0);
  return write_full(fd, header, sizeof header) && write_full(fd, json, length);
}

/* Reads [u32 json_len][u32 blob_len][json][blob] with a timeout. */
static gboolean read_frame(int fd, char **json_out, unsigned char **blob_out,
                           gsize *blob_length_out, int timeout_ms,
                           char **error) {
  unsigned char header[8];
  gboolean ok = FALSE;
  for (int attempt = 0; attempt < 2; attempt++) {
    struct pollfd poll_fd = {.fd = fd, .events = POLLIN};
    if (poll(&poll_fd, 1, timeout_ms) <= 0) {
      if (error != NULL) {
        *error = g_strdup(attempt == 0 ? "el plugin no respondió a tiempo"
                                       : "respuesta incompleta del plugin");
      }
      return FALSE;
    }
    if (!read_full(fd, header + attempt * 4, 4)) {
      if (error != NULL) {
        *error = g_strdup("el plugin cerró la conexión");
      }
      return FALSE;
    }
    if (attempt == 0) {
      ok = TRUE;
    }
  }
  if (!ok) {
    return FALSE;
  }
  guint32 json_length = read_u32(header);
  guint32 blob_length = read_u32(header + 4);
  if (json_length == 0 || json_length > (64u << 20) ||
      blob_length > (64u << 20)) {
    if (error != NULL) {
      *error = g_strdup("respuesta del plugin fuera de límites");
    }
    return FALSE;
  }
  char *json = g_malloc(json_length + 1);
  if (!read_full(fd, json, json_length)) {
    g_free(json);
    return FALSE;
  }
  json[json_length] = '\0';
  unsigned char *blob = NULL;
  if (blob_length > 0) {
    blob = g_malloc(blob_length);
    if (!read_full(fd, blob, blob_length)) {
      g_free(json);
      g_free(blob);
      return FALSE;
    }
  }
  *json_out = json;
  if (blob_out != NULL) {
    *blob_out = blob;
  } else {
    g_free(blob);
  }
  if (blob_length_out != NULL) {
    *blob_length_out = blob_length;
  }
  return TRUE;
}

void f_isolated_shutdown(FLoadedPlugin *plugin) {
  if (plugin == NULL) {
    return;
  }
  if (plugin->host_fd > 0) {
    close(plugin->host_fd);
    plugin->host_fd = -1;
  }
  if (plugin->host_pid > 0) {
    kill(plugin->host_pid, SIGKILL);
    waitpid(plugin->host_pid, NULL, 0);
    plugin->host_pid = 0;
  }
}

/* Starts the worker on first use and keeps it for later calls: a fresh
 * process per render would pay dlopen and font setup every time. */
static gboolean ensure_host(FLoadedPlugin *plugin, char **error) {
  if (plugin->host_fd > 0) {
    return TRUE;
  }
  char *helper = plugin_host_path();
  if (helper == NULL || !g_file_test(helper, G_FILE_TEST_IS_EXECUTABLE)) {
    if (error != NULL) {
      *error = g_strdup("falta folio-plugin-host");
    }
    g_free(helper);
    return FALSE;
  }
  int sockets[2] = {-1, -1};
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0) {
    if (error != NULL) {
      *error = g_strdup_printf("socketpair: %s", g_strerror(errno));
    }
    g_free(helper);
    return FALSE;
  }
  pid_t child = fork();
  if (child < 0) {
    if (error != NULL) {
      *error = g_strdup_printf("fork: %s", g_strerror(errno));
    }
    close(sockets[0]);
    close(sockets[1]);
    g_free(helper);
    return FALSE;
  }
  if (child == 0) {
    /* Between fork and exec only async-signal-safe calls are used. */
    int socket = sockets[0];
    if (socket != 3) {
      dup2(socket, 3);
      close(socket);
    } else {
      /* dup2(3, 3) does not clear CLOEXEC; the helper needs fd 3. */
      int flags = fcntl(3, F_GETFD);
      fcntl(3, F_SETFD, flags & ~FD_CLOEXEC);
    }
    close(sockets[1]);
    int null_fd = open("/dev/null", O_RDWR);
    if (null_fd >= 0) {
      dup2(null_fd, 0);
      dup2(null_fd, 1);
      if (null_fd > 2) {
        close(null_fd);
      }
    }
    execl(helper, helper, "3", (char *)NULL);
    _exit(127);
  }
  close(sockets[0]);
  g_free(helper);
  plugin->host_fd = sockets[1];
  plugin->host_pid = (int)child;
  return TRUE;
}

/* CPU time of the worker in milliseconds, or -1. */
static gint64 worker_cpu_ms(int pid) {
  char *path = g_strdup_printf("/proc/%d/stat", pid);
  char *contents = NULL;
  gint64 result = -1;
  if (g_file_get_contents(path, &contents, NULL, NULL)) {
    char *close = strrchr(contents, ')');
    if (close != NULL) {
      char **fields = g_strsplit(close + 2, " ", -1);
      /* after comm: state ppid ... utime(11) stime(12) in clock ticks */
      if (g_strv_length(fields) > 12) {
        guint64 ticks = g_ascii_strtoull(fields[11], NULL, 10) +
                        g_ascii_strtoull(fields[12], NULL, 10);
        result = (gint64)(ticks * 1000 / (guint64)sysconf(_SC_CLK_TCK));
      }
      g_strfreev(fields);
    }
  }
  g_free(contents);
  g_free(path);
  return result;
}

/* Sends one request to the worker; a failure kills it so the next call
 * starts clean (a hung, crashed or CPU-burning plugin never blocks the app). */
static gboolean exchange(FLoadedPlugin *plugin, const char *request_json,
                         char **response_json,
                         unsigned char **response_blob,
                         gsize *response_blob_length, char **error) {
  if (!ensure_host(plugin, error)) {
    return FALSE;
  }
  gint64 cpu_before = worker_cpu_ms(plugin->host_pid);
  gboolean ok = write_frame(plugin->host_fd, request_json) &&
                read_frame(plugin->host_fd, response_json, response_blob,
                           response_blob_length, ISOLATE_TIMEOUT_MS, error);
  if (ok) {
    gint64 cpu_after = worker_cpu_ms(plugin->host_pid);
    if (cpu_before >= 0 && cpu_after >= 0 &&
        cpu_after - cpu_before > ISOLATE_CPU_BUDGET_MS) {
      ok = FALSE;
      if (error != NULL && *error == NULL) {
        *error = g_strdup_printf(
            "el plugin consumió %" G_GINT64_FORMAT " ms de CPU en una petición",
            cpu_after - cpu_before);
      }
    }
  }
  if (!ok) {
    f_isolated_shutdown(plugin);
  }
  return ok;
}

static json_object *base_request(FLoadedPlugin *plugin, const char *command,
                                 const char *block_type, const char *block_id,
                                 const char *state_json) {
  json_object *request = json_object_new_object();
  json_object_object_add(request, "command", json_object_new_string(command));
  json_object_object_add(request, "dir",
                         json_object_new_string(plugin->dir == NULL ? ""
                                                                    : plugin->dir));
  json_object_object_add(
      request, "entry",
      json_object_new_string(plugin->entry == NULL ? "" : plugin->entry));
  json_object_object_add(request, "block_type",
                         json_object_new_string(block_type == NULL
                                                   ? ""
                                                   : block_type));
  json_object_object_add(request, "block_id",
                         json_object_new_string(block_id == NULL ? ""
                                                                  : block_id));
  json_object_object_add(
      request, "state", json_object_new_string(state_json == NULL ? "{}"
                                                                   : state_json));
  json_object *permissions = json_object_new_object();
  json_object_object_add(permissions, "network",
                         json_object_new_boolean(plugin->perm_network));
  json_object_object_add(permissions, "read_notes",
                         json_object_new_boolean(plugin->perm_read_notes));
  json_object_object_add(permissions, "storage",
                         json_object_new_boolean(plugin->perm_storage));
  json_object_object_add(request, "permissions", permissions);
  return request;
}

static bool response_ok(json_object *response, char **error) {
  json_object *ok = NULL;
  if (response != NULL && json_object_object_get_ex(response, "ok", &ok) &&
      json_object_get_boolean(ok)) {
    return true;
  }
  if (error != NULL) {
    json_object *message = NULL;
    if (response != NULL &&
        json_object_object_get_ex(response, "error", &message)) {
      *error = g_strdup(json_object_get_string(message));
    } else if (*error == NULL) {
      *error = g_strdup("el plugin falló");
    }
  }
  return false;
}

bool f_isolated_check(FLoadedPlugin *plugin, char **error) {
  json_object *request = base_request(plugin, "check", "", "", NULL);
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  char *response_text = NULL;
  bool ok = exchange(plugin, request_text, &response_text, NULL, NULL, error);
  g_free(request_text);
  if (!ok) {
    f_isolated_shutdown(plugin);
    return false;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  ok = response_ok(response, error);
  if (response != NULL) {
    json_object_put(response);
  }
  /* The check worker has no warmed fonts: don't reuse it for rendering. */
  f_isolated_shutdown(plugin);
  return ok;
}

bool f_isolated_render(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       cairo_t *cr, FRect rect, char **error) {
  json_object *request =
      base_request(plugin, "render", block_type, block_id, state_json);
  json_object_object_add(request, "width", json_object_new_double(rect.w));
  json_object_object_add(request, "height", json_object_new_double(rect.h));
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  char *response_text = NULL;
  unsigned char *blob = NULL;
  gsize blob_length = 0;
  bool ok =
      exchange(plugin, request_text, &response_text, &blob, &blob_length, error);
  g_free(request_text);
  if (!ok) {
    return false;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  ok = response_ok(response, error);
  if (ok) {
    json_object *width_value = NULL;
    json_object *height_value = NULL;
    json_object_object_get_ex(response, "width", &width_value);
    json_object_object_get_ex(response, "height", &height_value);
    int width = width_value != NULL ? json_object_get_int(width_value) : 0;
    int height = height_value != NULL ? json_object_get_int(height_value) : 0;
    if (width <= 0 || height <= 0 ||
        blob_length != (gsize)width * (gsize)height * 4) {
      ok = false;
      if (error != NULL) {
        *error = g_strdup("el plugin devolvió un búfer de imagen inválido");
      }
    } else {
      cairo_surface_t *surface = cairo_image_surface_create_for_data(
          blob, CAIRO_FORMAT_ARGB32, width, height, width * 4);
      cairo_set_source_surface(cr, surface, rect.x, rect.y);
      cairo_paint(cr);
      cairo_surface_destroy(surface);
    }
  }
  if (response != NULL) {
    json_object_put(response);
  }
  g_free(blob);
  return ok;
}

char *f_isolated_event(FLoadedPlugin *plugin, const char *block_type,
                       const char *block_id, const char *state_json,
                       const char *event_json, char **error) {
  json_object *request =
      base_request(plugin, "event", block_type, block_id, state_json);
  json_object *event = json_tokener_parse(event_json == NULL ? "{}"
                                                              : event_json);
  json_object_object_add(request, "event",
                         event != NULL ? event : json_object_new_object());
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  char *response_text = NULL;
  bool ok = exchange(plugin, request_text, &response_text, NULL, NULL, error);
  g_free(request_text);
  if (!ok) {
    return NULL;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  char *state = NULL;
  if (response_ok(response, error)) {
    json_object *value = NULL;
    if (response != NULL &&
        json_object_object_get_ex(response, "state", &value)) {
      state = g_strdup(json_object_get_string(value));
    }
  }
  if (response != NULL) {
    json_object_put(response);
  }
  return state;
}
