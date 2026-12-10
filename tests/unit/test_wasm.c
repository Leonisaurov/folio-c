#include <cairo.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "plugins/plugin.h"
#include "store/vault.h"
#include "plugins/wasm_host.h"
static const char *fixture_dir(void) {
  const char *dir = g_getenv("FOLIO_WASM_FIXTURE");
  g_assert_nonnull(dir);
  return dir;
}

static FLoadedPlugin *make_plugin(const char *entry, bool network) {
  FLoadedPlugin *plugin = g_new0(FLoadedPlugin, 1);
  plugin->dir = g_strdup(fixture_dir());
  plugin->entry = g_strdup(entry);
  plugin->id = g_strdup("test.wasm");
  plugin->name = g_strdup("WASM test");
  plugin->version = g_strdup("1");
  plugin->perm_network = network;
  return plugin;
}

static void free_plugin(FLoadedPlugin *plugin) {
  f_wasm_plugin_unload(plugin);
  g_free(plugin->dir);
  g_free(plugin->entry);
  g_free(plugin->id);
  g_free(plugin->name);
  g_free(plugin->version);
  g_free(plugin->error);
  g_free(plugin);
}

static void test_wasm_render_and_event(void) {
  FLoadedPlugin *plugin = make_plugin("plugin.wasm", false);
  g_assert_true(f_wasm_plugin_load(plugin));
  g_assert_null(plugin->error);

  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 320, 160);
  cairo_t *cr = cairo_create(surface);
  char *error = NULL;
  bool rendered = f_wasm_plugin_render(plugin, "block-1", NULL, cr,
                                      f_rect(0, 0, 320, 160), &error);
  if (!rendered) {
    g_printerr("render error: %s\n", error == NULL ? "(sin mensaje)" : error);
  }
  g_assert_true(rendered);
  g_assert_null(error);

  char *state = f_wasm_plugin_event(plugin, "block-1", "{\"count\":0}",
                                   "{\"type\":\"activate\"}", &error);
  g_assert_null(error);
  g_assert_nonnull(state);
  g_assert_cmpstr(state, ==, "{\"count\":1}");
  g_free(state);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  free_plugin(plugin);
}

