#include "text.h"

#include <math.h>
#include <string.h>

#include "layout/text_composition.h"

static PangoAlignment paragraph_alignment(const FParagraph *paragraph);

static void insert_attr(PangoAttrList *attrs, PangoAttribute *attr,
                        guint start, guint end) {
  attr->start_index = start;
  attr->end_index = end;
  pango_attr_list_insert(attrs, attr);
}

double f_paragraph_font_size(const char *style) {
  if (style == NULL) {
    return F_TEXT_BODY_SIZE;
  }
  if (strcmp(style, "h1") == 0) return 28.0;
  if (strcmp(style, "h2") == 0) return 22.0;
  if (strcmp(style, "h3") == 0) return 18.0;
  if (strcmp(style, "code") == 0) return 13.5;
  return F_TEXT_BODY_SIZE;
}

PangoWeight f_paragraph_weight(const char *style) {
  if (style != NULL &&
      (strcmp(style, "h1") == 0 || strcmp(style, "h2") == 0 ||
       strcmp(style, "h3") == 0)) {
    return PANGO_WEIGHT_BOLD;
  }
  return PANGO_WEIGHT_NORMAL;
}

PangoStyle f_paragraph_font_style(const char *style) {
  if (style != NULL && strcmp(style, "quote") == 0) {
    return PANGO_STYLE_ITALIC;
  }
  return PANGO_STYLE_NORMAL;
}

const char *f_paragraph_font_family(const char *style) {
  if (style != NULL && strcmp(style, "code") == 0) {
    return "monospace";
  }
  return "Sans";
}

