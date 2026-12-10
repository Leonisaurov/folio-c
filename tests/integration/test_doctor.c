#include <glib.h>
#include <glib/gstdio.h>

#include "core/model.h"
#include "store/doctor.h"
#include "store/repository.h"
#include "store/vault.h"

/* Recovery journal round-trip and corrupt-note quarantine. */

static void test_recovery_roundtrip(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-doctor-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Doctor", &error);
  g_assert_no_error(error);
  FNote *note = f_note_new("Borrador");
  g_ptr_array_add(note->blocks, f_block_text("texto recuperable"));
  g_assert_true(f_vault_write_recovery(vault, note, &error));
  g_assert_no_error(error);
  FNote *back = f_vault_read_recovery(vault, note->id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(back);
  g_assert_cmpstr(back->title, ==, "Borrador");
  char *plain = f_note_plain_text(back);
  g_assert_nonnull(strstr(plain, "recuperable"));
  g_free(plain);
  f_note_free(back);
  f_vault_clear_recovery(vault, note->id);
  g_assert_null(f_vault_read_recovery(vault, note->id, &error));
  g_clear_error(&error);
  f_note_free(note);
  f_vault_free(vault);
  g_free(dir);
}

static void test_quarantine_moves_corrupt(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-quarantine-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Cuarentena", &error);
  g_assert_no_error(error);
  FBook *book =
      f_vault_create_book(vault, "Libro", "manual", NULL, NULL, &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  char *notes_dir = f_book_notes_dir(book);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  g_assert_nonnull(repository);
  FNote *created =
      f_repository_create_note(repository, book_id, "Buena", &error);
  g_assert_no_error(error);
  f_note_free(created);
  char *corrupt =
      g_build_filename(notes_dir, "V99999999999_corrupta.json", NULL);
  g_assert_true(
      g_file_set_contents(corrupt, "{\"schema\":\"no\"}", -1, &error));
  g_assert_no_error(error);

  FDoctorReport *report =
      f_doctor_scan(f_repository_vault(repository), TRUE, &error);
  g_assert_no_error(error);
  g_assert_nonnull(report);
  g_assert_cmpuint(report->notes_ok, ==, 1);
  g_assert_cmpuint(report->corrupt, ==, 1);
  g_assert_cmpuint(report->quarantined->len, ==, 1);
  g_assert_false(g_file_test(corrupt, G_FILE_TEST_EXISTS));
  const char *moved = g_ptr_array_index(report->quarantined, 0);
  g_assert_true(g_file_test(moved, G_FILE_TEST_EXISTS));
  g_assert_nonnull(strstr(moved, "quarantine"));
  f_doctor_report_free(report);

  report = f_doctor_scan(f_repository_vault(repository), TRUE, &error);
  g_assert_no_error(error);
  g_assert_cmpuint(report->corrupt, ==, 0);
  f_doctor_report_free(report);

  g_free(corrupt);
  g_free(book_id);
  g_free(notes_dir);
  f_repository_free(repository);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/doctor/recovery", test_recovery_roundtrip);
  g_test_add_func("/doctor/quarantine", test_quarantine_moves_corrupt);
  return g_test_run();
}
