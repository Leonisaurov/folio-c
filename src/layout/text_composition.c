#include "text_composition.h"

#include <math.h>
#include <string.h>

static void composed_fragment_free(FComposedTextFragment *fragment) {
  if (fragment == NULL) {
    return;
  }
  g_clear_object(&fragment->layout);
  g_clear_pointer(&fragment->cursor_boundaries, g_byte_array_unref);
  g_free(fragment);
}

static void composed_line_free(FComposedTextLine *line) {
  if (line == NULL) {
    return;
  }
  g_ptr_array_unref(line->fragments);
  g_free(line);
}

void f_composed_paragraph_init(FComposedParagraph *paragraph) {
  g_return_if_fail(paragraph != NULL);
  paragraph->text_length = 0;
  paragraph->lines =
      g_ptr_array_new_with_free_func((GDestroyNotify)composed_line_free);
}

void f_composed_paragraph_clear(FComposedParagraph *paragraph) {
  if (paragraph == NULL) {
    return;
  }
  if (paragraph->lines != NULL) {
    g_ptr_array_unref(paragraph->lines);
  }
  paragraph->lines = NULL;
  paragraph->text_length = 0;
}

static bool utf8_boundary(const char *text, gsize length, gsize offset) {
  return offset <= length &&
         (offset == length || (((guint8)text[offset] & 0xC0u) != 0x80u));
}

static PangoAttrList *attributes_slice(PangoAttrList *attributes,
                                      guint start, guint end) {
  if (attributes == NULL) {
    return NULL;
  }
  PangoAttrList *slice = pango_attr_list_new();
  GSList *source = pango_attr_list_get_attributes(attributes);
  for (GSList *node = source; node != NULL; node = node->next) {
    PangoAttribute *attribute = node->data;
    guint attr_start = MAX(attribute->start_index, start);
    guint attr_end = MIN(attribute->end_index, end);
    if (attr_end > attr_start) {
      PangoAttribute *copy = pango_attribute_copy(attribute);
      copy->start_index = attr_start - start;
      copy->end_index = attr_end - start;
      pango_attr_list_insert(slice, copy);
    }
  }
  g_slist_free_full(source, (GDestroyNotify)pango_attribute_destroy);
  return slice;
}

static PangoContext *paragraph_context_new(PangoContext *source,
                                           PangoDirection direction) {
  PangoFontMap *font_map = pango_context_get_font_map(source);
  if (font_map == NULL) {
    return NULL;
  }
  PangoContext *context = pango_font_map_create_context(font_map);
  pango_context_set_language(context, pango_context_get_language(source));
  pango_context_set_base_dir(context, direction);
  const PangoFontDescription *description =
      pango_context_get_font_description(source);
  if (description != NULL) {
    pango_context_set_font_description(context, description);
  }
  const PangoMatrix *matrix = pango_context_get_matrix(source);
  if (matrix != NULL) {
    pango_context_set_matrix(context, matrix);
  }
  pango_cairo_context_set_resolution(
      context, pango_cairo_context_get_resolution(source));
  const cairo_font_options_t *font_options =
      pango_cairo_context_get_font_options(source);
  if (font_options != NULL) {
    pango_cairo_context_set_font_options(context, font_options);
  }
  return context;
}

