#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>

#include "ui/canvas.h"

/* WebKit release check: opening and closing a web card several times must not
 * accumulate web processes or memory in the process tree. Destroying the
 * widget is not accepted as proof by itself: the OS process table and the
 * resident memory of every descendant are measured. */

static void dump_children(void) {
  GDir *proc = g_dir_open("/proc", 0, NULL);
  if (proc == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(proc)) != NULL) {
    if (name[0] < '0' || name[0] > '9') {
      continue;
    }
    char *stat_path = g_build_filename("/proc", name, "stat", NULL);
    char *contents = NULL;
    if (g_file_get_contents(stat_path, &contents, NULL, NULL)) {
      char *close = strrchr(contents, ')');
      int ppid = 0;
      if (close != NULL && sscanf(close + 2, "%*c %d", &ppid) == 1 &&
          ppid == (int)getpid()) {
        char *cmd_path = g_build_filename("/proc", name, "cmdline", NULL);
        char *cmd = NULL;
        gsize len = 0;
        if (g_file_get_contents(cmd_path, &cmd, &len, NULL)) {
          for (gsize i = 0; i < len; i++) {
            if (cmd[i] == '\0') cmd[i] = ' ';
          }
          g_printerr(" hijo %s: %s\n", name, cmd);
        }
        g_free(cmd);
        g_free(cmd_path);
      }
    }
    g_free(contents);
    g_free(stat_path);
  }
  g_dir_close(proc);
}

static GHashTable *process_parents(void) {
  GHashTable *parents = g_hash_table_new(g_direct_hash, g_direct_equal);
  GDir *proc = g_dir_open("/proc", 0, NULL);
  if (proc == NULL) {
    return parents;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(proc)) != NULL) {
    if (name[0] < '0' || name[0] > '9') {
      continue;
    }
    char *stat_path = g_build_filename("/proc", name, "stat", NULL);
    char *contents = NULL;
    if (g_file_get_contents(stat_path, &contents, NULL, NULL)) {
      char *close = strrchr(contents, ')');
      int ppid = 0;
      if (close != NULL && sscanf(close + 2, "%*c %d", &ppid) == 1) {
        g_hash_table_insert(parents, GINT_TO_POINTER(atoi(name)),
                            GINT_TO_POINTER(ppid));
      }
    }
    g_free(contents);
    g_free(stat_path);
  }
  g_dir_close(proc);
  return parents;
}

/* True when pid descends from this process (children, grandchildren...). */
static bool is_descendant(pid_t pid, GHashTable *parents) {
  pid_t root = getpid();
  int current = pid;
  for (int depth = 0; depth < 64 && current > 1; depth++) {
    if (current == root) {
      return pid != root;
    }
    current = GPOINTER_TO_INT(
        g_hash_table_lookup(parents, GINT_TO_POINTER(current)));
  }
  return false;
}

static GPtrArray *process_tree(void) {
  GHashTable *parents = process_parents();
  GPtrArray *pids = g_ptr_array_new();
  GHashTableIter iter;
  gpointer key = NULL;
  g_hash_table_iter_init(&iter, parents);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    pid_t pid = GPOINTER_TO_INT(key);
    if (is_descendant(pid, parents)) {
      g_ptr_array_add(pids, key);
    }
  }
  g_hash_table_unref(parents);
  return pids;
}

static guint child_count(void) {
  GPtrArray *pids = process_tree();
  guint count = pids->len;
  g_ptr_array_unref(pids);
  return count;
}

static long tree_rss_kb(void) {
  long total = 0;
  GPtrArray *pids = process_tree();
  for (guint i = 0; i < pids->len; i++) {
    char *name = g_strdup_printf("%d", GPOINTER_TO_INT(g_ptr_array_index(pids, i)));
    char *status_path = g_build_filename("/proc", name, "status", NULL);
    char *contents = NULL;
    if (g_file_get_contents(status_path, &contents, NULL, NULL)) {
      char *line = strstr(contents, "VmRSS:");
      long kb = 0;
      if (line != NULL) {
        sscanf(line, "VmRSS: %ld", &kb);
        total += kb;
      }
    }
    g_free(contents);
    g_free(status_path);
    g_free(name);
  }
  g_ptr_array_unref(pids);
  char *self_status = g_strdup_printf("/proc/%d/status", (int)getpid());
  char *contents = NULL;
  if (g_file_get_contents(self_status, &contents, NULL, NULL)) {
    char *line = strstr(contents, "VmRSS:");
    long kb = 0;
    if (line != NULL) {
      sscanf(line, "VmRSS: %ld", &kb);
      total += kb;
    }
  }
  g_free(contents);
  g_free(self_status);
  return total;
}

