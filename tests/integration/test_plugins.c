#include <glib.h>
#include <glib/gstdio.h>

#include <cairo.h>

#include "layout/layout.h"
#include "plugins/plugin.h"
#include "store/atomic.h"
#include "store/vault.h"

static const char *build_plugins_dir(void) {
  const char *dir = g_getenv("FOLIO_PLUGIN_BUILD_DIR");
  g_assert_nonnull(dir);
  return dir;
}

static char *make_tmpdir(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-plugins-XXXXXX", &error);
  g_assert_no_error(error);
  return dir;
}

static void copy_file(const char *from, const char *to) {
  GError *error = NULL;
  g_assert_true(f_copy_atomic(from, to, &error));
  g_assert_no_error(error);
}

static void install_plugin(const char *vault, const char *folder,
                           const char *manifest_from, const char *entry_name,
                           const char *entry_from) {
  char *dir = g_build_filename(vault, "plugins", folder, NULL);
  GError *error = NULL;
  g_assert_true(f_ensure_dir(dir, &error));
  char *manifest = g_build_filename(dir, "manifest.toml", NULL);
  copy_file(manifest_from, manifest);
  if (entry_from != NULL) {
    char *entry = g_build_filename(dir, entry_name, NULL);
    copy_file(entry_from, entry);
    g_free(entry);
  }
  g_free(manifest);
  g_free(dir);
}

static FVault *make_vault(char **dir_out) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Plugins", &error);
  g_assert_no_error(error);
  *dir_out = dir;
  return vault;
}

static void test_c_plugin_renders_and_handles_events(void) {
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  const char *plugins = build_plugins_dir();
  char *manifest = g_build_filename(plugins, "counter-manifest.toml", NULL);
  char *module = g_build_filename(plugins, "counter.so", NULL);
  install_plugin(dir, "org.folio.counter", manifest, "counter.so", module);
  g_free(manifest);
  g_free(module);

  GError *error = NULL;
  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  g_assert_nonnull(registry);
  FLoadedPlugin *plugin = f_plugins_find(registry, "org.folio.counter");
  g_assert_nonnull(plugin);
  if (plugin->error != NULL) {
    g_printerr("counter load error: %s\n", plugin->error);
  }
  if (plugin->error != NULL &&
      strstr(plugin->error, "sandbox no disponible") != NULL) {
    /* Runners whose seccomp blocks Landlock: isolated plugins stay
     * disabled fail-closed by design, so this cannot be exercised here. */
    g_test_skip("Landlock no disponible en este entorno");
    return;
  }
  g_assert_null(plugin->error);
  g_assert_cmpint(plugin->language, ==, F_PLUGIN_LANGUAGE_C);
  g_assert_nonnull(f_plugins_block(registry, "org.folio.counter", "counter"));

  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 200, 120);
  cairo_t *cr = cairo_create(surface);
  char *render_error = NULL;
  bool rendered = f_plugins_render(registry, "org.folio.counter", "counter",
                                 "b1", "{\"count\":3}", cr,
                                 f_rect(0, 0, 200, 120), &render_error);
  if (!rendered) {
    g_printerr("counter render: %s\n",
               render_error == NULL ? "(sin mensaje)" : render_error);
  }
  g_assert_true(rendered);
  g_assert_null(render_error);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);

  char *event_error = NULL;
  char *state = f_plugins_event(registry, "org.folio.counter", "counter", "b1",
                                "{\"count\":3}", "{\"type\":\"activate\"}",
                                &event_error);
  if (state == NULL) {
    g_printerr("event error: %s\n",
               event_error == NULL ? "(sin mensaje)" : event_error);
  }
  g_assert_nonnull(state);
  g_assert_nonnull(strstr(state, "4"));
  g_free(state);

  f_plugins_free(registry);
  f_vault_free(vault);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static double surface_luminance(cairo_surface_t *surface, int x, int y) {
  cairo_surface_flush(surface);
  unsigned char *data = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);
  unsigned char *pixel = data + y * stride + x * 4;
  /* Sum is order-independent for ARGB32 channel layout. */
  return (pixel[0] + pixel[1] + pixel[2]) / 765.0;
}

static double render_counter_bg(FPluginRegistry *registry) {
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 200, 120);
  cairo_t *cr = cairo_create(surface);
  char *render_error = NULL;
  bool rendered = f_plugins_render(registry, "org.folio.counter", "counter",
                                   "b1", "{\"count\":1}", cr,
                                   f_rect(0, 0, 200, 120), &render_error);
  g_assert_true(rendered);
  g_assert_null(render_error);
  double lum = surface_luminance(surface, 190, 60);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return lum;
}

