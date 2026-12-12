#include "repository.h"

#include <errno.h>
#include <string.h>
#include <glib/gstdio.h>

#include "assets.h"
#include "atomic.h"
#include "core/ordering.h"
#include "core/str.h"
#include "core/time.h"
#include "core/id.h"

struct FRepository {
  FVault *vault;
  FIndex *index;
  GPtrArray *books; /* FBook* */
};

static gint compare_books(gconstpointer a, gconstpointer b);

void f_note_summary_free(FNoteSummary *summary) {
  if (summary == NULL) {
    return;
  }
  g_free(summary->note_id);
  g_free(summary->book_id);
  g_free(summary->book_dir);
  g_free(summary->path);
  g_free(summary->order_key);
  g_free(summary->title);
  g_free(summary->updated_at);
  g_free(summary);
}

bool f_note_filename_parse(const char *name, char **order_key,
                           char **note_id) {
  if (name == NULL || name[0] == '.' || !g_str_has_suffix(name, ".json")) {
    return false;
  }
  char *stem = g_strndup(name, strlen(name) - 5);
  char *underscore = strchr(stem, '_');
  if (underscore == NULL) {
    g_free(stem);
    return false;
  }
  *underscore = '\0';
  const char *key = stem;
  const char *id = underscore + 1;
  if (*key == '\0' || *id == '\0' || !f_order_is_valid_key(key)) {
    g_free(stem);
    return false;
  }
  if (order_key != NULL) {
    *order_key = g_strdup(key);
  }
  if (note_id != NULL) {
    *note_id = g_strdup(id);
  }
  g_free(stem);
  return true;
}

static FRepository *repository_open_impl(const char *root,
                                         const char *password,
                                         const char *recovery,
                                         GError **error) {
  FVault *vault = f_vault_open(root, error);
  if (vault == NULL) {
    return NULL;
  }
  if (f_vault_is_encrypted(vault) && recovery != NULL &&
      !f_vault_unlock_cipher_recovery(vault, recovery, error)) {
    f_vault_free(vault);
    return NULL;
  }
  if (f_vault_is_encrypted(vault) && password != NULL &&
      !f_vault_unlock_cipher(vault, password, error)) {
    f_vault_free(vault);
    return NULL;
  }
  if (!f_vault_lock(vault, error)) {
    f_vault_free(vault);
    return NULL;
  }
  if (!f_vault_is_unlocked(vault)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "bóveda bloqueada");
    f_vault_free(vault);
    return NULL;
  }
  FRepository *repository = g_new0(FRepository, 1);
  repository->vault = vault;
  repository->books = g_ptr_array_new_with_free_func((GDestroyNotify)f_book_free);

  /* An encrypted vault never writes a plaintext index to disk. */
  if (!f_vault_is_encrypted(vault)) {
    char *folio = f_vault_folio_dir(vault);
    char *index_path = g_build_filename(folio, "index.sqlite", NULL);
    GError *local = NULL;
    repository->index = f_index_open(index_path, &local);
    if (repository->index == NULL) {
      g_clear_error(&local);
    }
    g_free(index_path);
    g_free(folio);
  }

  if (!f_repository_reload_books(repository, error)) {
    f_repository_free(repository);
    return NULL;
  }
  return repository;
}

FRepository *f_repository_open(const char *root, GError **error) {
  return repository_open_impl(root, NULL, NULL, error);
}

FRepository *f_repository_open_with_password(const char *root,
                                             const char *password,
                                             GError **error) {
  return repository_open_impl(root, password, NULL, error);
}

FRepository *f_repository_open_with_recovery(const char *root,
                                             const char *phrase,
                                             GError **error) {
  return repository_open_impl(root, NULL, phrase, error);
}

void f_repository_free(FRepository *repository) {
  if (repository == NULL) {
    return;
  }
  g_ptr_array_unref(repository->books);
  f_index_close(repository->index);
  f_vault_free(repository->vault);
  g_free(repository);
}

FVault *f_repository_vault(FRepository *repository) {
  return repository->vault;
}

FIndex *f_repository_index(FRepository *repository) {
  return repository->index;
}

bool f_repository_reload_books(FRepository *repository, GError **error) {
  GPtrArray *books = f_vault_list_books(repository->vault, error);
  if (books == NULL) {
    return false;
  }
  g_ptr_array_set_size(repository->books, 0);
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    g_ptr_array_add(repository->books, book);
  }
  /* Ownership moved to the repository cache. */
  g_ptr_array_set_free_func(books, NULL);
  g_ptr_array_unref(books);
  g_ptr_array_sort(repository->books, (GCompareFunc)compare_books);
  return true;
}

GPtrArray *f_repository_books(FRepository *repository) {
  return repository->books;
}

