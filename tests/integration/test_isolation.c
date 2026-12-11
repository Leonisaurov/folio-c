#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <linux/landlock.h>

#include "plugins/isolate.h"
#include "plugins/plugin.h"
#include "store/vault.h"

/* The native plugin runs in folio-plugin-host: hangs, crashes and memory
 * exhaustion must become errors, and the sandbox must deny vault and network
 * access. */

static const char *plugin_source(void) {
  const char *path = g_getenv("FOLIO_ISOLATE_PLUGIN");
  g_assert_nonnull(path);
  return path;
}

static void copy_file(const char *from, const char *to) {
  char *bytes = NULL;
  gsize length = 0;
  GError *error = NULL;
  g_assert_true(g_file_get_contents(from, &bytes, &length, &error));
  g_assert_no_error(error);
  g_assert_true(g_file_set_contents(to, bytes, (gssize)length, &error));
  g_assert_no_error(error);
  g_free(bytes);
}

static FPluginRegistry *make_registry(FVault **vault_out, char **dir_out) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-isolate-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Aislamiento", &error);
  g_assert_no_error(error);
  char *plugin_dir = g_build_filename(dir, "plugins", "isolate", NULL);
  g_assert_cmpint(g_mkdir_with_parents(plugin_dir, 0700), ==, 0);
  char *manifest = g_build_filename(plugin_dir, "manifest.toml", NULL);
  g_assert_true(g_file_set_contents(
      manifest,
      "schema = 1\nid = \"org.test.isolate\"\nname = \"Aislado\"\n"
      "version = \"1.0.0\"\napi = 1\nentry = \"libisolate-plugin.so\"\n"
      "enabled = true\n\n[[blocks]]\nid = \"aislado\"\nname = \"Aislado\"\n",
      -1, &error));
  g_assert_no_error(error);
  char *entry = g_build_filename(plugin_dir, "libisolate-plugin.so", NULL);
  copy_file(plugin_source(), entry);
  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  g_assert_nonnull(f_plugins_block(registry, "org.test.isolate", "aislado"));
  g_free(entry);
  g_free(manifest);
  g_free(plugin_dir);
  *vault_out = vault;
  *dir_out = dir;
  return registry;
}

static void free_registry(FPluginRegistry *registry, FVault *vault, char *dir) {
  f_plugins_free(registry);
  f_vault_free(vault);
  g_free(dir);
}

static bool render_state(FPluginRegistry *registry, const char *state,
                         char **error) {
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 140);
  cairo_t *cr = cairo_create(surface);
  bool ok = f_plugins_render(registry, "org.test.isolate", "aislado", "b-1",
                            state, cr, f_rect(0, 0, 300, 140), error);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return ok;
}