static void test_plugin_theme_propagates(void) {
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  const char *plugins = build_plugins_dir();
  char *manifest = g_build_filename(plugins, "counter-manifest.toml", NULL);
  char *module = g_build_filename(plugins, "counter.so", NULL);
  install_plugin(dir, "org.folio.counter", manifest, "counter.so", module);
  g_free(manifest);
  g_free(module);

  GError *error = NULL;
  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  FLoadedPlugin *counter = f_plugins_find(registry, "org.folio.counter");
  g_assert_nonnull(counter);
  if (counter->error != NULL &&
      strstr(counter->error, "sandbox no disponible") != NULL) {
    g_test_skip("Landlock no disponible en este entorno");
    return;
  }

  /* Same plugin, same state: only the shared theme switches. The counter
   * paints its background from block.theme (ABI 2), so the sampled pixel
   * must follow the theme in both the direct and isolated paths. */
  f_plugins_set_theme_dark(false);
  const FolioPluginTheme *light = f_plugins_theme();
  g_assert_nonnull(light);
  g_assert_cmpint(light->dark, ==, 0);
  double light_bg = render_counter_bg(registry);
  g_assert_cmpfloat(light_bg, >, 0.7);

  f_plugins_set_theme_dark(true);
  const FolioPluginTheme *dark = f_plugins_theme();
  g_assert_nonnull(dark);
  g_assert_cmpint(dark->dark, ==, 1);
  /* Cache key includes dark: no stale light bitmap is served. */
  double dark_bg = render_counter_bg(registry);
  g_assert_cmpfloat(dark_bg, <, 0.35);
  g_assert_cmpfloat(dark_bg, <, light_bg - 0.3);

  f_plugins_set_theme_dark(false); /* restore global state for other tests */
  f_plugins_free(registry);
  f_vault_free(vault);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_lua_plugin_renders_and_handles_events(void) {
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  const char *plugins = build_plugins_dir();
  char *manifest = g_build_filename(plugins, "lua-hello-manifest.toml", NULL);
  char *script = g_build_filename(plugins, "lua-hello-plugin.lua", NULL);
  install_plugin(dir, "org.folio.lua-greeting", manifest, "plugin.lua", script);
  g_free(manifest);
  g_free(script);

  GError *error = NULL;
  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  FLoadedPlugin *plugin = f_plugins_find(registry, "org.folio.lua-greeting");
  g_assert_nonnull(plugin);
  if (!f_plugins_lua_available()) {
    g_assert_nonnull(plugin->error);
    g_test_message("Lua no compilado: %s", plugin->error);
  } else {
    g_assert_null(plugin->error);
    g_assert_cmpint(plugin->language, ==, F_PLUGIN_LANGUAGE_LUA);
    cairo_surface_t *surface =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 240, 100);
    cairo_t *cr = cairo_create(surface);
    char *render_error = NULL;
    g_assert_true(f_plugins_render(registry, "org.folio.lua-greeting",
                                   "greeting", "b1", "{\"count\":2}", cr,
                                   f_rect(0, 0, 240, 100), &render_error));
    g_assert_null(render_error);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    char *state = f_plugins_event(registry, "org.folio.lua-greeting",
                                  "greeting", "b1", "{\"count\":2}",
                                  "{\"type\":\"activate\"}", NULL);
    g_assert_nonnull(state);
    g_assert_nonnull(strstr(state, "3"));
    g_free(state);

    /* The Lua sandbox must abort runaway scripts instead of hanging. */
    char *runaway = g_build_filename(dir, "plugins", "org.folio.lua-greeting",
                                     "plugin.lua", NULL);
    g_file_set_contents(runaway,
                        "function render(block) while true do end end\n", -1,
                        NULL);
    g_free(runaway);
    FPluginRegistry *second = f_plugins_load(vault, true, NULL);
    cairo_surface_t *surface2 =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 100, 60);
    cairo_t *cr2 = cairo_create(surface2);
    char *limit_error = NULL;
    g_assert_false(f_plugins_render(second, "org.folio.lua-greeting", "greeting",
                                   "b1", "{}", cr2, f_rect(0, 0, 100, 60),
                                   &limit_error));
    g_assert_nonnull(limit_error);
    g_free(limit_error);
    cairo_destroy(cr2);
    cairo_surface_destroy(surface2);
    f_plugins_free(second);
  }
  f_plugins_free(registry);
  f_vault_free(vault);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_broken_plugin_does_not_block_others(void) {
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  const char *plugins = build_plugins_dir();
  char *manifest = g_build_filename(plugins, "counter-manifest.toml", NULL);
  char *module = g_build_filename(plugins, "counter.so", NULL);
  install_plugin(dir, "org.folio.counter", manifest, "counter.so", module);
  g_free(manifest);
  g_free(module);
  /* Missing entry file: must load as an error, not crash. */
  char *broken_dir = g_build_filename(dir, "plugins", "org.folio.broken", NULL);
  GError *error = NULL;
  g_assert_true(f_ensure_dir(broken_dir, &error));
  g_assert_no_error(error);
  char *broken_manifest = g_build_filename(broken_dir, "manifest.toml", NULL);
  g_file_set_contents(broken_manifest,
                      "schema = 1\nid = \"org.folio.broken\"\nentry = \"missing.so\"\n",
                      -1, NULL);
  g_free(broken_manifest);
  g_free(broken_dir);

  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  FLoadedPlugin *broken = f_plugins_find(registry, "org.folio.broken");
  g_assert_nonnull(broken);
  g_assert_nonnull(broken->error);
  g_assert_nonnull(f_plugins_find(registry, "org.folio.counter"));
  f_plugins_free(registry);
  f_vault_free(vault);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/plugins/c", test_c_plugin_renders_and_handles_events);
  g_test_add_func("/plugins/theme", test_plugin_theme_propagates);
  g_test_add_func("/plugins/lua", test_lua_plugin_renders_and_handles_events);
  g_test_add_func("/plugins/broken", test_broken_plugin_does_not_block_others);
  return g_test_run();
}
