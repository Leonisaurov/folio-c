#include "model.h"

#include <math.h>
#include <string.h>

#include "id.h"
#include "str.h"
#include "time.h"

static FBlock *block_from_json(json_object *object);
static json_object *block_to_json(const FBlock *block);

const char *const F_PARAGRAPH_STYLES[] = {
    "body", "h1", "h2", "h3", "quote", "code",
    "list_item", "ordered_list_item", "checklist_item", NULL};

const char *const F_TEXT_MARKS[] = {
    "bold", "italic", "underline", "strikethrough", "code",
    "highlight", "superscript", "subscript", NULL};

const char *const F_KNOWN_BLOCK_KINDS[] = {
    "text", "table", "image", "file", "audio", "video", "web", "drawing",
    "plugin", NULL};

/* ------------------------------------------------------- JSON utilities */

json_object *f_json_parse(const char *bytes, gssize length, GError **error) {
  if (bytes == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "JSON vacío");
    return NULL;
  }
  struct json_tokener *tok = json_tokener_new();
  json_tokener_set_flags(tok, JSON_TOKENER_STRICT);
  json_object *object =
      json_tokener_parse_ex(tok, bytes, length < 0 ? (int)strlen(bytes) : (int)length);
  enum json_tokener_error jerr = json_tokener_get_error(tok);
  json_tokener_free(tok);
  if (jerr != json_tokener_success || object == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "JSON inválido: %s",
                json_tokener_error_desc(jerr));
    if (object != NULL) {
      json_object_put(object);
    }
    return NULL;
  }
  return object;
}

char *f_json_to_pretty(json_object *object) {
  if (object == NULL) {
    return g_strdup("{}");
  }
  const char *text = json_object_to_json_string_ext(
      object, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED |
                  JSON_C_TO_STRING_NOSLASHESCAPE);
  size_t length = strlen(text);
  /* json-c omits the trailing newline; files in the vault end with one. */
  char *out = g_malloc(length + 2);
  memcpy(out, text, length);
  out[length] = '\n';
  out[length + 1] = '\0';
  return out;
}

const char *f_json_string(json_object *object, const char *key,
                          const char *fallback) {
  json_object *value = NULL;
  if (object == NULL || !json_object_object_get_ex(object, key, &value) ||
      value == NULL || json_object_is_type(value, json_type_null)) {
    return fallback;
  }
  const char *text = json_object_get_string(value);
  return text == NULL ? fallback : text;
}

double f_json_double(json_object *object, const char *key, double fallback) {
  json_object *value = NULL;
  if (object == NULL || !json_object_object_get_ex(object, key, &value) ||
      value == NULL) {
    return fallback;
  }
  if (!json_object_is_type(value, json_type_double) &&
      !json_object_is_type(value, json_type_int)) {
    return fallback;
  }
  return json_object_get_double(value);
}

gint64 f_json_int64(json_object *object, const char *key, gint64 fallback) {
  json_object *value = NULL;
  if (object == NULL || !json_object_object_get_ex(object, key, &value) ||
      value == NULL ||
      !json_object_is_type(value, json_type_int)) {
    return fallback;
  }
  return json_object_get_int64(value);
}

guint64 f_json_uint64(json_object *object, const char *key, guint64 fallback) {
  gint64 value = f_json_int64(object, key, -1);
  return value < 0 ? fallback : (guint64)value;
}

bool f_json_bool(json_object *object, const char *key, bool fallback) {
  json_object *value = NULL;
  if (object == NULL || !json_object_object_get_ex(object, key, &value) ||
      value == NULL || !json_object_is_type(value, json_type_boolean)) {
    return fallback;
  }
  return json_object_get_boolean(value) != 0;
}

static json_object *jvalue(json_object *object, const char *key) {
  json_object *value = NULL;
  if (object == NULL || !json_object_object_get_ex(object, key, &value)) {
    return NULL;
  }
  return value;
}

static char *jdup_string(json_object *object, const char *key,
                         const char *fallback) {
  json_object *value = jvalue(object, key);
  if (value == NULL || !json_object_is_type(value, json_type_string)) {
    return fallback == NULL ? NULL : g_strdup(fallback);
  }
  return g_strdup(json_object_get_string(value));
}

static void jset_string(json_object *object, const char *key, const char *text) {
  json_object_object_add(object, key,
                         json_object_new_string(text == NULL ? "" : text));
}

/* Optional string without skip: always present, null when absent. */
static void jset_opt_string(json_object *object, const char *key,
                            const char *text) {
  if (text == NULL) {
    json_object_object_add(object, key, NULL);
  } else {
    jset_string(object, key, text);
  }
}

/* Optional string with skip_serializing_if: omitted when absent. */
static void jset_skip_string(json_object *object, const char *key,
                             const char *text) {
  if (text != NULL) {
    jset_string(object, key, text);
  }
}

static json_object *extra_fields(json_object *object,
                                 const char *const *known) {
  json_object *extra = json_object_new_object();
  if (object == NULL) {
    return extra;
  }
  json_object_object_foreach(object, key, value) {
    bool is_known = false;
    for (const char *const *k = known; k != NULL && *k != NULL; k++) {
      if (strcmp(key, *k) == 0) {
        is_known = true;
        break;
      }
    }
    if (!is_known) {
      json_object_object_add(extra, key, json_object_get(value));
    }
  }
  return extra;
}

static void merge_extra(json_object *target, json_object *extra) {
  if (target == NULL || extra == NULL ||
      !json_object_is_type(extra, json_type_object)) {
    return;
  }
  json_object_object_foreach(extra, key, value) {
    json_object_object_add(target, key, json_object_get(value));
  }
}

static GPtrArray *string_array_from_json(json_object *array) {
  GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
  if (array == NULL || !json_object_is_type(array, json_type_array)) {
    return items;
  }
  size_t length = json_object_array_length(array);
  for (size_t i = 0; i < length; i++) {
    json_object *value = json_object_array_get_idx(array, i);
    if (value != NULL && json_object_is_type(value, json_type_string)) {
      g_ptr_array_add(items, g_strdup(json_object_get_string(value)));
    }
  }
  return items;
}

static json_object *string_array_to_json(GPtrArray *items) {
  json_object *array = json_object_new_array();
  if (items != NULL) {
    for (guint i = 0; i < items->len; i++) {
      json_object_array_add(array,
                            json_object_new_string(g_ptr_array_index(items, i)));
    }
  }
  return array;
}

/* ----------------------------------------------------------------- spans */

static const char *const SPAN_KEYS[] = {"text", "marks", "link", "color", NULL};

FSpan *f_span_new(const char *text) {
  FSpan *span = g_new0(FSpan, 1);
  span->text = f_strdup(text);
  span->marks = g_ptr_array_new_with_free_func(g_free);
  span->extra = json_object_new_object();
  return span;
}

FSpan *f_span_marked(const char *text, const char *const *marks) {
  FSpan *span = f_span_new(text);
  for (const char *const *mark = marks; mark != NULL && *mark != NULL; mark++) {
    g_ptr_array_add(span->marks, g_strdup(*mark));
  }
  return span;
}

FSpan *f_span_copy(const FSpan *span) {
  FSpan *copy = f_span_new(span->text);
  for (guint i = 0; i < span->marks->len; i++) {
    g_ptr_array_add(copy->marks,
                    g_strdup(g_ptr_array_index(span->marks, i)));
  }
  g_free(copy->link);
  copy->link = span->link == NULL ? NULL : g_strdup(span->link);
  g_free(copy->color);
  copy->color = span->color == NULL ? NULL : g_strdup(span->color);
  json_object_put(copy->extra);
  copy->extra = json_object_get(span->extra);
  return copy;
}

void f_span_free(FSpan *span) {
  if (span == NULL) {
    return;
  }
  g_free(span->text);
  g_ptr_array_unref(span->marks);
  g_free(span->link);
  g_free(span->color);
  json_object_put(span->extra);
  g_free(span);
}

static FSpan *span_from_json(json_object *object) {
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return f_span_new("");
  }
  FSpan *span = g_new0(FSpan, 1);
  span->text = jdup_string(object, "text", "");
  span->marks = string_array_from_json(jvalue(object, "marks"));
  span->link = jdup_string(object, "link", NULL);
  span->color = jdup_string(object, "color", NULL);
  span->extra = extra_fields(object, SPAN_KEYS);
  return span;
}

static json_object *span_to_json(const FSpan *span) {
  json_object *object = json_object_new_object();
  merge_extra(object, span->extra);
  jset_string(object, "text", span->text);
  json_object_object_add(object, "marks",
                         string_array_to_json(span->marks));
  jset_skip_string(object, "link", span->link);
  jset_skip_string(object, "color", span->color);
  return object;
}