static void test_isolated_plugin(void) {
  g_assert_true(f_isolation_available());
  FVault *vault = NULL;
  char *dir = NULL;
  FPluginRegistry *registry = make_registry(&vault, &dir);

  char *error = NULL;
  bool baseline = render_state(registry, NULL, &error);
  if (!baseline) {
    g_printerr("render error: %s\n", error == NULL ? "(sin mensaje)" : error);
  }
  g_assert_true(baseline);
  g_assert_null(error);

  char *state = f_plugins_event(registry, "org.test.isolate", "aislado", "b-1",
                                "{}", "{\"type\":\"activate\"}", &error);
  g_assert_null(error);
  g_assert_nonnull(state);
  g_assert_cmpstr(state, ==, "{\"count\":2}");
  g_free(state);

  /* A hang is cut by the timeout, not by blocking the app. */
  gint64 start = g_get_monotonic_time();
  g_assert_false(render_state(registry, "{\"mode\":\"hang\"}", &error));
  double elapsed = (double)(g_get_monotonic_time() - start) / 1e6;
  g_assert_nonnull(error);
  g_assert_cmpfloat(elapsed, <, 20.0);
  g_clear_pointer(&error, g_free);

  /* A crash is contained. */
  g_assert_false(render_state(registry, "{\"mode\":\"crash\"}", &error));
  g_assert_nonnull(error);
  g_clear_pointer(&error, g_free);

  /* Memory exhaustion is bounded by RLIMIT_AS. */
  start = g_get_monotonic_time();
  render_state(registry, "{\"mode\":\"alloc\"}", &error);
  elapsed = (double)(g_get_monotonic_time() - start) / 1e6;
  g_assert_cmpfloat(elapsed, <, 20.0);
  g_clear_pointer(&error, g_free);

  /* The sandbox denies reading the vault and opening TCP connections. */
  char *keyring = g_build_filename(dir, "vault.toml", NULL);
  char *probe = g_strdup_printf("{\"mode\":\"probe-file\",\"path\":\"%s\"}", keyring);
  g_assert_false(render_state(registry, probe, &error));
  g_assert_nonnull(error);
  g_assert_nonnull(strstr(error, "DENEGADO"));
  g_clear_pointer(&error, g_free);
  g_assert_false(render_state(registry, "{\"mode\":\"probe-net\"}", &error));
  g_assert_nonnull(error);
  g_assert_nonnull(strstr(error, "DENEGADA"));
  g_clear_pointer(&error, g_free);

  /* UDP and Unix sockets are denied too when the manifest grants no network:
   * Landlock only covers TCP, so seccomp must close the rest. */
  g_assert_false(render_state(registry, "{\"mode\":\"probe-udp\"}", &error));
  g_assert_nonnull(error);
  g_assert_nonnull(strstr(error, "DENEGADO"));
  g_clear_pointer(&error, g_free);
  g_assert_false(render_state(registry, "{\"mode\":\"probe-unix\"}", &error));
  g_assert_nonnull(error);
  g_assert_nonnull(strstr(error, "DENEGADO"));
  g_clear_pointer(&error, g_free);

  /* The plugin cannot signal its parent, execute a shell, reach X11 or inspect
   * /proc, and it inherits no descriptors beyond the protocol socket. */
  const char *probes[] = {"probe-signal", "probe-exec", "probe-x11",
                          "probe-proc", "probe-fds"};
  for (size_t i = 0; i < G_N_ELEMENTS(probes); i++) {
    char *probe_state = g_strdup_printf("{\"mode\":\"%s\"}", probes[i]);
    g_assert_false(render_state(registry, probe_state, &error));
    g_free(probe_state);
    g_assert_nonnull(error);
    g_assert_nonnull(strstr(error, "DENEGAD"));
    g_clear_pointer(&error, g_free);
  }

  /* A finite CPU burn is interrupted while it runs, not flagged afterwards. */
  g_assert_true(render_state(registry, NULL, &error)); /* warm worker */
  g_clear_pointer(&error, g_free);
  start = g_get_monotonic_time();
  g_assert_false(render_state(registry, "{\"mode\":\"burn5\"}", &error));
  elapsed = (double)(g_get_monotonic_time() - start) / 1e6;
  g_assert_cmpfloat(elapsed, <, 12.0);
  g_assert_nonnull(error);
  g_assert_nonnull(strstr(error, "CPU"));
  g_clear_pointer(&error, g_free);

  /* CPU burned by a descendant counts against the request and the process
   * group is killed: without tree accounting this would wait for the wall
   * timeout. */
  g_assert_true(render_state(registry, NULL, &error));
  g_clear_pointer(&error, g_free);
  g_setenv("FOLIO_PLUGIN_TIMEOUT_MS", "30000", TRUE);
  start = g_get_monotonic_time();
  g_assert_false(render_state(registry, "{\"mode\":\"fork-burn\"}", &error));
  elapsed = (double)(g_get_monotonic_time() - start) / 1e6;
  g_unsetenv("FOLIO_PLUGIN_TIMEOUT_MS");
  g_assert_cmpfloat(elapsed, <, 20.0);
  g_assert_nonnull(error);
  g_clear_pointer(&error, g_free);

  free_registry(registry, vault, dir);
  g_free(probe);
  g_free(keyring);
}

/* A lying/broken worker must never hang or crash the app: every malformed
 * frame becomes an error within the deadline. */
static void test_malformed_ipc(void) {
  const char *fake_host = g_getenv("FOLIO_FAKE_HOST");
  g_assert_nonnull(fake_host);
  char *original_host = g_strdup(g_getenv("FOLIO_PLUGIN_HOST"));
  g_setenv("FOLIO_PLUGIN_HOST", fake_host, TRUE);
  g_setenv("FOLIO_PLUGIN_TIMEOUT_MS", "800", TRUE);
  FVault *vault = NULL;
  char *dir = NULL;
  FPluginRegistry *registry = make_registry(&vault, &dir);
  const char *modes[] = {
      "truncated-header", "huge-json",  "huge-blob",    "zero-json",
      "short-json",       "bad-json",   "invalid-dims", "dims-overflow",
      "blob-mismatch",    "close-mid",  "error-field",  "silent",
  };
  for (size_t i = 0; i < G_N_ELEMENTS(modes); i++) {
    g_setenv("FOLIO_FAKE_HOST_MODE", modes[i], TRUE);
    char *error = NULL;
    gint64 start = g_get_monotonic_time();
    g_assert_false(render_state(registry, NULL, &error));
    double elapsed = (double)(g_get_monotonic_time() - start) / 1e6;
    g_assert_cmpfloat(elapsed, <, 5.0);
    g_assert_nonnull(error);
    g_clear_pointer(&error, g_free);
  }
  g_unsetenv("FOLIO_PLUGIN_TIMEOUT_MS");
  g_unsetenv("FOLIO_FAKE_HOST_MODE");
  if (original_host != NULL) {
    g_setenv("FOLIO_PLUGIN_HOST", original_host, TRUE);
  } else {
    g_unsetenv("FOLIO_PLUGIN_HOST");
  }
  g_free(original_host);
  free_registry(registry, vault, dir);
}

typedef struct {
  int ready_count;
} ReadyCounter;

typedef struct {
  int done;
  char *block_id;
  char *state;
  char *error;
} EventResult;

