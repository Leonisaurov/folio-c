#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "core/id.h"
#include "core/model.h"
#include "store/atomic.h"
#include "store/repository.h"
#include "store/vault.h"

static char *make_tmpdir(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-test-XXXXXX", &error);
  g_assert_no_error(error);
  g_assert_nonnull(dir);
  return dir;
}

static guint directory_entry_count(const char *path) {
  GDir *dir = g_dir_open(path, 0, NULL);
  if (dir == NULL) {
    return 0;
  }
  guint count = 0;
  while (g_dir_read_name(dir) != NULL) {
    count++;
  }
  g_dir_close(dir);
  return count;
}

static void test_vault_init_idempotent(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Pruebas", &error);
  g_assert_no_error(error);
  g_assert_nonnull(vault);
  char *id = g_strdup(vault->id);
  f_vault_free(vault);

  vault = f_vault_init(dir, "Otro nombre", &error);
  g_assert_no_error(error);
  g_assert_cmpstr(vault->id, ==, id);
  f_vault_free(vault);
  g_free(id);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_repository_note_lifecycle(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Pruebas", &error);
  g_assert_no_error(error);
  FBook *book = f_vault_create_book(vault, "Personal", "manual", NULL, NULL,
                                   &error);
  g_assert_no_error(error);
  g_assert_nonnull(book);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  g_assert_nonnull(repository);
  g_assert_cmpuint(f_repository_books(repository)->len, ==, 1);

  FNote *note = f_repository_create_note(repository, book_id, "Primera", &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  g_assert_true(f_id_is_valid(note->id));
  char *note_id = g_strdup(note->id);

  /* The first block is editable text. */
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  FParagraph *paragraph = g_ptr_array_index(block->content.text.paragraphs, 0);
  g_ptr_array_set_size(paragraph->spans, 0);
  g_ptr_array_add(paragraph->spans, f_span_new("Hola desde C"));
  g_assert_true(f_repository_save_note(repository, book_id, note, &error));
  g_assert_no_error(error);
  f_note_free(note);

  GPtrArray *notes = f_repository_notes(repository, book_id, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(notes->len, ==, 1);
  FNoteSummary *summary = g_ptr_array_index(notes, 0);
  g_assert_cmpstr(summary->note_id, ==, note_id);
  g_assert_cmpstr(summary->title, ==, "Primera");
  g_ptr_array_unref(notes);

  FNote *loaded = f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(loaded);
  char *plain = f_note_plain_text(loaded);
  g_assert_nonnull(strstr(plain, "Hola desde C"));
  g_free(plain);
  f_note_free(loaded);

  /* A second note sorts after the first. */
  FNote *second = f_repository_create_note(repository, book_id, "Segunda", &error);
  g_assert_no_error(error);
  char *second_id = g_strdup(second->id);
  f_note_free(second);
  notes = f_repository_notes(repository, book_id, &error);
  g_assert_cmpuint(notes->len, ==, 2);
  g_assert_cmpstr(((FNoteSummary *)g_ptr_array_index(notes, 0))->note_id, ==, note_id);
  g_assert_cmpstr(((FNoteSummary *)g_ptr_array_index(notes, 1))->note_id, ==, second_id);
  /* Reorder: move the second note before the first. */
  g_assert_true(f_repository_reorder_note(repository, book_id, second_id,
                                          note_id, NULL, &error));
  g_assert_no_error(error);
  g_ptr_array_unref(notes);
  notes = f_repository_notes(repository, book_id, &error);
  g_assert_cmpstr(((FNoteSummary *)g_ptr_array_index(notes, 0))->note_id, ==, second_id);
  g_ptr_array_unref(notes);

  /* Search through the rebuildable index. */
  g_assert_true(f_repository_rebuild_index(repository, &error));
  g_assert_no_error(error);
  GPtrArray *hits = f_repository_search(repository, "Hola", 10);
  g_assert_cmpuint(hits->len, >=, 1);
  g_ptr_array_unref(hits);

  /* Move to a second book. */
  FBook *target = f_vault_create_book(f_repository_vault(repository), "Archivo",
                                      "manual", NULL, NULL, &error);
  g_assert_no_error(error);
  char *target_id = g_strdup(target->id);
  f_book_free(target);
  g_assert_true(f_repository_reload_books(repository, &error));
  g_assert_true(f_repository_move_note(repository, book_id, note_id, target_id,
                                       &error));
  g_assert_no_error(error);
  notes = f_repository_notes(repository, target_id, &error);
  g_assert_cmpuint(notes->len, ==, 1);
  g_ptr_array_unref(notes);

  /* Delete goes to the trash, never unlinks. */
  g_assert_true(f_repository_delete_note(repository, target_id, note_id, &error));
  g_assert_no_error(error);
  char *folio = g_build_filename(dir, ".folio", "trash", NULL);
  GDir *trash = g_dir_open(folio, 0, NULL);
  g_assert_nonnull(trash);
  g_assert_nonnull(g_dir_read_name(trash));
  g_dir_close(trash);
  g_free(folio);

  /* The trash lists the entry and restores it to its original place. */
  GPtrArray *entries = f_repository_trash_list(repository, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(entries->len, ==, 1);
  FTrashEntry *entry = g_ptr_array_index(entries, 0);
  g_assert_cmpstr(entry->note_id, ==, note_id);
  g_assert_cmpstr(entry->kind, ==, "note");
  char *entry_dir = g_strdup(entry->dir);
  g_ptr_array_unref(entries);
  g_assert_true(f_repository_trash_restore(repository, entry_dir, &error));
  g_assert_no_error(error);
  notes = f_repository_notes(repository, target_id, &error);
  g_assert_cmpuint(notes->len, ==, 1);
  g_ptr_array_unref(notes);
  entries = f_repository_trash_list(repository, &error);
  g_assert_cmpuint(entries->len, ==, 0);
  g_ptr_array_unref(entries);

  /* Purge only removes entries older than the requested days. */
  g_assert_true(f_repository_delete_note(repository, target_id, note_id, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(f_repository_trash_purge(repository, 30, &error), ==, 0);
  entries = f_repository_trash_list(repository, &error);
  g_assert_cmpuint(entries->len, ==, 1);
  char *meta_path =
      g_build_filename(((FTrashEntry *)g_ptr_array_index(entries, 0))->dir,
                       "meta.json", NULL);
  g_ptr_array_unref(entries);
  char *meta = NULL;
  gsize meta_length = 0;
  g_assert_true(g_file_get_contents(meta_path, &meta, &meta_length, &error));
  GRegex *pattern = g_regex_new("\"deleted_at\"\\s*:\\s*\"[^\"]*\"", 0, 0, NULL);
  char *aged = g_regex_replace(pattern, meta, -1, 0,
                               "\"deleted_at\": \"2020-01-01T00:00:00Z\"", 0,
                               &error);
  g_assert_no_error(error);
  g_assert_true(g_file_set_contents(meta_path, aged, -1, &error));
  g_assert_no_error(error);
  /* A symlink inside the entry must be unlinked, not followed: purging must
   * never delete anything outside the vault. */
  char *entry_path = g_path_get_dirname(meta_path);
  char *outside = g_dir_make_tmp("folio-outside-XXXXXX", &error);
  g_assert_no_error(error);
  char *sentinel = g_build_filename(outside, "sentinel.txt", NULL);
  g_assert_true(g_file_set_contents(sentinel, "keep me", -1, NULL));
  char *link_path = g_build_filename(entry_path, "link-to-outside", NULL);
  g_assert_cmpint(symlink(outside, link_path), ==, 0);
  g_assert_cmpuint(f_repository_trash_purge(repository, 30, &error), ==, 1);
  g_assert_true(g_file_test(sentinel, G_FILE_TEST_EXISTS));
  g_assert_cmpint(unlink(sentinel), ==, 0);
  g_assert_cmpint(rmdir(outside), ==, 0);
  g_free(link_path);
  g_free(sentinel);
  g_free(outside);
  g_free(entry_path);
  entries = f_repository_trash_list(repository, &error);
  g_assert_cmpuint(entries->len, ==, 0);
  g_ptr_array_unref(entries);
  g_regex_unref(pattern);
  g_free(aged);
  g_free(meta);
  g_free(meta_path);
  g_free(entry_dir);

  f_repository_free(repository);
  g_free(note_id);
  g_free(second_id);
  g_free(book_id);
  g_free(target_id);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_rejected_note_save_has_no_side_effects(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Pruebas", &error);
  g_assert_no_error(error);
  FBook *book = f_vault_create_book(vault, "Personal", "manual", NULL, NULL,
                                   &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FNote *note = f_repository_create_note(repository, book_id, "Segura", &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  g_free(note->title);
  note->title = g_strdup("Base guardada");
  g_assert_true(f_repository_save_note(repository, book_id, note, &error));
  g_assert_no_error(error);

  char *note_id = g_strdup(note->id);
  char *path = f_repository_note_path(repository, book_id, note_id);
  char *before = NULL;
  gsize before_length = 0;
  g_assert_true(g_file_get_contents(path, &before, &before_length, &error));
  g_assert_no_error(error);
  char *versions = g_build_filename(dir, ".folio", "versions", note_id, NULL);
  guint versions_before = directory_entry_count(versions);
  char *updated_at_before = g_strdup(note->updated_at);

  FDocumentRegion *region = f_document_region_new(0.0, 0.0, 640.0);
  g_ptr_array_add(region->block_ids, g_strdup("missing-block-id"));
  g_ptr_array_add(note->regions, region);
  g_assert_false(f_repository_save_note(repository, book_id, note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  g_assert_cmpstr(note->updated_at, ==, updated_at_before);
  g_assert_cmpuint(directory_entry_count(versions), ==, versions_before);

  g_ptr_array_remove_index(note->regions, note->regions->len - 1);
  FBlock *text_block = g_ptr_array_index(note->blocks, 0);
  FParagraph *paragraph = g_ptr_array_index(text_block->content.text.paragraphs, 0);
  FSpan *span = g_ptr_array_index(paragraph->spans, 0);
  g_free(span->text);
  span->text = g_malloc(F_MAX_NOTE_BYTES + 1u);
  memset(span->text, 'z', F_MAX_NOTE_BYTES);
  span->text[F_MAX_NOTE_BYTES] = '\0';
  g_assert_false(f_repository_save_note(repository, book_id, note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_assert_nonnull(strstr(error->message, "límite"));
  g_clear_error(&error);
  g_assert_cmpstr(note->updated_at, ==, updated_at_before);
  g_assert_cmpuint(directory_entry_count(versions), ==, versions_before);

  g_free(span->text);
  span->text = g_strdup("");
  char *held_path = g_strconcat(path, ".held", NULL);
  g_assert_cmpint(g_rename(path, held_path), ==, 0);
  g_assert_cmpint(g_mkdir(path, 0755), ==, 0);
  char *sentinel = g_build_filename(path, "keep", NULL);
  g_assert_true(g_file_set_contents(sentinel, "keep", -1, &error));
  g_assert_no_error(error);
  g_free(note->title);
  note->title = g_strdup("Fallará la escritura");
  g_assert_false(f_repository_save_note(repository, book_id, note, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);
  g_assert_cmpstr(note->updated_at, ==, updated_at_before);
  g_assert_cmpuint(directory_entry_count(versions), ==, versions_before);
  g_assert_cmpint(g_unlink(sentinel), ==, 0);
  g_assert_cmpint(g_rmdir(path), ==, 0);
  g_assert_cmpint(g_rename(held_path, path), ==, 0);
  g_free(held_path);
  g_free(sentinel);

  char *after = NULL;
  gsize after_length = 0;
  g_assert_true(g_file_get_contents(path, &after, &after_length, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(after_length, ==, before_length);
  g_assert_cmpmem(after, after_length, before, before_length);

  g_free(after);
  g_free(before);
  g_free(updated_at_before);
  g_free(versions);
  g_free(path);
  f_note_free(note);
  f_repository_free(repository);
  g_free(note_id);
  g_free(book_id);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_version_history_preserves_all_revisions(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Versiones", &error);
  g_assert_no_error(error);
  FBook *book = f_vault_create_book(vault, "Personal", "manual", NULL, NULL,
                                   &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FNote *note = f_repository_create_note(repository, book_id, "v0", &error);
  g_assert_no_error(error);
  for (guint i = 1; i <= 22; i++) {
    g_free(note->title);
    note->title = g_strdup_printf("v%u", i);
    g_assert_true(f_repository_save_note(repository, book_id, note, &error));
    g_assert_no_error(error);
  }
  char *versions = g_build_filename(dir, ".folio", "versions", note->id, NULL);
  g_assert_cmpuint(directory_entry_count(versions), ==, 22);

  g_free(versions);
  f_note_free(note);
  f_repository_free(repository);
  g_free(book_id);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_lock_is_exclusive(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Bloqueo", &error);
  g_assert_no_error(error);
  f_vault_free(vault);
  FRepository *first = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FRepository *second = f_repository_open(dir, &error);
  g_assert_null(second);
  g_assert_nonnull(error);
  g_clear_error(&error);
  f_repository_free(first);
  second = f_repository_open(dir, &error);
  g_assert_no_error(error);
  g_assert_nonnull(second);
  f_repository_free(second);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_daily_book_is_unique(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Diario", &error);
  g_assert_no_error(error);
  f_vault_free(vault);
  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FBook *first = f_repository_daily_book(repository, "2026-12-08", "Europe/Madrid",
                                         "08/12/2026", &error);
  g_assert_no_error(error);
  char *id = g_strdup(first->id);
  FBook *second = f_repository_daily_book(repository, "2026-12-08", "Europe/Madrid",
                                          "08/12/2026", &error);
  g_assert_no_error(error);
  g_assert_cmpstr(second->id, ==, id);
  g_free(id);
  f_repository_free(repository);

  /* Reopen from disk: still a single daily book. */
  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  GPtrArray *books = f_repository_books(repository);
  guint daily = 0;
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    if (book->daily_date != NULL) {
      daily++;
    }
  }
  g_assert_cmpuint(daily, ==, 1);
  f_repository_free(repository);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_daily_rename_no_duplicate(void) {
  /* Mirror of the Rust rename_book_does_not_create_duplicate test: a daily
   * book's identity is its logical date, never its visible title. Renaming
   * the title (however done) must not make create/open/backfill duplicate
   * it, and the renamed title must be preserved. */
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Renombrar", &error);
  g_assert_no_error(error);
  f_vault_free(vault);
  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);

  FBook *first = f_repository_daily_book(repository, "2026-10-29",
                                         "Europe/Madrid", "29/10/2026", &error);
  g_assert_no_error(error);
  char *id = g_strdup(first->id);

  /* Rename the visible title only (identity fields untouched). */
  FVault *vault2 = f_repository_vault(repository);
  FBook *loaded = f_vault_find_book(vault2, id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(loaded);
  g_free(loaded->title);
  loaded->title = g_strdup("Mi día");
  g_assert_true(f_book_save(vault2, loaded, &error));
  f_book_free(loaded);

  /* Reopen from disk and ask for the same logical day again. */
  f_repository_free(repository);
  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FBook *again = f_repository_daily_book(repository, "2026-10-29",
                                         "America/New_York", "10/29/2026",
                                         &error);
  g_assert_no_error(error);
  g_assert_cmpstr(again->id, ==, id);
  g_assert_cmpstr(again->title, ==, "Mi día");

  /* Backfill over the renamed day creates nothing. */
  GPtrArray *created = f_repository_backfill_daily(
      repository, "2026-10-28", "2026-10-30", "Europe/Madrid", "%F", &error);
  g_assert_no_error(error);
  g_assert_cmpuint(created->len, ==, 2); /* 28 and 30 only */
  g_ptr_array_unref(created);

  f_repository_free(repository);
  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  GPtrArray *books = f_repository_books(repository);
  guint on_29th = 0;
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    if (book->daily_date != NULL && strcmp(book->daily_date, "2026-10-29") == 0) {
      on_29th++;
    }
  }
  g_assert_cmpuint(on_29th, ==, 1);
  g_free(id);
  f_repository_free(repository);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_daily_backfill(void) {
  char *dir = make_tmpdir();
  GError *error = NULL;
  FVault *vault = f_vault_init(dir, "Retro", &error);
  g_assert_no_error(error);
  f_vault_free(vault);
  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);

  /* Pre-create the middle day; backfill must skip it, never duplicate. */
  FBook *middle = f_repository_daily_book(repository, "2026-03-29",
                                          "Europe/Madrid", "29/03/2026",
                                          &error);
  g_assert_no_error(error);
  (void)middle;

  GPtrArray *created = f_repository_backfill_daily(
      repository, "2026-03-28", "2026-03-30", "Europe/Madrid", "%F", &error);
  g_assert_no_error(error);
  g_assert_nonnull(created);
  g_assert_cmpuint(created->len, ==, 2); /* 28 and 30; 29 already existed */
  g_ptr_array_unref(created);

  /* Idempotent: a second run over the same range creates nothing. */
  created = f_repository_backfill_daily(repository, "2026-03-28", "2026-03-30",
                                        "Europe/Madrid", "%F", &error);
  g_assert_no_error(error);
  g_assert_cmpuint(created->len, ==, 0);
  g_ptr_array_unref(created);

  /* Invalid ranges are rejected. */
  created = f_repository_backfill_daily(repository, "2026-03-30", "2026-03-28",
                                        NULL, "%F", &error);
  g_assert_null(created);
  g_assert_nonnull(error);
  g_clear_error(&error);
  created = f_repository_backfill_daily(repository, "2026-02-31", "2026-03-01",
                                        NULL, "%F", &error);
  g_assert_null(created);
  g_assert_nonnull(error);
  g_clear_error(&error);

  /* Titles come from the pattern; exactly three daily books on disk. */
  f_repository_free(repository);
  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  GPtrArray *books = f_repository_books(repository);
  guint daily = 0;
  bool saw_28 = false, saw_30 = false;
  for (guint i = 0; i < books->len; i++) {
    FBook *book = g_ptr_array_index(books, i);
    if (book->daily_date != NULL) {
      daily++;
      saw_28 = saw_28 || strcmp(book->daily_date, "2026-03-28") == 0;
      saw_30 = saw_30 || strcmp(book->daily_date, "2026-03-30") == 0;
      if (strcmp(book->daily_date, "2026-03-28") == 0) {
        g_assert_cmpstr(book->title, ==, "2026-03-28");
        g_assert_cmpstr(book->daily_timezone, ==, "Europe/Madrid");
      }
    }
  }
  g_assert_cmpuint(daily, ==, 3);
  g_assert_true(saw_28 && saw_30);
  f_repository_free(repository);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void copy_tree(const char *from, const char *to) {
  GError *error = NULL;
  g_assert_true(f_ensure_dir(to, &error));
  g_assert_no_error(error);
  GDir *dir = g_dir_open(from, 0, &error);
  g_assert_no_error(error);
  g_assert_nonnull(dir);
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char *src = g_build_filename(from, name, NULL);
    char *dst = g_build_filename(to, name, NULL);
    if (g_file_test(src, G_FILE_TEST_IS_DIR)) {
      copy_tree(src, dst);
    } else {
      g_assert_true(f_copy_atomic(src, dst, &error));
      g_assert_no_error(error);
    }
    g_free(src);
    g_free(dst);
  }
  g_dir_close(dir);
}

static void test_rust_encrypted_vault_compatibility(void) {
  const char *fixture = g_getenv("FOLIO_ENCRYPTED_VAULT_FIXTURE");
  g_assert_nonnull(fixture);
  char *dir = make_tmpdir();
  char *target = g_build_filename(dir, "vault", NULL);
  copy_tree(fixture, target);

  GError *error = NULL;
  g_assert_null(f_repository_open_with_password(target, "incorrecta", &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  FRepository *repository =
      f_repository_open_with_password(target, "correcta", &error);
  g_assert_no_error(error);
  g_assert_nonnull(repository);
  g_assert_cmpuint(f_repository_books(repository)->len, ==, 1);
  FBook *book = g_ptr_array_index(f_repository_books(repository), 0);
  GPtrArray *notes = f_repository_notes(repository, book->id, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(notes->len, ==, 1);
  FNoteSummary *summary = g_ptr_array_index(notes, 0);
  char *note_id = g_strdup(summary->note_id);
  char *note_path = g_strdup(summary->path);
  char *book_id = g_strdup(book->id);
  g_ptr_array_unref(notes);

  FNote *note = f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  g_ptr_array_add(note->blocks, f_block_text("escrito por C"));
  g_assert_true(f_repository_save_note(repository, book_id, note, &error));
  g_assert_no_error(error);
  f_note_free(note);
  f_repository_free(repository);

  /* The note on disk must stay encrypted. */
  gsize length = 0;
  char *raw = f_read_file(note_path, &length, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(length, >, 9);
  g_assert_cmpmem(raw, 9, "FOLIOENC1", 9);
  g_assert_null(g_strstr_len(raw, (gssize)length, "escrito por C"));
  g_free(raw);

  /* Reopen and check the C-written block survives. */
  repository = f_repository_open_with_password(target, "correcta", &error);
  g_assert_no_error(error);
  note = f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  char *plain = f_note_plain_text(note);
  g_assert_nonnull(strstr(plain, "escrito por C"));
  g_free(plain);
  f_note_free(note);
  f_repository_free(repository);
  g_free(book_id);
  g_free(note_id);
  g_free(note_path);
  g_free(target);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/store/vault-init", test_vault_init_idempotent);
  g_test_add_func("/store/note-lifecycle", test_repository_note_lifecycle);
  g_test_add_func("/store/rejected-save-no-side-effects",
                  test_rejected_note_save_has_no_side_effects);
  g_test_add_func("/store/version-history-retained",
                  test_version_history_preserves_all_revisions);
  g_test_add_func("/store/lock", test_lock_is_exclusive);
  g_test_add_func("/store/daily", test_daily_book_is_unique);
  g_test_add_func("/store/daily-rename", test_daily_rename_no_duplicate);
  g_test_add_func("/store/daily-backfill", test_daily_backfill);
  g_test_add_func("/store/rust-encrypted-vault",
                  test_rust_encrypted_vault_compatibility);
  return g_test_run();
}
