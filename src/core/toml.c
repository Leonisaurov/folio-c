#include "toml.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void entry_free(FTomlEntry *entry) {
  if (entry == NULL) {
    return;
  }
  g_free(entry->section);
  g_free(entry->key);
  g_free(entry->text);
  if (entry->array != NULL) {
    g_ptr_array_unref(entry->array);
  }
  g_free(entry);
}

FToml *f_toml_new(void) {
  FToml *toml = g_new0(FToml, 1);
  toml->entries = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
  return toml;
}

void f_toml_free(FToml *toml) {
  if (toml == NULL) {
    return;
  }
  g_ptr_array_unref(toml->entries);
  g_free(toml);
}

static void split_dotted(const char *dotted, char **section, char **key) {
  const char *last = strrchr(dotted, '.');
  if (last == NULL) {
    *section = g_strdup("");
    *key = g_strdup(dotted);
  } else {
    *section = g_strndup(dotted, (gsize)(last - dotted));
    *key = g_strdup(last + 1);
  }
}

static FTomlEntry *find_entry(const FToml *toml, const char *dotted) {
  char *section = NULL;
  char *key = NULL;
  split_dotted(dotted, &section, &key);
  FTomlEntry *found = NULL;
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (strcmp(entry->section, section) == 0 && strcmp(entry->key, key) == 0) {
      found = entry;
    }
  }
  g_free(section);
  g_free(key);
  return found;
}

static void set_entry(FToml *toml, const char *dotted, FTomlEntry *replacement) {
  char *section = NULL;
  char *key = NULL;
  split_dotted(dotted, &section, &key);
  replacement->section = g_strdup(section);
  replacement->key = g_strdup(key);
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (strcmp(entry->section, section) == 0 && strcmp(entry->key, key) == 0) {
      g_ptr_array_index(toml->entries, i) = replacement;
      entry_free(entry);
      g_free(section);
      g_free(key);
      return;
    }
  }
  g_ptr_array_add(toml->entries, replacement);
  g_free(section);
  g_free(key);
}

/* ---------------------------------------------------------------- parsing */

static char *strip_comment(const char *line) {
  bool in_basic = false;
  bool in_literal = false;
  bool escaped = false;
  for (const char *p = line; *p != '\0'; p++) {
    if (in_basic) {
      if (escaped) {
        escaped = false;
      } else if (*p == '\\') {
        escaped = true;
      } else if (*p == '"') {
        in_basic = false;
      }
    } else if (in_literal) {
      if (*p == '\'') {
        in_literal = false;
      }
    } else if (*p == '"') {
      in_basic = true;
    } else if (*p == '\'') {
      in_literal = true;
    } else if (*p == '#') {
      return g_strndup(line, (gsize)(p - line));
    }
  }
  return g_strdup(line);
}

static int bracket_balance(const char *text) {
  int balance = 0;
  bool in_basic = false;
  bool in_literal = false;
  bool escaped = false;
  for (const char *p = text; *p != '\0'; p++) {
    if (in_basic) {
      if (escaped) {
        escaped = false;
      } else if (*p == '\\') {
        escaped = true;
      } else if (*p == '"') {
        in_basic = false;
      }
    } else if (in_literal) {
      if (*p == '\'') {
        in_literal = false;
      }
    } else if (*p == '"') {
      in_basic = true;
    } else if (*p == '\'') {
      in_literal = true;
    } else if (*p == '[') {
      balance++;
    } else if (*p == ']') {
      balance--;
    }
  }
  return balance;
}

static char *parse_basic_string(const char *text, GError **error) {
  GString *out = g_string_new(NULL);
  size_t length = strlen(text);
  if (length < 2 || text[0] != '"' || text[length - 1] != '"') {
    if (error != NULL && *error == NULL) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "cadena TOML mal formada: %s", text);
    }
    g_string_free(out, TRUE);
    return NULL;
  }
  for (size_t i = 1; i + 1 < length; i++) {
    char c = text[i];
    if (c != '\\') {
      g_string_append_c(out, c);
      continue;
    }
    i++;
    if (i + 1 > length - 1) {
      break;
    }
    switch (text[i]) {
      case 'n': g_string_append_c(out, '\n'); break;
      case 't': g_string_append_c(out, '\t'); break;
      case 'r': g_string_append_c(out, '\r'); break;
      case '"': g_string_append_c(out, '"'); break;
      case '\\': g_string_append_c(out, '\\'); break;
      case 'u': {
        if (i + 4 < length) {
          char hex[5] = {text[i + 1], text[i + 2], text[i + 3], text[i + 4], 0};
          gunichar ch = (gunichar)strtoul(hex, NULL, 16);
          char buffer[8] = {0};
          int written = g_unichar_to_utf8(ch, buffer);
          g_string_append_len(out, buffer, written);
          i += 4;
        }
        break;
      }
      default:
        g_string_append_c(out, text[i]);
        break;
    }
  }
  return g_string_free(out, FALSE);
}