static void ready_cb(gpointer data, gpointer unused) {
  (void)unused;
  ((ReadyCounter *)data)->ready_count++;
}

static void event_done_cb(gpointer data, const char *block_id, char *state,
                          char *error) {
  EventResult *result = data;
  result->done++;
  result->block_id = g_strdup(block_id);
  result->state = state;
  result->error = error;
}

static void pump_until(int *counter) {
  gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  while (*counter == 0 && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(2000);
  }
}

/* The UI path never blocks: the first call starts the request, the main loop
 * delivers the answer, and the next call paints from cache. */
static void test_async_render(void) {
  FVault *vault = NULL;
  char *dir = NULL;
  FPluginRegistry *registry = make_registry(&vault, &dir);
  FLoadedPlugin *plugin = f_plugins_find(registry, "org.test.isolate");
  g_assert_nonnull(plugin);
  ReadyCounter counter = {0};
  f_isolated_set_ready_callback(plugin, ready_cb, &counter);
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 140);
  cairo_t *cr = cairo_create(surface);
  char *error = NULL;
  g_assert_false(f_isolated_render_async(plugin, "aislado", "b-1", NULL, cr,
                                        f_rect(0, 0, 300, 140), &error));
  g_assert_null(error);
  gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  while (counter.ready_count == 0 && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(2000);
  }
  g_assert_cmpint(counter.ready_count, >, 0);
  g_assert_true(f_isolated_render_async(plugin, "aislado", "b-1", NULL, cr,
                                       f_rect(0, 0, 300, 140), &error));
  g_assert_null(error);

  /* Cancelling an in-flight request kills its worker and leaves the plugin
   * usable for the next render. */
  counter.ready_count = 0;
  g_assert_false(f_isolated_render_async(plugin, "aislado", "b-2",
                                        "{\"mode\":\"hang\"}", cr,
                                        f_rect(0, 0, 300, 140), &error));
  f_isolated_cancel(plugin);
  g_assert_false(f_isolated_render_async(plugin, "aislado", "b-3", NULL, cr,
                                        f_rect(0, 0, 300, 140), &error));
  deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
  while (counter.ready_count == 0 && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(2000);
  }
  g_assert_cmpint(counter.ready_count, >, 0);
  g_assert_true(f_isolated_render_async(plugin, "aislado", "b-3", NULL, cr,
                                       f_rect(0, 0, 300, 140), &error));
  g_assert_null(error);

  /* Events travel the same non-blocking pipeline and deliver the new state. */
  EventResult event = {0};
  g_assert_true(f_isolated_event_async(plugin, "aislado", "b-4", NULL,
                                      "{\"type\":\"activate\"}",
                                      event_done_cb, &event, &error));
  g_assert_null(error);
  pump_until(&event.done);
  g_assert_cmpint(event.done, >, 0);
  g_assert_cmpstr(event.block_id, ==, "b-4");
  g_assert_cmpstr(event.state, ==, "{\"count\":2}");
  g_assert_null(event.error);
  g_free(event.block_id);
  g_free(event.state);
  g_free(event.error);

  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  free_registry(registry, vault, dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  /* Some CI sandboxes block parts of the Landlock sequence (seccomp):
   * ruleset creation may succeed while add_rule/restrict_self fail, and
   * the product then disables isolated plugins fail-closed, so the
   * isolation suite cannot run there. Probe the full sequence in a child
   * (restrict_self is irreversible) and skip explicitly instead of
   * failing. The env var forces the skip path for local verification. */
  bool landlock_ok = false;
  if (g_getenv("FOLIO_TEST_FORCE_NO_SANDBOX") == NULL) {
    pid_t pid = fork();
    if (pid == 0) {
      struct {
        unsigned long long handled_access_fs;
      } attr = {1ULL}; /* LANDLOCK_ACCESS_FS_EXECUTE */
      int fd = (int)syscall(SYS_landlock_create_ruleset, &attr, sizeof(attr),
                            0);
      if (fd < 0) {
        _exit(1);
      }
      int root = open("/", O_PATH | O_DIRECTORY);
      if (root < 0) {
        _exit(1);
      }
      struct landlock_path_beneath_attr pb = {1ULL, root};
      if (syscall(SYS_landlock_add_rule, fd, 0 /* PATH_BENEATH */, &pb,
                  0) != 0) {
        _exit(1);
      }
      if (syscall(SYS_landlock_restrict_self, fd, 0) != 0) {
        _exit(1);
      }
      _exit(0);
    }
    if (pid > 0) {
      int status = 0;
      if (waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
          WEXITSTATUS(status) == 0) {
        landlock_ok = true;
      }
    }
  }
  if (!landlock_ok) {
    g_print("SKIP: Landlock no disponible en este entorno\n");
    return 0;
  }
  g_test_add_func("/isolation/native-plugin", test_isolated_plugin);
  g_test_add_func("/isolation/malformed-ipc", test_malformed_ipc);
  g_test_add_func("/isolation/async-render", test_async_render);
  return g_test_run();
}