static PangoLayout *layout_new(PangoContext *context, const char *text,
                               guint start, guint length, double width,
                               const PangoFontDescription *font_description,
                               PangoAttrList *attributes, bool rtl) {
  PangoLayout *layout = pango_layout_new(context);
  pango_layout_set_auto_dir(layout, FALSE);
  pango_layout_set_single_paragraph_mode(layout, TRUE);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_alignment(layout, rtl ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
  pango_layout_set_width(layout, (gint)floor(width * PANGO_SCALE));
  if (font_description != NULL) {
    pango_layout_set_font_description(layout, font_description);
  }
  pango_layout_set_text(layout, text + start, (gint)length);
  PangoAttrList *slice = attributes_slice(attributes, start, start + length);
  if (slice != NULL) {
    pango_layout_set_attributes(layout, slice);
    pango_attr_list_unref(slice);
  }
  return layout;
}

static GArray *line_break_positions_new(PangoLayout *layout, const char *text,
                                        guint text_length) {
  gint attr_count = 0;
  const PangoLogAttr *attrs =
      pango_layout_get_log_attrs_readonly(layout, &attr_count);
  GArray *positions = g_array_new(FALSE, FALSE, sizeof(guint));
  const char *cursor = text;
  for (gint i = 0; i < attr_count; i++) {
    guint offset = (guint)(cursor - text);
    if (offset > 0 && offset <= text_length && attrs[i].is_line_break) {
      g_array_append_val(positions, offset);
    }
    if (i + 1 < attr_count && offset < text_length) {
      cursor = g_utf8_next_char(cursor);
    }
  }
  if (positions->len == 0 ||
      g_array_index(positions, guint, positions->len - 1) != text_length) {
    g_array_append_val(positions, text_length);
  }
  return positions;
}

static GArray *cursor_positions_new(GByteArray *boundaries, guint text_length) {
  GArray *positions = g_array_new(FALSE, FALSE, sizeof(guint));
  for (guint offset = 0; offset <= text_length; offset++) {
    guint byte = offset / 8u;
    if (boundaries != NULL && byte < boundaries->len &&
        (boundaries->data[byte] & (guint8)(1u << (offset % 8u))) != 0) {
      g_array_append_val(positions, offset);
    }
  }
  return positions;
}

static bool pango_line_is_unidirectional(PangoLayoutLine *line) {
  bool have_level = false;
  guint8 level = 0;
  for (GSList *node = line->runs; node != NULL; node = node->next) {
    PangoGlyphItem *glyph_item = node->data;
    guint8 run_level = glyph_item->item->analysis.level;
    if (!have_level) {
      level = run_level;
      have_level = true;
    } else if (run_level != level) {
      return false;
    }
  }
  return true;
}

static int pango_x_for_offset(PangoLayoutLine *line, guint byte_offset,
                              GHashTable *x_cache) {
  gpointer key = GUINT_TO_POINTER(byte_offset + 1u);
  gint *cached = g_hash_table_lookup(x_cache, key);
  if (cached != NULL) {
    return *cached;
  }
  gint *x = g_new(gint, 1);
  pango_layout_line_index_to_x(line, (int)byte_offset, FALSE, x);
  g_hash_table_insert(x_cache, key, x);
  return *x;
}

static double pango_range_width(PangoLayoutLine *line, guint start,
                                guint end, bool unidirectional,
                                GHashTable *x_cache) {
  if (line == NULL || end <= start ||
      end > (guint)(line->start_index + line->length)) {
    return INFINITY;
  }
  if (unidirectional) {
    int x_start = pango_x_for_offset(line, start, x_cache);
    int x_end = pango_x_for_offset(line, end, x_cache);
    return fabs((double)x_end - (double)x_start) / PANGO_SCALE;
  }
  int *ranges = NULL;
  int range_count = 0;
  pango_layout_line_get_x_ranges(line, (int)start, (int)end, &ranges,
                                 &range_count);
  double width = 0.0;
  for (int i = 0; i < range_count; i++) {
    width += fabs((double)ranges[i * 2 + 1] - (double)ranges[i * 2]);
  }
  g_free(ranges);
  return width / PANGO_SCALE;
}

static guint measure_first_fitting_range(PangoLayoutLine *line, guint start,
                                         double width,
                                         const GArray *breaks,
                                         bool unidirectional,
                                         GHashTable *x_cache) {
  guint low = 0;
  guint high = breaks->len;
  while (low < high) {
    guint middle = low + (high - low) / 2;
    guint position = g_array_index(breaks, guint, middle);
    if (position <= start) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  high = breaks->len;
  guint consumed = 0;
  while (low < high) {
    guint middle = low + (high - low) / 2;
    guint end = g_array_index(breaks, guint, middle);
    if (pango_range_width(line, start, end, unidirectional, x_cache) <=
        width - 1.0 / PANGO_SCALE) {
      consumed = end - start;
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return consumed;
}

static guint previous_break(const GArray *breaks, guint start,
                           guint current_end) {
  guint low = 0;
  guint high = breaks->len;
  while (low < high) {
    guint middle = low + (high - low) / 2;
    if (g_array_index(breaks, guint, middle) < current_end) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low > 0 && g_array_index(breaks, guint, low - 1) > start
             ? g_array_index(breaks, guint, low - 1) - start
             : 0;
}

static bool fragment_fits(const FComposedTextFragment *fragment,
                          double width, guint text_length) {
  if (fragment == NULL || fragment->layout == NULL) {
    return false;
  }
  PangoLayoutLine *line = fragment->line != NULL
                              ? fragment->line
                              : (pango_layout_get_line_count(fragment->layout) ==
                                         1
                                     ? pango_layout_get_line_readonly(
                                           fragment->layout, 0)
                                     : NULL);
  if (line == NULL || line->length != (int)text_length) {
    return false;
  }
  PangoRectangle logical;
  pango_layout_line_get_extents(line, NULL, &logical);
  return logical.width <= (int)floor(width * PANGO_SCALE);
}

static FComposedTextFragment *make_fragment(
    PangoContext *context, const char *text, guint start, guint end,
    FTextLineFragment interval, double y, double line_height,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    GByteArray *cursor_boundaries, bool rtl, PangoWrapMode wrap_mode) {
  FComposedTextFragment *fragment = g_new0(FComposedTextFragment, 1);
  fragment->start_byte = start;
  fragment->end_byte = end;
  fragment->rect = f_rect(interval.x, y, interval.width, line_height);
  fragment->layout_text_start = start;
  fragment->layout = layout_new(context, text, start, end - start,
                                interval.width, font_description, attributes,
                                rtl);
  pango_layout_set_wrap(fragment->layout, wrap_mode);
  fragment->cursor_boundaries = g_byte_array_ref(cursor_boundaries);
  return fragment;
}

static FComposedTextFragment *make_shared_line_fragment(
    PangoLayout *layout, PangoLayoutLine *line, guint start, guint end,
    FTextLineFragment interval, double y, double line_height,
    GByteArray *cursor_boundaries, double baseline_offset) {
  FComposedTextFragment *fragment = g_new0(FComposedTextFragment, 1);
  fragment->start_byte = start;
  fragment->end_byte = end;
  fragment->rect = f_rect(interval.x, y, interval.width, line_height);
  fragment->layout = g_object_ref(layout);
  fragment->line = line;
  fragment->baseline_offset = baseline_offset;
  fragment->layout_text_start = 0;
  fragment->cursor_boundaries = g_byte_array_ref(cursor_boundaries);
  return fragment;
}

static GByteArray *cursor_boundaries_new(PangoLayout *layout,
                                         const char *text, guint length) {
  gint attr_count = 0;
  const PangoLogAttr *attrs =
      pango_layout_get_log_attrs_readonly(layout, &attr_count);
  guint byte_count = (length + 1u + 7u) / 8u;
  GByteArray *boundaries = g_byte_array_sized_new(byte_count);
  g_byte_array_set_size(boundaries, byte_count);
  memset(boundaries->data, 0, byte_count);

  const char *cursor = text;
  for (gint i = 0; i < attr_count; i++) {
    guint offset = (guint)(cursor - text);
    if (offset <= length && attrs[i].is_cursor_position) {
      boundaries->data[offset / 8u] |= (guint8)(1u << (offset % 8u));
    }
    if (i + 1 < attr_count && offset < length) {
      cursor = g_utf8_next_char(cursor);
    }
  }
  return boundaries;
}

static bool is_cursor_boundary(GByteArray *boundaries, guint byte_offset) {
  if (boundaries == NULL || byte_offset / 8u >= boundaries->len) {
    return false;
  }
  return (boundaries->data[byte_offset / 8u] &
          (guint8)(1u << (byte_offset % 8u))) != 0;
}

static double layout_line_height(PangoLayout *layout) {
  double height = 0.0;
  gint line_count = pango_layout_get_line_count(layout);
  for (gint i = 0; i < line_count; i++) {
    PangoLayoutLine *line = pango_layout_get_line_readonly(layout, i);
    PangoRectangle logical;
    pango_layout_line_get_extents(line, NULL, &logical);
    height = MAX(height, (double)logical.height / PANGO_SCALE);
  }
  return height;
}

static FComposedTextLine *line_new(double y, double height, guint start) {
  FComposedTextLine *line = g_new0(FComposedTextLine, 1);
  line->start_byte = start;
  line->end_byte = start;
  line->y = y;
  line->height = height;
  line->fragments =
      g_ptr_array_new_with_free_func((GDestroyNotify)composed_fragment_free);
  return line;
}

static bool composition_compose_paragraph_internal(
    PangoContext *context, const char *text, FRect content, double start_y,
    double line_height, double min_fragment_width, const FRect *exclusions,
    gsize exclusion_count, double exclusion_margin,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    bool explicit_alignment, PangoAlignment alignment,
    FComposedParagraph *out, GError **error) {
  if (context == NULL || text == NULL || out == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Contexto, texto o salida de composición nulos");
    return false;
  }
  gsize text_size = strlen(text);
  if (text_size > G_MAXINT || !g_utf8_validate(text, -1, NULL) ||
      !isfinite(content.x) || !isfinite(content.y) ||
      !isfinite(content.w) || !isfinite(content.h) || content.w <= 0.0 ||
      content.h <= 0.0 || !isfinite(content.x + content.w) ||
      !isfinite(content.y + content.h) ||
      !isfinite(start_y) || !isfinite(line_height) || line_height <= 0.0 ||
      !isfinite(min_fragment_width) || min_fragment_width < 0.0 ||
      min_fragment_width > content.w || !isfinite(exclusion_margin) ||
      exclusion_margin < 0.0 ||
      (exclusion_count > 0 && exclusions == NULL) ||
      content.w > (double)G_MAXINT / PANGO_SCALE) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Párrafo UTF-8 o métricas de composición inválidos");
    return false;
  }
  for (gsize i = 0; i < exclusion_count; i++) {
    FRect exclusion = exclusions[i];
    if (!isfinite(exclusion.x) || !isfinite(exclusion.y) ||
        !isfinite(exclusion.w) || !isfinite(exclusion.h) ||
        !isfinite(exclusion.x + exclusion.w) ||
        !isfinite(exclusion.y + exclusion.h) || exclusion.w <= 0.0 ||
        exclusion.h <= 0.0) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "Rectángulo de exclusión inválido");
      return false;
    }
  }
  if (out->lines == NULL) {
    f_composed_paragraph_init(out);
  } else {
    g_ptr_array_set_size(out->lines, 0);
  }
  out->text_length = (guint)text_size;

  PangoLayout *direction_layout = pango_layout_new(context);
  pango_layout_set_text(direction_layout, text, (int)text_size);
  PangoDirection direction = pango_layout_get_direction(direction_layout, 0);
  g_object_unref(direction_layout);
  bool rtl = direction == PANGO_DIRECTION_RTL ||
             direction == PANGO_DIRECTION_WEAK_RTL;
  PangoContext *compose_context =
      paragraph_context_new(context, rtl ? PANGO_DIRECTION_RTL
                                         : PANGO_DIRECTION_LTR);
  if (compose_context == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "No se pudo crear el contexto Pango para el párrafo");
    return false;
  }
  PangoLayout *full_layout =
      layout_new(compose_context, text, 0, (guint)text_size, content.w,
                 font_description, attributes, rtl);
  pango_layout_set_alignment(
      full_layout, explicit_alignment
                       ? alignment
                       : (rtl ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT));
  line_height = MAX(line_height, layout_line_height(full_layout));
  if (!isfinite(line_height) || line_height <= 0.0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Las métricas tipográficas produjeron una altura inválida");
    g_clear_object(&full_layout);
    g_object_unref(compose_context);
    return false;
  }
  PangoLayout *boundary_layout = g_object_ref(full_layout);
  GByteArray *cursor_boundaries =
      cursor_boundaries_new(boundary_layout, text, (guint)text_size);

  gint line_count = pango_layout_get_line_count(full_layout);
  double required_height = (double)line_count * line_height;
  bool fast_path = isfinite(required_height) && start_y >= content.y &&
                   start_y + required_height <= content.y + content.h;
  if (fast_path) {
    FRect paragraph_band =
        f_rect(content.x, start_y, content.w, required_height);
    for (gsize i = 0; i < exclusion_count; i++) {
      if (f_rect_intersects(paragraph_band, exclusions[i])) {
        fast_path = false;
        break;
      }
    }
  }
  {
    guint expected_start = 0;
    double y = start_y;
    PangoLayoutIter *iter = pango_layout_get_iter(full_layout);
    for (gint i = 0; fast_path && i < line_count; i++) {
      PangoLayoutLine *pango_line =
          pango_layout_get_line_readonly(full_layout, i);
      if (pango_line == NULL || pango_line->start_index < 0 ||
          pango_line->length < 0 ||
          (guint)pango_line->start_index != expected_start ||
          (guint)pango_line->start_index + (guint)pango_line->length >
              text_size) {
        fast_path = false;
        break;
      }
      guint start = (guint)pango_line->start_index;
      guint end = start + (guint)pango_line->length;
      FComposedTextLine *line = line_new(y, line_height, start);
      line->end_byte = end;
      FTextLineFragment interval = {content.x, content.w};
      int line_top = 0;
      int line_bottom = 0;
      pango_layout_iter_get_line_yrange(iter, &line_top, &line_bottom);
      (void)line_bottom;
      double baseline_offset =
          (pango_layout_iter_get_baseline(iter) - line_top) /
          (double)PANGO_SCALE;
      FComposedTextFragment *fragment = make_shared_line_fragment(
          full_layout, pango_line, start, end, interval, y, line_height,
          cursor_boundaries, baseline_offset);
      g_ptr_array_add(line->fragments, fragment);
      g_ptr_array_add(out->lines, line);
      expected_start = end;
      y += line_height;
      if (i + 1 < line_count) {
        pango_layout_iter_next_line(iter);
      }
    }
    pango_layout_iter_free(iter);
    if (expected_start != text_size) {
      fast_path = false;
    }
    g_object_unref(full_layout);
    full_layout = NULL;
    if (fast_path) {
      g_byte_array_unref(cursor_boundaries);
      g_object_unref(boundary_layout);
      g_object_unref(compose_context);
      return true;
    }
    g_ptr_array_set_size(out->lines, 0);
  }

  GArray *line_breaks =
      line_break_positions_new(boundary_layout, text, (guint)text_size);
  g_object_unref(boundary_layout);

  GArray *cursor_positions =
      cursor_positions_new(cursor_boundaries, (guint)text_size);
  PangoLayout *shape_layout =
      layout_new(compose_context, text, 0, (guint)text_size, content.w,
                 font_description, attributes, rtl);
  pango_layout_set_width(shape_layout, -1);
  pango_layout_set_wrap(shape_layout, PANGO_WRAP_WORD_CHAR);
  PangoLayoutLine *shape_line =
      pango_layout_get_line_readonly(shape_layout, 0);
  if (shape_line == NULL || pango_layout_get_line_count(shape_layout) != 1 ||
      (guint)shape_line->length < text_size) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "El párrafo no pudo moldearse en una línea base Pango");
    g_array_unref(cursor_positions);
    g_array_unref(line_breaks);
    g_object_unref(shape_layout);
    g_byte_array_unref(cursor_boundaries);
    g_object_unref(compose_context);
    return false;
  }
  bool unidirectional = pango_line_is_unidirectional(shape_line);
  GHashTable *x_cache =
      g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  guint position = 0;
  double y = start_y;
  gsize attempts = 0;
  gsize max_attempts = text_size + exclusion_count + 1;
  bool empty_pending = text_size == 0;
  while (position < text_size || empty_pending) {
    if (++attempts > max_attempts) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                  "La composición no progresa; se detiene para evitar un ciclo");
      g_byte_array_unref(cursor_boundaries);
      g_array_unref(cursor_positions);
      g_hash_table_unref(x_cache);
      g_array_unref(line_breaks);
      g_object_unref(shape_layout);
      g_object_unref(compose_context);
      return false;
    }
    FTextLineFragments intervals = {0};
    if (!f_composition_get_line_fragments(
            content, y, line_height, min_fragment_width, exclusions,
            exclusion_count, exclusion_margin, &intervals, error)) {
      f_text_line_fragments_clear(&intervals);
      g_byte_array_unref(cursor_boundaries);
      g_array_unref(cursor_positions);
      g_hash_table_unref(x_cache);
      g_array_unref(line_breaks);
      g_object_unref(shape_layout);
      g_object_unref(compose_context);
      return false;
    }
    if (!intervals.has_space) {
      double next_y = intervals.next_y;
      f_text_line_fragments_clear(&intervals);
      if (!isfinite(next_y) || next_y <= y) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "No existe un intervalo capaz de contener la línea");
        g_byte_array_unref(cursor_boundaries);
        g_array_unref(cursor_positions);
        g_hash_table_unref(x_cache);
        g_array_unref(line_breaks);
        g_object_unref(shape_layout);
        g_object_unref(compose_context);
        return false;
      }
      y = next_y;
      continue;
    }

    FComposedTextLine *line = line_new(y, line_height, position);
    gint interval_index = rtl ? (gint)intervals.fragments->len - 1 : 0;
    gint interval_step = rtl ? -1 : 1;
    bool made_progress = false;
    double widest_interval = 0.0;
    for (guint used = 0; used < intervals.fragments->len; used++) {
      FTextLineFragment interval = g_array_index(
          intervals.fragments, FTextLineFragment, (guint)interval_index);
      interval_index += interval_step;
      widest_interval = MAX(widest_interval, interval.width);
      if (empty_pending) {
        FComposedTextFragment *fragment = make_fragment(
            compose_context, text, position, position, interval, y, line_height,
            font_description, attributes, cursor_boundaries, rtl,
            PANGO_WRAP_WORD);
        g_ptr_array_add(line->fragments, fragment);
        made_progress = true;
        empty_pending = false;
        break;
      }

      const GArray *breaks = line_breaks;
      PangoWrapMode wrap_mode = PANGO_WRAP_WORD;
      guint consumed = measure_first_fitting_range(
          shape_line, position, interval.width, breaks, unidirectional,
          x_cache);
      if (consumed == 0 && interval.width >= content.w - 1e-6) {
        /* Break an overlong token only when no exclusion fragments the line. */
        breaks = cursor_positions;
        wrap_mode = PANGO_WRAP_WORD_CHAR;
        consumed = measure_first_fitting_range(
            shape_line, position, interval.width, breaks, unidirectional,
            x_cache);
      }
      while (consumed > 0) {
        guint end = position + consumed;
        FComposedTextFragment *fragment = make_fragment(
            compose_context, text, position, end, interval, y, line_height,
            font_description, attributes, cursor_boundaries, rtl, wrap_mode);
        if (fragment_fits(fragment, interval.width, consumed)) {
          g_ptr_array_add(line->fragments, fragment);
          position = end;
          made_progress = true;
          break;
        }
        composed_fragment_free(fragment);
        consumed = previous_break(breaks, position, end);
      }
      if (!made_progress) {
        continue;
      }
      if (position == text_size) {
        break;
      }
    }
    f_text_line_fragments_clear(&intervals);
    if (!made_progress) {
      composed_line_free(line);
      if (widest_interval < content.w) {
        FTextLineFragments deferred = {0};
        double required_width = widest_interval + 1e-6;
        bool deferred_ok = f_composition_get_line_fragments(
            content, y, line_height, required_width, exclusions,
            exclusion_count, exclusion_margin, &deferred, error);
        if (deferred_ok && !deferred.has_space &&
            isfinite(deferred.next_y) && deferred.next_y > y) {
          y = deferred.next_y;
          f_text_line_fragments_clear(&deferred);
          continue;
        }
        f_text_line_fragments_clear(&deferred);
        if (!deferred_ok) {
          g_byte_array_unref(cursor_boundaries);
          g_array_unref(cursor_positions);
          g_hash_table_unref(x_cache);
          g_array_unref(line_breaks);
          g_object_unref(shape_layout);
          g_object_unref(compose_context);
          return false;
        }
      }
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "Ningún intervalo puede contener el siguiente cluster");
      g_byte_array_unref(cursor_boundaries);
      g_array_unref(cursor_positions);
      g_hash_table_unref(x_cache);
      g_array_unref(line_breaks);
      g_object_unref(shape_layout);
      g_object_unref(compose_context);
      return false;
    }
    line->end_byte = position;
    g_ptr_array_add(out->lines, line);
    if (position < text_size) {
      y += line_height;
      if (!isfinite(y)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "La posición vertical de composición desbordó");
        g_byte_array_unref(cursor_boundaries);
        g_array_unref(cursor_positions);
        g_hash_table_unref(x_cache);
        g_array_unref(line_breaks);
        g_object_unref(shape_layout);
        g_object_unref(compose_context);
        return false;
      }
    }
  }
  g_byte_array_unref(cursor_boundaries);
  g_array_unref(cursor_positions);
  g_hash_table_unref(x_cache);
  g_array_unref(line_breaks);
  g_object_unref(shape_layout);
  g_object_unref(compose_context);
  return true;
}