FBook *f_repository_book(FRepository *repository, const char *book_id) {
  for (guint i = 0; i < repository->books->len; i++) {
    FBook *book = g_ptr_array_index(repository->books, i);
    if (strcmp(book->id, book_id) == 0) {
      return book;
    }
  }
  return NULL;
}

static char *stamp_now(void) {
  GDateTime *now = g_date_time_new_now_utc();
  char *stamp = g_date_time_format(now, "%Y%m%dT%H%M%SZ");
  g_date_time_unref(now);
  return stamp;
}

static gint compare_books(gconstpointer a, gconstpointer b) {
  const FBook *left = *(FBook *const *)a;
  const FBook *right = *(FBook *const *)b;
  if (left->pinned != right->pinned) {
    return left->pinned ? -1 : 1;
  }
  bool left_daily = left->daily_date != NULL;
  bool right_daily = right->daily_date != NULL;
  if (left_daily != right_daily) {
    return left_daily ? -1 : 1;
  }
  if (left_daily && right_daily) {
    return g_strcmp0(right->daily_date, left->daily_date);
  }
  return g_strcmp0(left->title, right->title);
}

static char *find_note_path(FBook *book, const char *note_id, char **order_key) {
  char *notes_dir = f_book_notes_dir(book);
  GDir *dir = g_dir_open(notes_dir, 0, NULL);
  char *found = NULL;
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char *key = NULL;
      char *id = NULL;
      if (f_note_filename_parse(name, &key, &id) && strcmp(id, note_id) == 0) {
        found = g_build_filename(notes_dir, name, NULL);
        if (order_key != NULL) {
          *order_key = key;
          key = NULL;
        }
        g_free(id);
        g_free(key);
        break;
      }
      g_free(key);
      g_free(id);
    }
    g_dir_close(dir);
  }
  g_free(notes_dir);
  return found;
}

static char *last_order_key(FBook *book) {
  char *notes_dir = f_book_notes_dir(book);
  GDir *dir = g_dir_open(notes_dir, 0, NULL);
  char *last = NULL;
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char *key = NULL;
      if (f_note_filename_parse(name, &key, NULL)) {
        if (last == NULL || strcmp(key, last) > 0) {
          g_free(last);
          last = key;
          key = NULL;
        }
        g_free(key);
      }
    }
    g_dir_close(dir);
  }
  g_free(notes_dir);
  return last;
}

typedef struct {
  char *staging_path;
  char *version_path;
} FVersionSnapshot;

static bool snapshot_version_stage(FRepository *repository, const char *path,
                                   const char *note_id,
                                   FVersionSnapshot *snapshot,
                                   GError **error) {
  memset(snapshot, 0, sizeof(*snapshot));
  if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
    return true;
  }
  char *folio = f_vault_folio_dir(repository->vault);
  char *versions = g_build_filename(folio, "versions", note_id, NULL);
  g_free(folio);
  if (!f_ensure_dir(versions, error)) {
    g_free(versions);
    return false;
  }
  char *stamp = stamp_now();
  char *suffix = f_id_new();
  snapshot->staging_path = g_strdup_printf("%s/.pending-%s", versions, suffix);
  snapshot->version_path = g_strdup_printf("%s/%s-%s", versions, stamp, suffix);
  g_free(suffix);
  g_free(stamp);
  if (!f_link_or_copy(path, snapshot->staging_path, error)) {
    g_unlink(snapshot->staging_path);
    g_clear_pointer(&snapshot->staging_path, g_free);
    g_clear_pointer(&snapshot->version_path, g_free);
    g_free(versions);
    return false;
  }
  g_free(versions);
  return true;
}

static bool snapshot_version_commit(FVersionSnapshot *snapshot,
                                    GError **error) {
  if (snapshot->staging_path == NULL || snapshot->version_path == NULL) {
    return true;
  }
  if (g_rename(snapshot->staging_path, snapshot->version_path) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "No se pudo finalizar snapshot %s: %s",
                snapshot->version_path, g_strerror(errno));
    return false;
  }
  g_free(snapshot->staging_path);
  snapshot->staging_path = NULL;
  return true;
}

static void snapshot_version_discard(FVersionSnapshot *snapshot) {
  if (snapshot->staging_path != NULL) {
    g_unlink(snapshot->staging_path);
  }
}

static void snapshot_version_rollback(FVersionSnapshot *snapshot) {
  snapshot_version_discard(snapshot);
  if (snapshot->staging_path == NULL && snapshot->version_path != NULL &&
      g_unlink(snapshot->version_path) != 0 && errno != ENOENT) {
    g_warning("No se pudo retirar snapshot no confirmado %s: %s",
              snapshot->version_path, g_strerror(errno));
  }
}

static void snapshot_version_clear(FVersionSnapshot *snapshot) {
  g_free(snapshot->staging_path);
  g_free(snapshot->version_path);
  memset(snapshot, 0, sizeof(*snapshot));
}

