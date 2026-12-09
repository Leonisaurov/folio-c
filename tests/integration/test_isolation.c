#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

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

  free_registry(registry, vault, dir);
  g_free(probe);
  g_free(keyring);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/isolation/native-plugin", test_isolated_plugin);
  return g_test_run();
}
