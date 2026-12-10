#include "vault.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "atomic.h"
#include "core/id.h"
#include "core/str.h"
#include "core/time.h"

static void vault_free_impl(FVault *vault) {
  if (vault == NULL) {
    return;
  }
  g_free(vault->root);
  g_free(vault->config_path);
  g_free(vault->id);
  g_free(vault->name);
  g_free(vault->created_at);
  f_toml_free(vault->meta);
  g_free(vault);
}

static bool ensure_layout(const char *root, GError **error) {
  const char *dirs[] = {"books",      "assets",        ".folio",
                        ".folio/trash", ".folio/backups", ".folio/versions",
                        ".folio/quarantine", ".folio/cache", ".folio/plugins-data",
                        ".folio/journal", NULL};
  for (int i = 0; dirs[i] != NULL; i++) {
    char *path = g_build_filename(root, dirs[i], NULL);
    bool ok = f_ensure_dir(path, error);
    g_free(path);
    if (!ok) {
      return false;
    }
  }
  return true;
}

FVault *f_vault_init(const char *root, const char *name, GError **error) {
  char *absolute = g_canonicalize_filename(root, NULL);
  if (!f_ensure_dir(absolute, error)) {
    g_free(absolute);
    return NULL;
  }
  if (!ensure_layout(absolute, error)) {
    g_free(absolute);
    return NULL;
  }
  char *config = g_build_filename(absolute, "vault.toml", NULL);
  if (f_path_exists(config)) {
    g_free(config);
    FVault *existing = f_vault_open(absolute, error);
    g_free(absolute);
    return existing;
  }
  FToml *meta = f_toml_new();
  f_toml_set_int(meta, "schema", (int64_t)F_VAULT_SCHEMA);
  char *id = f_id_new();
  f_toml_set_string(meta, "id", id);
  g_free(id);
  f_toml_set_string(meta, "name", name == NULL ? "Notas" : name);
  char *created = f_time_now_rfc3339();
  f_toml_set_string(meta, "created_at", created);
  g_free(created);
  f_toml_set_string(meta, "storage.format", "json");
  f_toml_set_string(meta, "storage.fsync", "always");
  f_toml_set_string(meta, "storage.assets", "copy");
  f_toml_set_int(meta, "storage.max_asset_mb", 2048);
  f_toml_set_string(meta, "encryption.mode", "none");
  f_toml_set_bool(meta, "daily.enabled", true);
  char *text = f_toml_to_string(meta);
  bool ok = f_atomic_write_string(config, text, error);
  g_free(text);
  f_toml_free(meta);
  if (!ok) {
    g_free(config);
    g_free(absolute);
    return NULL;
  }
  FVault *vault = f_vault_open(absolute, error);
  g_free(config);
  g_free(absolute);
  return vault;
}

FVault *f_vault_open(const char *root, GError **error) {
  char *absolute = g_canonicalize_filename(root, NULL);
  char *config = g_build_filename(absolute, "vault.toml", NULL);
  if (!g_file_test(config, G_FILE_TEST_EXISTS)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                "no es una bóveda Folio (falta vault.toml): %s", absolute);
    g_free(config);
    g_free(absolute);
    return NULL;
  }
  FToml *meta = f_toml_parse_file(config, error);
  if (meta == NULL) {
    g_free(config);
    g_free(absolute);
    return NULL;
  }
  FVault *vault = g_new0(FVault, 1);
  vault->root = absolute;
  vault->config_path = config;
  vault->meta = meta;
  vault->id = g_strdup(f_toml_get_string(meta, "id", ""));
  vault->name = g_strdup(f_toml_get_string(meta, "name", "Notas"));
  vault->created_at = g_strdup(f_toml_get_string(meta, "created_at", ""));
  vault->lock_fd = -1;
  vault->encrypted =
      strcmp(f_toml_get_string(meta, "encryption.mode", "none"), "password") == 0;
  return vault;
}

bool f_vault_save(FVault *vault, GError **error) {
  if (vault == NULL || vault->meta == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda inválida");
    return false;
  }
  char *text = f_toml_to_string(vault->meta);
  bool ok = f_atomic_write_string(vault->config_path, text, error);
  g_free(text);
  return ok;
}

void f_vault_free(FVault *vault) {
  if (vault == NULL) {
    return;
  }
  f_vault_unlock(vault);
  f_vault_lock_cipher(vault);
  vault_free_impl(vault);
}

