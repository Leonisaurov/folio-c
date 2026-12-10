#include "watcher.h"

#include <errno.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <glib-unix.h>
#include <glib/gstdio.h>

#define WATCH_MASK                                                        \
  (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_MOVED_FROM | IN_MOVED_TO | \
   IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF)

/* inotify when the environment allows it, a metadata poll otherwise (some
 * containers exhaust the per-user inotify instance limit). Both paths feed the
 * same debounced callback. */
struct FVaultWatcher {
  FVault *vault; /* borrowed */
  bool polling;
  int fd;
  guint io_source;
  guint poll_source;
  guint debounce_source;
  guint debounce_ms;
  FVaultWatchFunc callback;
  gpointer data;
  GHashTable *by_wd;   /* wd -> directory path (char*) */
  GHashTable *pending; /* relative path -> NULL */
  GHashTable *snapshot; /* relative path -> "mtime:size" (char*) */
};

static bool skip_name(const char *name) {
  return strcmp(name, ".folio") == 0 || strcmp(name, ".git") == 0;
}

static void add_watch_tree(FVaultWatcher *watcher, const char *path) {
  int wd = inotify_add_watch(watcher->fd, path, WATCH_MASK);
  if (wd >= 0 &&
      !g_hash_table_contains(watcher->by_wd, GINT_TO_POINTER(wd))) {
    g_hash_table_insert(watcher->by_wd, GINT_TO_POINTER(wd), g_strdup(path));
  }
  GDir *dir = g_dir_open(path, 0, NULL);
  if (dir == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    if (skip_name(name)) {
      continue;
    }
    char *child = g_build_filename(path, name, NULL);
    GStatBuf status;
    /* lstat: never follow a symlink out of the vault. */
    if (g_lstat(child, &status) == 0 && S_ISDIR(status.st_mode)) {
      add_watch_tree(watcher, child);
    }
    g_free(child);
  }
  g_dir_close(dir);
}

static gboolean flush_events(gpointer data);

static void queue_change(FVaultWatcher *watcher, const char *relative) {
  g_hash_table_add(watcher->pending, g_strdup(relative));
  if (watcher->debounce_source == 0) {
    watcher->debounce_source =
        g_timeout_add(watcher->debounce_ms, flush_events, watcher);
  }
}

/* Relative path -> "mtime:size" for every regular file outside the
 * bookkeeping dirs. */
static void snapshot_walk(FVaultWatcher *watcher, const char *path,
                          const char *relative, GHashTable *out) {
  GDir *dir = g_dir_open(path, 0, NULL);
  if (dir == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    if (skip_name(name)) {
      continue;
    }
    char *child = *relative == '\0' ? g_strdup(name)
                                   : g_build_filename(relative, name, NULL);
    char *full = g_build_filename(path, name, NULL);
    GStatBuf status;
    if (g_lstat(full, &status) == 0) {
      if (S_ISDIR(status.st_mode)) {
        snapshot_walk(watcher, full, child, out);
      } else if (S_ISREG(status.st_mode)) {
        char *signature = g_strdup_printf(
            "%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT,
            (gint64)status.st_mtime, (gint64)status.st_size);
        g_hash_table_insert(out, child, signature);
        child = NULL;
      }
    }
    g_free(child);
    g_free(full);
  }
  g_dir_close(dir);
}

static gboolean poll_tick(gpointer data) {
  FVaultWatcher *watcher = data;
  GHashTable *current =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  snapshot_walk(watcher, watcher->vault->root, "", current);
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init(&iter, current);
  while (g_hash_table_iter_next(&iter, &key, &value)) {
    const char *previous = g_hash_table_lookup(watcher->snapshot, key);
    if (previous == NULL || strcmp(previous, value) != 0) {
      queue_change(watcher, key);
    }
  }
  g_hash_table_iter_init(&iter, watcher->snapshot);
  while (g_hash_table_iter_next(&iter, &key, &value)) {
    if (!g_hash_table_contains(current, key)) {
      queue_change(watcher, key);
    }
  }
  g_hash_table_destroy(watcher->snapshot);
  watcher->snapshot = current;
  return G_SOURCE_CONTINUE;
}

