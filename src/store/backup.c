#include "backup.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <json-c/json.h>

#include <glib/gstdio.h>

#include "atomic.h"
#include "core/blake3.h"
#include "core/time.h"

static char *backups_dir(FVault *vault) {
  char *folio = f_vault_folio_dir(vault);
  char *dir = g_build_filename(folio, "backups", NULL);
  g_free(folio);
  return dir;
}

/* Relative paths of regular files, skipping the bookkeeping dirs and any
 * symlink (never followed). */
static void collect_files(const char *root, const char *relative,
                          GPtrArray *out) {
  char *dir_path = *relative == '\0' ? g_strdup(root)
                                     : g_build_filename(root, relative, NULL);
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  g_free(dir_path);
  if (dir == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char *child = *relative == '\0'
                      ? g_strdup(name)
                      : g_build_filename(relative, name, NULL);
    if (strcmp(child, ".folio") == 0 || strcmp(child, ".git") == 0) {
      g_free(child);
      continue;
    }
    char *full = g_build_filename(root, child, NULL);
    GStatBuf status;
    if (g_lstat(full, &status) == 0) {
      if (S_ISDIR(status.st_mode)) {
        collect_files(root, child, out);
        g_free(child);
      } else if (S_ISREG(status.st_mode)) {
        g_ptr_array_add(out, child); /* takes ownership */
      } else {
        g_free(child);
      }
    } else {
      g_free(child);
    }
    g_free(full);
  }
  g_dir_close(dir);
}

/* A manifest path must stay inside the backup: no absolute paths, no "..". */
static bool safe_relative(const char *path) {
  if (path == NULL || *path == '\0' || g_path_is_absolute(path)) {
    return false;
  }
  char **parts = g_strsplit(path, "/", -1);
  bool ok = true;
  for (char **part = parts; *part != NULL; part++) {
    if (strcmp(*part, "..") == 0) {
      ok = false;
      break;
    }
  }
  g_strfreev(parts);
  return ok;
}

static char *manifest_path(const char *backup_dir) {
  return g_build_filename(backup_dir, "manifest.json", NULL);
}

static json_object *read_manifest(const char *backup_dir, GError **error) {
  char *path = manifest_path(backup_dir);
  gsize length = 0;
  char *text = f_read_file(path, &length, error);
  g_free(path);
  if (text == NULL) {
    return NULL;
  }
  json_object *manifest = json_tokener_parse(text);
  g_free(text);
  if (manifest == NULL || !json_object_is_type(manifest, json_type_object)) {
    if (manifest != NULL) {
      json_object_put(manifest);
    }
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "manifiesto de backup inválido");
    return NULL;
  }
  return manifest;
}

void f_backup_entry_free(FBackupEntry *entry) {
  if (entry == NULL) {
    return;
  }
  g_free(entry->dir);
  g_free(entry->created_at);
  g_free(entry->vault_id);
  g_free(entry);
}

static FBackupEntry *entry_from_dir(const char *dir) {
  char *manifest_file = manifest_path(dir);
  gsize length = 0;
  char *text = f_read_file(manifest_file, &length, NULL);
  g_free(manifest_file);
  if (text == NULL) {
    return NULL;
  }
  json_object *manifest = json_tokener_parse(text);
  g_free(text);
  if (manifest == NULL || !json_object_is_type(manifest, json_type_object)) {
    if (manifest != NULL) {
      json_object_put(manifest);
    }
    return NULL;
  }
  FBackupEntry *entry = g_new0(FBackupEntry, 1);
  entry->dir = g_strdup(dir);
  json_object *value = NULL;
  if (json_object_object_get_ex(manifest, "created_at", &value)) {
    entry->created_at = g_strdup(json_object_get_string(value));
  }
  if (json_object_object_get_ex(manifest, "vault_id", &value)) {
    entry->vault_id = g_strdup(json_object_get_string(value));
  }
  if (json_object_object_get_ex(manifest, "files", &value) &&
      json_object_is_type(value, json_type_object)) {
    entry->file_count = (guint)json_object_object_length(value);
  }
  json_object_put(manifest);
  if (entry->created_at == NULL) {
    f_backup_entry_free(entry);
    return NULL;
  }
  return entry;
}

static gint compare_entries(gconstpointer a, gconstpointer b) {
  const FBackupEntry *left = *(FBackupEntry *const *)a;
  const FBackupEntry *right = *(FBackupEntry *const *)b;
  return g_strcmp0(left->created_at, right->created_at);
}

GPtrArray *f_backup_list(FVault *vault, GError **error) {
  GPtrArray *entries =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_backup_entry_free);
  char *dir_path = backups_dir(vault);
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char *child = g_build_filename(dir_path, name, NULL);
      GStatBuf status;
      /* Only real directories: a symlink here must never be followed. */
      if (g_lstat(child, &status) == 0 && S_ISDIR(status.st_mode)) {
        FBackupEntry *entry = entry_from_dir(child);
        if (entry != NULL) {
          g_ptr_array_add(entries, entry);
        }
      }
      g_free(child);
    }
    g_dir_close(dir);
  }
  g_free(dir_path);
  (void)error;
  g_ptr_array_sort(entries, compare_entries);
  return entries;
}

char *f_backup_latest(FVault *vault, GError **error) {
  GPtrArray *entries = f_backup_list(vault, error);
  char *latest = NULL;
  if (entries->len > 0) {
    FBackupEntry *entry = g_ptr_array_index(entries, entries->len - 1);
    latest = g_strdup(entry->dir);
  }
  g_ptr_array_unref(entries);
  return latest;
}