/* ------------------------------------------------------------ paragraphs */

static const char *const PARAGRAPH_KEYS[] = {"style", "align", "indent",
                                             "checked", "lang", "spans", NULL};

FParagraph *f_paragraph_body(const char *text) {
  FParagraph *paragraph = g_new0(FParagraph, 1);
  paragraph->style = g_strdup("body");
  paragraph->align = g_strdup("left");
  paragraph->checked = -1;
  paragraph->spans = g_ptr_array_new_with_free_func((GDestroyNotify)f_span_free);
  paragraph->extra = json_object_new_object();
  g_ptr_array_add(paragraph->spans, f_span_new(text));
  return paragraph;
}

FParagraph *f_paragraph_styled(const char *style, const char *text) {
  FParagraph *paragraph = f_paragraph_body(text);
  g_free(paragraph->style);
  paragraph->style = f_strdup(style);
  return paragraph;
}

char *f_paragraph_plain_text(const FParagraph *paragraph) {
  GString *out = g_string_new(NULL);
  if (paragraph != NULL) {
    for (guint i = 0; i < paragraph->spans->len; i++) {
      FSpan *span = g_ptr_array_index(paragraph->spans, i);
      g_string_append(out, span->text);
    }
  }
  return g_string_free(out, FALSE);
}

void f_paragraph_free(FParagraph *paragraph) {
  if (paragraph == NULL) {
    return;
  }
  g_free(paragraph->style);
  g_free(paragraph->align);
  g_free(paragraph->lang);
  g_ptr_array_unref(paragraph->spans);
  json_object_put(paragraph->extra);
  g_free(paragraph);
}

static FParagraph *paragraph_from_json(json_object *object) {
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return f_paragraph_body("");
  }
  FParagraph *paragraph = g_new0(FParagraph, 1);
  paragraph->style = jdup_string(object, "style", "body");
  paragraph->align = jdup_string(object, "align", "left");
  paragraph->indent =
      (guint8)f_json_int64(object, "indent", 0);
  json_object *checked = jvalue(object, "checked");
  paragraph->checked = checked != NULL &&
                                json_object_is_type(checked, json_type_boolean)
                            ? (json_object_get_boolean(checked) ? 1 : 0)
                            : -1;
  paragraph->lang = jdup_string(object, "lang", NULL);
  paragraph->spans = g_ptr_array_new_with_free_func((GDestroyNotify)f_span_free);
  json_object *spans = jvalue(object, "spans");
  if (spans != NULL && json_object_is_type(spans, json_type_array)) {
    size_t length = json_object_array_length(spans);
    for (size_t i = 0; i < length; i++) {
      g_ptr_array_add(paragraph->spans,
                      span_from_json(json_object_array_get_idx(spans, i)));
    }
  }
  paragraph->extra = extra_fields(object, PARAGRAPH_KEYS);
  return paragraph;
}

static json_object *paragraph_to_json(const FParagraph *paragraph) {
  json_object *object = json_object_new_object();
  merge_extra(object, paragraph->extra);
  jset_string(object, "style", paragraph->style);
  jset_string(object, "align", paragraph->align);
  json_object_object_add(object, "indent",
                         json_object_new_int((int32_t)paragraph->indent));
  if (paragraph->checked < 0) {
    json_object_object_add(object, "checked", NULL);
  } else {
    json_object_object_add(
        object, "checked",
        json_object_new_boolean(paragraph->checked != 0));
  }
  jset_opt_string(object, "lang", paragraph->lang);
  json_object *spans = json_object_new_array();
  for (guint i = 0; i < paragraph->spans->len; i++) {
    json_object_array_add(
        spans, span_to_json(g_ptr_array_index(paragraph->spans, i)));
  }
  json_object_object_add(object, "spans", spans);
  return object;
}

/* ------------------------------------------------------------ text block */

static const char *const TEXT_KEYS[] = {"paragraphs", NULL};

char *f_text_content_plain_text(const FTextContent *content) {
  GString *out = g_string_new(NULL);
  if (content != NULL) {
    for (guint i = 0; i < content->paragraphs->len; i++) {
      if (i > 0) {
        g_string_append_c(out, '\n');
      }
      char *text =
          f_paragraph_plain_text(g_ptr_array_index(content->paragraphs, i));
      g_string_append(out, text);
      g_free(text);
    }
  }
  return g_string_free(out, FALSE);
}

void f_text_content_free(FTextContent *content) {
  if (content == NULL) {
    return;
  }
  g_ptr_array_unref(content->paragraphs);
  json_object_put(content->extra);
}

static void text_content_from_json(FTextContent *content, json_object *object) {
  content->paragraphs =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_paragraph_free);
  content->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  json_object *paragraphs = jvalue(object, "paragraphs");
  if (paragraphs != NULL && json_object_is_type(paragraphs, json_type_array)) {
    size_t length = json_object_array_length(paragraphs);
    for (size_t i = 0; i < length; i++) {
      g_ptr_array_add(content->paragraphs,
                      paragraph_from_json(json_object_array_get_idx(paragraphs, i)));
    }
  }
  json_object_put(content->extra);
  content->extra = extra_fields(object, TEXT_KEYS);
}

static json_object *text_content_to_json(const FTextContent *content) {
  json_object *object = json_object_new_object();
  merge_extra(object, content->extra);
  json_object *paragraphs = json_object_new_array();
  for (guint i = 0; i < content->paragraphs->len; i++) {
    json_object_array_add(
        paragraphs,
        paragraph_to_json(g_ptr_array_index(content->paragraphs, i)));
  }
  json_object_object_add(object, "paragraphs", paragraphs);
  return object;
}

/* ---------------------------------------------------------------- tables */

static const char *const TABLE_KEYS[] = {"rows", "cols", "header", "widths",
                                         "cells", NULL};
static const char *const CELL_KEYS[] = {"row", "col", "paragraphs", NULL};

static void table_cell_free(FTableCell *cell);

FTableContent *f_table_new(guint32 rows, guint32 cols) {
  FTableContent *table = g_new0(FTableContent, 1);
  table->rows = rows;
  table->cols = cols;
  table->header = true;
  table->widths = g_array_new(FALSE, FALSE, sizeof(double));
  for (guint32 i = 0; i < cols; i++) {
    double width = 180.0;
    g_array_append_val(table->widths, width);
  }
  table->cells =
      g_ptr_array_new_with_free_func((GDestroyNotify)table_cell_free);
  table->extra = json_object_new_object();
  return table;
}

FTableCell *f_table_cell(const FTableContent *table, guint32 row, guint32 col) {
  if (table == NULL) {
    return NULL;
  }
  for (guint i = 0; i < table->cells->len; i++) {
    FTableCell *cell = g_ptr_array_index(table->cells, i);
    if (cell->row == row && cell->col == col) {
      return cell;
    }
  }
  return NULL;
}

void f_table_set_cell(FTableContent *table, guint32 row, guint32 col,
                      const char *text) {
  if (table == NULL || row >= table->rows || col >= table->cols) {
    return;
  }
  FTableCell *cell = f_table_cell(table, row, col);
  if (cell == NULL) {
    cell = g_new0(FTableCell, 1);
    cell->row = row;
    cell->col = col;
    cell->paragraphs =
        g_ptr_array_new_with_free_func((GDestroyNotify)f_paragraph_free);
    cell->extra = json_object_new_object();
    g_ptr_array_add(table->cells, cell);
  } else {
    g_ptr_array_set_size(cell->paragraphs, 0);
  }
  g_ptr_array_add(cell->paragraphs, f_paragraph_body(text));
}

char *f_table_plain_text(const FTableContent *table) {
  GString *out = g_string_new(NULL);
  if (table != NULL) {
    for (guint32 row = 0; row < table->rows; row++) {
      for (guint32 col = 0; col < table->cols; col++) {
        FTableCell *cell = f_table_cell(table, row, col);
        if (cell != NULL) {
          for (guint i = 0; i < cell->paragraphs->len; i++) {
            char *text = f_paragraph_plain_text(
                g_ptr_array_index(cell->paragraphs, i));
            g_string_append(out, text);
            g_free(text);
          }
          g_string_append_c(out, '\t');
        }
      }
      g_string_append_c(out, '\n');
    }
  }
  return g_string_free(out, FALSE);
}

static void table_cell_free(FTableCell *cell) {
  if (cell == NULL) {
    return;
  }
  g_ptr_array_unref(cell->paragraphs);
  json_object_put(cell->extra);
  g_free(cell);
}

