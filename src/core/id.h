#pragma once

#include <glib.h>
#include <stdbool.h>

/* Generates a UUIDv7 (time-ordered, RFC 9562) as a lowercase string.
 * Caller owns the returned string. */
char *f_id_new(void);

/* Validates the canonical 8-4-4-4-12 hex shape. */
bool f_id_is_valid(const char *id);

/* Short stable slug used for book folders ("a1b2c3"). */
char *f_id_short(const char *id);
