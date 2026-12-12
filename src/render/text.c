#include "text.h"

#include <math.h>
#include <string.h>

#include "layout/text_composition.h"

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
  bool composed_ok = f_composition_compose_paragraph(
      context, text, f_rect(0.0, 0.0, available_width, 1e9), 0.0, 1.0, 1.0,
      NULL, 0, 0.0, font, attributes, &composed, &error);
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
