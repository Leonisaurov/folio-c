#include "doctor.h"

#include <string.h>

#include <glib/gstdio.h>

#include "atomic.h"
#include "core/id.h"
#include "core/time.h"

static char *recovery_path(FVault *vault, const char *note_id) {
  char *folio = f_vault_folio_dir(vault);
  char *dir = g_build_filename(folio, "recovery", NULL);
  g_free(folio);
  char *name = g_strdup_printf("%s.json", note_id);
  char *path = g_build_filename(dir, name, NULL);
  g_free(name);
  g_free(dir);
  return path;
}

bool f_vault_write_recovery(FVault *vault, const FNote *note, GError **error) {
  if (vault == NULL || note == NULL || note->id == NULL) {
    return false;
  }
  char *path = recovery_path(vault, note->id);
  char *dir = g_path_get_dirname(path);
  bool ok = f_ensure_dir(dir, error);
  g_free(dir);
  if (ok) {
    char *json = f_note_to_pretty_json(note);
    ok = json != NULL &&
         f_vault_write_bytes(vault, path, json, strlen(json), error);
    g_free(json);
  }
  g_free(path);
  return ok;
}

FNote *f_vault_read_recovery(FVault *vault, const char *note_id,
                             GError **error) {
  if (vault == NULL || note_id == NULL) {
    return NULL;
  }
  char *path = recovery_path(vault, note_id);
  gsize length = 0;
  char *bytes = f_vault_read_bytes(vault, path, &length, error);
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
      note = NULL;
    }
  }
  return note;
}

void f_vault_clear_recovery(FVault *vault, const char *note_id) {
  if (vault == NULL || note_id == NULL) {
    return;
  }
  char *path = recovery_path(vault, note_id);
  if (f_path_exists(path)) {
    g_unlink(path);
  }
  g_free(path);
}

/* ------------------------------------------------------------ doctor scan */

void f_doctor_report_free(FDoctorReport *report) {
  if (report == NULL) {
    return;
  }
  g_ptr_array_unref(report->quarantined);
  g_ptr_array_unref(report->orphan_tmps);
  g_free(report);
}

static void collect_tmps(const char *dir_path, GPtrArray *out) {
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  if (dir == NULL) {
    return;
  }
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    if (g_str_has_prefix(name, ".tmp-")) {
      g_ptr_array_add(out, g_build_filename(dir_path, name, NULL));
    }
  }
  g_dir_close(dir);
}

FDoctorReport *f_doctor_scan(FVault *vault, gboolean quarantine,
                             GError **error) {
  FDoctorReport *report = g_new0(FDoctorReport, 1);
  report->quarantined = g_ptr_array_new_with_free_func(g_free);
  report->orphan_tmps = g_ptr_array_new_with_free_func(g_free);
  char *folio = f_vault_folio_dir(vault);
  char *quarantine_dir = g_build_filename(folio, "quarantine", NULL);
  if (!f_ensure_dir(quarantine_dir, error)) {
    g_free(folio);
    g_free(quarantine_dir);
    f_doctor_report_free(report);
    return NULL;
  }
  collect_tmps(vault->root, report->orphan_tmps);
  collect_tmps(folio, report->orphan_tmps);
  GPtrArray *books = f_vault_list_books(vault, error);
  if (books == NULL) {
    g_free(folio);
    g_free(quarantine_dir);
    f_doctor_report_free(report);
    return NULL;
  }
  report->books = books->len;
  for (guint b = 0; b < books->len; b++) {
    FBook *book = g_ptr_array_index(books, b);
    char *notes_dir = f_book_notes_dir(book);
    collect_tmps(notes_dir, report->orphan_tmps);
    GDir *dir = g_dir_open(notes_dir, 0, NULL);
    if (dir != NULL) {
      const char *name = NULL;
      while ((name = g_dir_read_name(dir)) != NULL) {
        if (!g_str_has_suffix(name, ".json") || name[0] == '.') {
          continue;
        }
        char *path = g_build_filename(notes_dir, name, NULL);
        gsize length = 0;
        char *bytes = f_vault_read_bytes(vault, path, &length, NULL);
        FNote *note = NULL;
        if (bytes != NULL) {
          GError *local = NULL;
          note = f_note_parse(bytes, (gssize)length, &local);
          if (note != NULL && !f_note_validate(note, &local)) {
            f_note_free(note);
            note = NULL;
          }
          g_clear_error(&local);
          g_free(bytes);
        }
        if (note != NULL) {
          report->notes_ok++;
          f_note_free(note);
        } else {
          report->corrupt++;
          if (quarantine) {
            char *stamp = f_id_new();
            char *target_name = g_strdup_printf("%s-%s", stamp, name);
            g_free(stamp);
            char *target =
                g_build_filename(quarantine_dir, target_name, NULL);
            g_free(target_name);
            if (g_rename(path, target) == 0) {
              g_ptr_array_add(report->quarantined, target);
            } else {
              g_free(target);
            }
          }
        }
        g_free(path);
      }
      g_dir_close(dir);
    }
    g_free(notes_dir);
  }
  g_ptr_array_unref(books);
  g_free(folio);
  g_free(quarantine_dir);
  return report;
}