void f_table_free(FTableContent *table) {
  if (table == NULL) {
    return;
  }
  g_array_unref(table->widths);
  g_ptr_array_unref(table->cells);
  json_object_put(table->extra);
}

static void table_from_json(FTableContent *table, json_object *object) {
  table->rows = (guint32)f_json_uint64(object, "rows", 0);
  table->cols = (guint32)f_json_uint64(object, "cols", 0);
  table->header = f_json_bool(object, "header", false);
  table->widths = g_array_new(FALSE, FALSE, sizeof(double));
  json_object *widths = jvalue(object, "widths");
  if (widths != NULL && json_object_is_type(widths, json_type_array)) {
    size_t length = json_object_array_length(widths);
    for (size_t i = 0; i < length; i++) {
      json_object *item = json_object_array_get_idx(widths, i);
      double width = item != NULL ? json_object_get_double(item) : 180.0;
      g_array_append_val(table->widths, width);
    }
  }
  table->cells =
      g_ptr_array_new_with_free_func((GDestroyNotify)table_cell_free);
  json_object *cells = jvalue(object, "cells");
  if (cells != NULL && json_object_is_type(cells, json_type_array)) {
    size_t length = json_object_array_length(cells);
    for (size_t i = 0; i < length; i++) {
      json_object *item = json_object_array_get_idx(cells, i);
      if (item == NULL || !json_object_is_type(item, json_type_object)) {
        continue;
      }
      FTableCell *cell = g_new0(FTableCell, 1);
      cell->row = (guint32)f_json_uint64(item, "row", 0);
      cell->col = (guint32)f_json_uint64(item, "col", 0);
      cell->paragraphs =
          g_ptr_array_new_with_free_func((GDestroyNotify)f_paragraph_free);
      json_object *paragraphs = jvalue(item, "paragraphs");
      if (paragraphs != NULL && json_object_is_type(paragraphs, json_type_array)) {
        size_t count = json_object_array_length(paragraphs);
        for (size_t p = 0; p < count; p++) {
          g_ptr_array_add(
              cell->paragraphs,
              paragraph_from_json(json_object_array_get_idx(paragraphs, p)));
        }
      }
      cell->extra = extra_fields(item, CELL_KEYS);
      g_ptr_array_add(table->cells, cell);
    }
  }
  table->extra = extra_fields(object, TABLE_KEYS);
}

static json_object *table_to_json(const FTableContent *table) {
  json_object *object = json_object_new_object();
  merge_extra(object, table->extra);
  json_object_object_add(object, "rows",
                         json_object_new_int64(table->rows));
  json_object_object_add(object, "cols",
                         json_object_new_int64(table->cols));
  json_object_object_add(object, "header",
                         json_object_new_boolean(table->header));
  json_object *widths = json_object_new_array();
  for (guint i = 0; i < table->widths->len; i++) {
    double width = g_array_index(table->widths, double, i);
    json_object_array_add(widths, json_object_new_double(width));
  }
  json_object_object_add(object, "widths", widths);
  json_object *cells = json_object_new_array();
  for (guint i = 0; i < table->cells->len; i++) {
    FTableCell *cell = g_ptr_array_index(table->cells, i);
    json_object *item = json_object_new_object();
    merge_extra(item, cell->extra);
    json_object_object_add(item, "row", json_object_new_int64(cell->row));
    json_object_object_add(item, "col", json_object_new_int64(cell->col));
    json_object *paragraphs = json_object_new_array();
    for (guint p = 0; p < cell->paragraphs->len; p++) {
      json_object_array_add(
          paragraphs,
          paragraph_to_json(g_ptr_array_index(cell->paragraphs, p)));
    }
    json_object_object_add(item, "paragraphs", paragraphs);
    json_object_array_add(cells, item);
  }
  json_object_object_add(object, "cells", cells);
  return object;
}

/* ----------------------------------------------------------------- media */

static const char *const IMAGE_KEYS[] = {"asset", "caption", "alt", "width",
                                         "height", "external_path", NULL};
static const char *const FILE_KEYS[] = {"asset", "name", "mime", "size", NULL};
static const char *const AUDIO_KEYS[] = {"asset", "title", "duration_ms",
                                         "peaks", NULL};
static const char *const VIDEO_KEYS[] = {"asset", "title", "duration_ms",
                                         "poster", NULL};
static const char *const WEB_KEYS[] = {"url", "mode", "title", "description",
                                       "favicon", "image", "fetched_at", NULL};
static const char *const DRAWING_KEYS[] = {"version", "width", "height",
                                           "background", "strokes", NULL};
static const char *const STROKE_KEYS[] = {"tool", "color", "width", "points",
                                          NULL};
static const char *const PLUGIN_KEYS[] = {"plugin", "block", "schema", "state",
                                          "height", NULL};

static void media_extra_free(json_object *extra) {
  if (extra != NULL) {
    json_object_put(extra);
  }
}

static void image_free(FImageContent *image) {
  g_free(image->asset);
  g_free(image->caption);
  g_free(image->alt);
  g_free(image->external_path);
  media_extra_free(image->extra);
}

static void image_from_json(FImageContent *image, json_object *object) {
  *image = (FImageContent){0};
  image->asset = g_strdup("");
  image->caption = g_strdup("");
  image->alt = g_strdup("");
  image->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(image->asset);
  g_free(image->caption);
  g_free(image->alt);
  json_object_put(image->extra);
  image->asset = jdup_string(object, "asset", "");
  image->caption = jdup_string(object, "caption", "");
  image->alt = jdup_string(object, "alt", "");
  json_object *width = jvalue(object, "width");
  image->has_width = width != NULL && json_object_is_type(width, json_type_double);
  image->width = image->has_width ? json_object_get_double(width) : 0;
  json_object *height = jvalue(object, "height");
  image->has_height =
      height != NULL && json_object_is_type(height, json_type_double);
  image->height = image->has_height ? json_object_get_double(height) : 0;
  image->external_path = jdup_string(object, "external_path", NULL);
  image->extra = extra_fields(object, IMAGE_KEYS);
}

static json_object *image_to_json(const FImageContent *image) {
  json_object *object = json_object_new_object();
  merge_extra(object, image->extra);
  jset_string(object, "asset", image->asset);
  jset_string(object, "caption", image->caption);
  jset_string(object, "alt", image->alt);
  if (image->has_width) {
    json_object_object_add(object, "width",
                           json_object_new_double(image->width));
  } else {
    json_object_object_add(object, "width", NULL);
  }
  if (image->has_height) {
    json_object_object_add(object, "height",
                           json_object_new_double(image->height));
  } else {
    json_object_object_add(object, "height", NULL);
  }
  jset_skip_string(object, "external_path", image->external_path);
  return object;
}

static void file_free(FFileContent *file) {
  g_free(file->asset);
  g_free(file->name);
  g_free(file->mime);
  media_extra_free(file->extra);
}

static void file_from_json(FFileContent *file, json_object *object) {
  *file = (FFileContent){0};
  file->asset = g_strdup("");
  file->name = g_strdup("");
  file->mime = g_strdup("");
  file->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(file->asset);
  g_free(file->name);
  g_free(file->mime);
  json_object_put(file->extra);
  file->asset = jdup_string(object, "asset", "");
  file->name = jdup_string(object, "name", "");
  file->mime = jdup_string(object, "mime", "");
  file->size = f_json_uint64(object, "size", 0);
  file->extra = extra_fields(object, FILE_KEYS);
}

static json_object *file_to_json(const FFileContent *file) {
  json_object *object = json_object_new_object();
  merge_extra(object, file->extra);
  jset_string(object, "asset", file->asset);
  jset_string(object, "name", file->name);
  jset_string(object, "mime", file->mime);
  json_object_object_add(object, "size",
                         json_object_new_int64((int64_t)file->size));
  return object;
}

static void audio_free(FAudioContent *audio) {
  g_free(audio->asset);
  g_free(audio->title);
  g_free(audio->peaks);
  media_extra_free(audio->extra);
}

static void audio_from_json(FAudioContent *audio, json_object *object) {
  *audio = (FAudioContent){0};
  audio->asset = g_strdup("");
  audio->title = g_strdup("");
  audio->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(audio->asset);
  g_free(audio->title);
  json_object_put(audio->extra);
  audio->asset = jdup_string(object, "asset", "");
  audio->title = jdup_string(object, "title", "");
  audio->duration_ms = f_json_uint64(object, "duration_ms", 0);
  audio->peaks = jdup_string(object, "peaks", NULL);
  audio->extra = extra_fields(object, AUDIO_KEYS);
}