static bool parse_hex_color(const char *text, double rgb[3]) {
  if (text == NULL || text[0] != '#') {
    return false;
  }
  const char *hex = text + 1;
  size_t length = strlen(hex);
  if (length == 3) {
    for (int i = 0; i < 3; i++) {
      if (!g_ascii_isxdigit(hex[i])) {
        return false;
      }
      char pair[3] = {hex[i], hex[i], 0};
      rgb[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
    return true;
  }
  if (length == 6) {
    for (int i = 0; i < 3; i++) {
      char pair[3] = {hex[i * 2], hex[i * 2 + 1], 0};
      if (!g_ascii_isxdigit(pair[0]) || !g_ascii_isxdigit(pair[1])) {
        return false;
      }
      rgb[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
    return true;
  }
  return false;
}

static char *paragraph_marker(const FParagraph *paragraph, guint index) {
  if (paragraph->style == NULL) {
    return g_strdup("");
  }
  if (strcmp(paragraph->style, "list_item") == 0) {
    return g_strdup("•  ");
  }
  if (strcmp(paragraph->style, "ordered_list_item") == 0) {
    return g_strdup_printf("%u.  ", index + 1);
  }
  if (strcmp(paragraph->style, "checklist_item") == 0) {
    return g_strdup(paragraph->checked == 1 ? "☑  " : "☐  ");
  }
  return g_strdup("");
}

static char *paragraph_full_text(const FParagraph *paragraph, guint index,
                                 guint *marker_length) {
  char *marker = paragraph_marker(paragraph, index);
  char *body = f_paragraph_plain_text(paragraph);
  char *full = g_strconcat(marker, body, NULL);
  if (marker_length != NULL) {
    *marker_length = (guint)strlen(marker);
  }
  g_free(marker);
  g_free(body);
  return full;
}

char *f_paragraph_editor_text(const FParagraph *paragraph) {
  return f_paragraph_plain_text(paragraph);
}

static void add_mark_attributes(PangoAttrList *attrs, const char *mark,
                                 guint start, guint end) {
  if (strcmp(mark, "bold") == 0) {
    insert_attr(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD), start, end);
  } else if (strcmp(mark, "italic") == 0) {
    insert_attr(attrs, pango_attr_style_new(PANGO_STYLE_ITALIC), start, end);
  } else if (strcmp(mark, "underline") == 0) {
    insert_attr(attrs, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), start, end);
  } else if (strcmp(mark, "strikethrough") == 0) {
    insert_attr(attrs, pango_attr_strikethrough_new(TRUE), start, end);
  } else if (strcmp(mark, "code") == 0) {
    insert_attr(attrs, pango_attr_family_new("monospace"), start, end);
    insert_attr(attrs, pango_attr_background_new(0xe8e8, 0xe8e8, 0xe8e8), start, end);
    /* Fixed dark foreground: the code background is light in every theme. */
    insert_attr(attrs, pango_attr_foreground_new(0x2020, 0x2020, 0x2020), start, end);
  } else if (strcmp(mark, "highlight") == 0) {
    insert_attr(attrs, pango_attr_background_new(0xfff0, 0xe040, 0x4040), start, end);
  } else if (strcmp(mark, "superscript") == 0) {
    insert_attr(attrs, pango_attr_rise_new(6000), start, end);
    insert_attr(attrs, pango_attr_scale_new(0.8), start, end);
  } else if (strcmp(mark, "subscript") == 0) {
    insert_attr(attrs, pango_attr_rise_new(-4000), start, end);
    insert_attr(attrs, pango_attr_scale_new(0.8), start, end);
  }
}

static PangoAttrList *attributes_for(const FParagraph *paragraph,
                                      guint marker_length) {
  PangoAttrList *attrs = pango_attr_list_new();
  guint offset = marker_length;
  for (guint i = 0; i < paragraph->spans->len; i++) {
    FSpan *span = g_ptr_array_index(paragraph->spans, i);
    guint length = (guint)strlen(span->text);
    guint start = offset;
    guint end = offset + length;
    for (guint m = 0; m < span->marks->len; m++) {
      add_mark_attributes(attrs, g_ptr_array_index(span->marks, m), start, end);
    }
    double rgb[3];
    if (span->color != NULL && parse_hex_color(span->color, rgb)) {
      PangoAttribute *color = pango_attr_foreground_new(
          (guint16)(rgb[0] * 65535.0), (guint16)(rgb[1] * 65535.0),
          (guint16)(rgb[2] * 65535.0));
      color->start_index = start;
      color->end_index = end;
      pango_attr_list_insert(attrs, color);
    }
    if (span->link != NULL && *span->link != '\0') {
      PangoAttribute *link_color = pango_attr_foreground_new(0x1a1a, 0x4c4c, 0xd0d0);
      link_color->start_index = start;
      link_color->end_index = end;
      pango_attr_list_insert(attrs, link_color);
      PangoAttribute *underline = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
      underline->start_index = start;
      underline->end_index = end;
      pango_attr_list_insert(attrs, underline);
    }
    offset = end;
  }
  return attrs;
}

static void configure_layout(PangoLayout *layout, const FParagraph *paragraph,
                             const char *text, double width, guint marker_length) {
  pango_layout_set_text(layout, text, -1);
  PangoAttrList *attrs = attributes_for(paragraph, marker_length);
  pango_layout_set_attributes(layout, attrs);
  pango_attr_list_unref(attrs);
  if (width > 0) {
    pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  }
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, f_paragraph_font_family(paragraph->style));
  pango_font_description_set_size(
      font, (int)(f_paragraph_font_size(paragraph->style) * PANGO_SCALE));
  pango_font_description_set_weight(font, f_paragraph_weight(paragraph->style));
  pango_font_description_set_style(font, f_paragraph_font_style(paragraph->style));
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
}

static double paragraph_spacing_before(const char *style) {
  if (style == NULL) {
    return 0;
  }
  if (strcmp(style, "h1") == 0) return 18.0;
  if (strcmp(style, "h2") == 0) return 14.0;
  if (strcmp(style, "h3") == 0) return 10.0;
  return 0;
}

static double paragraph_spacing_after(const char *style) {
  if (style == NULL) {
    return F_TEXT_LINE_SPACING;
  }
  if (strcmp(style, "h1") == 0) return 12.0;
  if (strcmp(style, "h2") == 0) return 9.0;
  if (strcmp(style, "h3") == 0) return 6.0;
  if (strcmp(style, "code") == 0) return 8.0;
  return F_TEXT_LINE_SPACING;
}

static double paragraph_indent(const FParagraph *paragraph) {
  double indent = (double)paragraph->indent * 16.0;
  if (paragraph->style != NULL && strcmp(paragraph->style, "quote") == 0) {
    indent += 12.0;
  }
  return indent;
}

double f_paragraph_measure(PangoContext *context, const FParagraph *paragraph,
                           guint index, double width) {
  if (paragraph == NULL || context == NULL) {
    return 0;
  }
  guint marker_length = 0;
  char *text = paragraph_full_text(paragraph, index, &marker_length);
  PangoAttrList *attributes = attributes_for(paragraph, marker_length);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font,
                                    f_paragraph_font_family(paragraph->style));
  pango_font_description_set_size(
      font, (int)(f_paragraph_font_size(paragraph->style) * PANGO_SCALE));
  pango_font_description_set_weight(font, f_paragraph_weight(paragraph->style));
  pango_font_description_set_style(font,
                                   f_paragraph_font_style(paragraph->style));
  double available_width = MAX(width - paragraph_indent(paragraph), 1.0);
  FComposedParagraph composed = {0};
  f_composed_paragraph_init(&composed);
  GError *error = NULL;
  bool composed_ok = f_composition_compose_paragraph_aligned(
      context, text, f_rect(0.0, 0.0, available_width, 1e9), 0.0, 1.0, 1.0,
      NULL, 0, 0.0, font, attributes, paragraph_alignment(paragraph),
      &composed, &error);
  double layout_height = 0.0;
  if (composed_ok && composed.lines->len > 0) {
    FComposedTextLine *last =
        g_ptr_array_index(composed.lines, composed.lines->len - 1);
    layout_height = last->y + last->height;
  } else {
    PangoLayout *layout = pango_layout_new(context);
    configure_layout(layout, paragraph, text, available_width, marker_length);
    int pixel_height = 0;
    pango_layout_get_pixel_size(layout, NULL, &pixel_height);
    layout_height = (double)pixel_height;
    g_object_unref(layout);
  }
  g_clear_error(&error);
  f_composed_paragraph_clear(&composed);
  pango_font_description_free(font);
  pango_attr_list_unref(attributes);
  g_free(text);
  return layout_height + paragraph_spacing_before(paragraph->style) +
         paragraph_spacing_after(paragraph->style);
}

