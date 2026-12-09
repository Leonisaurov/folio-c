#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/model.h"
#include "store/vault.h"

typedef enum {
  F_EXPORT_MARKDOWN = 0,
  F_EXPORT_HTML,
  F_EXPORT_PDF,
} FExportFormat;

const char *f_export_extension(FExportFormat format);
const char *f_export_label(FExportFormat format);
bool f_export_parse_format(const char *text, FExportFormat *out);

/* Exports a note; media referenced by the note is copied next to the target as
 * "<name>_assets/". Returns false with a GError on I/O failures. */
bool f_export_note(FNote *note, FExportFormat format, const char *path,
                   FVault *vault, GError **error);