static json_object *audio_to_json(const FAudioContent *audio) {
  json_object *object = json_object_new_object();
  merge_extra(object, audio->extra);
  jset_string(object, "asset", audio->asset);
  jset_string(object, "title", audio->title);
  json_object_object_add(object, "duration_ms",
                         json_object_new_int64((int64_t)audio->duration_ms));
  jset_skip_string(object, "peaks", audio->peaks);
  return object;
}

static void video_free(FVideoContent *video) {
  g_free(video->asset);
  g_free(video->title);
  g_free(video->poster);
  media_extra_free(video->extra);
}

static void video_from_json(FVideoContent *video, json_object *object) {
  *video = (FVideoContent){0};
  video->asset = g_strdup("");
  video->title = g_strdup("");
  video->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(video->asset);
  g_free(video->title);
  json_object_put(video->extra);
  video->asset = jdup_string(object, "asset", "");
  video->title = jdup_string(object, "title", "");
  video->duration_ms = f_json_uint64(object, "duration_ms", 0);
  video->poster = jdup_string(object, "poster", NULL);
  video->extra = extra_fields(object, VIDEO_KEYS);
}

static json_object *video_to_json(const FVideoContent *video) {
  json_object *object = json_object_new_object();
  merge_extra(object, video->extra);
  jset_string(object, "asset", video->asset);
  jset_string(object, "title", video->title);
  json_object_object_add(object, "duration_ms",
                         json_object_new_int64((int64_t)video->duration_ms));
  jset_skip_string(object, "poster", video->poster);
  return object;
}

static void web_free(FWebContent *web) {
  g_free(web->url);
  g_free(web->mode);
  g_free(web->title);
  g_free(web->description);
  g_free(web->favicon);
  g_free(web->image);
  g_free(web->fetched_at);
  media_extra_free(web->extra);
}

static void web_from_json(FWebContent *web, json_object *object) {
  *web = (FWebContent){0};
  web->url = g_strdup("");
  web->mode = g_strdup("card");
  web->title = g_strdup("");
  web->description = g_strdup("");
  web->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(web->url);
  g_free(web->mode);
  g_free(web->title);
  g_free(web->description);
  json_object_put(web->extra);
  web->url = jdup_string(object, "url", "");
  web->mode = jdup_string(object, "mode", "card");
  web->title = jdup_string(object, "title", "");
  web->description = jdup_string(object, "description", "");
  web->favicon = jdup_string(object, "favicon", NULL);
  web->image = jdup_string(object, "image", NULL);
  web->fetched_at = jdup_string(object, "fetched_at", NULL);
  web->extra = extra_fields(object, WEB_KEYS);
}

static json_object *web_to_json(const FWebContent *web) {
  json_object *object = json_object_new_object();
  merge_extra(object, web->extra);
  jset_string(object, "url", web->url);
  jset_string(object, "mode", web->mode);
  jset_string(object, "title", web->title);
  jset_string(object, "description", web->description);
  jset_skip_string(object, "favicon", web->favicon);
  jset_skip_string(object, "image", web->image);
  jset_skip_string(object, "fetched_at", web->fetched_at);
  return object;
}

/* --------------------------------------------------------------- drawing */

FStroke *f_stroke_new(const char *tool, const char *color, double width) {
  FStroke *stroke = g_new0(FStroke, 1);
  stroke->tool = f_strdup(tool == NULL ? "pen" : tool);
  stroke->color = f_strdup(color == NULL ? "#1a1a1a" : color);
  stroke->width = width > 0 ? width : 2.5;
  stroke->points = g_ptr_array_new_with_free_func(g_free);
  stroke->extra = json_object_new_object();
  return stroke;
}

void f_stroke_add_point(FStroke *stroke, double x, double y, double pressure,
                        double time_ms, guint8 fields) {
  FStrokePoint *point = g_new0(FStrokePoint, 1);
  point->x = x;
  point->y = y;
  point->pressure = pressure;
  point->time_ms = time_ms;
  point->fields = fields < 2 ? 2 : (fields > 4 ? 4 : fields);
  g_ptr_array_add(stroke->points, point);
}

void f_stroke_free(FStroke *stroke) {
  if (stroke == NULL) {
    return;
  }
  g_free(stroke->tool);
  g_free(stroke->color);
  g_ptr_array_unref(stroke->points);
  json_object_put(stroke->extra);
  g_free(stroke);
}

void f_drawing_free(FDrawingContent *drawing) {
  if (drawing == NULL) {
    return;
  }
  g_free(drawing->background);
  g_ptr_array_unref(drawing->strokes);
  json_object_put(drawing->extra);
}

static FStroke *stroke_from_json(json_object *object) {
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return f_stroke_new("pen", "#1a1a1a", 2.5);
  }
  FStroke *stroke = g_new0(FStroke, 1);
  stroke->tool = jdup_string(object, "tool", "pen");
  stroke->color = jdup_string(object, "color", "#1a1a1a");
  stroke->width = f_json_double(object, "width", 2.5);
  stroke->points = g_ptr_array_new_with_free_func(g_free);
  json_object *points = jvalue(object, "points");
  if (points != NULL && json_object_is_type(points, json_type_array)) {
    size_t length = json_object_array_length(points);
    for (size_t i = 0; i < length; i++) {
      json_object *pair = json_object_array_get_idx(points, i);
      if (pair == NULL || !json_object_is_type(pair, json_type_array)) {
        continue;
      }
      FStrokePoint *point = g_new0(FStrokePoint, 1);
      size_t count = json_object_array_length(pair);
      point->fields = (guint8)(count < 2 ? 2 : (count > 4 ? 4 : count));
      double values[4] = {0, 0, 0, 0};
      for (size_t v = 0; v < count && v < 4; v++) {
        json_object *item = json_object_array_get_idx(pair, v);
        values[v] = item != NULL ? json_object_get_double(item) : 0;
      }
      point->x = values[0];
      point->y = values[1];
      point->pressure = values[2];
      point->time_ms = values[3];
      g_ptr_array_add(stroke->points, point);
    }
  }
  stroke->extra = extra_fields(object, STROKE_KEYS);
  return stroke;
}

static json_object *stroke_to_json(const FStroke *stroke) {
  json_object *object = json_object_new_object();
  merge_extra(object, stroke->extra);
  jset_string(object, "tool", stroke->tool);
  jset_string(object, "color", stroke->color);
  json_object_object_add(object, "width",
                         json_object_new_double(stroke->width));
  json_object *points = json_object_new_array();
  for (guint i = 0; i < stroke->points->len; i++) {
    FStrokePoint *point = g_ptr_array_index(stroke->points, i);
    json_object *pair = json_object_new_array();
    json_object_array_add(pair, json_object_new_double(point->x));
    json_object_array_add(pair, json_object_new_double(point->y));
    if (point->fields >= 3) {
      json_object_array_add(pair, json_object_new_double(point->pressure));
    }
    if (point->fields >= 4) {
      json_object_array_add(pair, json_object_new_double(point->time_ms));
    }
    json_object_array_add(points, pair);
  }
  json_object_object_add(object, "points", points);
  return object;
}

static void drawing_from_json(FDrawingContent *drawing, json_object *object) {
  *drawing = (FDrawingContent){0};
  drawing->version = F_SCHEMA_VERSION;
  drawing->width = 1200.0;
  drawing->height = 800.0;
  drawing->background = g_strdup("transparent");
  drawing->strokes = g_ptr_array_new_with_free_func((GDestroyNotify)f_stroke_free);
  drawing->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(drawing->background);
  json_object_put(drawing->extra);
  drawing->version = (guint32)f_json_uint64(object, "version", F_SCHEMA_VERSION);
  drawing->width = f_json_double(object, "width", 1200.0);
  drawing->height = f_json_double(object, "height", 800.0);
  drawing->background = jdup_string(object, "background", "transparent");
  json_object *strokes = jvalue(object, "strokes");
  if (strokes != NULL && json_object_is_type(strokes, json_type_array)) {
    size_t length = json_object_array_length(strokes);
    for (size_t i = 0; i < length; i++) {
      g_ptr_array_add(drawing->strokes,
                      stroke_from_json(json_object_array_get_idx(strokes, i)));
    }
  }
  drawing->extra = extra_fields(object, DRAWING_KEYS);
}

static json_object *drawing_to_json(const FDrawingContent *drawing) {
  json_object *object = json_object_new_object();
  merge_extra(object, drawing->extra);
  json_object_object_add(object, "version",
                         json_object_new_int64(drawing->version));
  json_object_object_add(object, "width",
                         json_object_new_double(drawing->width));
  json_object_object_add(object, "height",
                         json_object_new_double(drawing->height));
  jset_string(object, "background", drawing->background);
  json_object *strokes = json_object_new_array();
  for (guint i = 0; i < drawing->strokes->len; i++) {
    json_object_array_add(
        strokes, stroke_to_json(g_ptr_array_index(drawing->strokes, i)));
  }
  json_object_object_add(object, "strokes", strokes);
  return object;
}