double f_paragraph_draw(cairo_t *cr, const FParagraph *paragraph, guint index,
                        double x, double y, double width) {
  if (paragraph == NULL || cr == NULL) {
    return 0;
  }
  double cursor = y + paragraph_spacing_before(paragraph->style);
  guint marker_length = 0;
  char *text = paragraph_full_text(paragraph, index, &marker_length);
  double available_width = MAX(width - paragraph_indent(paragraph), 1.0);
  PangoLayout *layout = pango_cairo_create_layout(cr);
  pango_context_set_matrix(pango_layout_get_context(layout), NULL);
  configure_layout(layout, paragraph, text, available_width, marker_length);
  pango_layout_set_alignment(
      layout, paragraph->align != NULL && strcmp(paragraph->align, "center") == 0
                  ? PANGO_ALIGN_CENTER
                  : (paragraph->align != NULL &&
                             strcmp(paragraph->align, "right") == 0
                         ? PANGO_ALIGN_RIGHT
                         : PANGO_ALIGN_LEFT));
  int layout_height = 0;
  pango_layout_get_pixel_size(layout, NULL, &layout_height);
  cairo_move_to(cr, x + paragraph_indent(paragraph), cursor);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  g_free(text);
  return (double)layout_height + paragraph_spacing_before(paragraph->style) +
         paragraph_spacing_after(paragraph->style);
}

