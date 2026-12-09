#include "assets.h"

#include <errno.h>
#include <string.h>

#include "atomic.h"
#include "core/blake3.h"

char *f_assets_dir_for(FVault *vault, const char *hash) {
  if (vault == NULL || hash == NULL || strlen(hash) < 4) {
    return NULL;
  }
  char *assets = f_vault_assets_dir(vault);
  char *prefix = g_strndup(hash, 2);
  char *next = g_strndup(hash + 2, 2);
  char *dir = g_build_filename(assets, prefix, next, NULL);
  g_free(prefix);
  g_free(next);
  g_free(assets);
  return dir;
}

char *f_assets_path(FVault *vault, const char *hash) {
  if (hash == NULL || strlen(hash) < 4) {
    return NULL;
  }
  char *dir_path = f_assets_dir_for(vault, hash);
  if (dir_path == NULL) {
    return NULL;
  }
  char *found = NULL;
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      if (g_str_has_prefix(name, hash) && name[strlen(hash)] == '.') {
        found = g_build_filename(dir_path, name, NULL);
        break;
      }
    }
    g_dir_close(dir);
  }
  g_free(dir_path);
  return found;
}

bool f_assets_import(FVault *vault, const char *source_path, char **hash_out,
                     GError **error) {
  if (vault == NULL || source_path == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "asset inválido");
    return false;
  }
  gsize length = 0;
  char *bytes = f_read_file(source_path, &length, error);
  if (bytes == NULL) {
    return false;
  }
  char *hash = f_blake3_hex(bytes, length);

  char *extension = NULL;
  const char *dot = strrchr(source_path, '.');
  if (dot != NULL && dot != source_path && dot[1] != '\0') {
    extension = g_ascii_strdown(dot + 1, -1);
    for (char *p = extension; *p != '\0'; p++) {
      if (!g_ascii_isalnum(*p)) {
        *p = '_';
      }
    }
  }

  char *dir_path = f_assets_dir_for(vault, hash);
  char *target = extension == NULL
                     ? g_strdup_printf("%s/%s", dir_path, hash)
                     : g_strdup_printf("%s/%s.%s", dir_path, hash, extension);
  g_free(extension);
  bool ok = true;
  if (!g_file_test(target, G_FILE_TEST_EXISTS)) {
    ok = f_vault_write_bytes(vault, target, bytes, length, error);
  }
  g_free(bytes);
  if (ok && hash_out != NULL) {
    *hash_out = hash;
    hash = NULL;
  }
  g_free(hash);
  g_free(target);
  g_free(dir_path);
  return ok;
}

char *f_assets_display_path(FVault *vault, const char *hash, GError **error) {
  char *path = f_assets_path(vault, hash);
  if (path == NULL || !f_vault_is_encrypted(vault)) {
    return path;
  }
  if (!f_vault_is_unlocked(vault)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "bóveda bloqueada");
    g_free(path);
    return NULL;
  }
  char *cache = g_build_filename(f_vault_root(vault), ".folio", "cache",
                                 "plain", NULL);
  if (!f_ensure_dir(cache, error)) {
    g_free(cache);
    g_free(path);
    return NULL;
  }
  char *name = g_path_get_basename(path);
  char *target = g_build_filename(cache, name, NULL);
  if (!g_file_test(target, G_FILE_TEST_EXISTS)) {
    gsize length = 0;
    char *bytes = f_vault_read_bytes(vault, path, &length, error);
    if (bytes == NULL) {
      g_free(name);
      g_free(cache);
      g_free(target);
      g_free(path);
      return NULL;
    }
    f_atomic_write(target, bytes, length, error);
    g_free(bytes);
  }
  g_free(name);
  g_free(cache);
  g_free(path);
  return target;
}