static bool vault_file_equals_string(FVault *vault, const char *path,
                                     const char *expected) {
  GError *local = NULL;
  gsize length = 0;
  char *bytes = f_vault_read_bytes(vault, path, &length, &local);
  g_clear_error(&local);
  if (bytes == NULL) {
    return false;
  }
  gsize expected_length = strlen(expected);
  bool equal = length == expected_length &&
               memcmp(bytes, expected, expected_length) == 0;
  g_free(bytes);
  return equal;
}

static void update_index(FRepository *repository, FBook *book, const char *path,
                         const char *order_key, const FNote *note) {
  if (repository->index == NULL) {
    return;
  }
  GError *local = NULL;
  if (!f_index_upsert_note(repository->index, book->id, path, order_key, note,
                          &local)) {
    g_warning("índice: %s", local == NULL ? "error" : local->message);
    g_clear_error(&local);
  }
}

static bool save_note_with_key(FRepository *repository, FBook *book,
                               FNote *note, const char *order_key,
                               GError **error) {
  if (!f_note_validate(note, error)) {
    return false;
  }
  char *previous_updated_at = g_strdup(note->updated_at);
  f_note_touch(note);
  char *json = f_note_to_pretty_json(note);
  if (strlen(json) > F_MAX_NOTE_BYTES) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "La nota serializada excede el límite de %u bytes",
                F_MAX_NOTE_BYTES);
    g_free(note->updated_at);
    note->updated_at = previous_updated_at;
    g_free(json);
    return false;
  }
  char *notes_dir = f_book_notes_dir(book);
  if (!f_ensure_dir(notes_dir, error)) {
    g_free(note->updated_at);
    note->updated_at = previous_updated_at;
    g_free(json);
    g_free(notes_dir);
    return false;
  }
  char *path = g_strdup_printf("%s/%s_%s.json", notes_dir, order_key, note->id);
  char *previous = find_note_path(book, note->id, NULL);
  FVersionSnapshot snapshot = {0};
  if (previous != NULL) {
    bool staged = snapshot_version_stage(repository, previous, note->id,
                                         &snapshot, error);
    if (!staged || !snapshot_version_commit(&snapshot, error)) {
      snapshot_version_discard(&snapshot);
      snapshot_version_clear(&snapshot);
      g_free(note->updated_at);
      note->updated_at = previous_updated_at;
      g_free(previous);
      g_free(json);
      g_free(path);
      g_free(notes_dir);
      return false;
    }
  }
  g_free(previous);
  bool ok = f_vault_write_string(repository->vault, path, json, error);
  bool committed = ok || vault_file_equals_string(repository->vault, path, json);
  if (committed) {
    update_index(repository, book, path, order_key, note);
    g_free(previous_updated_at);
  } else {
    snapshot_version_rollback(&snapshot);
    g_free(note->updated_at);
    note->updated_at = previous_updated_at;
  }
  g_free(json);
  snapshot_version_clear(&snapshot);
  g_free(path);
  g_free(notes_dir);
  return ok;
}

FNote *f_repository_load_note(FRepository *repository, const char *book_id,
                             const char *note_id, GError **error) {
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return NULL;
  }
  char *path = find_note_path(book, note_id, NULL);
  if (path == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "nota %s no existe",
                note_id);
    return NULL;
  }
  gsize length = 0;
  char *bytes = f_vault_read_bytes(repository->vault, path, &length, error);
  g_free(path);
  if (bytes == NULL) {
    return NULL;
  }
  FNote *note = f_note_parse(bytes, (gssize)length, error);
  g_free(bytes);
  if (note != NULL) {
    GError *local = NULL;
    if (!f_note_validate(note, &local)) {
      g_propagate_error(error, local);
      f_note_free(note);
      return NULL;
    }
  }
  return note;
}

char *f_repository_note_path(FRepository *repository, const char *book_id,
                             const char *note_id) {
  if (repository == NULL || book_id == NULL || note_id == NULL) {
    return NULL;
  }
  FBook *book = f_repository_book(repository, book_id);
  return book == NULL ? NULL : find_note_path(book, note_id, NULL);
}

bool f_repository_save_note(FRepository *repository, const char *book_id,
                            FNote *note, GError **error) {
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL || note == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return false;
  }
  if (!f_note_validate(note, error)) {
    return false;
  }
  char *order_key = NULL;
  char *path = find_note_path(book, note->id, &order_key);
  if (path == NULL) {
    char *last = last_order_key(book);
    order_key = f_order_key_after(last);
    g_free(last);
    if (order_key == NULL) {
      order_key = g_strdup(F_ORDER_FIRST_KEY);
    }
  }
  g_free(path);
  bool ok = save_note_with_key(repository, book, note, order_key, error);
  g_free(order_key);
  return ok;
}