double f_text_measure(PangoContext *context, const FTextContent *content,
                      double width) {
  if (content == NULL || context == NULL) {
    return 0;
  }
  double total = 0;
  for (guint i = 0; i < content->paragraphs->len; i++) {
    total += f_paragraph_measure(
        context, g_ptr_array_index(content->paragraphs, i), i, width);
  }
  return total;
}

void f_text_draw(cairo_t *cr, const FTextContent *content, double x, double y,
                 double width) {
  if (content == NULL || cr == NULL) {
    return;
  }
  double cursor = y;
  for (guint i = 0; i < content->paragraphs->len; i++) {
    cursor += f_paragraph_draw(
        cr, g_ptr_array_index(content->paragraphs, i), i, x, cursor, width);
  }
}

static PangoAlignment paragraph_alignment(const FParagraph *paragraph) {
  if (paragraph->align != NULL && strcmp(paragraph->align, "center") == 0) {
    return PANGO_ALIGN_CENTER;
  }
  if (paragraph->align != NULL && strcmp(paragraph->align, "right") == 0) {
    return PANGO_ALIGN_RIGHT;
  }
  return PANGO_ALIGN_LEFT;
}

static bool compose_paragraph_with_exclusions(
    PangoContext *context, const FParagraph *paragraph, guint index,
    double width, double start_y, const FRect *exclusions,
    gsize exclusion_count, double margin, FComposedParagraph *composed,
    char **text_out, guint *marker_length_out, PangoFontDescription **font_out,
    PangoAttrList **attributes_out) {
  guint marker_length = 0;
  char *text = paragraph_full_text(paragraph, index, &marker_length);
  PangoAttrList *attributes = attributes_for(paragraph, marker_length);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font,
                                    f_paragraph_font_family(paragraph->style));
  pango_font_description_set_size(
      font, (int)(f_paragraph_font_size(paragraph->style) * PANGO_SCALE));
  pango_font_description_set_weight(font, f_paragraph_weight(paragraph->style));
  pango_font_description_set_style(font,
                                   f_paragraph_font_style(paragraph->style));
  double indent = paragraph_indent(paragraph);
  double available_width = MAX(width - indent, 1.0);
  double minimum_fragment_width =
      CLAMP(available_width * 0.45, 160.0, 240.0);
  GError *compose_error = NULL;
  bool ok = f_composition_compose_paragraph_aligned(
      context, text,
      f_rect(indent, 0.0, available_width, 1e9),
      start_y + paragraph_spacing_before(paragraph->style), 1.0,
      minimum_fragment_width,
      exclusions, exclusion_count, margin, font, attributes,
      paragraph_alignment(paragraph), composed, &compose_error);
  if (!ok) {
    g_warning("No se pudo componer el texto alrededor de la exclusión: %s",
              compose_error == NULL ? "error desconocido"
                                    : compose_error->message);
    g_clear_error(&compose_error);
    g_free(text);
    pango_attr_list_unref(attributes);
    pango_font_description_free(font);
    return false;
  }
  g_clear_error(&compose_error);
  *text_out = text;
  *marker_length_out = marker_length;
  *font_out = font;
  *attributes_out = attributes;
  return true;
}

static double composed_paragraph_height(const FComposedParagraph *composed,
                                        double start_y,
                                        const FParagraph *paragraph) {
  double bottom = start_y;
  if (composed->lines->len > 0) {
    FComposedTextLine *last =
        g_ptr_array_index(composed->lines, composed->lines->len - 1);
    bottom = last->y + last->height;
  }
  return MAX(bottom - start_y, 0.0) +
         paragraph_spacing_after(paragraph->style);
}