FCipher *f_vault_cipher(FVault *vault) {
  return vault == NULL ? NULL : vault->cipher;
}

bool f_vault_is_encrypted(const FVault *vault) {
  return vault != NULL && vault->encrypted;
}

bool f_vault_is_unlocked(const FVault *vault) {
  return vault != NULL && (!vault->encrypted || vault->cipher != NULL);
}

bool f_vault_unlock_cipher(FVault *vault, const char *password, GError **error) {
  if (vault == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda nula");
    return false;
  }
  if (!vault->encrypted || vault->cipher != NULL) {
    return true;
  }
  vault->cipher = f_cipher_unlock(vault->root, password, error);
  return vault->cipher != NULL;
}

bool f_vault_unlock_cipher_recovery(FVault *vault, const char *phrase,
                                   GError **error) {
  if (vault == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda nula");
    return false;
  }
  if (!vault->encrypted || vault->cipher != NULL) {
    return true;
  }
  vault->cipher = f_cipher_from_recovery(vault->root, phrase, error);
  return vault->cipher != NULL;
}

void f_vault_lock_cipher(FVault *vault) {
  if (vault == NULL) {
    return;
  }
  if (vault->cipher != NULL) {
    f_cipher_free(vault->cipher);
    vault->cipher = NULL;
  }
  /* Never leave decrypted copies behind. */
  char *plain = g_build_filename(vault->root, ".folio", "cache", "plain", NULL);
  if (g_file_test(plain, G_FILE_TEST_IS_DIR)) {
    GError *local = NULL;
    f_remove_tree(plain, &local);
    g_clear_error(&local);
  }
  g_free(plain);
}

char *f_vault_read_bytes(FVault *vault, const char *path, gsize *length,
                         GError **error) {
  gsize file_length = 0;
  char *bytes = f_read_file(path, &file_length, error);
  if (bytes == NULL) {
    return NULL;
  }
  if (vault == NULL || !vault->encrypted) {
    if (length != NULL) {
      *length = file_length;
    }
    return bytes;
  }
  if (vault->cipher == NULL) {
    g_free(bytes);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "bóveda bloqueada");
    return NULL;
  }
  GBytes *plain =
      f_cipher_decrypt(vault->cipher, bytes, file_length, error);
  g_free(bytes);
  if (plain == NULL) {
    return NULL;
  }
  gsize plain_length = 0;
  const void *data = g_bytes_get_data(plain, &plain_length);
  char *out = g_malloc(plain_length + 1);
  memcpy(out, data, plain_length);
  out[plain_length] = '\0';
  if (length != NULL) {
    *length = plain_length;
  }
  g_bytes_unref(plain);
  return out;
}

bool f_vault_write_bytes(FVault *vault, const char *path, const void *data,
                         gsize length, GError **error) {
  if (vault == NULL || !vault->encrypted) {
    return f_atomic_write(path, data, length, error);
  }
  if (vault->cipher == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "bóveda bloqueada");
    return false;
  }
  GBytes *encrypted = f_cipher_encrypt(vault->cipher, data, length, error);
  if (encrypted == NULL) {
    return false;
  }
  gsize encrypted_length = 0;
  const void *encrypted_data = g_bytes_get_data(encrypted, &encrypted_length);
  bool ok = f_atomic_write(path, encrypted_data, encrypted_length, error);
  g_bytes_unref(encrypted);
  return ok;
}

bool f_vault_write_string(FVault *vault, const char *path, const char *text,
                          GError **error) {
  return f_vault_write_bytes(vault, path, text, strlen(text), error);
}

static void collect_files(const char *dir_path, GPtrArray *out) {
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  if (dir == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    if (name[0] == '.') {
      continue;
    }
    char *path = g_build_filename(dir_path, name, NULL);
    if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
      collect_files(path, out);
      g_free(path);
    } else if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
      g_ptr_array_add(out, path);
    } else {
      g_free(path);
    }
  }
  g_dir_close(dir);
}

static GPtrArray *content_files(FVault *vault) {
  GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
  char *books = f_vault_books_dir(vault);
  collect_files(books, files);
  g_free(books);
  char *assets = f_vault_assets_dir(vault);
  collect_files(assets, files);
  g_free(assets);
  return files;
}

