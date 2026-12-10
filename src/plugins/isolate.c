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

#include <glib-unix.h>

#include <cairo.h>
#include <json-c/json.h>

#define ISOLATE_TIMEOUT_MS 15000
/* CPU consumed by a single request; a plugin that burns more is killed even
 * while it is still running (see wait_for). The three budgets separate a
 * throwaway load check from interactive work and from justified long jobs. */
#define ISOLATE_CPU_BUDGET_MS 2000
#define ISOLATE_CPU_INIT_MS 10000
#define ISOLATE_CPU_LONG_MS 60000
#define ISOLATE_CPU_SAMPLE_MS 100

typedef enum {
  F_ISOLATE_BUDGET_INTERACTIVE = 0,
  F_ISOLATE_BUDGET_INIT,
  F_ISOLATE_BUDGET_LONG,
} FIsolateBudget;

static gint64 mono_ms(void) { return g_get_monotonic_time() / 1000; }

static gint64 budget_cpu_ms(FIsolateBudget budget) {
  const char *override = g_getenv("FOLIO_PLUGIN_CPU_BUDGET_MS");
  if (override != NULL && *override != '\0') {
    gint64 value = g_ascii_strtoll(override, NULL, 10);
    if (value > 0) {
      return value;
    }
  }
  switch (budget) {
    case F_ISOLATE_BUDGET_INIT: return ISOLATE_CPU_INIT_MS;
    case F_ISOLATE_BUDGET_LONG: return ISOLATE_CPU_LONG_MS;
    case F_ISOLATE_BUDGET_INTERACTIVE:
    default: return ISOLATE_CPU_BUDGET_MS;
  }
}

static gint64 budget_timeout_ms(FIsolateBudget budget) {
  const char *override = g_getenv("FOLIO_PLUGIN_TIMEOUT_MS");
  if (override != NULL && *override != '\0') {
    gint64 value = g_ascii_strtoll(override, NULL, 10);
    if (value > 0) {
      return value;
    }
  }
  return budget == F_ISOLATE_BUDGET_LONG ? 120000 : ISOLATE_TIMEOUT_MS;
}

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

/* Deadline-aware I/O: every wait samples the worker's CPU tree. A plugin
 * that burns its budget is killed while the request is still running, and a
 * plugin that blocks without using CPU still hits the wall-clock deadline. */
typedef struct {
  FLoadedPlugin *plugin;
  gint64 deadline_ms;
  gint64 cpu_budget_ms;
  gint64 cpu_start_ms;
  char **error;
} FExchangeIO;

static void io_error(FExchangeIO *io, const char *message) {
  if (io->error != NULL && *io->error == NULL) {
    *io->error = g_strdup(message);
  }
}

/* CPU time of one process in milliseconds, or -1. */
static gint64 process_cpu_ms(pid_t pid) {
  char *path = g_strdup_printf("/proc/%d/stat", pid);
  char *contents = NULL;
  gint64 result = -1;
  if (g_file_get_contents(path, &contents, NULL, NULL)) {
    char *close = strrchr(contents, ')');
    if (close != NULL) {
      char **fields = g_strsplit(close + 2, " ", -1);
      /* after comm: state ppid ... utime(11) stime(12) cutime(13) cstime(14)
       * in clock ticks. cutime/cstime keep the CPU of already-reaped
       * children, which the live-process walk would otherwise lose. */
      if (g_strv_length(fields) > 14) {
        guint64 ticks = g_ascii_strtoull(fields[11], NULL, 10) +
                        g_ascii_strtoull(fields[12], NULL, 10) +
                        g_ascii_strtoull(fields[13], NULL, 10) +
                        g_ascii_strtoull(fields[14], NULL, 10);
        result = (gint64)(ticks * 1000 / (guint64)sysconf(_SC_CLK_TCK));
      }
      g_strfreev(fields);
    }
  }
  g_free(contents);
  g_free(path);
  return result;
}

static void enqueue_children(GHashTable *seen, GQueue *queue, pid_t pid) {
  char *tasks_path = g_strdup_printf("/proc/%d/task", pid);
  GDir *tasks = g_dir_open(tasks_path, 0, NULL);
  if (tasks != NULL) {
    const char *task;
    while ((task = g_dir_read_name(tasks)) != NULL) {
      char *children_path =
          g_strdup_printf("/proc/%d/task/%s/children", pid, task);
      char *contents = NULL;
      if (g_file_get_contents(children_path, &contents, NULL, NULL)) {
        char **parts = g_strsplit_set(contents, " \n\t", -1);
        for (char **part = parts; *part != NULL; part++) {
          if (**part == '\0') {
            continue;
          }
          pid_t child = (pid_t)g_ascii_strtoll(*part, NULL, 10);
          if (child > 0 &&
              !g_hash_table_contains(seen, GINT_TO_POINTER(child))) {
            g_hash_table_add(seen, GINT_TO_POINTER(child));
            g_queue_push_tail(queue, GINT_TO_POINTER(child));
          }
        }
        g_strfreev(parts);
      }
      g_free(contents);
      g_free(children_path);
    }
    g_dir_close(tasks);
  }
  g_free(tasks_path);
}

