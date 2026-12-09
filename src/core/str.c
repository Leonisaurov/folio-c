#include "str.h"

#include <math.h>
#include <string.h>

char *f_strdup(const char *text) {
  if (text == NULL) {
    return g_strdup("");
  }
  return g_strdup(text);
}

char *f_strstrip(const char *text) {
  if (text == NULL) {
    return g_strdup("");
  }
  char *copy = g_strdup(text);
  return g_strstrip(copy);
}

char *f_strreplace(const char *text, const char *needle, const char *replacement) {
  if (text == NULL || needle == NULL || *needle == '\0') {
    return f_strdup(text);
  }
  if (replacement == NULL) {
    replacement = "";
  }
  GString *out = g_string_new(NULL);
  const char *cursor = text;
  size_t needle_len = strlen(needle);
  const char *found = NULL;
  while ((found = strstr(cursor, needle)) != NULL) {
    g_string_append_len(out, cursor, (gssize)(found - cursor));
    g_string_append(out, replacement);
    cursor = found + needle_len;
  }
  g_string_append(out, cursor);
  return g_string_free(out, FALSE);
}

int f_parse_bool(const char *text) {
  if (text == NULL) {
    return -1;
  }
  if (g_ascii_strcasecmp(text, "true") == 0 || strcmp(text, "1") == 0 ||
      g_ascii_strcasecmp(text, "yes") == 0 || g_ascii_strcasecmp(text, "on") == 0) {
    return 1;
  }
  if (g_ascii_strcasecmp(text, "false") == 0 || strcmp(text, "0") == 0 ||
      g_ascii_strcasecmp(text, "no") == 0 || g_ascii_strcasecmp(text, "off") == 0) {
    return 0;
  }
  return -1;
}

double f_clamp(double value, double min, double max, double fallback) {
  if (isnan(value)) {
    return fallback;
  }
  if (value < min) {
    return min;
  }
  if (value > max) {
    return max;
  }
  return value;
}

size_t f_utf8_len(const char *text) {
  if (text == NULL) {
    return 0;
  }
  size_t count = 0;
  for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
    if ((*p & 0xC0) != 0x80) {
      count++;
    }
  }
  return count;
}

size_t f_utf8_offset(const char *text, size_t n) {
  if (text == NULL) {
    return 0;
  }
  size_t count = 0;
  size_t index = 0;
  while (text[index] != '\0') {
    if (count == n) {
      return index;
    }
    if (((unsigned char)text[index] & 0xC0) != 0x80) {
      count++;
    }
    index++;
  }
  return index;
}

size_t f_word_count(const char *text) {
  if (text == NULL) {
    return 0;
  }
  size_t count = 0;
  bool in_word = false;
  for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
    if (g_ascii_isspace((char)*p)) {
      in_word = false;
    } else if (!in_word) {
      in_word = true;
      count++;
    }
  }
  return count;
}

char *f_truncate_chars(const char *text, size_t chars) {
  if (text == NULL) {
    return g_strdup("");
  }
  size_t total = f_utf8_len(text);
  if (total <= chars) {
    return g_strdup(text);
  }
  size_t offset = f_utf8_offset(text, chars);
  GString *out = g_string_new_len(text, (gssize)offset);
  g_string_append(out, "…");
  return g_string_free(out, FALSE);
}

gboolean f_strv_contains(const char *const *items, const char *value) {
  if (items == NULL || value == NULL) {
    return FALSE;
  }
  for (size_t i = 0; items[i] != NULL; i++) {
    if (strcmp(items[i], value) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

void f_strv_init(FStrv *v) {
  v->items = g_ptr_array_new_with_free_func(g_free);
}

void f_strv_push(FStrv *v, const char *text) {
  g_ptr_array_add(v->items, g_strdup(text));
}

void f_strv_push_take(FStrv *v, char *text) {
  g_ptr_array_add(v->items, text);
}

bool f_strv_has(const FStrv *v, const char *text) {
  for (guint i = 0; i < v->items->len; i++) {
    if (strcmp(g_ptr_array_index(v->items, i), text) == 0) {
      return true;
    }
  }
  return false;
}

void f_strv_clear(FStrv *v) {
  g_ptr_array_set_size(v->items, 0);
}

const char *f_strv_get(const FStrv *v, size_t index) {
  if (index >= v->items->len) {
    return NULL;
  }
  return g_ptr_array_index(v->items, index);
}

size_t f_strv_len(const FStrv *v) {
  return v->items->len;
}