static bool convert_files(GPtrArray *files, bool encrypt, FCipher *cipher,
                          GError **error) {
  for (guint i = 0; i < files->len; i++) {
    const char *path = g_ptr_array_index(files, i);
    gsize length = 0;
    char *bytes = f_read_file(path, &length, error);
    if (bytes == NULL) {
      return false;
    }
    bool is_encrypted = f_cipher_is_encrypted_bytes(bytes, length);
    if (encrypt == is_encrypted) {
      g_free(bytes);
      continue;
    }
    GBytes *converted = encrypt
                            ? f_cipher_encrypt(cipher, bytes, length, error)
                            : f_cipher_decrypt(cipher, bytes, length, error);
    g_free(bytes);
    if (converted == NULL) {
      return false;
    }
    gsize out_length = 0;
    const void *out = g_bytes_get_data(converted, &out_length);
    bool ok = f_atomic_write(path, out, out_length, error);
    g_bytes_unref(converted);
    if (!ok) {
      return false;
    }
  }
  return true;
}

bool f_vault_encrypt_in_place_with_recovery(FVault *vault, const char *password,
                                           char **out_recovery,
                                           GError **error) {
  if (vault->encrypted) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la bóveda ya está cifrada");
    return false;
  }
  char *recovery = f_cipher_create_keyring(vault->root, password, error);
  if (recovery == NULL) {
    return false;
  }
  if (out_recovery != NULL) {
    *out_recovery = recovery;
  } else {
    g_free(recovery);
  }
  FCipher *cipher = f_cipher_unlock(vault->root, password, error);
  if (cipher == NULL) {
    return false;
  }
  GPtrArray *files = content_files(vault);
  bool ok = convert_files(files, true, cipher, error);
  g_ptr_array_unref(files);
  if (!ok) {
    f_cipher_free(cipher);
    return false;
  }
  vault->encrypted = true;
  vault->cipher = cipher;
  f_toml_set_string(vault->meta, "encryption.mode", "password");
  return f_vault_save(vault, error);
}

bool f_vault_encrypt_in_place(FVault *vault, const char *password,
                             GError **error) {
  return f_vault_encrypt_in_place_with_recovery(vault, password, NULL, error);
}

bool f_vault_decrypt_in_place(FVault *vault, const char *password,
                             GError **error) {
  if (!vault->encrypted) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la bóveda no está cifrada");
    return false;
  }
  if (!f_vault_unlock_cipher(vault, password, error)) {
    return false;
  }
  FCipher *cipher = vault->cipher;
  GPtrArray *files = content_files(vault);
  bool ok = convert_files(files, false, cipher, error);
  g_ptr_array_unref(files);
  if (!ok) {
    return false;
  }
  vault->encrypted = false;
  vault->cipher = NULL;
  f_cipher_free(cipher);
  f_toml_set_string(vault->meta, "encryption.mode", "none");
  return f_vault_save(vault, error);
}

const char *f_vault_root(const FVault *vault) {
  return vault == NULL ? NULL : vault->root;
}

const char *f_vault_name(const FVault *vault) {
  return vault == NULL ? "" : vault->name;
}

char *f_vault_books_dir(const FVault *vault) {
  return g_build_filename(vault->root, "books", NULL);
}

char *f_vault_assets_dir(const FVault *vault) {
  return g_build_filename(vault->root, "assets", NULL);
}

char *f_vault_folio_dir(const FVault *vault) {
  return g_build_filename(vault->root, ".folio", NULL);
}

bool f_vault_lock(FVault *vault, GError **error) {
  if (vault == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda nula");
    return false;
  }
  if (vault->lock_fd >= 0) {
    return true;
  }
  char *folio = f_vault_folio_dir(vault);
  char *lock_path = g_build_filename(folio, "lock", NULL);
  int fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "no se pudo abrir el bloqueo %s: %s", lock_path,
                g_strerror(errno));
    g_free(lock_path);
    g_free(folio);
    return false;
  }
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_AGAIN,
                "la bóveda está abierta por otro proceso Folio");
    close(fd);
    g_free(lock_path);
    g_free(folio);
    return false;
  }
  char pid[32];
  int n = snprintf(pid, sizeof pid, "%ld\n", (long)getpid());
  if (ftruncate(fd, 0) == 0 && n > 0) {
    ssize_t ignored = write(fd, pid, (size_t)n);
    (void)ignored;
  }
  vault->lock_fd = fd;
  g_free(lock_path);
  g_free(folio);
  return true;
}