static GPtrArray *parse_array(const char *text, GError **error) {
  GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
  const char *p = text;
  while (*p != '\0' && *p != '[') {
    p++;
  }
  if (*p == '[') {
    p++;
  }
  while (*p != '\0') {
    while (g_ascii_isspace(*p) || *p == ',') {
      p++;
    }
    if (*p == ']' || *p == '\0') {
      break;
    }
    if (*p == '"' || *p == '\'') {
      char quote = *p;
      const char *start = p;
      p++;
      bool escaped = false;
      while (*p != '\0') {
        if (quote == '"' && !escaped && *p == '\\') {
          escaped = true;
          p++;
          continue;
        }
        if (*p == quote && !escaped) {
          p++;
          break;
        }
        escaped = false;
        p++;
      }
      char *raw = g_strndup(start, (gsize)(p - start));
      char *value = quote == '"' ? parse_basic_string(raw, error)
                                 : g_strndup(raw + 1, strlen(raw) - 2);
      g_free(raw);
      if (value != NULL) {
        g_ptr_array_add(items, value);
      }
    } else {
      const char *start = p;
      while (*p != '\0' && *p != ',' && *p != ']') {
        p++;
      }
      char *raw = g_strndup(start, (gsize)(p - start));
      g_strstrip(raw);
      if (*raw != '\0') {
        g_ptr_array_add(items, raw);
      } else {
        g_free(raw);
      }
    }
  }
  return items;
}

static bool parse_number(const char *text, int64_t *integer, double *real,
                         bool *is_double) {
  char *clean = g_strdup(text);
  g_strstrip(clean);
  GString *compact = g_string_new(NULL);
  for (const char *p = clean; *p != '\0'; p++) {
    if (*p != '_') {
      g_string_append_c(compact, *p);
    }
  }
  g_free(clean);
  char *end = NULL;
  errno = 0;
  if (strchr(compact->str, '.') != NULL || strchr(compact->str, 'e') != NULL ||
      strchr(compact->str, 'E') != NULL || g_str_has_prefix(compact->str, "inf") ||
      g_str_has_prefix(compact->str, "nan")) {
    double value = g_ascii_strtod(compact->str, &end);
    bool ok = errno == 0 && end != compact->str && *end == '\0';
    if (ok && real != NULL) {
      *real = value;
    }
    if (ok && is_double != NULL) {
      *is_double = true;
    }
    g_string_free(compact, TRUE);
    return ok;
  }
  int64_t value = g_ascii_strtoll(compact->str, &end, 10);
  bool ok = errno == 0 && end != compact->str && *end == '\0';
  if (ok && integer != NULL) {
    *integer = value;
  }
  if (ok && is_double != NULL) {
    *is_double = false;
  }
  g_string_free(compact, TRUE);
  return ok;
}

