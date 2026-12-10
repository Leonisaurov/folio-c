#include <glib.h>
#include <glib/gstdio.h>

#include "store/backup.h"
#include "store/vault.h"

/* Backups are snapshots of the on-disk vault: create, verify, detect
 * corruption, prune and restore into a new directory. */

static FVault *make_vault(char **dir_out) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-backup-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Backups", &error);
  g_assert_no_error(error);
  char *books = f_vault_books_dir(vault);
  char *note = g_build_filename(books, "nota.json", NULL);
  g_assert_true(g_file_set_contents(note, "{\"titulo\":\"hola\"}", -1, &error));
  g_assert_no_error(error);
  g_free(note);
  g_free(books);
  *dir_out = dir;
  return vault;
}

static void test_create_list_verify_restore(void) {
  GError *error = NULL;
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  char *backup = f_backup_create(vault, 7, &error);
  g_assert_no_error(error);
  g_assert_nonnull(backup);
  g_assert_true(f_backup_verify(vault, backup, &error));
  g_assert_no_error(error);

  GPtrArray *entries = f_backup_list(vault, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(entries->len, ==, 1);
  FBackupEntry *entry = g_ptr_array_index(entries, 0);
  g_assert_nonnull(entry->created_at);
  g_assert_cmpstr(entry->vault_id, ==, vault->id);
  /* vault.toml + the note. */
  g_assert_cmpuint(entry->file_count, >=, 2);
  g_ptr_array_unref(entries);

  /* Restore into a new directory and check the content survived. */
  char *target = g_build_filename(dir, "restaurado", NULL);
  guint restored = f_backup_restore(vault, backup, target, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(restored, >=, 2);
  char *restored_note = g_build_filename(target, "books", "nota.json", NULL);
  char *contents = NULL;
  g_assert_true(g_file_get_contents(restored_note, &contents, NULL, &error));
  g_assert_no_error(error);
  g_assert_nonnull(strstr(contents, "hola"));
  g_free(contents);
  g_free(restored_note);
  /* Never restores over an existing path. */
  g_assert_cmpuint(f_backup_restore(vault, backup, target, &error), ==, 0);
  g_assert_nonnull(error);
  g_clear_error(&error);
  g_free(target);

  /* Corruption is detected and blocks the restore. */
  char *copy = g_build_filename(backup, "books", "nota.json", NULL);
  g_assert_true(g_file_set_contents(copy, "corrupto", -1, NULL));
  g_assert_false(f_backup_verify(vault, backup, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);
  char *bad_target = g_build_filename(dir, "no-debe-existir", NULL);
  g_assert_cmpuint(f_backup_restore(vault, backup, bad_target, &error), ==, 0);
  g_assert_nonnull(error);
  g_clear_error(&error);
  g_assert_false(g_file_test(bad_target, G_FILE_TEST_EXISTS));
  g_free(bad_target);
  g_free(copy);

  g_free(backup);
  f_vault_free(vault);
  g_free(dir);
}

static void test_prune_keeps_newest(void) {
  GError *error = NULL;
  char *dir = NULL;
  FVault *vault = make_vault(&dir);
  /* created_at has second precision: separate the snapshots. */
  for (int i = 0; i < 3; i++) {
    char *backup = f_backup_create(vault, 2, &error);
    g_assert_no_error(error);
    g_free(backup);
    g_usleep(1100000);
  }
  GPtrArray *entries = f_backup_list(vault, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(entries->len, ==, 2);
  g_ptr_array_unref(entries);
  char *latest = f_backup_latest(vault, &error);
  g_assert_no_error(error);
  g_assert_nonnull(latest);
  g_assert_true(f_backup_verify(vault, latest, &error));
  g_assert_no_error(error);
  g_free(latest);
  f_vault_free(vault);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/backup/roundtrip", test_create_list_verify_restore);
  g_test_add_func("/backup/prune", test_prune_keeps_newest);
  return g_test_run();
}
