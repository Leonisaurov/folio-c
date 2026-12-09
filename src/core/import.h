#pragma once

#include "core/model.h"

/* Converts sanitized Markdown into a Folio note. The first heading, when
 * present, becomes the title. No HTML is executed: inline tags are mapped to
 * text marks and everything else stays literal. */
FNote *f_import_markdown(const char *text, const char *fallback_title);