FToml *f_toml_parse(const char *text, GError **error) {
  FToml *toml = f_toml_new();
  if (text == NULL) {
    return toml;
  }
  char **lines = g_strsplit(text, "\n", -1);
  char *section = g_strdup("");
  GHashTable *array_counts = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                   g_free, NULL);
  for (size_t i = 0; lines[i] != NULL; i++) {
    char *line = strip_comment(lines[i]);
    char *trimmed = g_strstrip(line);
    if (*trimmed == '\0') {
      g_free(line);
      continue;
    }
    if (*trimmed == '[') {
      char *end = strchr(trimmed, ']');
      if (end != NULL) {
        *end = '\0';
        char *name = g_strstrip(trimmed + 1);
        g_free(section);
        if (*name == '[') {
          /* [[array.of.tables]]: index each occurrence so values survive. */
          name++;
          int count = GPOINTER_TO_INT(g_hash_table_lookup(array_counts, name));
          g_hash_table_insert(array_counts, g_strdup(name),
                              GINT_TO_POINTER(count + 1));
          section = g_strdup_printf("%s.%d", name, count);
        } else {
          section = g_strdup(name);
          g_strstrip(section);
        }
      }
      g_free(line);
      continue;
    }
    char *equals = strchr(trimmed, '=');
    if (equals == NULL) {
      g_free(line);
      continue;
    }
    *equals = '\0';
    char *key = g_strstrip(trimmed);
    char *value = equals + 1;
    /* Multiline arrays: keep appending lines until brackets balance. */
    GString *joined = g_string_new(value);
    char **consumed = NULL;
    size_t consumed_count = 0;
    while (bracket_balance(joined->str) > 0 && lines[i + 1] != NULL) {
      i++;
      consumed = g_realloc(consumed, sizeof(char *) * (consumed_count + 1));
      consumed[consumed_count++] = lines[i];
      char *next = strip_comment(lines[i]);
      g_string_append_c(joined, '\n');
      g_string_append(joined, next);
      g_free(next);
    }
    (void)consumed;
    g_free(consumed);
    char *raw_value = g_strstrip(joined->str);

    FTomlEntry *entry = g_new0(FTomlEntry, 1);
    entry->section = g_strdup(section);
    entry->key = g_strdup(key);
    entry->kind = F_TOML_RAW;
    if (*raw_value == '"' || *raw_value == '\'') {
      if (*raw_value == '"') {
        char *parsed = parse_basic_string(raw_value, error);
        if (parsed != NULL) {
          entry->kind = F_TOML_STRING;
          entry->text = parsed;
        }
      } else {
        size_t length = strlen(raw_value);
        if (length >= 2 && raw_value[length - 1] == '\'') {
          entry->kind = F_TOML_STRING;
          entry->text = g_strndup(raw_value + 1, length - 2);
        }
      }
      if (entry->kind == F_TOML_RAW) {
        entry->text = g_strdup(raw_value);
      }
    } else if (strcmp(raw_value, "true") == 0 || strcmp(raw_value, "false") == 0) {
      entry->kind = F_TOML_BOOL;
      entry->boolean = strcmp(raw_value, "true") == 0;
    } else if (*raw_value == '[') {
      entry->kind = F_TOML_ARRAY;
      entry->array = parse_array(raw_value, error);
    } else {
      bool is_double = false;
      int64_t integer = 0;
      double real = 0;
      if (parse_number(raw_value, &integer, &real, &is_double)) {
        if (is_double) {
          entry->kind = F_TOML_DOUBLE;
          entry->real = real;
        } else {
          entry->kind = F_TOML_INT;
          entry->integer = integer;
        }
      } else {
        entry->text = g_strdup(raw_value);
      }
    }
    g_ptr_array_add(toml->entries, entry);
    g_string_free(joined, TRUE);
    g_free(line);
  }
  g_free(section);
  g_hash_table_unref(array_counts);
  g_strfreev(lines);
  return toml;
}

FToml *f_toml_parse_file(const char *path, GError **error) {
  char *text = NULL;
  GError *read_error = NULL;
  if (!g_file_get_contents(path, &text, NULL, &read_error)) {
    g_propagate_error(error, read_error);
    return NULL;
  }
  FToml *toml = f_toml_parse(text, error);
  g_free(text);
  return toml;
}

/* -------------------------------------------------------------- emitting */

static char *escape_string(const char *text) {
  GString *out = g_string_new(NULL);
  for (const char *p = text; *p != '\0'; p++) {
    switch (*p) {
      case '"': g_string_append(out, "\\\""); break;
      case '\\': g_string_append(out, "\\\\"); break;
      case '\n': g_string_append(out, "\\n"); break;
      case '\t': g_string_append(out, "\\t"); break;
      case '\r': g_string_append(out, "\\r"); break;
      default: g_string_append_c(out, *p); break;
    }
  }
  return g_string_free(out, FALSE);
}

static void emit_entry(GString *out, const FTomlEntry *entry) {
  g_string_append_printf(out, "%s = ", entry->key);
  switch (entry->kind) {
    case F_TOML_STRING: {
      char *escaped = escape_string(entry->text);
      g_string_append_printf(out, "\"%s\"", escaped);
      g_free(escaped);
      break;
    }
    case F_TOML_INT:
      g_string_append_printf(out, "%" G_GINT64_FORMAT, entry->integer);
      break;
    case F_TOML_DOUBLE: {
      char buffer[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_dtostr(buffer, sizeof buffer, entry->real);
      g_string_append(out, buffer);
      break;
    }
    case F_TOML_BOOL:
      g_string_append(out, entry->boolean ? "true" : "false");
      break;
    case F_TOML_ARRAY: {
      g_string_append_c(out, '[');
      for (guint i = 0; i < entry->array->len; i++) {
        if (i > 0) {
          g_string_append(out, ", ");
        }
        char *escaped = escape_string(g_ptr_array_index(entry->array, i));
        g_string_append_printf(out, "\"%s\"", escaped);
        g_free(escaped);
      }
      g_string_append_c(out, ']');
      break;
    }
    case F_TOML_RAW:
      g_string_append(out, entry->text == NULL ? "\"\"" : entry->text);
      break;
  }
  g_string_append_c(out, '\n');
}

char *f_toml_to_string(const FToml *toml) {
  GString *out = g_string_new(NULL);
  char *current_section = NULL;
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (g_strcmp0(current_section, entry->section) != 0) {
      if (current_section != NULL) {
        g_string_append_c(out, '\n');
      }
      g_free(current_section);
      current_section = g_strdup(entry->section);
      if (*entry->section != '\0') {
        g_string_append_printf(out, "[%s]\n", entry->section);
      }
    }
    emit_entry(out, entry);
  }
  g_free(current_section);
  return g_string_free(out, FALSE);
}