bool f_composition_compose_paragraph(
    PangoContext *context, const char *text, FRect content, double start_y,
    double line_height, double min_fragment_width, const FRect *exclusions,
    gsize exclusion_count, double exclusion_margin,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    FComposedParagraph *out, GError **error) {
  return composition_compose_paragraph_internal(
      context, text, content, start_y, line_height, min_fragment_width,
      exclusions, exclusion_count, exclusion_margin, font_description,
      attributes, false, PANGO_ALIGN_LEFT, out, error);
}

bool f_composition_compose_paragraph_aligned(
    PangoContext *context, const char *text, FRect content, double start_y,
    double line_height, double min_fragment_width, const FRect *exclusions,
    gsize exclusion_count, double exclusion_margin,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    PangoAlignment alignment, FComposedParagraph *out, GError **error) {
  return composition_compose_paragraph_internal(
      context, text, content, start_y, line_height, min_fragment_width,
      exclusions, exclusion_count, exclusion_margin, font_description,
      attributes, true, alignment, out, error);
}

static bool fragment_local_index(const FComposedTextFragment *fragment,
                                 guint byte_offset, guint *local) {
  if (fragment == NULL || fragment->layout == NULL ||
      byte_offset < fragment->start_byte || byte_offset > fragment->end_byte) {
    return false;
  }
  const char *text = pango_layout_get_text(fragment->layout);
  gsize length = strlen(text);
  guint offset = byte_offset - fragment->layout_text_start;
  if (!g_utf8_validate(text, -1, NULL) || !utf8_boundary(text, length, offset)) {
    return false;
  }
  if (!is_cursor_boundary(fragment->cursor_boundaries, byte_offset)) {
    return false;
  }
  *local = offset;
  return true;
}