/* ---------------------------------------------------------------- plugin */

static void plugin_free(FPluginContent *plugin) {
  g_free(plugin->plugin);
  g_free(plugin->block);
  json_object_put(plugin->state);
  media_extra_free(plugin->extra);
}

static void plugin_from_json(FPluginContent *plugin, json_object *object) {
  *plugin = (FPluginContent){0};
  plugin->plugin = g_strdup("");
  plugin->block = g_strdup("");
  plugin->schema = F_SCHEMA_VERSION;
  plugin->state = json_object_new_object();
  plugin->extra = json_object_new_object();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return;
  }
  g_free(plugin->plugin);
  g_free(plugin->block);
  plugin->plugin = jdup_string(object, "plugin", "");
  plugin->block = jdup_string(object, "block", "");
  plugin->schema = (guint32)f_json_uint64(object, "schema", F_SCHEMA_VERSION);
  json_object *state = jvalue(object, "state");
  if (state != NULL) {
    json_object_put(plugin->state);
    plugin->state = json_object_get(state);
  }
  json_object *height = jvalue(object, "height");
  plugin->has_height =
      height != NULL && json_object_is_type(height, json_type_double);
  plugin->height = plugin->has_height ? json_object_get_double(height) : 0;
  json_object_put(plugin->extra);
  plugin->extra = extra_fields(object, PLUGIN_KEYS);
}

static json_object *plugin_to_json(const FPluginContent *plugin) {
  json_object *object = json_object_new_object();
  merge_extra(object, plugin->extra);
  jset_string(object, "plugin", plugin->plugin);
  jset_string(object, "block", plugin->block);
  json_object_object_add(object, "schema",
                         json_object_new_int64(plugin->schema));
  json_object_object_add(object, "state",
                         json_object_get(plugin->state));
  if (plugin->has_height) {
    json_object_object_add(object, "height",
                           json_object_new_double(plugin->height));
  } else {
    json_object_object_add(object, "height", NULL);
  }
  return object;
}

/* ------------------------------------------------------------- placement */

FPlacement f_placement_flow(void) {
  FPlacement placement = {0};
  placement.kind = F_PLACEMENT_FLOW;
  placement.extra = json_object_new_object();
  return placement;
}

FPlacement f_placement_free(double x, double y, double w, double h) {
  FPlacement placement = {0};
  placement.kind = F_PLACEMENT_FREE;
  placement.x = x;
  placement.y = y;
  placement.w = w;
  placement.h = h;
  placement.extra = json_object_new_object();
  return placement;
}

FPlacement f_placement_copy(const FPlacement *placement) {
  FPlacement copy = *placement;
  copy.extra = json_object_get(placement->extra);
  return copy;
}

void f_placement_clear(FPlacement *placement) {
  if (placement == NULL) {
    return;
  }
  json_object_put(placement->extra);
  placement->extra = NULL;
}

bool f_placement_is_free(const FPlacement *placement) {
  return placement != NULL && placement->kind == F_PLACEMENT_FREE;
}

static const char *const PLACEMENT_KEYS[] = {"kind", "x", "y", "w", "h", "z",
                                              NULL};

static FPlacement placement_from_json(json_object *object) {
  FPlacement placement = f_placement_flow();
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return placement;
  }
  const char *kind = f_json_string(object, "kind", "flow");
  if (strcmp(kind, "free") == 0) {
    placement.kind = F_PLACEMENT_FREE;
    placement.x = f_json_double(object, "x", 0);
    placement.y = f_json_double(object, "y", 0);
    placement.w = f_json_double(object, "w", 0);
    placement.h = f_json_double(object, "h", 0);
    placement.z = f_json_int64(object, "z", 0);
  }
  json_object_put(placement.extra);
  placement.extra = extra_fields(object, PLACEMENT_KEYS);
  return placement;
}

static json_object *placement_to_json(const FPlacement *placement) {
  json_object *object = json_object_new_object();
  merge_extra(object, placement->extra);
  jset_string(object, "kind",
              placement->kind == F_PLACEMENT_FREE ? "free" : "flow");
  if (placement->kind == F_PLACEMENT_FREE) {
    json_object_object_add(object, "x", json_object_new_double(placement->x));
    json_object_object_add(object, "y", json_object_new_double(placement->y));
    json_object_object_add(object, "w", json_object_new_double(placement->w));
    json_object_object_add(object, "h", json_object_new_double(placement->h));
    if (placement->z != 0) {
      json_object_object_add(object, "z",
                             json_object_new_int64(placement->z));
    }
  }
  return object;
}

/* ----------------------------------------------------------------- block */

static const char *const BLOCK_KEYS[] = {"id", "type", "placement", "content",
                                          NULL};

static FBlockKind kind_from_type(const char *type);

FBlock *f_block_new(const char *type) {
  FBlock *block = g_new0(FBlock, 1);
  block->id = f_id_new();
  block->type = f_strdup(type == NULL ? "text" : type);
  block->placement = f_placement_flow();
  block->kind = kind_from_type(block->type);
  switch (block->kind) {
    case F_BLOCK_TEXT:
      text_content_from_json(&block->content.text, NULL);
      break;
    case F_BLOCK_TABLE:
      table_from_json(&block->content.table, NULL);
      break;
    case F_BLOCK_IMAGE:
      image_from_json(&block->content.image, NULL);
      break;
    case F_BLOCK_FILE:
      file_from_json(&block->content.file, NULL);
      break;
    case F_BLOCK_AUDIO:
      audio_from_json(&block->content.audio, NULL);
      break;
    case F_BLOCK_VIDEO:
      video_from_json(&block->content.video, NULL);
      break;
    case F_BLOCK_WEB:
      web_from_json(&block->content.web, NULL);
      break;
    case F_BLOCK_DRAWING:
      drawing_from_json(&block->content.drawing, NULL);
      break;
    case F_BLOCK_PLUGIN:
      plugin_from_json(&block->content.plugin, NULL);
      break;
    case F_BLOCK_RAW:
      block->content.raw = json_object_new_object();
      break;
  }
  block->extra = json_object_new_object();
  return block;
}

FBlock *f_block_text(const char *plain) {
  FBlock *block = f_block_new("text");
  g_ptr_array_add(block->content.text.paragraphs, f_paragraph_body(plain));
  return block;
}

FBlock *f_block_copy(const FBlock *block) {
  if (block == NULL) {
    return NULL;
  }
  json_object *object = block_to_json(block);
  FBlock *copy = block_from_json(object);
  json_object_put(object);
  return copy;
}

char *f_block_plain_text(const FBlock *block) {
  if (block == NULL) {
    return g_strdup("");
  }
  switch (block->kind) {
    case F_BLOCK_TEXT:
      return f_text_content_plain_text(&block->content.text);
    case F_BLOCK_TABLE:
      return f_table_plain_text(&block->content.table);
    case F_BLOCK_IMAGE:
      return g_strdup(block->content.image.caption);
    case F_BLOCK_FILE:
      return g_strdup(block->content.file.name);
    case F_BLOCK_AUDIO:
      return g_strdup(block->content.audio.title);
    case F_BLOCK_VIDEO:
      return g_strdup(block->content.video.title);
    case F_BLOCK_WEB: {
      const FWebContent *web = &block->content.web;
      if (web->title == NULL || *web->title == '\0') {
        return g_strdup(web->url);
      }
      return g_strdup_printf("%s %s", web->title,
                             web->description == NULL ? "" : web->description);
    }
    case F_BLOCK_DRAWING:
      return g_strdup("");
    case F_BLOCK_PLUGIN: {
      json_object *title = NULL;
      if (json_object_object_get_ex(block->content.plugin.state, "title",
                                    &title) &&
          title != NULL) {
        return g_strdup(json_object_get_string(title));
      }
      return g_strdup(block->content.plugin.plugin);
    }
    case F_BLOCK_RAW: {
      json_object *text = NULL;
      if (block->content.raw != NULL &&
          json_object_object_get_ex(block->content.raw, "text", &text) &&
          text != NULL && json_object_is_type(text, json_type_string)) {
        return g_strdup(json_object_get_string(text));
      }
      return g_strdup("");
    }
  }
  return g_strdup("");
}

const FTextContent *f_block_text_content(const FBlock *block) {
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return NULL;
  }
  return &block->content.text;
}

bool f_block_is_preserved_unknown(const FBlock *block) {
  if (block == NULL) {
    return false;
  }
  if (block->kind == F_BLOCK_RAW) {
    return true;
  }
  return !f_strv_contains(F_KNOWN_BLOCK_KINDS, block->type);
}