FNote *f_repository_create_note(FRepository *repository, const char *book_id,
                                const char *title, GError **error) {
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return NULL;
  }
  FNote *note = f_note_new(title == NULL ? "" : title);
  FBlock *block = f_block_text("");
  g_ptr_array_add(note->blocks, block);
  FDocumentRegion *region = f_document_region_new(
      0.0, 0.0, note->layout.flow_width + 48.0);
  g_ptr_array_add(region->block_ids, g_strdup(block->id));
  g_ptr_array_add(note->regions, region);
  char *last = last_order_key(book);
  char *order_key = f_order_key_after(last);
  g_free(last);
  if (order_key == NULL) {
    order_key = g_strdup(F_ORDER_FIRST_KEY);
  }
  bool ok = save_note_with_key(repository, book, note, order_key, error);
  g_free(order_key);
  if (!ok) {
    f_note_free(note);
    return NULL;
  }
  return note;
}

GPtrArray *f_repository_notes(FRepository *repository, const char *book_id,
                              GError **error) {
  GPtrArray *summaries =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_note_summary_free);
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return summaries;
  }
  char *notes_dir = f_book_notes_dir(book);
  GDir *dir = g_dir_open(notes_dir, 0, error);
  if (dir == NULL) {
    g_free(notes_dir);
    return summaries;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char *order_key = NULL;
    char *note_id = NULL;
    if (!f_note_filename_parse(name, &order_key, &note_id)) {
      continue;
    }
    char *path = g_build_filename(notes_dir, name, NULL);
    gsize length = 0;
    char *bytes = f_vault_read_bytes(repository->vault, path, &length, NULL);
    if (bytes != NULL) {
      GError *local = NULL;
      FNote *note = f_note_parse(bytes, (gssize)length, &local);
      if (note != NULL) {
        FNoteSummary *summary = g_new0(FNoteSummary, 1);
        summary->note_id = g_strdup(note_id);
        summary->book_id = g_strdup(book->id);
        summary->book_dir = g_strdup(book->dir);
        summary->path = path;
        path = NULL;
        summary->order_key = order_key;
        order_key = NULL;
        summary->title = f_note_display_title(note);
        summary->updated_at = g_strdup(note->updated_at);
        summary->block_count = note->blocks->len;
        g_ptr_array_add(summaries, summary);
        f_note_free(note);
      }
      g_clear_error(&local);
      g_free(bytes);
    }
    g_free(path);
    g_free(order_key);
    g_free(note_id);
  }
  g_dir_close(dir);
  g_free(notes_dir);
  /* Sort by fractional key: order determines the visual list order. */
  for (guint i = 1; i < summaries->len; i++) {
    FNoteSummary *item = g_ptr_array_index(summaries, i);
    guint j = i;
    while (j > 0) {
      FNoteSummary *prev = g_ptr_array_index(summaries, j - 1);
      if (g_strcmp0(prev->order_key, item->order_key) <= 0) {
        break;
      }
      g_ptr_array_index(summaries, j) = prev;
      j--;
    }
    g_ptr_array_index(summaries, j) = item;
  }
  return summaries;
}

bool f_repository_delete_note(FRepository *repository, const char *book_id,
                              const char *note_id, GError **error) {
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return false;
  }
  char *path = find_note_path(book, note_id, NULL);
  if (path == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "nota %s no existe",
                note_id);
    return false;
  }
  char *folio = f_vault_folio_dir(repository->vault);
  char *stamp = stamp_now();
  char *trash_name = g_strdup_printf("%s-%s", stamp, note_id);
  char *trash_dir = g_build_filename(folio, "trash", trash_name, NULL);
  g_free(trash_name);
  g_free(stamp);
  g_free(folio);
  if (!f_ensure_dir(trash_dir, error)) {
    g_free(trash_dir);
    g_free(path);
    return false;
  }
  char *meta_path = g_build_filename(trash_dir, "meta.json", NULL);
  json_object *meta = json_object_new_object();
  json_object_object_add(meta, "kind", json_object_new_string("note"));
  json_object_object_add(meta, "note_id", json_object_new_string(note_id));
  json_object_object_add(meta, "book_id", json_object_new_string(book_id));
  json_object_object_add(meta, "original_path", json_object_new_string(path));
  FNote *note = f_repository_load_note(repository, book_id, note_id, NULL);
  json_object_object_add(meta, "title", json_object_new_string(
      note != NULL && note->title != NULL ? note->title : note_id));
  f_note_free(note);
  char *now = f_time_now_rfc3339();
  json_object_object_add(meta, "deleted_at", json_object_new_string(now));
  g_free(now);
  char *meta_text = f_json_to_pretty(meta);
  json_object_put(meta);
  bool ok = f_vault_write_string(repository->vault, meta_path, meta_text, error);
  g_free(meta_text);
  g_free(meta_path);
  if (ok) {
    char *target = g_strdup_printf("%s/%s.json", trash_dir, note_id);
    if (g_rename(path, target) != 0) {
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                  "no se pudo mover a la papelera: %s", g_strerror(errno));
      ok = false;
    }
    g_free(target);
  }
  if (ok && repository->index != NULL) {
    GError *local = NULL;
    f_index_remove_note(repository->index, note_id, &local);
    g_clear_error(&local);
  }
  g_free(trash_dir);
  g_free(path);
  return ok;
}

