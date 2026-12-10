#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/model.h"
#include "store/vault.h"

/* Recovery journal (autosave snapshots) and corrupt-note quarantine,
 * compatible with the original doctor module:
 * - snapshots live in `.folio/recovery/<note-id>.json` (encrypted with the
 *   vault when it is encrypted) and are cleared after a successful save;
 * - corrupt notes are moved (never deleted) to
 *   `.folio/quarantine/<id>-<filename>`. */

bool f_vault_write_recovery(FVault *vault, const FNote *note, GError **error);
FNote *f_vault_read_recovery(FVault *vault, const char *note_id,
                             GError **error);
void f_vault_clear_recovery(FVault *vault, const char *note_id);

/* Moves every note that does not parse/validate into the quarantine dir.
 * Returns the quarantined paths (char*, caller owns the array) and, through
 * counts, how many notes were OK. */
typedef struct {
  guint books;
  guint notes_ok;
  guint corrupt;
  GPtrArray *quarantined; /* char* full paths */
  GPtrArray *orphan_tmps; /* char* full paths */
} FDoctorReport;

void f_doctor_report_free(FDoctorReport *report);
FDoctorReport *f_doctor_scan(FVault *vault, gboolean quarantine,
                             GError **error);