void f_block_free(FBlock *block) {
  if (block == NULL) {
    return;
  }
  g_free(block->id);
  g_free(block->type);
  f_placement_clear(&block->placement);
  switch (block->kind) {
    case F_BLOCK_TEXT:
      f_text_content_free(&block->content.text);
      break;
    case F_BLOCK_TABLE:
      f_table_free(&block->content.table);
      break;
    case F_BLOCK_IMAGE:
      image_free(&block->content.image);
      break;
    case F_BLOCK_FILE:
      file_free(&block->content.file);
      break;
    case F_BLOCK_AUDIO:
      audio_free(&block->content.audio);
      break;
    case F_BLOCK_VIDEO:
      video_free(&block->content.video);
      break;
    case F_BLOCK_WEB:
      web_free(&block->content.web);
      break;
    case F_BLOCK_DRAWING:
      f_drawing_free(&block->content.drawing);
      break;
    case F_BLOCK_PLUGIN:
      plugin_free(&block->content.plugin);
      break;
    case F_BLOCK_RAW:
      json_object_put(block->content.raw);
      break;
  }
  json_object_put(block->extra);
  g_free(block);
}

static FBlockKind kind_from_type(const char *type) {
  if (strcmp(type, "text") == 0) return F_BLOCK_TEXT;
  if (strcmp(type, "table") == 0) return F_BLOCK_TABLE;
  if (strcmp(type, "image") == 0) return F_BLOCK_IMAGE;
  if (strcmp(type, "file") == 0) return F_BLOCK_FILE;
  if (strcmp(type, "audio") == 0) return F_BLOCK_AUDIO;
  if (strcmp(type, "video") == 0) return F_BLOCK_VIDEO;
  if (strcmp(type, "web") == 0) return F_BLOCK_WEB;
  if (strcmp(type, "drawing") == 0) return F_BLOCK_DRAWING;
  if (strcmp(type, "plugin") == 0) return F_BLOCK_PLUGIN;
  return F_BLOCK_RAW;
}

static FBlock *block_from_json(json_object *object) {
  FBlock *block = g_new0(FBlock, 1);
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    block->id = f_id_new();
    block->type = g_strdup("text");
    block->placement = f_placement_flow();
    block->kind = F_BLOCK_TEXT;
    text_content_from_json(&block->content.text, NULL);
    block->extra = json_object_new_object();
    return block;
  }
  block->id = jdup_string(object, "id", NULL);
  if (block->id == NULL) {
    block->id = f_id_new();
  }
  block->type = jdup_string(object, "type", "text");
  block->placement = placement_from_json(jvalue(object, "placement"));
  block->kind = kind_from_type(block->type);
  json_object *content = jvalue(object, "content");
  switch (block->kind) {
    case F_BLOCK_TEXT:
      text_content_from_json(&block->content.text, content);
      break;
    case F_BLOCK_TABLE:
      table_from_json(&block->content.table, content);
      break;
    case F_BLOCK_IMAGE:
      image_from_json(&block->content.image, content);
      break;
    case F_BLOCK_FILE:
      file_from_json(&block->content.file, content);
      break;
    case F_BLOCK_AUDIO:
      audio_from_json(&block->content.audio, content);
      break;
    case F_BLOCK_VIDEO:
      video_from_json(&block->content.video, content);
      break;
    case F_BLOCK_WEB:
      web_from_json(&block->content.web, content);
      break;
    case F_BLOCK_DRAWING:
      drawing_from_json(&block->content.drawing, content);
      break;
    case F_BLOCK_PLUGIN:
      plugin_from_json(&block->content.plugin, content);
      break;
    case F_BLOCK_RAW:
      block->content.raw =
          content == NULL ? json_object_new_object() : json_object_get(content);
      break;
  }
  block->extra = extra_fields(object, BLOCK_KEYS);
  return block;
}

static json_object *block_to_json(const FBlock *block) {
  json_object *object = json_object_new_object();
  merge_extra(object, block->extra);
  jset_string(object, "id", block->id);
  jset_string(object, "type", block->type);
  json_object_object_add(object, "placement",
                         placement_to_json(&block->placement));
  json_object *content = NULL;
  switch (block->kind) {
    case F_BLOCK_TEXT:
      content = text_content_to_json(&block->content.text);
      break;
    case F_BLOCK_TABLE:
      content = table_to_json(&block->content.table);
      break;
    case F_BLOCK_IMAGE:
      content = image_to_json(&block->content.image);
      break;
    case F_BLOCK_FILE:
      content = file_to_json(&block->content.file);
      break;
    case F_BLOCK_AUDIO:
      content = audio_to_json(&block->content.audio);
      break;
    case F_BLOCK_VIDEO:
      content = video_to_json(&block->content.video);
      break;
    case F_BLOCK_WEB:
      content = web_to_json(&block->content.web);
      break;
    case F_BLOCK_DRAWING:
      content = drawing_to_json(&block->content.drawing);
      break;
    case F_BLOCK_PLUGIN:
      content = plugin_to_json(&block->content.plugin);
      break;
    case F_BLOCK_RAW:
      content = json_object_get(block->content.raw);
      break;
  }
  json_object_object_add(object, "content", content);
  return object;
}

/* ------------------------------------------------------------------ note */

static const char *const NOTE_KEYS[] = {"schema", "id", "title", "created_at",
                                        "updated_at", "layout", "blocks", "meta",
                                        "groups", NULL};
static const char *const GROUP_KEYS[] = {"id", "block_ids", NULL};

void f_group_free(FGroup *group) {
  if (group == NULL) {
    return;
  }
  g_free(group->id);
  if (group->block_ids != NULL) {
    g_ptr_array_unref(group->block_ids);
  }
  json_object_put(group->extra);
  g_free(group);
}

static FGroup *group_from_json(json_object *object) {
  if (object == NULL || !json_object_is_type(object, json_type_object)) {
    return NULL;
  }
  char *id = jdup_string(object, "id", "");
  json_object *ids = jvalue(object, "block_ids");
  if (*id == '\0' || ids == NULL ||
      !json_object_is_type(ids, json_type_array)) {
    g_free(id);
    return NULL;
  }
  FGroup *group = g_new0(FGroup, 1);
  group->id = id;
  group->block_ids = string_array_from_json(ids);
  group->extra = extra_fields(object, GROUP_KEYS);
  return group;
}


static const char *const LAYOUT_KEYS[] = {"mode", "flow_width", "background",
                                          "show_grid", NULL};
static const char *const META_KEYS[] = {"tags", "word_count", "properties",
                                        NULL};

FNote *f_note_new(const char *title) {
  FNote *note = g_new0(FNote, 1);
  note->schema = F_SCHEMA_VERSION;
  note->id = f_id_new();
  note->title = f_strdup(title);
  note->created_at = f_time_now_rfc3339();
  note->updated_at = g_strdup(note->created_at);
  note->layout.mode = g_strdup("flow");
  note->layout.flow_width = 720.0;
  note->layout.background = g_strdup("paper");
  note->layout.show_grid = false;
  note->layout.extra = json_object_new_object();
  note->blocks = g_ptr_array_new_with_free_func((GDestroyNotify)f_block_free);
  note->groups = g_ptr_array_new_with_free_func((GDestroyNotify)f_group_free);
  note->meta.tags = g_ptr_array_new_with_free_func(g_free);
  note->meta.properties = json_object_new_object();
  note->meta.extra = json_object_new_object();
  note->extra = json_object_new_object();
  return note;
}