/* utime+stime of the worker and every descendant it can create. RLIMIT_NPROC
 * bounds the tree, and the visited set makes cycles impossible. */
static gint64 worker_tree_cpu_ms(pid_t root) {
  if (root <= 0) {
    return -1;
  }
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  GQueue queue = G_QUEUE_INIT;
  g_hash_table_add(seen, GINT_TO_POINTER(root));
  g_queue_push_tail(&queue, GINT_TO_POINTER(root));
  gint64 total = 0;
  bool any = false;
  int guard = 0;
  while (!g_queue_is_empty(&queue) && guard++ < 4096) {
    pid_t pid = (pid_t)GPOINTER_TO_INT(g_queue_pop_head(&queue));
    gint64 cpu = process_cpu_ms(pid);
    if (cpu >= 0) {
      total += cpu;
      any = true;
    }
    enqueue_children(seen, &queue, pid);
  }
  g_hash_table_destroy(seen);
  return any ? total : -1;
}

static gboolean wait_for(int fd, short events, FExchangeIO *io) {
  for (;;) {
    gint64 remaining = io->deadline_ms - mono_ms();
    if (remaining <= 0) {
      io_error(io, "el plugin no respondió a tiempo");
      return FALSE;
    }
    gint64 slice = MIN(remaining, ISOLATE_CPU_SAMPLE_MS);
    struct pollfd poll_fd = {.fd = fd, .events = events};
    int ready = poll(&poll_fd, 1, (int)slice);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      io_error(io, g_strerror(errno));
      return FALSE;
    }
    if (ready > 0) {
      return TRUE;
    }
    if (io->cpu_budget_ms > 0) {
      gint64 used = worker_tree_cpu_ms(io->plugin->host_pid) - io->cpu_start_ms;
      if (used > io->cpu_budget_ms) {
        if (io->error != NULL && *io->error == NULL) {
          *io->error = g_strdup_printf(
              "el plugin consumió %" G_GINT64_FORMAT
              " ms de CPU en una petición (límite %" G_GINT64_FORMAT " ms)",
              used, io->cpu_budget_ms);
        }
        return FALSE;
      }
    }
  }
}

static gboolean read_full_io(int fd, void *buffer, gsize length,
                             FExchangeIO *io) {
  unsigned char *bytes = buffer;
  while (length > 0) {
    if (!wait_for(fd, POLLIN, io)) {
      return FALSE;
    }
    ssize_t got = read(fd, bytes, length);
    if (got < 0) {
      if (errno == EINTR || errno == EAGAIN) {
        continue;
      }
      io_error(io, g_strerror(errno));
      return FALSE;
    }
    if (got == 0) {
      io_error(io, "el plugin cerró la conexión");
      return FALSE;
    }
    bytes += got;
    length -= (gsize)got;
  }
  return TRUE;
}

