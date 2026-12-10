#include <glib.h>
#include <glib/gstdio.h>

#include "store/vault.h"
#include "store/watcher.h"

/* External changes are detected with debounce, nested directories are
 * watched and the bookkeeping directories stay silent. (This VM has no
 * inotify instances left, so the metadata-poll fallback is the path
 * exercised here.) */

typedef struct {
  GMainLoop *loop;
  char *path;
  bool timed_out;
} Watch;

static void on_change(gpointer data, const char *relative) {
  Watch *watch = data;
  if (watch->path == NULL) {
    watch->path = g_strdup(relative);
  }
  g_main_loop_quit(watch->loop);
}

static gboolean on_timeout(gpointer data) {
  Watch *watch = data;
  watch->timed_out = true;
  g_main_loop_quit(watch->loop);
  return G_SOURCE_REMOVE;
}

static void run_until_event(Watch *watch) {
  watch->timed_out = false;
  guint timeout = g_timeout_add(5000, on_timeout, watch);
  g_main_loop_run(watch->loop);
  if (!watch->timed_out) {
    g_source_remove(timeout);
  }
}

static void test_detects_changes(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-watch-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Watch", &error);
  g_assert_no_error(error);
  char *books = f_vault_books_dir(vault);
  char *sub = g_build_filename(books, "sub", NULL);
  g_assert_cmpint(g_mkdir(sub, 0700), ==, 0);
  Watch watch = {.loop = g_main_loop_new(NULL, FALSE)};
  FVaultWatcher *watcher =
      f_vault_watcher_new(vault, 100, on_change, &watch, &error);
  g_assert_no_error(error);
  g_assert_nonnull(watcher);

  char *note = g_build_filename(books, "nota.json", NULL);
  g_assert_true(g_file_set_contents(note, "{}", -1, &error));
  g_assert_no_error(error);
  run_until_event(&watch);
  g_assert_cmpstr(watch.path, ==, "books/nota.json");
  g_clear_pointer(&watch.path, g_free);

  char *nested = g_build_filename(sub, "x.json", NULL);
  g_assert_true(g_file_set_contents(nested, "{}", -1, &error));
  g_assert_no_error(error);
  run_until_event(&watch);
  g_assert_cmpstr(watch.path, ==, "books/sub/x.json");
  g_clear_pointer(&watch.path, g_free);

  /* The index and other bookkeeping writes never reach the callback. */
  char *hidden = g_build_filename(dir, ".folio", "ruido.txt", NULL);
  g_assert_true(g_file_set_contents(hidden, "x", -1, &error));
  g_assert_no_error(error);
  guint quiet = g_timeout_add(900, on_timeout, &watch);
  g_main_loop_run(watch.loop);
  if (!watch.timed_out) {
    g_source_remove(quiet);
  }
  g_assert_null(watch.path);

  f_vault_watcher_free(watcher);
  g_main_loop_unref(watch.loop);
  g_free(nested);
  g_free(note);
  g_free(sub);
  g_free(books);
  g_free(hidden);
  f_vault_free(vault);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/watcher/detects-changes", test_detects_changes);
  return g_test_run();
}