static void debug_composed_paragraph(const char *phase, guint paragraph_index,
                                     const FComposedParagraph *composed,
                                     double height, PangoContext *context,
                                     const PangoFontDescription *font) {
  static guint draw_reports = 0;
  if (g_getenv("FOLIO_DEBUG_CANVAS") == NULL) {
    return;
  }
  if (strcmp(phase, "draw") == 0 && draw_reports++ >= 48) {
    return;
  }
  PangoFontMetrics *metrics = pango_context_get_metrics(context, font, NULL);
  const PangoMatrix *matrix = pango_context_get_matrix(context);
  FComposedTextLine *last = composed->lines->len > 0
                                ? g_ptr_array_index(
                                      composed->lines,
                                      composed->lines->len - 1)
                                : NULL;
  g_printerr("text-%s p=%u lines=%u height=%.1f font=%.1f metrics=%.1f "
             "matrix=(%.3f,%.3f) last=(%.1f,%.1f,%u..%u)\n",
             phase, paragraph_index, composed->lines->len, height,
             pango_font_description_get_size(font) / (double)PANGO_SCALE,
             (pango_font_metrics_get_ascent(metrics) +
              pango_font_metrics_get_descent(metrics)) /
                 (double)PANGO_SCALE,
             matrix == NULL ? 1.0 : matrix->xx,
             matrix == NULL ? 1.0 : matrix->yy, last == NULL ? 0.0 : last->y,
             last == NULL ? 0.0 : last->height,
             last == NULL ? 0 : last->start_byte,
             last == NULL ? 0 : last->end_byte);
  pango_font_metrics_unref(metrics);
}

double f_text_measure_composed(PangoContext *context,
                               const FTextContent *content, double width,
                               const FRect *exclusions,
                               gsize exclusion_count, double margin) {
  if (content == NULL || context == NULL || content->paragraphs == NULL) {
    return 0.0;
  }
  if (exclusion_count == 0) {
    return f_text_measure(context, content, width);
  }
  double y = 0.0;
  for (guint i = 0; i < content->paragraphs->len; i++) {
    FParagraph *paragraph = g_ptr_array_index(content->paragraphs, i);
    if (paragraph == NULL) {
      continue;
    }
    FComposedParagraph composed = {0};
    f_composed_paragraph_init(&composed);
    char *text = NULL;
    guint marker_length = 0;
    PangoFontDescription *font = NULL;
    PangoAttrList *attributes = NULL;
    if (!compose_paragraph_with_exclusions(
            context, paragraph, i, width, y, exclusions, exclusion_count,
            margin, &composed, &text, &marker_length, &font, &attributes)) {
      f_composed_paragraph_clear(&composed);
      return 0.0;
    }
    double paragraph_height = composed_paragraph_height(&composed, y, paragraph);
    debug_composed_paragraph("measure", i, &composed, paragraph_height,
                             context, font);
    y += paragraph_height;
    g_free(text);
    pango_attr_list_unref(attributes);
    pango_font_description_free(font);
    f_composed_paragraph_clear(&composed);
  }
  return y;
}

double f_paragraph_cursor_y(PangoContext *context,
                            const FParagraph *paragraph, guint index,
                            double width, guint64 byte_offset) {
  return f_paragraph_cursor_y_composed(context, paragraph, index, width, 0.0,
                                       byte_offset, NULL, 0, 0.0);
}

double f_paragraph_measure_composed(PangoContext *context,
                                    const FParagraph *paragraph, guint index,
                                    double width, double start_y,
                                    const FRect *exclusions,
                                    gsize exclusion_count, double margin) {
  if (context == NULL || paragraph == NULL || !isfinite(width) ||
      width <= 0.0 || !isfinite(start_y)) {
    return 0.0;
  }
  FComposedParagraph composed = {0};
  f_composed_paragraph_init(&composed);
  char *text = NULL;
  guint marker_length = 0;
  PangoFontDescription *font = NULL;
  PangoAttrList *attributes = NULL;
  if (!compose_paragraph_with_exclusions(
          context, paragraph, index, width, start_y, exclusions,
          exclusion_count, margin, &composed, &text, &marker_length, &font,
          &attributes)) {
    f_composed_paragraph_clear(&composed);
    return 0.0;
  }
  double height = composed_paragraph_height(&composed, start_y, paragraph);
  g_free(text);
  pango_attr_list_unref(attributes);
  pango_font_description_free(font);
  f_composed_paragraph_clear(&composed);
  return height;
}

