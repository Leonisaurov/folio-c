/* String helpers used across the C port. */
#pragma once

#include <glib.h>
#include <stddef.h>
#include <stdbool.h>

/* Duplicate a string, never returning NULL for NULL input. */
char *f_strdup(const char *text);

/* Trim ASCII/Unicode whitespace from both ends into a fresh string. */
char *f_strstrip(const char *text);

/* Replace every occurrence of `needle` with `replacement`. */
char *f_strreplace(const char *text, const char *needle, const char *replacement);

/* Parse a boolean using the TOML/JSON vocabulary. Returns -1 when invalid. */
int f_parse_bool(const char *text);

/* Clamp helper for doubles that handles NaN by returning `fallback`. */
double f_clamp(double value, double min, double max, double fallback);

/* Count UTF-8 code points (approximation: counts non-continuation bytes). */
size_t f_utf8_len(const char *text);

/* Byte offset of the `n`-th code point, or the string length. */
size_t f_utf8_offset(const char *text, size_t n);

/* Word count matching the Rust `split_whitespace().count()`. */
size_t f_word_count(const char *text);

/* Truncate to at most `chars` code points, appending `…` when cut. */
char *f_truncate_chars(const char *text, size_t chars);

gboolean f_strv_contains(const char *const *items, const char *value);

/* Growable NULL-terminated string vector. */
typedef struct {
  GPtrArray *items;
} FStrv;

void f_strv_init(FStrv *v);
void f_strv_push(FStrv *v, const char *text);       /* copies */
void f_strv_push_take(FStrv *v, char *text);        /* takes ownership */
bool f_strv_has(const FStrv *v, const char *text);
void f_strv_clear(FStrv *v);
const char *f_strv_get(const FStrv *v, size_t index);
size_t f_strv_len(const FStrv *v);
