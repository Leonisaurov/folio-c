#pragma once

#include <glib.h>
#include <stdbool.h>

__extension__ typedef unsigned __int128 f_u128;

#define F_ORDER_KEY_LEN 12
#define F_ORDER_FIRST_KEY "V00000000000"

/* Fixed-length base62 fractional ordering keys, compatible with the Rust
 * implementation (alphabet 0-9A-Za-z, 12 chars, step 1e6). */

bool f_order_is_valid_key(const char *key);
char *f_order_encode(f_u128 value);
bool f_order_decode(const char *key, f_u128 *out);
char *f_order_key_between(const char *prev, const char *next);
char *f_order_key_after(const char *prev);
char *f_order_key_before(const char *next);
bool f_order_validate_sequence(const char *const *keys, GError **error);
