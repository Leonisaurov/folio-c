#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

/* Minimal TOML subset used by the vault, books and app configuration.
 * Supports: [sections], basic/literal strings, integers, floats, booleans,
 * arrays of scalars (single or multi-line) and comments. Unknown values are
 * preserved verbatim as RAW so a rewrite never loses user data. */

typedef enum {
  F_TOML_STRING = 0,
  F_TOML_INT,
  F_TOML_DOUBLE,
  F_TOML_BOOL,
  F_TOML_ARRAY,
  F_TOML_RAW,
} FTomlKind;

typedef struct {
  char *section;
  char *key;
  FTomlKind kind;
  char *text;      /* STRING, RAW */
  int64_t integer;
  double real;
  bool boolean;
  GPtrArray *array; /* char* */
} FTomlEntry;

typedef struct {
  GPtrArray *entries; /* FTomlEntry* */
} FToml;

FToml *f_toml_new(void);
FToml *f_toml_parse(const char *text, GError **error);
FToml *f_toml_parse_file(const char *path, GError **error);
char *f_toml_to_string(const FToml *toml);
void f_toml_free(FToml *toml);

const char *f_toml_get_string(const FToml *toml, const char *dotted,
                             const char *fallback);
int64_t f_toml_get_int(const FToml *toml, const char *dotted, int64_t fallback);
double f_toml_get_double(const FToml *toml, const char *dotted,
                         double fallback);
bool f_toml_get_bool(const FToml *toml, const char *dotted, bool fallback);
GPtrArray *f_toml_get_array(const FToml *toml, const char *dotted);
bool f_toml_has(const FToml *toml, const char *dotted);

void f_toml_set_string(FToml *toml, const char *dotted, const char *value);
void f_toml_set_int(FToml *toml, const char *dotted, int64_t value);
void f_toml_set_bool(FToml *toml, const char *dotted, bool value);
void f_toml_set_double(FToml *toml, const char *dotted, double value);
void f_toml_remove(FToml *toml, const char *dotted);