double f_paragraph_cursor_y_composed(
    PangoContext *context, const FParagraph *paragraph, guint index,
    double width, double start_y, guint64 byte_offset,
    const FRect *exclusions, gsize exclusion_count, double margin) {
  if (context == NULL || paragraph == NULL || !isfinite(width) ||
      width <= 0.0 || !isfinite(start_y)) {
    return start_y;
  }
  FComposedParagraph composed = {0};
  f_composed_paragraph_init(&composed);
  char *text = NULL;
  guint marker_length = 0;
  PangoFontDescription *font = NULL;
  PangoAttrList *attributes = NULL;
  if (!compose_paragraph_with_exclusions(
          context, paragraph, index, width, start_y, exclusions,
          exclusion_count, margin, &composed, &text, &marker_length, &font,
          &attributes)) {
    f_composed_paragraph_clear(&composed);
    return start_y;
  }
  guint target = marker_length +
                 (guint)MIN(byte_offset,
                            (guint64)(strlen(text) - marker_length));
  double result = composed.lines->len > 0
                      ? ((FComposedTextLine *)g_ptr_array_index(
                             composed.lines, 0))->y
                      : start_y;
  for (guint i = 0; i < composed.lines->len; i++) {
    FComposedTextLine *line = g_ptr_array_index(composed.lines, i);
    if (target >= line->start_byte && target <= line->end_byte) {
      result = line->y;
      break;
    }
  }
  g_free(text);
  pango_attr_list_unref(attributes);
  pango_font_description_free(font);
  f_composed_paragraph_clear(&composed);
  return result;
}