static void test_wasm_invalid_module(void) {
  char *dir = g_dir_make_tmp("folio-wasm-XXXXXX", NULL);
  g_assert_nonnull(dir);
  char *path = g_build_filename(dir, "broken.wasm", NULL);
  g_assert_true(g_file_set_contents(path, "not wasm at all", -1, NULL));
  FLoadedPlugin *plugin = g_new0(FLoadedPlugin, 1);
  plugin->dir = g_strdup(dir);
  plugin->entry = g_strdup("broken.wasm");
  plugin->id = g_strdup("broken");
  g_assert_false(f_wasm_plugin_load(plugin));
  g_assert_nonnull(plugin->error);
  g_assert_null(plugin->wasm_bytes);
  g_free(plugin->dir);
  g_free(plugin->entry);
  g_free(plugin->id);
  g_free(plugin->error);
  g_free(plugin);
  g_assert_cmpint(g_remove(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
  g_free(path);
  g_free(dir);
}

static void test_wasm_gas_limit(void) {
  FLoadedPlugin *plugin = make_plugin("loop.wasm", false);
  g_assert_true(f_wasm_plugin_load(plugin));
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 200, 100);
  cairo_t *cr = cairo_create(surface);
  char *error = NULL;
  g_assert_false(f_wasm_plugin_render(plugin, "block-2", NULL, cr,
                                     f_rect(0, 0, 200, 100), &error));
  g_assert_nonnull(error);
  g_clear_pointer(&error, g_free);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  free_plugin(plugin);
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

static void test_wasm_through_registry(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-wasm-vault-XXXXXX", &error);
  g_assert_no_error(error);
  g_assert_nonnull(dir);
  FVault *vault = f_vault_init(dir, "WASM", &error);
  g_assert_no_error(error);
  g_assert_nonnull(vault);
  char *plugin_dir = g_build_filename(dir, "plugins", "wasm-hello", NULL);
  g_assert_cmpint(g_mkdir_with_parents(plugin_dir, 0700), ==, 0);
  char *from = g_build_filename(fixture_dir(), "manifest.toml", NULL);
  char *to = g_build_filename(plugin_dir, "manifest.toml", NULL);
  copy_file(from, to);
  g_free(from);
  g_free(to);
  from = g_build_filename(fixture_dir(), "plugin.wasm", NULL);
  to = g_build_filename(plugin_dir, "plugin.wasm", NULL);
  copy_file(from, to);
  g_free(from);
  g_free(to);

  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  FLoadedBlock *block = f_plugins_block(registry, "org.test.wasm", "saludo");
  g_assert_nonnull(block);
  FLoadedPlugin *plugin = f_plugins_find(registry, "org.test.wasm");
  g_assert_nonnull(plugin);
  /* The fixture is unsigned: declared permissions are not granted. */
  g_assert_false(plugin->signed_ok);
  g_assert_false(plugin->perm_network);
  g_assert_false(plugin->perm_storage);
  g_assert_false(plugin->perm_read_notes);
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 140);
  cairo_t *cr = cairo_create(surface);
  char *render_error = NULL;
  g_assert_true(f_plugins_render(registry, "org.test.wasm", "saludo", "b-1",
                                 NULL, cr, f_rect(0, 0, 300, 140),
                                 &render_error));
  g_assert_null(render_error);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  f_plugins_free(registry);
  f_vault_free(vault);
  g_free(plugin_dir);
  g_free(dir);
}

static void test_wasm_widget_hit(void) {
  FLoadedPlugin *plugin = make_plugin("widgets.wasm", false);
  g_assert_true(f_wasm_plugin_load(plugin));
  g_assert_null(plugin->error);
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 320, 160);
  cairo_t *cr = cairo_create(surface);
  char *error = NULL;
  g_assert_true(f_wasm_plugin_render(plugin, "block-w", NULL, cr,
                                    f_rect(0, 0, 320, 160), &error));
  g_assert_null(error);

  char *event = NULL;
  g_assert_true(f_wasm_plugin_hit(plugin, "block-w", 20, 15, &event));
  g_assert_nonnull(strstr(event, "\"id\":\"increment\""));
  g_assert_nonnull(strstr(event, "\"payload\":null"));
  g_clear_pointer(&event, g_free);

  g_assert_true(f_wasm_plugin_hit(plugin, "block-w", 20, 50, &event));
  g_assert_nonnull(strstr(event, "\"id\":\"toggle\""));
  g_assert_nonnull(strstr(event, "\"checked\":true"));
  g_clear_pointer(&event, g_free);

  g_assert_true(f_wasm_plugin_hit(plugin, "block-w", 20, 90, &event));
  g_assert_nonnull(strstr(event, "\"id\":\"level\""));
  g_assert_nonnull(strstr(event, "\"value\":"));
  /* The widget event is routed back through the plugin request. */
  char *state = f_wasm_plugin_event(plugin, "block-w", "{\"count\":0}", event,
                                   &error);
  g_assert_null(error);
  g_assert_nonnull(state);
  g_free(state);
  g_clear_pointer(&event, g_free);

  g_assert_false(f_wasm_plugin_hit(plugin, "block-w", 500, 500, &event));
  g_assert_null(event);

  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  free_plugin(plugin);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/wasm/render-event", test_wasm_render_and_event);
  g_test_add_func("/wasm/invalid-module", test_wasm_invalid_module);
  g_test_add_func("/wasm/gas-limit", test_wasm_gas_limit);
  g_test_add_func("/wasm/through-registry", test_wasm_through_registry);
  g_test_add_func("/wasm/widget-hit", test_wasm_widget_hit);
  return g_test_run();
}