bool f_composed_fragment_cursor_x(const FComposedTextFragment *fragment,
                                  guint byte_offset, bool weak,
                                  double *out_x) {
  guint local = 0;
  if (out_x == NULL || !fragment_local_index(fragment, byte_offset, &local)) {
    return false;
  }
  PangoRectangle strong;
  PangoRectangle weak_rect;
  pango_layout_get_cursor_pos(fragment->layout, (int)local, &strong,
                              &weak_rect);
  *out_x = fragment->rect.x +
           (double)(weak ? weak_rect.x : strong.x) / PANGO_SCALE;
  return isfinite(*out_x);
}

bool f_composed_fragment_hit_test(const FComposedTextFragment *fragment,
                                  double x, double y,
                                  guint *out_byte_offset) {
  if (fragment == NULL || fragment->layout == NULL ||
      out_byte_offset == NULL || !isfinite(x) || !isfinite(y)) {
    return false;
  }
  int index = 0;
  int trailing = 0;
  if (fragment->line != NULL) {
    pango_layout_line_x_to_index(fragment->line,
                                 (int)llround(x * PANGO_SCALE), &index,
                                 &trailing);
  } else {
    pango_layout_xy_to_index(fragment->layout,
                             (int)llround(x * PANGO_SCALE),
                             (int)llround(y * PANGO_SCALE), &index, &trailing);
  }
  const char *text = pango_layout_get_text(fragment->layout);
  gsize length = strlen(text);
  guint local = (guint)CLAMP(index, 0, (int)MIN(length, G_MAXINT));
  const char *cursor = text + local;
  for (int i = 0; i < trailing && (gsize)(cursor - text) < length; i++) {
    cursor = g_utf8_next_char(cursor);
  }
  guint byte_offset = fragment->layout_text_start + (guint)(cursor - text);
  byte_offset = CLAMP(byte_offset, fragment->start_byte, fragment->end_byte);
  if (!is_cursor_boundary(fragment->cursor_boundaries, byte_offset)) {
    guint lower = byte_offset;
    guint upper = byte_offset;
    bool found = false;
    while (lower > fragment->start_byte || upper < fragment->end_byte) {
      if (lower > fragment->start_byte) {
        lower--;
        while (lower > fragment->start_byte &&
               !utf8_boundary(text, length,
                              lower - fragment->layout_text_start)) {
          lower--;
        }
        if (is_cursor_boundary(fragment->cursor_boundaries, lower)) {
          byte_offset = lower;
          found = true;
          break;
        }
      }
      if (upper < fragment->end_byte) {
        upper++;
        while (upper < fragment->end_byte &&
               !utf8_boundary(text, length,
                              upper - fragment->layout_text_start)) {
          upper++;
        }
        if (is_cursor_boundary(fragment->cursor_boundaries, upper)) {
          byte_offset = upper;
          found = true;
          break;
        }
      }
    }
    if (!found) {
      return false;
    }
  }
  *out_byte_offset = byte_offset;
  return true;
}