char *f_backup_create(FVault *vault, guint keep, GError **error) {
  char *dir_path = backups_dir(vault);
  if (!f_ensure_dir(dir_path, error)) {
    g_free(dir_path);
    return NULL;
  }
  char *stamp = f_time_now_rfc3339();
  for (char *c = stamp; *c != '\0'; c++) {
    if (!g_ascii_isalnum(*c)) {
      *c = '-';
    }
  }
  char *target = g_build_filename(dir_path, stamp, NULL);
  for (int suffix = 2; f_path_exists(target); suffix++) {
    g_free(target);
    target = g_strdup_printf("%s/%s-%d", dir_path, stamp, suffix);
  }
  g_free(stamp);
  g_free(dir_path);
  if (!f_ensure_dir(target, error)) {
    g_free(target);
    return NULL;
  }
  GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
  collect_files(vault->root, "", files);
  json_object *file_map = json_object_new_object();
  bool ok = true;
  for (guint i = 0; ok && i < files->len; i++) {
    const char *relative = g_ptr_array_index(files, i);
    char *from = g_build_filename(vault->root, relative, NULL);
    char *to = g_build_filename(target, relative, NULL);
    char *parent = g_path_get_dirname(to);
    ok = f_ensure_dir(parent, error) && f_link_or_copy(from, to, error);
    g_free(parent);
    if (ok) {
      gsize length = 0;
      char *data = f_read_file(to, &length, error);
      if (data == NULL) {
        ok = false;
      } else {
        char *hash = f_blake3_hex(data, length);
        json_object_object_add(file_map, relative,
                               json_object_new_string(hash));
        g_free(hash);
        g_free(data);
      }
    }
    g_free(from);
    g_free(to);
  }
  g_ptr_array_unref(files);
  if (ok) {
    json_object *manifest = json_object_new_object();
    json_object_object_add(manifest, "schema", json_object_new_int(1));
    char *created = f_time_now_rfc3339();
    json_object_object_add(manifest, "created_at",
                           json_object_new_string(created));
    g_free(created);
    json_object_object_add(manifest, "vault_id",
                           json_object_new_string(vault->id == NULL ? ""
                                                                   : vault->id));
    json_object_object_add(manifest, "files", file_map);
    char *text =
        g_strdup(json_object_to_json_string_ext(manifest,
                                               JSON_C_TO_STRING_PRETTY));
    char *path = manifest_path(target);
    ok = f_atomic_write_string(path, text, error);
    g_free(path);
    g_free(text);
    json_object_put(manifest);
  } else {
    json_object_put(file_map);
  }
  if (!ok) {
    f_remove_tree(target, NULL);
    g_free(target);
    return NULL;
  }
  if (keep > 0) {
    f_backup_prune(vault, keep, NULL);
  }
  return target;
}

bool f_backup_verify(FVault *vault, const char *backup_dir, GError **error) {
  (void)vault;
  json_object *manifest = read_manifest(backup_dir, error);
  if (manifest == NULL) {
    return false;
  }
  json_object *files = NULL;
  if (!json_object_object_get_ex(manifest, "files", &files) ||
      !json_object_is_type(files, json_type_object)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "el manifiesto no lista archivos");
    json_object_put(manifest);
    return false;
  }
  bool ok = true;
  json_object_object_foreach(files, relative, value) {
    if (!safe_relative(relative)) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "ruta insegura en el backup: %s", relative);
      ok = false;
      break;
    }
    char *path = g_build_filename(backup_dir, relative, NULL);
    gsize length = 0;
    char *data = f_read_file(path, &length, NULL);
    g_free(path);
    if (data == NULL) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                  "falta en el backup: %s", relative);
      ok = false;
      break;
    }
    char *hash = f_blake3_hex(data, length);
    g_free(data);
    if (g_strcmp0(hash, json_object_get_string(value)) != 0) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "hash distinto en el backup: %s", relative);
      ok = false;
    }
    g_free(hash);
    if (!ok) {
      break;
    }
  }
  json_object_put(manifest);
  return ok;
}

guint f_backup_restore(FVault *vault, const char *backup_dir,
                       const char *target, GError **error) {
  if (f_path_exists(target)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_EXIST,
                "el destino ya existe: %s", target);
    return 0;
  }
  if (!f_backup_verify(vault, backup_dir, error)) {
    return 0;
  }
  GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
  collect_files(backup_dir, "", files);
  guint restored = 0;
  bool ok = true;
  for (guint i = 0; ok && i < files->len; i++) {
    const char *relative = g_ptr_array_index(files, i);
    if (strcmp(relative, "manifest.json") == 0) {
      continue;
    }
    char *from = g_build_filename(backup_dir, relative, NULL);
    char *to = g_build_filename(target, relative, NULL);
    char *parent = g_path_get_dirname(to);
    ok = f_ensure_dir(parent, error) && f_copy_atomic(from, to, error);
    g_free(parent);
    g_free(from);
    g_free(to);
    if (ok) {
      restored++;
    }
  }
  g_ptr_array_unref(files);
  if (!ok) {
    f_remove_tree(target, NULL);
    return 0;
  }
  return restored;
}

guint f_backup_prune(FVault *vault, guint keep, GError **error) {
  GPtrArray *entries = f_backup_list(vault, error);
  guint removed = 0;
  if (entries->len > keep) {
    for (guint i = 0; i < entries->len - keep; i++) {
      FBackupEntry *entry = g_ptr_array_index(entries, i);
      GStatBuf status;
      /* Never follow a symlink out of the backups directory. */
      if (g_lstat(entry->dir, &status) != 0 || !S_ISDIR(status.st_mode)) {
        continue;
      }
      if (!f_remove_tree(entry->dir, error)) {
        break;
      }
      removed++;
    }
  }
  g_ptr_array_unref(entries);
  return removed;
}