void f_trash_entry_free(FTrashEntry *entry) {
  if (entry == NULL) {
    return;
  }
  g_free(entry->dir);
  g_free(entry->kind);
  g_free(entry->book_id);
  g_free(entry->note_id);
  g_free(entry->title);
  g_free(entry->deleted_at);
  g_free(entry->original_path);
  g_free(entry);
}

static char *trash_root_dir(FRepository *repository) {
  char *folio = f_vault_folio_dir(repository->vault);
  char *root = g_build_filename(folio, "trash", NULL);
  g_free(folio);
  return root;
}

static char *meta_field(json_object *meta, const char *field,
                        const char *fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(meta, field, &value) && value != NULL &&
      json_object_is_type(value, json_type_string)) {
    return g_strdup(json_object_get_string(value));
  }
  return g_strdup(fallback);
}

static json_object *read_trash_meta(FRepository *repository,
                                    const char *entry_dir) {
  char *meta_path = g_build_filename(entry_dir, "meta.json", NULL);
  gsize length = 0;
  char *bytes =
      f_vault_read_bytes(repository->vault, meta_path, &length, NULL);
  g_free(meta_path);
  if (bytes == NULL) {
    return NULL;
  }
  json_object *meta = json_tokener_parse(bytes);
  g_free(bytes);
  if (meta == NULL || !json_object_is_type(meta, json_type_object)) {
    if (meta != NULL) {
      json_object_put(meta);
    }
    return NULL;
  }
  return meta;
}

static gint compare_trash(gconstpointer a, gconstpointer b) {
  const FTrashEntry *first = *(FTrashEntry *const *)a;
  const FTrashEntry *second = *(FTrashEntry *const *)b;
  return g_strcmp0(second->deleted_at, first->deleted_at);
}

GPtrArray *f_repository_trash_list(FRepository *repository, GError **error) {
  (void)error;
  GPtrArray *entries =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_trash_entry_free);
  char *root = trash_root_dir(repository);
  GDir *dir = g_dir_open(root, 0, NULL);
  if (dir == NULL) {
    g_free(root);
    return entries;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char *entry_dir = g_build_filename(root, name, NULL);
    if (!g_file_test(entry_dir, G_FILE_TEST_IS_DIR)) {
      g_free(entry_dir);
      continue;
    }
    json_object *meta = read_trash_meta(repository, entry_dir);
    if (meta == NULL) {
      g_free(entry_dir);
      continue;
    }
    FTrashEntry *entry = g_new0(FTrashEntry, 1);
    entry->dir = entry_dir;
    entry->kind = meta_field(meta, "kind", "note");
    entry->book_id = meta_field(meta, "book_id", "");
    entry->note_id = meta_field(meta, "note_id", name);
    entry->title = meta_field(meta, "title", entry->note_id);
    entry->deleted_at = meta_field(meta, "deleted_at", "");
    entry->original_path = meta_field(meta, "original_path", "");
    g_ptr_array_add(entries, entry);
    json_object_put(meta);
  }
  g_dir_close(dir);
  g_free(root);
  g_ptr_array_sort(entries, compare_trash);
  return entries;
}

/* Deletes only paths inside the trash entry: the caller never passes
 * arbitrary user paths here. lstat is used on purpose: following a symlink
 * stored in the trash could delete a directory outside the vault. */
static bool remove_entry_tree(const char *path) {
  GStatBuf stat_buf;
  if (g_lstat(path, &stat_buf) != 0) {
    return false;
  }
  if (!S_ISDIR(stat_buf.st_mode)) {
    return g_unlink(path) == 0;
  }
  GDir *dir = g_dir_open(path, 0, NULL);
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char *child = g_build_filename(path, name, NULL);
      remove_entry_tree(child);
      g_free(child);
    }
    g_dir_close(dir);
  }
  return g_rmdir(path) == 0;
}

/* Component-wise containment: "/vault-evil" is not inside "/vault". */
static bool path_inside(const char *root, const char *path) {
  if (root == NULL || path == NULL || *path == '\0') {
    return false;
  }
  char *canonical_root = g_canonicalize_filename(root, NULL);
  char *canonical_path = g_canonicalize_filename(path, NULL);
  bool inside = g_str_has_prefix(canonical_path, canonical_root);
  if (inside) {
    char next = canonical_path[strlen(canonical_root)];
    inside = next == '\0' || next == '/';
  }
  g_free(canonical_root);
  g_free(canonical_path);
  return inside;
}