GArray *f_composed_fragment_selection_rects(
    const FComposedTextFragment *fragment, guint start_byte, guint end_byte,
    GError **error) {
  GArray *rects = g_array_new(FALSE, FALSE, sizeof(FRect));
  if (fragment == NULL || fragment->layout == NULL || start_byte > end_byte) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Rango de selección inválido");
    return rects;
  }
  guint start = MAX(start_byte, fragment->start_byte);
  guint end = MIN(end_byte, fragment->end_byte);
  if (start >= end) {
    return rects;
  }
  guint local_start = 0;
  guint local_end = 0;
  if (!fragment_local_index(fragment, start, &local_start) ||
      !fragment_local_index(fragment, end, &local_end)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "La selección corta un cluster UTF-8");
    return rects;
  }
  PangoLayoutLine *line = fragment->line != NULL
                              ? fragment->line
                              : pango_layout_get_line_readonly(fragment->layout,
                                                               0);
  if (line == NULL) {
    return rects;
  }
  int *ranges = NULL;
  int range_count = 0;
  pango_layout_line_get_x_ranges(line, (int)local_start, (int)local_end, &ranges,
                                &range_count);
  for (int i = 0; i < range_count; i++) {
    double x1 = fragment->rect.x + (double)ranges[i * 2] / PANGO_SCALE;
    double x2 = fragment->rect.x + (double)ranges[i * 2 + 1] / PANGO_SCALE;
    FRect rect = {MIN(x1, x2), fragment->rect.y, fabs(x2 - x1),
                  fragment->rect.h};
    g_array_append_val(rects, rect);
  }
  g_free(ranges);
  return rects;
}