static gboolean flush_events(gpointer data) {
  FVaultWatcher *watcher = data;
  watcher->debounce_source = 0;
  /* Swap the set so events arriving during the callbacks are not lost. */
  GHashTable *batch = watcher->pending;
  watcher->pending =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GList *keys = g_hash_table_get_keys(batch);
  keys = g_list_sort(keys, (GCompareFunc)g_strcmp0);
  for (GList *item = keys; item != NULL; item = item->next) {
    if (watcher->callback != NULL) {
      watcher->callback(watcher->data, item->data);
    }
  }
  g_list_free(keys);
  g_hash_table_destroy(batch);
  return G_SOURCE_REMOVE;
}

static void queue_event_path(FVaultWatcher *watcher, const char *full) {
  const char *root = watcher->vault->root;
  if (root == NULL || !g_str_has_prefix(full, root)) {
    return;
  }
  const char *relative = full + strlen(root);
  while (*relative == '/') {
    relative++;
  }
  if (*relative == '\0' || g_str_has_prefix(relative, ".folio") ||
      g_str_has_prefix(relative, ".git")) {
    return;
  }
  queue_change(watcher, relative);
}

static gboolean on_inotify(gint fd, GIOCondition condition, gpointer data) {
  (void)condition;
  FVaultWatcher *watcher = data;
  char buffer[8192];
  for (;;) {
    ssize_t got = read(fd, buffer, sizeof buffer);
    if (got <= 0) {
      return got < 0 && (errno == EAGAIN || errno == EINTR) ? G_SOURCE_CONTINUE
                                                          : G_SOURCE_REMOVE;
    }
    for (char *cursor = buffer; cursor < buffer + got;) {
      struct inotify_event *event = (struct inotify_event *)cursor;
      cursor += sizeof *event + event->len;
      if ((event->mask & IN_IGNORED) != 0) {
        g_hash_table_remove(watcher->by_wd, GINT_TO_POINTER(event->wd));
        continue;
      }
      const char *base =
          g_hash_table_lookup(watcher->by_wd, GINT_TO_POINTER(event->wd));
      if (base == NULL) {
        continue;
      }
      char *full = event->len > 0 && event->name[0] != '\0'
                       ? g_build_filename(base, event->name, NULL)
                       : g_strdup(base);
      if ((event->mask & IN_ISDIR) != 0 &&
          (event->mask & (IN_CREATE | IN_MOVED_TO)) != 0) {
        add_watch_tree(watcher, full);
      }
      if ((event->mask & WATCH_MASK) != 0) {
        queue_event_path(watcher, full);
      }
      g_free(full);
    }
  }
}

FVaultWatcher *f_vault_watcher_new(FVault *vault, guint debounce_ms,
                                  FVaultWatchFunc callback, gpointer data,
                                  GError **error) {
  FVaultWatcher *watcher = g_new0(FVaultWatcher, 1);
  watcher->vault = vault;
  watcher->debounce_ms = MAX(debounce_ms, 10);
  watcher->callback = callback;
  watcher->data = data;
  watcher->pending =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  watcher->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (watcher->fd >= 0) {
    watcher->by_wd =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    add_watch_tree(watcher, vault->root);
    watcher->io_source =
        g_unix_fd_add(watcher->fd, G_IO_IN, on_inotify, watcher);
  } else {
    /* No inotify instance available: poll metadata instead. */
    watcher->polling = true;
    watcher->snapshot =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    snapshot_walk(watcher, vault->root, "", watcher->snapshot);
    watcher->poll_source =
        g_timeout_add(MAX(watcher->debounce_ms, 500), poll_tick, watcher);
    (void)error;
  }
  return watcher;
}

void f_vault_watcher_free(FVaultWatcher *watcher) {
  if (watcher == NULL) {
    return;
  }
  if (watcher->io_source != 0) {
    g_source_remove(watcher->io_source);
  }
  if (watcher->poll_source != 0) {
    g_source_remove(watcher->poll_source);
  }
  if (watcher->debounce_source != 0) {
    g_source_remove(watcher->debounce_source);
  }
  if (watcher->fd >= 0) {
    close(watcher->fd);
  }
  if (watcher->by_wd != NULL) {
    g_hash_table_destroy(watcher->by_wd);
  }
  if (watcher->snapshot != NULL) {
    g_hash_table_destroy(watcher->snapshot);
  }
  g_hash_table_destroy(watcher->pending);
  g_free(watcher);
}