static char *first_payload(const char *entry_dir) {
  GDir *dir = g_dir_open(entry_dir, 0, NULL);
  if (dir == NULL) {
    return NULL;
  }
  char *found = NULL;
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    if (g_str_has_suffix(name, ".json") && strcmp(name, "meta.json") != 0) {
      found = g_build_filename(entry_dir, name, NULL);
      break;
    }
  }
  g_dir_close(dir);
  return found;
}

bool f_repository_trash_restore(FRepository *repository, const char *entry_dir,
                               GError **error) {
  json_object *meta = read_trash_meta(repository, entry_dir);
  if (meta == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "entrada de papelera sin meta válido: %s", entry_dir);
    return false;
  }
  char *kind = meta_field(meta, "kind", "note");
  char *note_id = meta_field(meta, "note_id", "");
  char *book_id = meta_field(meta, "book_id", "");
  char *original_path = meta_field(meta, "original_path", "");
  json_object_put(meta);

  const char *root = f_vault_root(repository->vault);
  char *payload = NULL;
  char *target = NULL;
  char *books_dir = f_vault_books_dir(repository->vault);
  if (strcmp(kind, "book") == 0) {
    payload = g_build_filename(entry_dir, "payload", NULL);
    if (path_inside(root, original_path)) {
      target = g_strdup(original_path);
    } else {
      target = g_build_filename(books_dir, note_id, NULL);
    }
  } else {
    payload = g_strdup_printf("%s/%s.json", entry_dir, note_id);
    if (!g_file_test(payload, G_FILE_TEST_IS_REGULAR)) {
      g_free(payload);
      payload = first_payload(entry_dir);
    }
    if (path_inside(root, original_path)) {
      target = g_strdup(original_path);
    } else {
      target = g_strdup_printf("%s/%s/notes/restored-%s.json", books_dir,
                               book_id, note_id);
    }
  }
  g_free(books_dir);
  bool ok = false;
  if (payload == NULL || !g_file_test(payload, G_FILE_TEST_EXISTS)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                "entrada de papelera sin contenido: %s", entry_dir);
  } else if (g_file_test(target, G_FILE_TEST_EXISTS)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_EXIST,
                "la ruta original ya existe: %s", target);
  } else {
    char *parent = g_path_get_dirname(target);
    if (!f_ensure_dir(parent, error)) {
      g_free(parent);
      goto out;
    }
    g_free(parent);
    if (g_rename(payload, target) != 0) {
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                  "no se pudo restaurar: %s", g_strerror(errno));
      goto out;
    }
    remove_entry_tree(entry_dir);
    ok = true;
  }
out:
  g_free(kind);
  g_free(note_id);
  g_free(book_id);
  g_free(original_path);
  g_free(payload);
  g_free(target);
  if (ok) {
    GError *local = NULL;
    f_repository_reload_books(repository, &local);
    g_clear_error(&local);
    if (repository->index != NULL) {
      f_repository_rebuild_index(repository, &local);
      g_clear_error(&local);
    }
  }
  return ok;
}

guint f_repository_trash_purge(FRepository *repository, guint days,
                              GError **error) {
  if (days == 0) {
    return 0;
  }
  guint removed = 0;
  /* Clamp before the gint conversion: G_MAXUINT would become -1 and purge
   * recent entries. 36500 days is a century, effectively "everything". */
  days = MIN(days, 36500u);
  GPtrArray *entries = f_repository_trash_list(repository, error);
  GDateTime *now = g_date_time_new_now_utc();
  GDateTime *cutoff = g_date_time_add_days(now, -(gint)days);
  for (guint i = 0; i < entries->len; i++) {
    FTrashEntry *entry = g_ptr_array_index(entries, i);
    GDateTime *deleted = g_date_time_new_from_iso8601(entry->deleted_at, NULL);
    if (deleted != NULL && g_date_time_compare(deleted, cutoff) < 0) {
      if (remove_entry_tree(entry->dir)) {
        removed++;
      }
    }
    if (deleted != NULL) {
      g_date_time_unref(deleted);
    }
  }
  g_date_time_unref(cutoff);
  g_date_time_unref(now);
  g_ptr_array_unref(entries);
  return removed;
}