void f_vault_unlock(FVault *vault) {
  if (vault != NULL && vault->lock_fd >= 0) {
    flock(vault->lock_fd, LOCK_UN);
    close(vault->lock_fd);
    vault->lock_fd = -1;
  }
}

/* ----------------------------------------------------------------- books */

char *f_book_folder_name(const char *base, const char *id) {
  GString *safe = g_string_new(NULL);
  const char *p = base == NULL ? "" : base;
  while (*p != '\0') {
    gunichar ch = g_utf8_get_char(p);
    if (ch < 128 && (g_ascii_isalnum((char)ch) || ch == '-' || ch == '_')) {
      g_string_append_c(safe, (char)ch);
    } else {
      g_string_append_c(safe, '-');
    }
    p = g_utf8_next_char(p);
  }
  char *trimmed = g_strstrip(g_strdup(safe->str));
  g_string_free(safe, TRUE);
  char *start = trimmed;
  while (*start == '-') {
    start++;
  }
  char *end = start + strlen(start);
  while (end > start && end[-1] == '-') {
    end--;
  }
  *end = '\0';
  const char *stem = *start == '\0' ? "libro" : start;
  char *slug = f_id_short(id);
  char *folder = g_strdup_printf("%s_%s", stem, slug);
  g_free(slug);
  g_free(trimmed);
  return folder;
}

static FBook *book_new_meta(const char *title, const char *kind,
                           const char *daily_date, const char *daily_timezone) {
  FBook *book = g_new0(FBook, 1);
  book->id = f_id_new();
  book->title = f_strdup(title);
  book->kind = f_strdup(kind == NULL ? "manual" : kind);
  book->daily_date = daily_date == NULL ? NULL : g_strdup(daily_date);
  book->daily_timezone =
      daily_timezone == NULL ? NULL : g_strdup(daily_timezone);
  book->created_at = f_time_now_rfc3339();
  book->updated_at = g_strdup(book->created_at);
  book->icon = g_strdup(strcmp(book->kind, "daily") == 0 ? "calendar" : "book");
  book->color = g_strdup("");
  book->sort = g_strdup("manual");
  book->template = g_strdup("");
  book->meta = f_toml_new();
  return book;
}

FBook *f_book_open(FVault *vault, const char *dir, const char *folder,
                   GError **error) {
  char *config = g_build_filename(dir, "book.toml", NULL);
  gsize length = 0;
  char *bytes = f_vault_read_bytes(vault, config, &length, error);
  g_free(config);
  if (bytes == NULL) {
    return NULL;
  }
  FToml *meta = f_toml_parse(bytes, error);
  g_free(bytes);
  if (meta == NULL) {
    return NULL;
  }
  FBook *book = g_new0(FBook, 1);
  book->dir = g_strdup(dir);
  book->folder = g_strdup(folder == NULL ? "" : folder);
  book->meta = meta;
  book->id = g_strdup(f_toml_get_string(meta, "id", ""));
  book->title = g_strdup(f_toml_get_string(meta, "title", "Libro"));
  book->kind = g_strdup(f_toml_get_string(meta, "kind", "manual"));
  book->daily_date = g_strdup(f_toml_get_string(meta, "daily_date", NULL));
  book->daily_timezone =
      g_strdup(f_toml_get_string(meta, "daily_timezone", NULL));
  book->created_at = g_strdup(f_toml_get_string(meta, "created_at", ""));
  book->updated_at = g_strdup(f_toml_get_string(meta, "updated_at", ""));
  book->icon = g_strdup(f_toml_get_string(meta, "icon", ""));
  book->color = g_strdup(f_toml_get_string(meta, "color", ""));
  book->pinned = f_toml_get_bool(meta, "pinned", false);
  book->archived = f_toml_get_bool(meta, "archived", false);
  book->sort = g_strdup(f_toml_get_string(meta, "sort", "manual"));
  book->template = g_strdup(f_toml_get_string(meta, "template", ""));
  return book;
}