static void text_draw_composed_internal(
    cairo_t *cr, const FTextContent *content, double x, double y,
    double width, const FRect *exclusions, gsize exclusion_count,
    double margin, bool editing, guint32 cursor_paragraph,
    guint64 cursor_byte_offset, bool has_selection,
    guint32 selection_start_paragraph, guint64 selection_start_byte,
    guint32 selection_end_paragraph, guint64 selection_end_byte) {
  if (content == NULL || cr == NULL || content->paragraphs == NULL) {
    return;
  }
  if (exclusion_count == 0 && !editing) {
    f_text_draw(cr, content, x, y, width);
    return;
  }
  PangoContext *context = pango_cairo_create_context(cr);
  /* The canvas zoom is a view transform, not a document reflow. */
  pango_context_set_matrix(context, NULL);
  double paragraph_y = 0.0;
  for (guint i = 0; i < content->paragraphs->len; i++) {
    FParagraph *paragraph = g_ptr_array_index(content->paragraphs, i);
    if (paragraph == NULL) {
      continue;
    }
    FComposedParagraph composed = {0};
    f_composed_paragraph_init(&composed);
    char *text = NULL;
    guint marker_length = 0;
    PangoFontDescription *font = NULL;
    PangoAttrList *attributes = NULL;
    if (!compose_paragraph_with_exclusions(
            context, paragraph, i, width, paragraph_y, exclusions,
            exclusion_count, margin, &composed, &text, &marker_length, &font,
            &attributes)) {
      g_free(text);
      g_clear_pointer(&attributes, pango_attr_list_unref);
      g_clear_pointer(&font, pango_font_description_free);
      f_composed_paragraph_clear(&composed);
      g_object_unref(context);
      return;
    }
    for (guint line_index = 0; line_index < composed.lines->len;
         line_index++) {
      FComposedTextLine *line =
          g_ptr_array_index(composed.lines, line_index);
      for (guint fragment_index = 0; fragment_index < line->fragments->len;
           fragment_index++) {
        FComposedTextFragment *fragment =
            g_ptr_array_index(line->fragments, fragment_index);
        if (fragment->line == NULL) {
          pango_layout_set_alignment(fragment->layout,
                                     paragraph_alignment(paragraph));
        }
      }
    }
    if (editing && has_selection &&
        i >= selection_start_paragraph && i <= selection_end_paragraph) {
      guint body_length = (guint)strlen(text) - marker_length;
      guint start = i == selection_start_paragraph
                        ? (guint)MIN(selection_start_byte, body_length)
                        : 0;
      guint end = i == selection_end_paragraph
                      ? (guint)MIN(selection_end_byte, body_length)
                      : body_length;
      if (end > start) {
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0.24, 0.48, 0.86, 0.32);
        for (guint line_index = 0; line_index < composed.lines->len;
             line_index++) {
          FComposedTextLine *line =
              g_ptr_array_index(composed.lines, line_index);
          for (guint fragment_index = 0;
               fragment_index < line->fragments->len; fragment_index++) {
            FComposedTextFragment *fragment =
                g_ptr_array_index(line->fragments, fragment_index);
            GError *selection_error = NULL;
            GArray *rects = f_composed_fragment_selection_rects(
                fragment, marker_length + start, marker_length + end,
                &selection_error);
            for (guint rect_index = 0; rect_index < rects->len; rect_index++) {
              FRect rect = g_array_index(rects, FRect, rect_index);
              cairo_rectangle(cr, x + rect.x, y + rect.y, rect.w, rect.h);
            }
            cairo_fill(cr);
            g_array_unref(rects);
            g_clear_error(&selection_error);
          }
        }
        cairo_restore(cr);
      }
    }
    for (guint line_index = 0; line_index < composed.lines->len;
         line_index++) {
      FComposedTextLine *line =
          g_ptr_array_index(composed.lines, line_index);
      for (guint fragment_index = 0; fragment_index < line->fragments->len;
           fragment_index++) {
        FComposedTextFragment *fragment =
            g_ptr_array_index(line->fragments, fragment_index);
        if (fragment->line != NULL) {
          cairo_move_to(cr, x + fragment->rect.x,
                        y + fragment->rect.y + fragment->baseline_offset);
          pango_cairo_show_layout_line(cr, fragment->line);
        } else {
          cairo_move_to(cr, x + fragment->rect.x, y + fragment->rect.y);
          pango_cairo_show_layout(cr, fragment->layout);
        }
      }
    }
    if (editing && i == cursor_paragraph) {
      guint target = marker_length +
                     (guint)MIN(cursor_byte_offset,
                                (guint64)(strlen(text) - marker_length));
      bool cursor_drawn = false;
      for (guint line_index = 0;
           line_index < composed.lines->len && !cursor_drawn; line_index++) {
        FComposedTextLine *line =
            g_ptr_array_index(composed.lines, line_index);
        for (guint fragment_index = 0;
             fragment_index < line->fragments->len; fragment_index++) {
          FComposedTextFragment *fragment =
              g_ptr_array_index(line->fragments, fragment_index);
          if (target < fragment->start_byte || target > fragment->end_byte) {
            continue;
          }
          double cursor_x = 0.0;
          if (f_composed_fragment_cursor_x(fragment, target, false,
                                           &cursor_x)) {
            cairo_save(cr);
            cairo_set_source_rgb(cr, 0.12, 0.31, 0.72);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, x + cursor_x, y + fragment->rect.y);
            cairo_line_to(cr, x + cursor_x,
                          y + fragment->rect.y + fragment->rect.h);
            cairo_stroke(cr);
            cairo_restore(cr);
            cursor_drawn = true;
            break;
          }
        }
      }
    }
    double paragraph_height =
        composed_paragraph_height(&composed, paragraph_y, paragraph);
    debug_composed_paragraph("draw", i, &composed, paragraph_height, context,
                             font);
    paragraph_y += paragraph_height;
    g_free(text);
    pango_attr_list_unref(attributes);
    pango_font_description_free(font);
    f_composed_paragraph_clear(&composed);
  }
  g_object_unref(context);
}

void f_text_draw_composed(cairo_t *cr, const FTextContent *content, double x,
                          double y, double width, const FRect *exclusions,
                          gsize exclusion_count, double margin) {
  text_draw_composed_internal(cr, content, x, y, width, exclusions,
                              exclusion_count, margin, false, 0, 0, false, 0,
                              0, 0, 0);
}