static void spin(double seconds) {
  gint64 end = g_get_monotonic_time() + (gint64)(seconds * 1e6);
  while (g_get_monotonic_time() < end) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(5000);
  }
}

int main(int argc, char **argv) {
#ifndef FOLIO_HAVE_WEB
  /* Sin WebKit compilado no hay vista que ejercitar: skip explícito. */
  g_print("web_soak: WebKit deshabilitado en compilación, se omite\n");
  return 0;
#else
  gtk_init();
  char *dir = g_dir_make_tmp("folio-web-soak-XXXXXX", NULL);
  g_assert_nonnull(dir);
  char *page_path = g_build_filename(dir, "page.html", NULL);
  g_assert_true(g_file_set_contents(
      page_path,
      "<html><body><h1>Página de prueba</h1><p>contenido local</p></body>"
      "</html>",
      -1, NULL));
  char *uri = g_filename_to_uri(page_path, NULL, NULL);

  GtkWidget *window = gtk_window_new();
  gtk_window_set_default_size(GTK_WINDOW(window), 900, 600);
  FCanvas *canvas = f_canvas_new();
  gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(canvas));
  FNote *note = f_note_new("Web soak");
  FBlock *web = f_block_new("web");
  g_free(web->content.web.url);
  web->content.web.url = g_strdup(uri);
  g_ptr_array_add(note->blocks, web);
  char *block_id = g_strdup(web->id);
  f_canvas_set_note(canvas, note);
  gtk_window_present(GTK_WINDOW(window));
  spin(1.0);

  guint baseline_children = child_count();
  long baseline_rss = tree_rss_kb();
  printf("base: procesos=%u rss_arbol=%ld KB\n", baseline_children,
         baseline_rss);

  const int cycles = 5;
  guint max_children = 0;
  long warm_rss = -1; /* RSS after the first cycle (library already loaded) */
  for (int i = 0; i < cycles; i++) {
    g_assert_true(f_canvas_open_web(canvas, block_id));
    spin(1.5);
    guint opened = child_count();
    long opened_rss = tree_rss_kb();
    f_canvas_close_web(canvas);
    spin(8.0);
    guint closed = child_count();
    long closed_rss = tree_rss_kb();
    printf("ciclo %d: abierto procesos=%u rss=%ld KB | cerrado procesos=%u "
           "rss=%ld KB\n",
           i + 1, opened, opened_rss, closed, closed_rss);
    dump_children();
    max_children = MAX(max_children, opened);
    if (i == 0) {
      warm_rss = closed_rss;
    }
    g_assert_cmpuint(closed, <=, baseline_children + 1);
  }
  g_assert_cmpuint(max_children, >, baseline_children);
  long final_rss = tree_rss_kb();
  /* Growth is measured from the warm baseline (after cycle 1): with lazy
   * WebKit loading the cold baseline no longer includes the library, and
   * what this soak must catch is per-cycle leakage, not first-load cost.
   * Absolute numbers are still printed for the record. */
  printf("final: procesos=%u rss_arbol=%ld KB base=%ld KB tibia=%ld KB "
         "(limite +128 MB sobre tibia)\n",
         child_count(), final_rss, baseline_rss, warm_rss);
  g_assert_cmpint(final_rss - warm_rss, <, 128 * 1024);

  g_free(block_id);
  f_note_free(note);
  gtk_window_destroy(GTK_WINDOW(window));
  spin(0.5);
  g_free(uri);
  g_free(page_path);
  g_free(dir);
  return 0;
#endif
}