FNote *f_note_parse(const char *bytes, gssize length, GError **error) {
  json_object *root = f_json_parse(bytes, length, error);
  if (root == NULL) {
    return NULL;
  }
  if (!json_object_is_type(root, json_type_object)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "La nota no es un objeto JSON");
    json_object_put(root);
    return NULL;
  }
  FNote *note = g_new0(FNote, 1);
  note->schema = (guint32)f_json_uint64(root, "schema", F_SCHEMA_VERSION);
  note->id = jdup_string(root, "id", "");
  note->title = jdup_string(root, "title", "");
  note->created_at = jdup_string(root, "created_at", "");
  note->updated_at = jdup_string(root, "updated_at", "");

  json_object *layout = jvalue(root, "layout");
  note->layout.mode = jdup_string(layout, "mode", "flow");
  note->layout.flow_width = f_json_double(layout, "flow_width", 720.0);
  note->layout.background = jdup_string(layout, "background", "paper");
  note->layout.show_grid = f_json_bool(layout, "show_grid", false);
  note->layout.extra = extra_fields(layout, LAYOUT_KEYS);

  note->blocks = g_ptr_array_new_with_free_func((GDestroyNotify)f_block_free);
  json_object *blocks = jvalue(root, "blocks");
  if (blocks != NULL && json_object_is_type(blocks, json_type_array)) {
    size_t count = json_object_array_length(blocks);
    for (size_t i = 0; i < count && i < F_MAX_BLOCKS; i++) {
      g_ptr_array_add(note->blocks,
                      block_from_json(json_object_array_get_idx(blocks, i)));
    }
  }

  note->groups = g_ptr_array_new_with_free_func((GDestroyNotify)f_group_free);
  json_object *groups = jvalue(root, "groups");
  if (groups != NULL && json_object_is_type(groups, json_type_array)) {
    size_t gcount = json_object_array_length(groups);
    GHashTable *seen_group_ids =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (size_t i = 0; i < gcount; i++) {
      FGroup *group =
          group_from_json(json_object_array_get_idx(groups, i));
      if (group != NULL) {
        /* Duplicate group ids are ambiguous (first wins everywhere else):
         * drop later ones at parse instead of keeping both. */
        if (g_hash_table_contains(seen_group_ids, group->id)) {
          f_group_free(group);
          continue;
        }
        g_hash_table_add(seen_group_ids, g_strdup(group->id));
        g_ptr_array_add(note->groups, group);
      }
    }
    g_hash_table_destroy(seen_group_ids);
  }
  f_note_prune_groups(note);

  json_object *meta = jvalue(root, "meta");
  note->meta.tags = string_array_from_json(jvalue(meta, "tags"));
  note->meta.word_count = f_json_uint64(meta, "word_count", 0);
  json_object *properties = jvalue(meta, "properties");
  note->meta.properties = properties == NULL
                              ? json_object_new_object()
                              : json_object_get(properties);
  note->meta.extra = extra_fields(meta, META_KEYS);

  note->extra = extra_fields(root, NOTE_KEYS);
  json_object_put(root);
  return note;
}

FNote *f_note_copy(const FNote *note) {
  if (note == NULL) {
    return NULL;
  }
  char *text = f_note_to_pretty_json(note);
  FNote *copy = f_note_parse(text, -1, NULL);
  g_free(text);
  return copy;
}

void f_note_swap(FNote *a, FNote *b) {
  FNote tmp = *a;
  *a = *b;
  *b = tmp;
}

char *f_note_to_pretty_json(const FNote *note) {
  json_object *root = json_object_new_object();
  merge_extra(root, note->extra);
  json_object_object_add(root, "schema",
                         json_object_new_int64(note->schema));
  jset_string(root, "id", note->id);
  jset_string(root, "title", note->title);
  jset_string(root, "created_at", note->created_at);
  jset_string(root, "updated_at", note->updated_at);

  json_object *layout = json_object_new_object();
  merge_extra(layout, note->layout.extra);
  jset_string(layout, "mode", note->layout.mode);
  json_object_object_add(layout, "flow_width",
                         json_object_new_double(note->layout.flow_width));
  jset_string(layout, "background", note->layout.background);
  json_object_object_add(layout, "show_grid",
                         json_object_new_boolean(note->layout.show_grid));
  json_object_object_add(root, "layout", layout);

  json_object *blocks = json_object_new_array();
  for (guint i = 0; i < note->blocks->len; i++) {
    json_object_array_add(
        blocks, block_to_json(g_ptr_array_index(note->blocks, i)));
  }
  json_object_object_add(root, "blocks", blocks);

  /* Groups serialized first-class, filtered like f_note_prune_groups so a
   * const serialization never emits dangling/singleton groups. */
  {
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    GHashTable *seen_group_ids =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    json_object *groups = json_object_new_array();
    for (guint g = 0; g < note->groups->len; g++) {
      FGroup *group = g_ptr_array_index(note->groups, g);
      /* Duplicate group ids: first wins (as in parse and prune); a skipped
       * duplicate does not consume its member ids. Empty ids are invalid
       * too (the parser rejects them), so they are skipped the same way. */
      if (group->id == NULL || *group->id == '\0' ||
          g_hash_table_contains(seen_group_ids, group->id)) {
        continue;
      }
      g_hash_table_add(seen_group_ids, g_strdup(group->id));
      json_object *ids = json_object_new_array();
      for (guint i = 0; i < group->block_ids->len; i++) {
        const char *bid = g_ptr_array_index(group->block_ids, i);
        bool exists = false;
        for (guint b = 0; b < note->blocks->len && !exists; b++) {
          FBlock *block = g_ptr_array_index(note->blocks, b);
          exists = block->id != NULL && strcmp(block->id, bid) == 0;
        }
        if (exists && !g_hash_table_contains(seen, bid)) {
          g_hash_table_add(seen, g_strdup(bid));
          json_object_array_add(ids, json_object_new_string(bid));
        }
      }
      if (json_object_array_length(ids) >= 2) {
        json_object *object = json_object_new_object();
        merge_extra(object, group->extra);
        jset_string(object, "id", group->id);
        json_object_object_add(object, "block_ids", ids);
        json_object_array_add(groups, object);
      } else {
        json_object_put(ids);
      }
    }
    g_hash_table_destroy(seen);
    g_hash_table_destroy(seen_group_ids);
    if (json_object_array_length(groups) > 0) {
      json_object_object_add(root, "groups", groups);
    } else {
      json_object_put(groups);
    }
  }

  json_object *meta = json_object_new_object();
  merge_extra(meta, note->meta.extra);
  json_object_object_add(meta, "tags",
                         string_array_to_json(note->meta.tags));
  json_object_object_add(meta, "word_count",
                         json_object_new_int64((int64_t)note->meta.word_count));
  json_object_object_add(meta, "properties",
                         json_object_get(note->meta.properties));
  json_object_object_add(root, "meta", meta);

  char *text = f_json_to_pretty(root);
  json_object_put(root);
  return text;
}

bool f_note_validate(const FNote *note, GError **error) {
  if (note == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Nota nula");
    return false;
  }
  if (note->schema > F_SCHEMA_VERSION) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Esquema de nota %u no soportado (máximo %u)", note->schema,
                F_SCHEMA_VERSION);
    return false;
  }
  if (note->id == NULL || !f_id_is_valid(note->id)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "ID de nota inválido: %s", note->id == NULL ? "(nulo)" : note->id);
    return false;
  }
  if (note->blocks->len > F_MAX_BLOCKS) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Demasiados bloques: %u (máximo %u)", note->blocks->len,
                F_MAX_BLOCKS);
    return false;
  }
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    if (block->id == NULL || *block->id == '\0') {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "Bloque %u sin id", i);
      return false;
    }
  }
  return true;
}

void f_note_free(FNote *note) {
  if (note == NULL) {
    return;
  }
  g_free(note->id);
  g_free(note->title);
  g_free(note->created_at);
  g_free(note->updated_at);
  g_free(note->layout.mode);
  g_free(note->layout.background);
  json_object_put(note->layout.extra);
  g_ptr_array_unref(note->blocks);
  g_ptr_array_unref(note->groups);
  g_ptr_array_unref(note->meta.tags);
  json_object_put(note->meta.properties);
  json_object_put(note->meta.extra);
  json_object_put(note->extra);
  g_free(note);
}

/* Groups: membership by block id (recompose reorders blocks, never ids). */

FGroup *f_note_group_for_block(FNote *note, const char *block_id) {
  if (note == NULL || block_id == NULL) {
    return NULL;
  }
  for (guint g = 0; g < note->groups->len; g++) {
    FGroup *group = g_ptr_array_index(note->groups, g);
    for (guint i = 0; i < group->block_ids->len; i++) {
      if (strcmp(g_ptr_array_index(group->block_ids, i), block_id) == 0) {
        return group;
      }
    }
  }
  return NULL;
}

void f_note_prune_groups(FNote *note) {
  if (note == NULL || note->groups == NULL) {
    return;
  }
  /* Forward order, first group wins — exactly the filtering the serializer
   * applies, so prune and serialization never disagree. Ids of a dropped
   * group stay consumed (also as in the serializer). */
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                           NULL);
  GHashTable *seen_group_ids =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint g = 0; g < note->groups->len;) {
    FGroup *group = g_ptr_array_index(note->groups, g);
    if (group->id == NULL || *group->id == '\0' ||
        g_hash_table_contains(seen_group_ids, group->id)) {
      /* Duplicate/empty group id: drop without consuming member ids
       * (mirrors the serializer and the parser). */
      g_ptr_array_remove_index(note->groups, g);
      continue;
    }
    g_hash_table_add(seen_group_ids, g_strdup(group->id));
    GPtrArray *kept = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < group->block_ids->len; i++) {
      char *bid = g_ptr_array_index(group->block_ids, i);
      bool exists = false;
      for (guint b = 0; b < note->blocks->len && !exists; b++) {
        FBlock *block = g_ptr_array_index(note->blocks, b);
        exists = block->id != NULL && strcmp(block->id, bid) == 0;
      }
      if (exists && !g_hash_table_contains(seen, bid)) {
        g_hash_table_add(seen, g_strdup(bid));
        g_ptr_array_add(kept, g_strdup(bid));
      }
    }
    g_ptr_array_unref(group->block_ids);
    group->block_ids = kept;
    if (kept->len < 2) {
      g_ptr_array_remove_index(note->groups, g);
    } else {
      g++;
    }
  }
  g_hash_table_destroy(seen);
  g_hash_table_destroy(seen_group_ids);
}