static gboolean write_full_io(int fd, const void *buffer, gsize length,
                              FExchangeIO *io) {
  const unsigned char *bytes = buffer;
  while (length > 0) {
    if (!wait_for(fd, POLLOUT, io)) {
      return FALSE;
    }
    ssize_t written = send(fd, bytes, length, MSG_NOSIGNAL);
    if (written < 0) {
      if (errno == EINTR || errno == EAGAIN) {
        continue;
      }
      io_error(io, g_strerror(errno));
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

static gboolean write_frame_io(int fd, const char *json, const void *blob,
                               gsize blob_length, FExchangeIO *io) {
  gsize length = strlen(json);
  if (length == 0 || length > G_MAXUINT32 || blob_length > G_MAXUINT32) {
    io_error(io, "petición fuera de límites");
    return FALSE;
  }
  unsigned char header[8];
  write_u32(header, (guint32)length);
  write_u32(header + 4, (guint32)blob_length);
  return write_full_io(fd, header, sizeof header, io) &&
         write_full_io(fd, json, length, io) &&
         (blob_length == 0 || write_full_io(fd, blob, blob_length, io));
}

/* Reads [u32 json_len][u32 blob_len][json][blob] with the exchange deadline. */
static gboolean read_frame_io(int fd, char **json_out,
                              unsigned char **blob_out,
                              gsize *blob_length_out, FExchangeIO *io) {
  unsigned char header[8];
  if (!read_full_io(fd, header, sizeof header, io)) {
    return FALSE;
  }
  guint32 json_length = read_u32(header);
  guint32 blob_length = read_u32(header + 4);
  if (json_length == 0 || json_length > (64u << 20) ||
      blob_length > (64u << 20)) {
    io_error(io, "respuesta del plugin fuera de límites");
    return FALSE;
  }
  char *json = g_malloc((gsize)json_length + 1);
  if (!read_full_io(fd, json, json_length, io)) {
    g_free(json);
    return FALSE;
  }
  json[json_length] = '\0';
  unsigned char *blob = NULL;
  if (blob_length > 0) {
    blob = g_malloc(blob_length);
    if (!read_full_io(fd, blob, blob_length, io)) {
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

/* Kills the worker process group and reaps it. Returns the plugin to a clean
 * state so the next call starts a fresh worker. */
static void kill_host(FLoadedPlugin *plugin) {
  plugin->host_requests = 0;
  if (plugin->host_fd > 0) {
    close(plugin->host_fd);
    plugin->host_fd = -1;
  }
  if (plugin->host_pid > 0) {
    /* The worker leads its own process group: signal the whole group so
     * descendants the plugin may have created die with it. */
    kill(-plugin->host_pid, SIGKILL);
    kill(plugin->host_pid, SIGKILL);
    while (waitpid(plugin->host_pid, NULL, 0) < 0 && errno == EINTR) {
    }
    plugin->host_pid = 0;
  }
}

static void free_async_state(FLoadedPlugin *plugin);

void f_isolated_shutdown(FLoadedPlugin *plugin) {
  if (plugin == NULL) {
    return;
  }
  f_isolated_cancel(plugin);
  kill_host(plugin);
  free_async_state(plugin);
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
    setpgid(0, 0);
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
#ifdef SYS_close_range
    /* No descriptor above 3 survives exec (the loop is bounded by NOFILE,
     * which can be huge). */
    syscall(SYS_close_range, 4, ~0U, 0);
#endif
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
  setpgid(child, child); /* mirror the child; harmless if it already ran */
  g_free(helper);
  plugin->host_fd = sockets[1];
  plugin->host_pid = (int)child;
  int flags = fcntl(plugin->host_fd, F_GETFL);
  if (flags >= 0) {
    fcntl(plugin->host_fd, F_SETFL, flags | O_NONBLOCK);
  }
  return TRUE;
}

/* Verified entry bytes: the isolated host executes exactly these, never a
 * path that another process could swap after the signature check. */
static GBytes *plugin_entry_bytes(FLoadedPlugin *plugin) {
  if (plugin->entry_bytes != NULL) {
    return plugin->entry_bytes;
  }
  if (plugin->dir == NULL || plugin->entry == NULL) {
    return NULL;
  }
  char *path = g_build_filename(plugin->dir, plugin->entry, NULL);
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  g_free(path);
  if (fd < 0) {
    return NULL;
  }
  GByteArray *bytes = g_byte_array_new();
  unsigned char buffer[65536];
  ssize_t got = 0;
  while ((got = read(fd, buffer, sizeof buffer)) > 0) {
    g_byte_array_append(bytes, buffer, (guint)got);
  }
  close(fd);
  if (got < 0 || bytes->len == 0) {
    g_byte_array_unref(bytes);
    return NULL;
  }
  plugin->entry_bytes = g_byte_array_free_to_bytes(bytes);
  return plugin->entry_bytes;
}

/* Sends one request to the worker; a failure kills it so the next call
 * starts clean (a hung, crashed or CPU-burning plugin never blocks the app). */
static bool async_pending(FLoadedPlugin *plugin);

static gboolean exchange(FLoadedPlugin *plugin, const char *request_json,
                         char **response_json,
                         unsigned char **response_blob,
                         gsize *response_blob_length, FIsolateBudget budget,
                         char **error) {
  /* A synchronous call owns the worker: an in-flight async request would
   * desynchronize the protocol, so it is cancelled first. */
  if (async_pending(plugin)) {
    f_isolated_cancel(plugin);
  }
  if (!ensure_host(plugin, error)) {
    return FALSE;
  }
  GBytes *entry = plugin->host_requests == 0 ? plugin_entry_bytes(plugin) : NULL;
  gsize entry_length = 0;
  const void *entry_data =
      entry != NULL ? g_bytes_get_data(entry, &entry_length) : NULL;
  FExchangeIO io = {
      .plugin = plugin,
      .deadline_ms = mono_ms() + budget_timeout_ms(budget),
      .cpu_budget_ms = budget_cpu_ms(budget),
      .cpu_start_ms = worker_tree_cpu_ms(plugin->host_pid),
      .error = error,
  };
  gboolean ok = write_frame_io(plugin->host_fd, request_json, entry_data,
                               entry_length, &io) &&
                read_frame_io(plugin->host_fd, response_json, response_blob,
                              response_blob_length, &io);
  if (ok && io.cpu_start_ms >= 0) {
    gint64 cpu_after = worker_tree_cpu_ms(plugin->host_pid);
    if (cpu_after >= 0 && cpu_after - io.cpu_start_ms > io.cpu_budget_ms) {
      ok = FALSE;
      if (error != NULL && *error == NULL) {
        *error = g_strdup_printf(
            "el plugin consumió %" G_GINT64_FORMAT " ms de CPU en una petición",
            cpu_after - io.cpu_start_ms);
      }
    }
  }
  if (!ok) {
    f_isolated_shutdown(plugin);
  } else {
    plugin->host_requests++;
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
  /* Theme snapshot for the isolated host (ABI 2 plugins). Sent on every
   * request so a light/dark switch reaches already-running workers without
   * restarting them; the render cache key carries `dark` to match. */
  {
    const FolioPluginTheme *theme = f_plugins_theme();
    if (theme != NULL) {
      json_object *theme_json = json_object_new_object();
      json_object_object_add(theme_json, "dark",
                             json_object_new_boolean(theme->dark != 0));
      json_object_object_add(theme_json, "scale",
                             json_object_new_double(theme->scale));
      struct {
        const char *name;
        const float *rgb;
      } fields[] = {{"paper", theme->paper},
                    {"window_bg", theme->window_bg},
                    {"text", theme->text},
                    {"text_secondary", theme->text_secondary},
                    {"accent", theme->accent},
                    {"border", theme->border}};
      for (guint i = 0; i < G_N_ELEMENTS(fields); i++) {
        json_object *rgb = json_object_new_array();
        for (int c = 0; c < 3; c++) {
          json_object_array_add(rgb, json_object_new_double(fields[i].rgb[c]));
        }
        json_object_object_add(theme_json, fields[i].name, rgb);
      }
      json_object_object_add(request, "theme", theme_json);
    }
  }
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

static FIsolateBudget request_budget(FLoadedPlugin *plugin) {
  if (g_strcmp0(g_getenv("FOLIO_PLUGIN_LONG_OP"), "1") == 0) {
    return F_ISOLATE_BUDGET_LONG;
  }
  /* The first request on a fresh worker pays font/media initialization. */
  return plugin->host_requests == 0 ? F_ISOLATE_BUDGET_INIT
                                    : F_ISOLATE_BUDGET_INTERACTIVE;
}

bool f_isolated_check(FLoadedPlugin *plugin, char **error) {
  json_object *request = base_request(plugin, "check", "", "", NULL);
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  char *response_text = NULL;
  bool ok = exchange(plugin, request_text, &response_text, NULL, NULL,
                     F_ISOLATE_BUDGET_INIT, error);
  g_free(request_text);
  if (!ok) {
    f_isolated_shutdown(plugin);
    return false;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  ok = response_ok(response, error);
  if (ok) {
    json_object *sandbox = NULL;
    const char *description = NULL;
    if (response != NULL &&
        json_object_object_get_ex(response, "sandbox", &sandbox)) {
      description = json_object_get_string(sandbox);
    }
    if (description == NULL || g_str_has_prefix(description, "sin-")) {
      ok = false;
      if (error != NULL && *error == NULL) {
        *error = g_strdup("el host de plugins no aplicó el sandbox");
      }
    }
  }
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
      exchange(plugin, request_text, &response_text, &blob, &blob_length,
               request_budget(plugin), error);
  g_free(request_text);
  if (!ok) {
    return false;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  if (response == NULL) {
    if (error != NULL && *error == NULL) {
      *error = g_strdup("la respuesta del plugin no es JSON");
    }
    f_isolated_shutdown(plugin);
    return false;
  }
  ok = response_ok(response, error);
  if (ok) {
    json_object *width_value = NULL;
    json_object *height_value = NULL;
    json_object_object_get_ex(response, "width", &width_value);
    json_object_object_get_ex(response, "height", &height_value);
    int width = width_value != NULL ? json_object_get_int(width_value) : 0;
    int height = height_value != NULL ? json_object_get_int(height_value) : 0;
    /* Bound the dimensions before multiplying: a huge width*height could
     * overflow the expected blob size and reach Cairo with absurd values. */
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        blob_length != (gsize)width * (gsize)height * 4) {
      ok = false;
      if (error != NULL) {
        *error = g_strdup("el plugin devolvió un búfer de imagen inválido");
      }
      f_isolated_shutdown(plugin);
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
  bool ok = exchange(plugin, request_text, &response_text, NULL, NULL,
                     request_budget(plugin), error);
  g_free(request_text);
  if (!ok) {
    return NULL;
  }
  json_object *response = json_tokener_parse(response_text);
  g_free(response_text);
  if (response == NULL) {
    if (error != NULL && *error == NULL) {
      *error = g_strdup("la respuesta del plugin no es JSON");
    }
    f_isolated_shutdown(plugin);
    return NULL;
  }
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

/* ------------------------------------------------- non-blocking pipeline */

/* Rendering a plugin must never freeze the GTK loop: the request is written
 * to the (non-blocking) worker socket, a main-loop source drains the answer
 * when it arrives, and the canvas repaints from a bounded pixel cache. A
 * timer samples the worker's CPU tree while the request is in flight. */

#define ASYNC_CACHE_LIMIT ((gsize)96 << 20) /* one max frame fits */

typedef struct {
  unsigned char *pixels;
  int width;
  int height;
  guint64 last_used;
} FAsyncCacheEntry;

typedef struct {
  GHashTable *cache; /* key -> FAsyncCacheEntry* */
  gsize cache_bytes;
  guint64 clock;
  char *pending_key;
  bool pending_event;
  FIsolateEventDone event_done;
  gpointer event_data;
  char *event_block_id;
  GByteArray *incoming;
  GByteArray *outgoing;
  guint32 json_length;
  guint32 blob_length;
  bool header_parsed;
  guint watch_id;
  guint timer_id;
  gint64 deadline_ms;
  gint64 cpu_start_ms;
  gint64 cpu_budget_ms;
  char *error_key;
  char *error_message;
  GFunc ready;
  gpointer ready_data;
} FAsyncState;

static void async_cache_entry_free(gpointer data) {
  FAsyncCacheEntry *entry = data;
  g_free(entry->pixels);
  g_free(entry);
}

static FAsyncState *async_state(FLoadedPlugin *plugin, gboolean create) {
  FAsyncState *state = plugin->async_state;
  if (state == NULL && create) {
    state = g_new0(FAsyncState, 1);
    state->cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                         async_cache_entry_free);
    plugin->async_state = state;
  }
  return state;
}

static void async_stop_sources(FAsyncState *state) {
  if (state->watch_id != 0) {
    g_source_remove(state->watch_id);
    state->watch_id = 0;
  }
  if (state->timer_id != 0) {
    g_source_remove(state->timer_id);
    state->timer_id = 0;
  }
}

static void async_clear_pending(FAsyncState *state) {
  async_stop_sources(state);
  g_clear_pointer(&state->pending_key, g_free);
  g_clear_pointer(&state->incoming, g_byte_array_unref);
  g_clear_pointer(&state->outgoing, g_byte_array_unref);
  g_clear_pointer(&state->event_block_id, g_free);
  state->pending_event = false;
  state->event_done = NULL;
  state->event_data = NULL;
  state->header_parsed = false;
  state->json_length = 0;
  state->blob_length = 0;
}

static void async_ready(FAsyncState *state) {
  if (state->ready != NULL) {
    state->ready(state->ready_data, NULL);
  }
}

static void async_cache_put(FAsyncState *state, char *key,
                            unsigned char *pixels, int width, int height) {
  FAsyncCacheEntry *entry = g_new0(FAsyncCacheEntry, 1);
  entry->pixels = pixels;
  entry->width = width;
  entry->height = height;
  entry->last_used = ++state->clock;
  state->cache_bytes += (gsize)width * (gsize)height * 4;
  g_hash_table_insert(state->cache, key, entry);
  while (state->cache_bytes > ASYNC_CACHE_LIMIT) {
    GHashTableIter iter;
    gpointer iter_key = NULL;
    gpointer iter_value = NULL;
    char *victim_key = NULL;
    FAsyncCacheEntry *victim = NULL;
    g_hash_table_iter_init(&iter, state->cache);
    while (g_hash_table_iter_next(&iter, &iter_key, &iter_value)) {
      FAsyncCacheEntry *candidate = iter_value;
      if (candidate == entry) {
        continue; /* keep the result that was just produced */
      }
      if (victim == NULL || candidate->last_used < victim->last_used) {
        victim = candidate;
        victim_key = iter_key;
      }
    }
    if (victim == NULL) {
      break;
    }
    state->cache_bytes -= (gsize)victim->width * (gsize)victim->height * 4;
    g_hash_table_remove(state->cache, victim_key);
  }
}

/* Ends the in-flight request with an error. Protocol failures kill the
 * worker; a plugin that merely returned an error keeps it alive. */
static void async_fail(FLoadedPlugin *plugin, const char *message,
                       gboolean kill_worker) {
  FAsyncState *state = plugin->async_state;
  char *key = state->pending_key != NULL ? g_strdup(state->pending_key) : NULL;
  bool was_event = state->pending_event;
  FIsolateEventDone event_done = state->event_done;
  gpointer event_data = state->event_data;
  char *event_block =
      state->event_block_id != NULL ? g_strdup(state->event_block_id) : NULL;
  if (kill_worker) {
    kill_host(plugin);
  }
  async_clear_pending(state);
  if (was_event) {
    if (event_done != NULL) {
      event_done(event_data, event_block, NULL,
                 g_strdup(message != NULL ? message : "el plugin falló"));
    }
    g_free(event_block);
    g_free(key);
    return;
  }
  g_free(event_block);
  g_free(state->error_key);
  state->error_key = key;
  g_free(state->error_message);
  state->error_message =
      g_strdup(message != NULL ? message : "el plugin falló");
  async_ready(state);
}

static gboolean async_flush(FLoadedPlugin *plugin) {
  FAsyncState *state = plugin->async_state;
  while (state->outgoing != NULL && state->outgoing->len > 0) {
    ssize_t sent = send(plugin->host_fd, state->outgoing->data,
                        state->outgoing->len, MSG_NOSIGNAL);
    if (sent > 0) {
      g_byte_array_remove_range(state->outgoing, 0, (guint)sent);
      continue;
    }
    if (sent < 0 && (errno == EAGAIN || errno == EINTR)) {
      return TRUE;
    }
    return FALSE;
  }
  g_clear_pointer(&state->outgoing, g_byte_array_unref);
  return TRUE;
}

/* Returns 1 while open, 0 on EOF and -1 on error (message in *error). */
static int async_drain(FLoadedPlugin *plugin, char **error) {
  FAsyncState *state = plugin->async_state;
  unsigned char buffer[65536];
  for (;;) {
    ssize_t got = read(plugin->host_fd, buffer, sizeof buffer);
    if (got > 0) {
      g_byte_array_append(state->incoming, buffer, (guint)got);
      gsize limit = (gsize)8 + (64u << 20) + (64u << 20);
      if (state->incoming->len > limit) {
        *error = g_strdup("respuesta del plugin fuera de límites");
        return -1;
      }
      continue;
    }
    if (got == 0) {
      *error = g_strdup("el plugin cerró la conexión");
      return 0;
    }
    if (errno == EAGAIN || errno == EINTR) {
      return 1;
    }
    *error = g_strdup(g_strerror(errno));
    return -1;
  }
}

/* Returns TRUE when a full frame is buffered. */
static gboolean async_frame_complete(FAsyncState *state, char **error) {
  if (!state->header_parsed) {
    if (state->incoming->len < 8) {
      return FALSE;
    }
    state->json_length = read_u32(state->incoming->data);
    state->blob_length = read_u32(state->incoming->data + 4);
    if (state->json_length == 0 || state->json_length > (64u << 20) ||
        state->blob_length > (64u << 20)) {
      *error = g_strdup("respuesta del plugin fuera de límites");
      return FALSE;
    }
    state->header_parsed = true;
  }
  gsize expected =
      8 + (gsize)state->json_length + (gsize)state->blob_length;
  return state->incoming->len >= expected;
}

static void async_complete(FLoadedPlugin *plugin) {
  FAsyncState *state = plugin->async_state;
  plugin->host_requests++;
  char *json = g_strndup((const char *)state->incoming->data + 8,
                         state->json_length);
  unsigned char *blob = NULL;
  if (state->blob_length > 0) {
    blob = g_memdup2(state->incoming->data + 8 + state->json_length,
                     state->blob_length);
  }
  json_object *response = json_tokener_parse(json);
  g_free(json);
  if (response == NULL) {
    g_free(blob);
    async_fail(plugin, "la respuesta del plugin no es JSON", TRUE);
    return;
  }
  if (state->pending_event) {
    char *error = NULL;
    bool ok = response_ok(response, &error);
    char *new_state = NULL;
    if (ok) {
      json_object *value = NULL;
      if (json_object_object_get_ex(response, "state", &value)) {
        new_state = g_strdup(json_object_get_string(value));
      }
    }
    json_object_put(response);
    g_free(blob);
    FIsolateEventDone done = state->event_done;
    gpointer data = state->event_data;
    char *block_id = g_strdup(state->event_block_id);
    async_clear_pending(state);
    if (done != NULL) {
      done(data, block_id, new_state, error);
    } else {
      g_free(new_state);
      g_free(error);
    }
    g_free(block_id);
    return;
  }
  char *error = NULL;
  bool ok = response_ok(response, &error);
  if (!ok) {
    json_object_put(response);
    g_free(blob);
    async_fail(plugin, error != NULL ? error : "el plugin falló", FALSE);
    g_free(error);
    return;
  }
  json_object *width_value = NULL;
  json_object *height_value = NULL;
  json_object_object_get_ex(response, "width", &width_value);
  json_object_object_get_ex(response, "height", &height_value);
  int width = width_value != NULL ? json_object_get_int(width_value) : 0;
  int height = height_value != NULL ? json_object_get_int(height_value) : 0;
  json_object_put(response);
  if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
      state->blob_length != (gsize)width * (gsize)height * 4) {
    g_free(blob);
    async_fail(plugin, "el plugin devolvió un búfer de imagen inválido", TRUE);
    return;
  }
  char *key = g_strdup(state->pending_key);
  async_clear_pending(state);
  g_free(state->error_key);
  state->error_key = NULL;
  g_free(state->error_message);
  state->error_message = NULL;
  async_cache_put(state, key, blob, width, height);
  async_ready(state);
}

static gboolean async_fd_ready(gint fd, GIOCondition condition, gpointer data) {
  (void)fd;
  FLoadedPlugin *plugin = data;
  FAsyncState *state = plugin->async_state;
  if (state == NULL || state->pending_key == NULL) {
    return G_SOURCE_REMOVE;
  }
  if ((condition & G_IO_OUT) != 0 && state->outgoing != NULL &&
      !async_flush(plugin)) {
    async_fail(plugin, "no se pudo enviar la petición", TRUE);
    return G_SOURCE_REMOVE;
  }
  /* Once the request is fully written, stop watching for writability: the
   * socket stays writable and would spin this source until the answer. */
  if ((condition & G_IO_OUT) != 0 && state->outgoing == NULL &&
      state->watch_id != 0) {
    g_source_remove(state->watch_id);
    state->watch_id =
        g_unix_fd_add(plugin->host_fd, G_IO_IN, async_fd_ready, plugin);
  }
  if ((condition & (G_IO_IN | G_IO_HUP | G_IO_ERR)) != 0) {
    char *error = NULL;
    int open = async_drain(plugin, &error);
    if (open <= 0) {
      async_fail(plugin, error != NULL ? error : "el plugin cerró la conexión",
                 TRUE);
      g_free(error);
      return G_SOURCE_REMOVE;
    }
    if (async_frame_complete(state, &error)) {
      async_complete(plugin);
      return G_SOURCE_REMOVE;
    }
    if (error != NULL) {
      async_fail(plugin, error, TRUE);
      g_free(error);
      return G_SOURCE_REMOVE;
    }
  }
  return G_SOURCE_CONTINUE;
}

static gboolean async_timer(gpointer data) {
  FLoadedPlugin *plugin = data;
  FAsyncState *state = plugin->async_state;
  if (state == NULL || state->pending_key == NULL) {
    return G_SOURCE_REMOVE;
  }
  if (mono_ms() >= state->deadline_ms) {
    async_fail(plugin, "el plugin no respondió a tiempo", TRUE);
    return G_SOURCE_REMOVE;
  }
  if (state->cpu_start_ms >= 0) {
    gint64 used = worker_tree_cpu_ms(plugin->host_pid) - state->cpu_start_ms;
    if (used > state->cpu_budget_ms) {
      char *message = g_strdup_printf(
          "el plugin consumió %" G_GINT64_FORMAT
          " ms de CPU en una petición (límite %" G_GINT64_FORMAT " ms)",
          used, state->cpu_budget_ms);
      async_fail(plugin, message, TRUE);
      g_free(message);
      return G_SOURCE_REMOVE;
    }
  }
  return G_SOURCE_CONTINUE;
}

void f_isolated_set_ready_callback(FLoadedPlugin *plugin, GFunc callback,
                                  gpointer data) {
  if (plugin == NULL) {
    return;
  }
  FAsyncState *state = async_state(plugin, TRUE);
  state->ready = callback;
  state->ready_data = data;
}

/* Aborts an in-flight request (and its worker). The next request starts
 * from a clean process: reusing the socket would desynchronize the protocol. */
void f_isolated_cancel(FLoadedPlugin *plugin) {
  if (plugin == NULL) {
    return;
  }
  FAsyncState *state = plugin->async_state;
  if (state != NULL) {
    async_stop_sources(state);
    g_clear_pointer(&state->pending_key, g_free);
    g_clear_pointer(&state->incoming, g_byte_array_unref);
    g_clear_pointer(&state->outgoing, g_byte_array_unref);
    state->header_parsed = false;
    g_clear_pointer(&state->error_key, g_free);
    g_clear_pointer(&state->error_message, g_free);
  }
  kill_host(plugin);
}

/* Queues one request on the worker and arms the fd watch, the CPU timer and
 * the wall deadline. Returns false: the caller either gets the result later
 * through `done` (events) or a repaint (render). */
static bool async_start_request(FLoadedPlugin *plugin, const char *request_text,
                                char *key, bool is_event,
                                FIsolateEventDone done, gpointer data,
                                const char *event_block_id, char **error) {
  FAsyncState *state = async_state(plugin, TRUE);
  if (state->pending_key != NULL) {
    g_free(key);
    return false;
  }
  if (!ensure_host(plugin, error)) {
    g_free(key);
    return false;
  }
  gsize length = strlen(request_text);
  if (length == 0 || length > G_MAXUINT32) {
    g_free(key);
    if (error != NULL) {
      *error = g_strdup("petición fuera de límites");
    }
    return false;
  }
  unsigned char header[8];
  write_u32(header, (guint32)length);
  GBytes *entry =
      plugin->host_requests == 0 ? plugin_entry_bytes(plugin) : NULL;
  gsize entry_length = 0;
  const void *entry_data =
      entry != NULL ? g_bytes_get_data(entry, &entry_length) : NULL;
  if (entry_length > G_MAXUINT32) {
    g_free(key);
    if (error != NULL) {
      *error = g_strdup("petición fuera de límites");
    }
    return false;
  }
  write_u32(header + 4, (guint32)entry_length);
  state->outgoing = g_byte_array_new();
  g_byte_array_append(state->outgoing, header, sizeof header);
  g_byte_array_append(state->outgoing, (const guint8 *)request_text, length);
  if (entry_length > 0) {
    g_byte_array_append(state->outgoing, entry_data, entry_length);
  }
  state->incoming = g_byte_array_new();
  state->pending_key = key;
  state->pending_event = is_event;
  state->event_done = done;
  state->event_data = data;
  state->event_block_id = g_strdup(event_block_id);
  state->deadline_ms = mono_ms() + budget_timeout_ms(request_budget(plugin));
  state->cpu_budget_ms = budget_cpu_ms(request_budget(plugin));
  state->cpu_start_ms = worker_tree_cpu_ms(plugin->host_pid);
  if (!async_flush(plugin)) {
    async_fail(plugin, "no se pudo enviar la petición", TRUE);
    return false;
  }
  state->watch_id =
      g_unix_fd_add(plugin->host_fd,
                    G_IO_IN | (state->outgoing != NULL ? G_IO_OUT : 0),
                    async_fd_ready, plugin);
  state->timer_id = g_timeout_add(ISOLATE_CPU_SAMPLE_MS, async_timer, plugin);
  return true;
}

bool f_isolated_render_async(FLoadedPlugin *plugin, const char *block_type,
                            const char *block_id, const char *state_json,
                            cairo_t *cr, FRect rect, char **error) {
  FAsyncState *state = async_state(plugin, TRUE);
  const FolioPluginTheme *theme = f_plugins_theme();
  char *key = g_strdup_printf("%s|%s|%.17g|%.17g|%s|%d", block_type, block_id,
                             rect.w, rect.h, state_json == NULL ? "{}"
                                                                : state_json,
                             theme != NULL && theme->dark != 0 ? 1 : 0);
  FAsyncCacheEntry *cached = g_hash_table_lookup(state->cache, key);
  if (cached != NULL) {
    cached->last_used = ++state->clock;
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        cached->pixels, CAIRO_FORMAT_ARGB32, cached->width, cached->height,
        cached->width * 4);
    cairo_set_source_surface(cr, surface, rect.x, rect.y);
    cairo_paint(cr);
    cairo_surface_destroy(surface);
    g_free(key);
    return true;
  }
  if (state->error_key != NULL && strcmp(state->error_key, key) == 0) {
    if (error != NULL) {
      *error = g_strdup(state->error_message);
    }
    g_free(key);
    return false;
  }
  json_object *request =
      base_request(plugin, "render", block_type, block_id, state_json);
  json_object_object_add(request, "width", json_object_new_double(rect.w));
  json_object_object_add(request, "height", json_object_new_double(rect.h));
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  async_start_request(plugin, request_text, key, FALSE, NULL, NULL, NULL,
                      error);
  g_free(request_text);
  return false;
}

bool f_isolated_event_async(FLoadedPlugin *plugin, const char *block_type,
                            const char *block_id, const char *state_json,
                            const char *event_json, FIsolateEventDone done,
                            gpointer data, char **error) {
  json_object *request =
      base_request(plugin, "event", block_type, block_id, state_json);
  json_object *event = json_tokener_parse(event_json == NULL ? "{}"
                                                              : event_json);
  json_object_object_add(request, "event",
                         event != NULL ? event : json_object_new_object());
  char *request_text = g_strdup(json_object_to_json_string(request));
  json_object_put(request);
  char *key = g_strdup_printf("event|%s|%s", block_id,
                             event_json == NULL ? "{}" : event_json);
  bool queued = async_start_request(plugin, request_text, key, TRUE, done,
                                    data, block_id, error);
  g_free(request_text);
  return queued;
}

/* Frees the non-blocking state (cache included); the worker is already gone. */
static bool async_pending(FLoadedPlugin *plugin) {
  FAsyncState *state = plugin->async_state;
  return state != NULL && state->pending_key != NULL;
}

static void free_async_state(FLoadedPlugin *plugin) {
  FAsyncState *state = plugin->async_state;
  if (state == NULL) {
    return;
  }
  async_stop_sources(state);
  g_clear_pointer(&state->pending_key, g_free);
  g_clear_pointer(&state->incoming, g_byte_array_unref);
  g_clear_pointer(&state->outgoing, g_byte_array_unref);
  g_clear_pointer(&state->error_key, g_free);
  g_clear_pointer(&state->error_message, g_free);
  g_hash_table_unref(state->cache);
  g_free(state);
  plugin->async_state = NULL;
}