/* --------------------------------------------------------------- getters */

const char *f_toml_get_string(const FToml *toml, const char *dotted,
                             const char *fallback) {
  FTomlEntry *entry = toml == NULL ? NULL : find_entry(toml, dotted);
  if (entry == NULL) {
    return fallback;
  }
  switch (entry->kind) {
    case F_TOML_STRING:
    case F_TOML_RAW:
      return entry->text == NULL ? fallback : entry->text;
    case F_TOML_INT:
      return NULL; /* wrong type: caller uses the typed getter */
    default:
      return fallback;
  }
}

int64_t f_toml_get_int(const FToml *toml, const char *dotted, int64_t fallback) {
  FTomlEntry *entry = toml == NULL ? NULL : find_entry(toml, dotted);
  return entry != NULL && entry->kind == F_TOML_INT ? entry->integer : fallback;
}

double f_toml_get_double(const FToml *toml, const char *dotted,
                         double fallback) {
  FTomlEntry *entry = toml == NULL ? NULL : find_entry(toml, dotted);
  if (entry == NULL) {
    return fallback;
  }
  if (entry->kind == F_TOML_DOUBLE) {
    return entry->real;
  }
  if (entry->kind == F_TOML_INT) {
    return (double)entry->integer;
  }
  return fallback;
}

bool f_toml_get_bool(const FToml *toml, const char *dotted, bool fallback) {
  FTomlEntry *entry = toml == NULL ? NULL : find_entry(toml, dotted);
  return entry != NULL && entry->kind == F_TOML_BOOL ? entry->boolean : fallback;
}

GPtrArray *f_toml_get_array(const FToml *toml, const char *dotted) {
  FTomlEntry *entry = toml == NULL ? NULL : find_entry(toml, dotted);
  return entry != NULL && entry->kind == F_TOML_ARRAY ? entry->array : NULL;
}

bool f_toml_has(const FToml *toml, const char *dotted) {
  return toml != NULL && find_entry(toml, dotted) != NULL;
}

/* --------------------------------------------------------------- setters */

void f_toml_set_string(FToml *toml, const char *dotted, const char *value) {
  FTomlEntry *entry = g_new0(FTomlEntry, 1);
  entry->kind = F_TOML_STRING;
  entry->text = g_strdup(value == NULL ? "" : value);
  set_entry(toml, dotted, entry);
}

void f_toml_set_int(FToml *toml, const char *dotted, int64_t value) {
  FTomlEntry *entry = g_new0(FTomlEntry, 1);
  entry->kind = F_TOML_INT;
  entry->integer = value;
  set_entry(toml, dotted, entry);
}

void f_toml_set_bool(FToml *toml, const char *dotted, bool value) {
  FTomlEntry *entry = g_new0(FTomlEntry, 1);
  entry->kind = F_TOML_BOOL;
  entry->boolean = value;
  set_entry(toml, dotted, entry);
}

void f_toml_set_double(FToml *toml, const char *dotted, double value) {
  FTomlEntry *entry = g_new0(FTomlEntry, 1);
  entry->kind = F_TOML_DOUBLE;
  entry->real = value;
  set_entry(toml, dotted, entry);
}

void f_toml_remove(FToml *toml, const char *dotted) {
  char *section = NULL;
  char *key = NULL;
  split_dotted(dotted, &section, &key);
  for (guint i = 0; i < toml->entries->len; i++) {
    FTomlEntry *entry = g_ptr_array_index(toml->entries, i);
    if (strcmp(entry->section, section) == 0 && strcmp(entry->key, key) == 0) {
      g_ptr_array_remove_index(toml->entries, i);
      break;
    }
  }
  g_free(section);
  g_free(key);
}