char *f_note_create_group(FNote *note, GPtrArray *block_ids) {
  if (note == NULL || block_ids == NULL) {
    return NULL;
  }
  /* Distinct existing blocks only; members first leave any old group. */
  GPtrArray *members = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < block_ids->len; i++) {
    const char *bid = g_ptr_array_index(block_ids, i);
    bool dup = false;
    for (guint m = 0; m < members->len && !dup; m++) {
      dup = strcmp(g_ptr_array_index(members, m), bid) == 0;
    }
    if (!dup && f_note_block_by_id(note, bid) != NULL) {
      g_ptr_array_add(members, g_strdup(bid));
    }
  }
  if (members->len < 2) {
    g_ptr_array_unref(members);
    return NULL;
  }
  for (guint g = 0; g < note->groups->len; g++) {
    FGroup *group = g_ptr_array_index(note->groups, g);
    for (guint m = 0; m < members->len; m++) {
      const char *bid = g_ptr_array_index(members, m);
      for (gint i = (gint)group->block_ids->len - 1; i >= 0; i--) {
        if (strcmp(g_ptr_array_index(group->block_ids, (guint)i), bid) == 0) {
          g_ptr_array_remove_index(group->block_ids, (guint)i);
        }
      }
    }
  }
  f_note_prune_groups(note);
  FGroup *group = g_new0(FGroup, 1);
  group->id = f_id_new();
  group->block_ids = members;
  group->extra = json_object_new_object();
  g_ptr_array_add(note->groups, group);
  return g_strdup(group->id); /* caller frees */
}

bool f_note_remove_group(FNote *note, const char *group_id) {
  if (note == NULL || group_id == NULL) {
    return false;
  }
  for (guint g = 0; g < note->groups->len; g++) {
    FGroup *group = g_ptr_array_index(note->groups, g);
    if (strcmp(group->id, group_id) == 0) {
      g_ptr_array_remove_index(note->groups, g);
      f_note_prune_groups(note);
      return true;
    }
  }
  return false;
}

char *f_note_display_title(const FNote *note) {
  if (note == NULL) {
    return g_strdup("Nota sin título");
  }
  char *trimmed = f_strstrip(note->title);
  if (*trimmed != '\0') {
    g_free(trimmed);
    return f_truncate_chars(note->title, 120);
  }
  g_free(trimmed);
  for (guint i = 0; i < note->blocks->len; i++) {
    char *text = f_block_plain_text(g_ptr_array_index(note->blocks, i));
    char **lines = g_strsplit(text, "\n", -1);
    for (char **line = lines; *line != NULL; line++) {
      char *candidate = f_strstrip(*line);
      if (*candidate != '\0') {
        char *title = f_truncate_chars(candidate, 120);
        g_free(candidate);
        g_strfreev(lines);
        g_free(text);
        return title;
      }
      g_free(candidate);
    }
    g_strfreev(lines);
    g_free(text);
  }
  return g_strdup("Nota sin título");
}

char *f_note_plain_text(const FNote *note) {
  GString *out = g_string_new(NULL);
  if (note == NULL) {
    return g_string_free(out, FALSE);
  }
  for (guint i = 0; i < note->blocks->len; i++) {
    char *text = f_block_plain_text(g_ptr_array_index(note->blocks, i));
    if (*text != '\0') {
      if (out->len > 0) {
        g_string_append(out, "\n\n");
      }
      g_string_append(out, text);
    }
    g_free(text);
  }
  return g_string_free(out, FALSE);
}

size_t f_note_word_count(const FNote *note) {
  char *text = f_note_plain_text(note);
  size_t count = f_word_count(text);
  g_free(text);
  return count;
}

bool f_note_has_media(const FNote *note) {
  if (note == NULL) {
    return false;
  }
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    if (block->kind == F_BLOCK_IMAGE || block->kind == F_BLOCK_AUDIO ||
        block->kind == F_BLOCK_VIDEO || block->kind == F_BLOCK_FILE) {
      return true;
    }
  }
  return false;
}

FBlock *f_note_block_by_id(FNote *note, const char *id) {
  if (note == NULL || id == NULL) {
    return NULL;
  }
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    if (strcmp(block->id, id) == 0) {
      return block;
    }
  }
  return NULL;
}

typedef struct {
  guint index;
  FBlock *block;
} IndexedBlock;

static gint compare_block_visual(gconstpointer a, gconstpointer b,
                                 gpointer user_data) {
  const IndexedBlock *left = a;
  const IndexedBlock *right = b;
  double ly = left->block->placement.kind == F_PLACEMENT_FREE
                  ? left->block->placement.y
                  : (double)left->index * 1000.0;
  double ry = right->block->placement.kind == F_PLACEMENT_FREE
                  ? right->block->placement.y
                  : (double)right->index * 1000.0;
  double lx = left->block->placement.kind == F_PLACEMENT_FREE
                  ? left->block->placement.x
                  : 0.0;
  double rx = right->block->placement.kind == F_PLACEMENT_FREE
                  ? right->block->placement.x
                  : 0.0;
  if (ly < ry) return -1;
  if (ly > ry) return 1;
  if (lx < rx) return -1;
  if (lx > rx) return 1;
  return 0;
}

void f_note_recompose(FNote *note) {
  if (note == NULL) {
    return;
  }
  guint count = note->blocks->len;
  IndexedBlock *items = g_new0(IndexedBlock, count);
  for (guint i = 0; i < count; i++) {
    items[i].index = i;
    items[i].block = g_ptr_array_index(note->blocks, i);
  }
#if GLIB_CHECK_VERSION(2, 82, 0)
  g_sort_array(items, count, sizeof(IndexedBlock), compare_block_visual, NULL);
#else
  g_qsort_with_data(items, count, sizeof(IndexedBlock), compare_block_visual,
                    NULL);
#endif
  g_ptr_array_set_free_func(note->blocks, NULL);
  g_ptr_array_set_size(note->blocks, 0);
  for (guint i = 0; i < count; i++) {
    FBlock *block = items[i].block;
    f_placement_clear(&block->placement);
    block->placement = f_placement_flow();
    g_ptr_array_add(note->blocks, block);
  }
  g_free(items);
  g_ptr_array_set_free_func(note->blocks, (GDestroyNotify)f_block_free);
}

void f_note_touch(FNote *note) {
  if (note == NULL) {
    return;
  }
  g_free(note->updated_at);
  note->updated_at = f_time_now_rfc3339();
  note->meta.word_count = f_note_word_count(note);
}

GPtrArray *f_note_referenced_assets(const FNote *note) {
  GPtrArray *assets = g_ptr_array_new_with_free_func(g_free);
  if (note == NULL) {
    return assets;
  }
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                          NULL);
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    const char *candidates[3] = {NULL, NULL, NULL};
    switch (block->kind) {
      case F_BLOCK_IMAGE:
        candidates[0] = block->content.image.asset;
        break;
      case F_BLOCK_FILE:
        candidates[0] = block->content.file.asset;
        break;
      case F_BLOCK_AUDIO:
        candidates[0] = block->content.audio.asset;
        break;
      case F_BLOCK_VIDEO:
        candidates[0] = block->content.video.asset;
        candidates[1] = block->content.video.poster;
        break;
      case F_BLOCK_WEB:
        candidates[0] = block->content.web.favicon;
        candidates[1] = block->content.web.image;
        break;
      default:
        break;
    }
    for (int c = 0; c < 3; c++) {
      const char *asset = candidates[c];
      if (asset != NULL && *asset != '\0' &&
          !g_hash_table_contains(seen, asset)) {
        g_hash_table_add(seen, g_strdup(asset));
        g_ptr_array_add(assets, g_strdup(asset));
      }
    }
  }
  g_hash_table_unref(seen);
  g_ptr_array_sort(assets, (GCompareFunc)g_strcmp0);
  return assets;
}