void f_text_draw_composed_editor(
    cairo_t *cr, const FTextContent *content, double x, double y,
    double width, const FRect *exclusions, gsize exclusion_count,
    double margin, guint32 cursor_paragraph, guint64 cursor_byte_offset,
    bool has_selection, guint32 selection_start_paragraph,
    guint64 selection_start_byte, guint32 selection_end_paragraph,
    guint64 selection_end_byte) {
  text_draw_composed_internal(
      cr, content, x, y, width, exclusions, exclusion_count, margin, true,
      cursor_paragraph, cursor_byte_offset, has_selection,
      selection_start_paragraph, selection_start_byte,
      selection_end_paragraph, selection_end_byte);
}

bool f_text_hit_test_composed(PangoContext *context,
                              const FTextContent *content, double width,
                              const FRect *exclusions,
                              gsize exclusion_count, double margin,
                              double x, double y, guint32 *paragraph,
                              guint64 *byte_offset) {
  if (context == NULL || content == NULL || content->paragraphs == NULL ||
      paragraph == NULL || byte_offset == NULL || !isfinite(x) ||
      !isfinite(y) || !isfinite(width) || width <= 0.0) {
    return false;
  }
  double paragraph_y = 0.0;
  double best_score = INFINITY;
  guint32 best_paragraph = 0;
  guint64 best_byte = 0;
  bool found = false;
  for (guint i = 0; i < content->paragraphs->len; i++) {
    FParagraph *current = g_ptr_array_index(content->paragraphs, i);
    if (current == NULL) {
      continue;
    }
    FComposedParagraph composed = {0};
    f_composed_paragraph_init(&composed);
    char *text = NULL;
    guint marker_length = 0;
    PangoFontDescription *font = NULL;
    PangoAttrList *attributes = NULL;
    if (!compose_paragraph_with_exclusions(
            context, current, i, width, paragraph_y, exclusions,
            exclusion_count, margin, &composed, &text, &marker_length, &font,
            &attributes)) {
      f_composed_paragraph_clear(&composed);
      return false;
    }
    for (guint line_index = 0; line_index < composed.lines->len; line_index++) {
      FComposedTextLine *line = g_ptr_array_index(composed.lines, line_index);
      for (guint fragment_index = 0; fragment_index < line->fragments->len;
           fragment_index++) {
        FComposedTextFragment *fragment =
            g_ptr_array_index(line->fragments, fragment_index);
        double dx = x < fragment->rect.x
                        ? fragment->rect.x - x
                        : x > f_rect_right(fragment->rect)
                              ? x - f_rect_right(fragment->rect)
                              : 0.0;
        double dy = y < fragment->rect.y
                        ? fragment->rect.y - y
                        : y > f_rect_bottom(fragment->rect)
                              ? y - f_rect_bottom(fragment->rect)
                              : 0.0;
        double score = dy * 10000.0 + dx;
        if (score >= best_score) {
          continue;
        }
        double local_x = CLAMP(x, fragment->rect.x,
                               f_rect_right(fragment->rect)) -
                         fragment->rect.x;
        double local_y = CLAMP(y, fragment->rect.y,
                               f_rect_bottom(fragment->rect)) -
                         fragment->rect.y;
        guint absolute_byte = 0;
        if (!f_composed_fragment_hit_test(fragment, local_x, local_y,
                                          &absolute_byte)) {
          continue;
        }
        guint body_length = (guint)strlen(text) - marker_length;
        best_paragraph = i;
        best_byte = absolute_byte <= marker_length
                        ? 0
                        : MIN((guint64)(absolute_byte - marker_length),
                              (guint64)body_length);
        best_score = score;
        found = true;
      }
    }
    paragraph_y += composed_paragraph_height(&composed, paragraph_y, current);
    g_free(text);
    pango_attr_list_unref(attributes);
    pango_font_description_free(font);
    f_composed_paragraph_clear(&composed);
  }
  if (found) {
    *paragraph = best_paragraph;
    *byte_offset = best_byte;
  }
  return found;
}