bool f_repository_move_note(FRepository *repository, const char *book_id,
                            const char *note_id, const char *target_book_id,
                            GError **error) {
  FBook *source = f_repository_book(repository, book_id);
  FBook *target = f_repository_book(repository, target_book_id);
  if (source == NULL || target == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                "libro de origen o destino no existe");
    return false;
  }
  char *order_key = NULL;
  char *path = find_note_path(source, note_id, &order_key);
  if (path == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "nota %s no existe",
                note_id);
    return false;
  }
  char *target_dir = f_book_notes_dir(target);
  char *target_path =
      g_strdup_printf("%s/%s_%s.json", target_dir, order_key, note_id);
  bool ok = true;
  if (g_file_test(target_path, G_FILE_TEST_EXISTS)) {
    char *last = last_order_key(target);
    char *new_key = f_order_key_after(last);
    g_free(last);
    g_free(target_path);
    target_path = g_strdup_printf("%s/%s_%s.json", target_dir,
                                  new_key == NULL ? F_ORDER_FIRST_KEY : new_key,
                                  note_id);
    g_free(new_key);
  }
  if (g_rename(path, target_path) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "rename: %s", g_strerror(errno));
    ok = false;
  }
  if (ok && repository->index != NULL) {
    gsize length = 0;
    char *bytes = f_vault_read_bytes(repository->vault, target_path, &length, NULL);
    if (bytes != NULL) {
      FNote *note = f_note_parse(bytes, (gssize)length, NULL);
      if (note != NULL) {
        update_index(repository, target, target_path, order_key, note);
        f_note_free(note);
      }
      g_free(bytes);
    }
  }
  g_free(target_path);
  g_free(target_dir);
  g_free(order_key);
  g_free(path);
  return ok;
}

typedef struct {
  char *key;
  char *id;
} KeyId;

static void key_id_free(KeyId *item) {
  g_free(item->key);
  g_free(item->id);
  g_free(item);
}

static gint compare_key_id(gconstpointer a, gconstpointer b) {
  const KeyId *left = *(KeyId *const *)a;
  const KeyId *right = *(KeyId *const *)b;
  return g_strcmp0(left->key, right->key);
}

static GPtrArray *ordered_key_ids(FBook *book) {
  GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)key_id_free);
  char *notes_dir = f_book_notes_dir(book);
  GDir *dir = g_dir_open(notes_dir, 0, NULL);
  if (dir != NULL) {
    const char *name = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
      char *key = NULL;
      char *id = NULL;
      if (f_note_filename_parse(name, &key, &id)) {
        KeyId *item = g_new0(KeyId, 1);
        item->key = key;
        item->id = id;
        g_ptr_array_add(items, item);
      }
    }
    g_dir_close(dir);
  }
  g_free(notes_dir);
  g_ptr_array_sort(items, compare_key_id);
  return items;
}

bool f_repository_reorder_note(FRepository *repository, const char *book_id,
                               const char *note_id, const char *before_id,
                               const char *after_id, GError **error) {
  FBook *book = f_repository_book(repository, book_id);
  if (book == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "libro %s no existe",
                book_id);
    return false;
  }
  GPtrArray *items = ordered_key_ids(book);
  char *previous = NULL;
  char *next = NULL;
  char *current = NULL;
  for (guint i = 0; i < items->len; i++) {
    KeyId *item = g_ptr_array_index(items, i);
    if (after_id != NULL && strcmp(item->id, after_id) == 0) {
      previous = item->key;
      if (i + 1 < items->len) {
        next = ((KeyId *)g_ptr_array_index(items, i + 1))->key;
      }
    }
    if (before_id != NULL && strcmp(item->id, before_id) == 0) {
      next = item->key;
      if (i > 0) {
        previous = ((KeyId *)g_ptr_array_index(items, i - 1))->key;
      }
    }
    if (strcmp(item->id, note_id) == 0) {
      current = item->key;
    }
  }
  if (after_id == NULL && before_id == NULL) {
    previous = items->len > 0 ? ((KeyId *)g_ptr_array_index(items, items->len - 1))->key : NULL;
  }
  if (current == NULL) {
    g_ptr_array_unref(items);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "nota %s no existe",
                note_id);
    return false;
  }
  char *new_key = f_order_key_between(previous, next);
  if (new_key == NULL) {
    g_ptr_array_unref(items);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOSPC,
                "sin espacio entre claves de orden; hace falta rebalanceo");
    return false;
  }
  if (current != NULL && strcmp(current, new_key) == 0) {
    g_free(new_key);
    g_ptr_array_unref(items);
    return true;
  }
  char *notes_dir = f_book_notes_dir(book);
  char *from = g_strdup_printf("%s/%s_%s.json", notes_dir, current, note_id);
  char *to = g_strdup_printf("%s/%s_%s.json", notes_dir, new_key, note_id);
  bool ok = true;
  if (g_rename(from, to) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "rename: %s", g_strerror(errno));
    ok = false;
  }
  if (ok && repository->index != NULL) {
    gsize length = 0;
    char *bytes = f_vault_read_bytes(repository->vault, to, &length, NULL);
    if (bytes != NULL) {
      FNote *note = f_note_parse(bytes, (gssize)length, NULL);
      if (note != NULL) {
        update_index(repository, book, to, new_key, note);
        f_note_free(note);
      }
      g_free(bytes);
    }
  }
  g_free(from);
  g_free(to);
  g_free(notes_dir);
  g_free(new_key);
  g_ptr_array_unref(items);
  return ok;
}