bool f_book_save(FVault *vault, FBook *book, GError **error) {
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "libro nulo");
    return false;
  }
  if (book->meta == NULL) {
    book->meta = f_toml_new();
  }
  g_free(book->updated_at);
  book->updated_at = f_time_now_rfc3339();
  f_toml_set_int(book->meta, "schema", (int64_t)F_BOOK_SCHEMA);
  f_toml_set_string(book->meta, "id", book->id);
  f_toml_set_string(book->meta, "title", book->title);
  f_toml_set_string(book->meta, "kind", book->kind);
  if (book->daily_date != NULL) {
    f_toml_set_string(book->meta, "daily_date", book->daily_date);
  }
  if (book->daily_timezone != NULL) {
    f_toml_set_string(book->meta, "daily_timezone", book->daily_timezone);
  }
  f_toml_set_string(book->meta, "created_at", book->created_at);
  f_toml_set_string(book->meta, "updated_at", book->updated_at);
  f_toml_set_string(book->meta, "icon", book->icon);
  f_toml_set_string(book->meta, "color", book->color);
  f_toml_set_bool(book->meta, "pinned", book->pinned);
  f_toml_set_bool(book->meta, "archived", book->archived);
  f_toml_set_string(book->meta, "sort", book->sort);
  f_toml_set_string(book->meta, "template", book->template);
  char *text = f_toml_to_string(book->meta);
  char *config = g_build_filename(book->dir, "book.toml", NULL);
  bool ok = f_vault_write_string(vault, config, text, error);
  g_free(config);
  g_free(text);
  return ok;
}

void f_book_free(FBook *book) {
  if (book == NULL) {
    return;
  }
  g_free(book->id);
  g_free(book->title);
  g_free(book->kind);
  g_free(book->daily_date);
  g_free(book->daily_timezone);
  g_free(book->created_at);
  g_free(book->updated_at);
  g_free(book->icon);
  g_free(book->color);
  g_free(book->sort);
  g_free(book->template);
  g_free(book->folder);
  g_free(book->dir);
  f_toml_free(book->meta);
  g_free(book);
}

char *f_book_notes_dir(const FBook *book) {
  return g_build_filename(book->dir, "notes", NULL);
}

GPtrArray *f_vault_list_books(FVault *vault, GError **error) {
  GPtrArray *books = g_ptr_array_new_with_free_func((GDestroyNotify)f_book_free);
  char *books_dir = f_vault_books_dir(vault);
  GDir *dir = g_dir_open(books_dir, 0, error);
  if (dir == NULL) {
    g_free(books_dir);
    return books;
  }
  const char *folder = NULL;
  while ((folder = g_dir_read_name(dir)) != NULL) {
    if (folder[0] == '.') {
      continue;
    }
    char *book_dir = g_build_filename(books_dir, folder, NULL);
    char *config = g_build_filename(book_dir, "book.toml", NULL);
    if (g_file_test(config, G_FILE_TEST_EXISTS)) {
      GError *local = NULL;
      FBook *book = f_book_open(vault, book_dir, folder, &local);
      if (book != NULL) {
        g_ptr_array_add(books, book);
      } else {
        g_clear_error(&local);
      }
    }
    g_free(config);
    g_free(book_dir);
  }
  g_dir_close(dir);
  g_free(books_dir);
  return books;
}

FBook *f_vault_find_book(FVault *vault, const char *book_id, GError **error) {
  GPtrArray *books = f_vault_list_books(vault, error);
  FBook *found = NULL;
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    if (strcmp(book->id, book_id) == 0) {
      found = book;
      g_ptr_array_steal_index(books, i);
      break;
    }
  }
  g_ptr_array_unref(books);
  return found;
}

FBook *f_vault_find_daily_book(FVault *vault, const char *daily_date,
                              GError **error) {
  GPtrArray *books = f_vault_list_books(vault, error);
  FBook *found = NULL;
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    if (book->kind != NULL && strcmp(book->kind, "daily") == 0 &&
        book->daily_date != NULL &&
        strcmp(book->daily_date, daily_date) == 0) {
      found = book;
      g_ptr_array_steal_index(books, i);
      break;
    }
  }
  g_ptr_array_unref(books);
  return found;
}

FBook *f_vault_create_book(FVault *vault, const char *title, const char *kind,
                           const char *daily_date, const char *daily_timezone,
                           GError **error) {
  FBook *book = book_new_meta(title, kind, daily_date, daily_timezone);
  const char *base = daily_date != NULL ? daily_date : title;
  book->folder = f_book_folder_name(base, book->id);
  char *books_dir = f_vault_books_dir(vault);
  book->dir = g_build_filename(books_dir, book->folder, NULL);
  g_free(books_dir);
  char *notes = f_book_notes_dir(book);
  bool ok = f_ensure_dir(notes, error);
  g_free(notes);
  if (!ok || !f_book_save(vault, book, error)) {
    f_book_free(book);
    return NULL;
  }
  return book;
}

FBook *f_vault_daily_book(FVault *vault, const char *daily_date,
                          const char *daily_timezone, const char *title,
                          GError **error) {
  FBook *existing = f_vault_find_daily_book(vault, daily_date, error);
  if (existing != NULL) {
    return existing;
  }
  return f_vault_create_book(vault, title, "daily", daily_date, daily_timezone,
                             error);
}

GPtrArray *f_vault_backfill_daily(FVault *vault, const char *from_date,
                                  const char *to_date, const char *timezone,
                                  const char *title_format, GError **error) {
  if (!f_time_is_iso_date(from_date) || !f_time_is_iso_date(to_date) ||
      strcmp(from_date, to_date) > 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Rango de backfill inválido: %s .. %s",
                from_date != NULL ? from_date : "(nulo)",
                to_date != NULL ? to_date : "(nulo)");
    return NULL;
  }
  const char *pattern =
      title_format != NULL && *title_format != '\0' ? title_format : "%d/%m/%Y";
  /* Validate range length and pattern BEFORE creating anything: an invalid
   * request must not leave a partial backfill behind. (A mid-loop I/O error
   * may still leave created books; rerunning the backfill resumes safely
   * because existing days are detected and skipped.) */
  {
    int y1 = 0, m1 = 0, d1 = 0, y2 = 0, m2 = 0, d2 = 0;
    sscanf(from_date, "%4d-%2d-%2d", &y1, &m1, &d1);
    sscanf(to_date, "%4d-%2d-%2d", &y2, &m2, &d2);
    GDate *from = g_date_new_dmy(d1, m1, y1);
    GDate *to = g_date_new_dmy(d2, m2, y2);
    guint span = (guint)(g_date_get_julian(to) - g_date_get_julian(from) + 1);
    g_date_free(from);
    g_date_free(to);
    if (span > 3660) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "El rango de backfill supera los 3660 días");
      return NULL;
    }
    char *probe = f_time_title_for_date(from_date, pattern);
    if (probe == NULL) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "Formato de título diario inválido");
      return NULL;
    }
    g_free(probe);
    if (timezone != NULL && *timezone != '\0' &&
        strcmp(timezone, "system") != 0) {
      GTimeZone *zone = g_time_zone_new_identifier(timezone);
      if (zone == NULL) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "Zona horaria no válida: %s", timezone);
        return NULL;
      }
      g_time_zone_unref(zone);
    }
  }
  GPtrArray *created = g_ptr_array_new_with_free_func(g_free);
  char *cursor = g_strdup(from_date);
  guint count = 0;
  while (strcmp(cursor, to_date) <= 0) {
    if (++count > 3660) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "El rango de backfill supera los 3660 días");
      g_ptr_array_unref(created);
      g_free(cursor);
      return NULL;
    }
    GError *book_error = NULL;
    FBook *existing = f_vault_find_daily_book(vault, cursor, &book_error);
    if (book_error != NULL) {
      g_propagate_error(error, book_error);
      g_ptr_array_unref(created);
      g_free(cursor);
      return NULL;
    }
    if (existing != NULL) {
      f_book_free(existing);
    } else {
      char *title = f_time_title_for_date(cursor, pattern);
      if (title == NULL) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "Formato de título diario inválido");
        g_ptr_array_unref(created);
        g_free(cursor);
        return NULL;
      }
      FBook *book = f_vault_create_book(vault, title, "daily", cursor,
                                        timezone, &book_error);
      g_free(title);
      if (book == NULL) {
        if (book_error != NULL) {
          g_propagate_error(error, book_error);
        }
        g_ptr_array_unref(created);
        g_free(cursor);
        return NULL;
      }
      g_ptr_array_add(created, g_strdup(book->id));
      f_book_free(book);
    }
    char *next = f_time_add_days(cursor, 1);
    g_free(cursor);
    cursor = next;
  }
  g_free(cursor);
  return created;
}