char *f_repository_asset_path(FRepository *repository, const char *hash) {
  return f_assets_path(repository->vault, hash);
}

static GPtrArray *search_by_scan(FRepository *repository, const char *query,
                                 guint limit) {
  GPtrArray *hits = g_ptr_array_new_with_free_func((GDestroyNotify)f_search_hit_free);
  char *needle = g_utf8_strdown(query == NULL ? "" : query, -1);
  for (guint b = 0; b < repository->books->len && hits->len < limit; b++) {
    FBook *book = g_ptr_array_index(repository->books, b);
    char *notes_dir = f_book_notes_dir(book);
    GDir *dir = g_dir_open(notes_dir, 0, NULL);
    if (dir != NULL) {
      const char *name = NULL;
      while ((name = g_dir_read_name(dir)) != NULL && hits->len < limit) {
        char *note_id = NULL;
        if (!f_note_filename_parse(name, NULL, &note_id)) {
          continue;
        }
        char *path = g_build_filename(notes_dir, name, NULL);
        gsize length = 0;
        char *bytes = f_vault_read_bytes(repository->vault, path, &length, NULL);
        if (bytes != NULL) {
          FNote *note = f_note_parse(bytes, (gssize)length, NULL);
          if (note != NULL) {
            char *text = f_note_plain_text(note);
            char *title = f_note_display_title(note);
            char *haystack = g_utf8_strdown(text, -1);
            if (strstr(haystack, needle) != NULL) {
              FSearchHit *hit = g_new0(FSearchHit, 1);
              hit->note_id = g_strdup(note_id);
              hit->book_id = g_strdup(book->id);
              hit->path = g_strdup(path);
              hit->title = title;
              hit->snippet = g_strndup(text, 160);
              hit->updated_at = g_strdup(note->updated_at);
              g_ptr_array_add(hits, hit);
            } else {
              g_free(title);
            }
            g_free(haystack);
            g_free(text);
            f_note_free(note);
          }
          g_free(bytes);
        }
        g_free(path);
        g_free(note_id);
      }
      g_dir_close(dir);
    }
    g_free(notes_dir);
  }
  g_free(needle);
  return hits;
}

GPtrArray *f_repository_search(FRepository *repository, const char *query,
                               guint limit) {
  if (limit == 0) {
    limit = 100;
  }
  if (repository->index != NULL && f_index_is_ready(repository->index)) {
    return f_index_search(repository->index, query, limit);
  }
  return search_by_scan(repository, query, limit);
}

bool f_repository_rebuild_index(FRepository *repository, GError **error) {
  if (repository->index == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                f_vault_is_encrypted(repository->vault)
                    ? "el índice persistente está desactivado en bóvedas cifradas"
                    : "índice no disponible");
    return false;
  }
  return f_index_rebuild(repository->index, repository->vault, error);
}

FBook *f_repository_daily_book(FRepository *repository, const char *daily_date,
                               const char *timezone, const char *title,
                               GError **error) {
  FBook *existing = f_vault_find_daily_book(repository->vault, daily_date, error);
  if (existing != NULL) {
    for (guint i = 0; i < repository->books->len; i++) {
      FBook *book = g_ptr_array_index(repository->books, i);
      if (strcmp(book->id, existing->id) == 0) {
        f_book_free(existing);
        return book;
      }
    }
    g_ptr_array_add(repository->books, existing);
    g_ptr_array_sort(repository->books, (GCompareFunc)compare_books);
    return existing;
  }
  FBook *created = f_vault_create_book(repository->vault, title, "daily",
                                       daily_date, timezone, error);
  if (created == NULL) {
    return NULL;
  }
  g_ptr_array_add(repository->books, created);
  g_ptr_array_sort(repository->books, (GCompareFunc)compare_books);
  return created;
}

GPtrArray *f_repository_backfill_daily(FRepository *repository,
                                       const char *from_date,
                                       const char *to_date,
                                       const char *timezone,
                                       const char *title_format,
                                       GError **error) {
  GPtrArray *created = f_vault_backfill_daily(repository->vault, from_date,
                                              to_date, timezone, title_format,
                                              error);
  if (created == NULL) {
    return NULL;
  }
  for (guint i = 0; i < created->len; i++) {
    const char *id = g_ptr_array_index(created, i);
    bool present = false;
    for (guint b = 0; b < repository->books->len && !present; b++) {
      FBook *book = g_ptr_array_index(repository->books, b);
      present = strcmp(book->id, id) == 0;
    }
    if (!present) {
      GError *find_error = NULL;
      FBook *book = f_vault_find_book(repository->vault, id, &find_error);
      g_clear_error(&find_error);
      if (book != NULL) {
        g_ptr_array_add(repository->books, book);
      }
    }
  }
  g_ptr_array_sort(repository->books, (GCompareFunc)compare_books);
  return created;
}
