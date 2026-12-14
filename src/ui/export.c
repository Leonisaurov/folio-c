#include "export.h"

#include <cairo-pdf.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <string.h>

#include "core/str.h"
#include "render/image.h"
#include "render/text.h"
#include "store/assets.h"
#include "store/atomic.h"

const char *f_export_extension(FExportFormat format) {
  switch (format) {
    case F_EXPORT_MARKDOWN: return "md";
    case F_EXPORT_HTML: return "html";
    case F_EXPORT_PDF: return "pdf";
  }
  return "txt";
}

const char *f_export_label(FExportFormat format) {
  switch (format) {
    case F_EXPORT_MARKDOWN: return "Markdown";
    case F_EXPORT_HTML: return "HTML";
    case F_EXPORT_PDF: return "PDF";
  }
  return "Texto";
}

bool f_export_parse_format(const char *text, FExportFormat *out) {
  if (text == NULL || out == NULL) {
    return false;
  }
  if (g_ascii_strcasecmp(text, "md") == 0 ||
      g_ascii_strcasecmp(text, "markdown") == 0) {
    *out = F_EXPORT_MARKDOWN;
    return true;
  }
  if (g_ascii_strcasecmp(text, "html") == 0) {
    *out = F_EXPORT_HTML;
    return true;
  }
  if (g_ascii_strcasecmp(text, "pdf") == 0) {
    *out = F_EXPORT_PDF;
    return true;
  }
  return false;
}

/* ------------------------------------------------------------ shared bits */

static char *assets_folder_for(const char *export_path) {
  char *dir = g_path_get_dirname(export_path);
  char *base = g_path_get_basename(export_path);
  char *dot = strrchr(base, '.');
  if (dot != NULL) {
    *dot = '\0';
  }
  char *folder = g_strdup_printf("%s/%s_assets", dir, base);
  g_free(dir);
  g_free(base);
  return folder;
}

/* Copies an asset next to the export and returns its relative path. */
static char *copy_asset(FVault *vault, const char *hash, const char *export_path,
                        GError **error) {
  if (vault == NULL || hash == NULL || *hash == '\0') {
    return NULL;
  }
  char *source = f_assets_display_path(vault, hash, error);
  if (source == NULL) {
    return NULL;
  }
  char *folder = assets_folder_for(export_path);
  if (!f_ensure_dir(folder, error)) {
    g_free(folder);
    g_free(source);
    return NULL;
  }
  char *name = g_path_get_basename(source);
  char *target = g_build_filename(folder, name, NULL);
  bool ok = f_copy_atomic(source, target, error);
  char *folder_name = g_path_get_basename(folder);
  char *relative = ok ? g_strdup_printf("%s/%s", folder_name, name) : NULL;
  g_free(folder_name);
  g_free(target);
  g_free(name);
  g_free(folder);
  g_free(source);
  return relative;
}

static void drawing_stroke(cairo_t *cr, FStroke *stroke, double scale) {
  if (stroke->points->len == 0) {
    return;
  }
  double color[3] = {0.1, 0.1, 0.1};
  if (stroke->color != NULL && stroke->color[0] == '#') {
    for (int i = 0; i < 3; i++) {
      char pair[3] = {stroke->color[1 + i * 2], stroke->color[2 + i * 2], 0};
      color[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
  }
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
  cairo_set_line_width(cr, MAX(stroke->width * scale, 0.4));
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  FStrokePoint *first = g_ptr_array_index(stroke->points, 0);
  cairo_move_to(cr, first->x * scale, first->y * scale);
  for (guint i = 1; i < stroke->points->len; i++) {
    FStrokePoint *point = g_ptr_array_index(stroke->points, i);
    cairo_line_to(cr, point->x * scale, point->y * scale);
  }
  cairo_stroke(cr);
}

/* Renders a drawing block to a PNG next to the export. */
static char *export_drawing_png(FVault *vault, FBlock *block,
                                const char *export_path, GError **error) {
  FDrawingContent *drawing = &block->content.drawing;
  double scale = MIN(2.0, 1600.0 / MAX(drawing->width, 1.0));
  int width = (int)MAX(drawing->width * scale, 1.0);
  int height = (int)MAX(drawing->height * scale, 1.0);
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgba(cr, 1, 1, 1, 0);
  cairo_paint(cr);
  for (guint i = 0; i < drawing->strokes->len; i++) {
    drawing_stroke(cr, g_ptr_array_index(drawing->strokes, i), scale);
  }
  cairo_destroy(cr);
  char *folder = assets_folder_for(export_path);
  if (!f_ensure_dir(folder, error)) {
    cairo_surface_destroy(surface);
    g_free(folder);
    return NULL;
  }
  char *name = g_strdup_printf("drawing-%s.png", block->id);
  char *target = g_build_filename(folder, name, NULL);
  cairo_status_t status = cairo_surface_write_to_png(surface, target);
  cairo_surface_destroy(surface);
  char *folder_name = g_path_get_basename(folder);
  char *relative = NULL;
  if (status == CAIRO_STATUS_SUCCESS) {
    relative = g_strdup_printf("%s/%s", folder_name, name);
  } else {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "no se pudo escribir el PNG del dibujo");
  }
  g_free(folder_name);
  g_free(target);
  g_free(name);
  g_free(folder);
  return relative;
}

/* --------------------------------------------------------------- markdown */

static void append_markdown_span(GString *out, FSpan *span) {
  GString *open = g_string_new(NULL);
  GString *close = g_string_new(NULL);
  for (guint m = 0; m < span->marks->len; m++) {
    const char *mark = g_ptr_array_index(span->marks, m);
    if (strcmp(mark, "bold") == 0) {
      g_string_prepend(open, "**");
      g_string_append(close, "**");
    } else if (strcmp(mark, "italic") == 0) {
      g_string_prepend(open, "*");
      g_string_append(close, "*");
    } else if (strcmp(mark, "underline") == 0) {
      g_string_prepend(open, "<u>");
      g_string_append(close, "</u>");
    } else if (strcmp(mark, "strikethrough") == 0) {
      g_string_prepend(open, "~~");
      g_string_append(close, "~~");
    } else if (strcmp(mark, "code") == 0) {
      g_string_prepend(open, "`");
      g_string_append(close, "`");
    } else if (strcmp(mark, "highlight") == 0) {
      g_string_prepend(open, "<mark>");
      g_string_append(close, "</mark>");
    } else if (strcmp(mark, "superscript") == 0) {
      g_string_prepend(open, "<sup>");
      g_string_append(close, "</sup>");
    } else if (strcmp(mark, "subscript") == 0) {
      g_string_prepend(open, "<sub>");
      g_string_append(close, "</sub>");
    }
  }
  if (span->link != NULL && *span->link != '\0') {
    g_string_append_printf(out, "[%s%s%s](%s)", open->str, span->text,
                           close->str, span->link);
  } else {
    g_string_append_printf(out, "%s%s%s", open->str, span->text, close->str);
  }
  g_string_free(open, TRUE);
  g_string_free(close, TRUE);
}

static void append_markdown_paragraph(GString *out, FParagraph *paragraph,
                                      guint index) {
  const char *style = paragraph->style == NULL ? "body" : paragraph->style;
  if (strcmp(style, "h1") == 0) {
    g_string_append(out, "# ");
  } else if (strcmp(style, "h2") == 0) {
    g_string_append(out, "## ");
  } else if (strcmp(style, "h3") == 0) {
    g_string_append(out, "### ");
  } else if (strcmp(style, "quote") == 0) {
    g_string_append(out, "> ");
  } else if (strcmp(style, "list_item") == 0) {
    g_string_append(out, "- ");
  } else if (strcmp(style, "ordered_list_item") == 0) {
    g_string_append_printf(out, "%u. ", index + 1);
  } else if (strcmp(style, "checklist_item") == 0) {
    g_string_append(out, paragraph->checked == 1 ? "- [x] " : "- [ ] ");
  }
  for (guint s = 0; s < paragraph->spans->len; s++) {
    append_markdown_span(out, g_ptr_array_index(paragraph->spans, s));
  }
  g_string_append(out, "\n\n");
}

static char *note_to_markdown(FNote *note, FVault *vault, const char *path,
                              GError **error) {
  GString *out = g_string_new(NULL);
  char *title = f_note_display_title(note);
  g_string_append_printf(out, "# %s\n\n", title);
  g_free(title);
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    switch (block->kind) {
      case F_BLOCK_TEXT:
        for (guint p = 0; p < block->content.text.paragraphs->len; p++) {
          append_markdown_paragraph(
              out, g_ptr_array_index(block->content.text.paragraphs, p), p);
        }
        break;
      case F_BLOCK_TABLE: {
        FTableContent *table = &block->content.table;
        for (guint32 row = 0; row < table->rows; row++) {
          g_string_append(out, "|");
          for (guint32 col = 0; col < table->cols; col++) {
            FTableCell *cell = f_table_cell(table, row, col);
            char *text = cell != NULL
                             ? f_paragraph_plain_text(
                                   g_ptr_array_index(cell->paragraphs, 0))
                             : g_strdup("");
            g_string_append_printf(out, " %s |", text);
            g_free(text);
          }
          g_string_append(out, "\n");
          if (row == 0) {
            g_string_append(out, "|");
            for (guint32 col = 0; col < table->cols; col++) {
              g_string_append(out, " --- |");
            }
            g_string_append(out, "\n");
          }
        }
        g_string_append(out, "\n");
        break;
      }
      case F_BLOCK_IMAGE: {
        char *relative = copy_asset(vault, block->content.image.asset, path, error);
        g_string_append_printf(out, "![%s](%s)\n\n",
                               block->content.image.caption,
                               relative == NULL ? "" : relative);
        g_free(relative);
        break;
      }
      case F_BLOCK_DRAWING: {
        char *relative = export_drawing_png(vault, block, path, error);
        if (relative != NULL) {
          g_string_append_printf(out, "![Dibujo](%s)\n\n", relative);
          g_free(relative);
        }
        break;
      }
      case F_BLOCK_WEB:
        g_string_append_printf(out, "[%s](%s)\n\n%s\n\n",
                               block->content.web.title,
                               block->content.web.url,
                               block->content.web.description);
        break;
      case F_BLOCK_FILE:
        g_string_append_printf(out, "[%s](%s)\n\n", block->content.file.name,
                               block->content.file.asset);
        break;
      case F_BLOCK_AUDIO:
        g_string_append_printf(out, "[%s](%s)\n\n", block->content.audio.title,
                               block->content.audio.asset);
        break;
      case F_BLOCK_VIDEO:
        g_string_append_printf(out, "[%s](%s)\n\n", block->content.video.title,
                               block->content.video.asset);
        break;
      case F_BLOCK_PLUGIN:
        g_string_append_printf(out, "<!-- plugin %s -->\n\n",
                               block->content.plugin.plugin);
        break;
      case F_BLOCK_CONTAINER:
        break;
      case F_BLOCK_RAW:
        g_string_append_printf(out, "<!-- bloque %s no exportado -->\n\n",
                               block->type);
        break;
    }
  }
  return g_string_free(out, FALSE);
}

/* ------------------------------------------------------------------- html */

static void append_html_escaped(GString *out, const char *text) {
  if (text == NULL) {
    return;
  }
  for (const char *p = text; *p != '\0'; p++) {
    switch (*p) {
      case '&': g_string_append(out, "&amp;"); break;
      case '<': g_string_append(out, "&lt;"); break;
      case '>': g_string_append(out, "&gt;"); break;
      case '"': g_string_append(out, "&quot;"); break;
      default: g_string_append_c(out, *p); break;
    }
  }
}

static void append_html_span(GString *out, FSpan *span) {
  GString *open = g_string_new(NULL);
  GString *close = g_string_new(NULL);
  for (guint m = 0; m < span->marks->len; m++) {
    const char *mark = g_ptr_array_index(span->marks, m);
    const char *tag = NULL;
    if (strcmp(mark, "bold") == 0) tag = "strong";
    else if (strcmp(mark, "italic") == 0) tag = "em";
    else if (strcmp(mark, "underline") == 0) tag = "u";
    else if (strcmp(mark, "strikethrough") == 0) tag = "s";
    else if (strcmp(mark, "code") == 0) tag = "code";
    else if (strcmp(mark, "highlight") == 0) tag = "mark";
    else if (strcmp(mark, "superscript") == 0) tag = "sup";
    else if (strcmp(mark, "subscript") == 0) tag = "sub";
    if (tag != NULL) {
      g_string_prepend(open, "<");
      g_string_prepend(open, tag);
      g_string_prepend(open, ">");
      g_string_append_printf(close, "</%s>", tag);
    }
  }
  if (span->link != NULL && *span->link != '\0') {
    g_string_append_printf(out, "<a href=\"%s\">", span->link);
  }
  g_string_append(out, open->str);
  append_html_escaped(out, span->text);
  g_string_append(out, close->str);
  if (span->link != NULL && *span->link != '\0') {
    g_string_append(out, "</a>");
  }
  g_string_free(open, TRUE);
  g_string_free(close, TRUE);
}

static char *note_to_html(FNote *note, FVault *vault, const char *path,
                          GError **error) {
  GString *out = g_string_new(
      "<!doctype html>\n<html lang=\"es\"><head><meta charset=\"utf-8\">\n"
      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n");
  char *title = f_note_display_title(note);
  g_string_append(out, "<title>");
  append_html_escaped(out, title);
  g_string_append(out,
                  "</title><style>"
                  ":root{color-scheme:light dark}"
                  "body{font:16px/1.55 system-ui,sans-serif;max-width:760px;"
                  "margin:48px auto;padding:0 24px;color:#1f1f1f;background:#fff}"
                  "h1{font-size:2em;margin:.6em 0} h2{font-size:1.5em}"
                  "h3{font-size:1.2em} blockquote{border-left:3px solid #3584e4;"
                  "margin:1em 0;padding:.2em 1em;color:#555}"
                  "code{background:#f2f2f2;padding:.1em .3em;border-radius:4px;"
                  "font-family:monospace} pre{background:#f6f6f6;padding:12px;"
                  "border-radius:8px;overflow:auto} mark{background:#ffe080}"
                  "img{max-width:100%;border-radius:8px;display:block;margin:1em 0}"
                  "table{border-collapse:collapse;width:100%;margin:1em 0}"
                  "td,th{border:1px solid #ddd;padding:6px 8px;text-align:left}"
                  ".meta{color:#6b6b6b;font-size:.85em;margin-bottom:2em}"
                  "@media (prefers-color-scheme: dark){body{background:#242424;"
                  "color:#f2f2f2} code{background:#333} td,th{border-color:#444}}"
                  "</style></head><body>\n");
  g_string_append_printf(out, "<h1>%s</h1>\n<p class=\"meta\">%s · %zu palabras</p>\n",
                         title, note->updated_at, f_note_word_count(note));
  g_free(title);
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    switch (block->kind) {
      case F_BLOCK_TEXT:
        for (guint p = 0; p < block->content.text.paragraphs->len; p++) {
          FParagraph *paragraph =
              g_ptr_array_index(block->content.text.paragraphs, p);
          const char *style =
              paragraph->style == NULL ? "body" : paragraph->style;
          const char *tag = "p";
          if (strcmp(style, "h1") == 0) tag = "h1";
          else if (strcmp(style, "h2") == 0) tag = "h2";
          else if (strcmp(style, "h3") == 0) tag = "h3";
          else if (strcmp(style, "quote") == 0) tag = "blockquote";
          else if (strcmp(style, "code") == 0) tag = "pre";
          else if (strcmp(style, "list_item") == 0 ||
                   strcmp(style, "checklist_item") == 0) tag = "li";
          else if (strcmp(style, "ordered_list_item") == 0) tag = "li";
          g_string_append_printf(out, "<%s>", tag);
          if (strcmp(style, "checklist_item") == 0) {
            g_string_append(out, paragraph->checked == 1 ? "☑ " : "☐ ");
          }
          for (guint s = 0; s < paragraph->spans->len; s++) {
            append_html_span(out, g_ptr_array_index(paragraph->spans, s));
          }
          g_string_append_printf(out, "</%s>\n", tag);
        }
        break;
      case F_BLOCK_TABLE: {
        FTableContent *table = &block->content.table;
        g_string_append(out, "<table>");
        for (guint32 row = 0; row < table->rows; row++) {
          g_string_append(out, "<tr>");
          for (guint32 col = 0; col < table->cols; col++) {
            FTableCell *cell = f_table_cell(table, row, col);
            char *text = cell != NULL
                             ? f_paragraph_plain_text(
                                   g_ptr_array_index(cell->paragraphs, 0))
                             : g_strdup("");
            g_string_append_printf(out, "<td>%s</td>", text);
            g_free(text);
          }
          g_string_append(out, "</tr>");
        }
        g_string_append(out, "</table>\n");
        break;
      }
      case F_BLOCK_IMAGE: {
        char *relative = copy_asset(vault, block->content.image.asset, path, error);
        g_string_append_printf(out, "<figure><img src=\"%s\" alt=\"%s\">"
                                     "<figcaption>%s</figcaption></figure>\n",
                               relative == NULL ? "" : relative,
                               block->content.image.alt,
                               block->content.image.caption);
        g_free(relative);
        break;
      }
      case F_BLOCK_DRAWING: {
        char *relative = export_drawing_png(vault, block, path, error);
        if (relative != NULL) {
          g_string_append_printf(out, "<figure><img src=\"%s\" alt=\"Dibujo\">"
                                       "</figure>\n", relative);
          g_free(relative);
        }
        break;
      }
      case F_BLOCK_WEB:
        g_string_append_printf(out, "<p><a href=\"%s\">%s</a><br><small>%s</small></p>\n",
                               block->content.web.url, block->content.web.title,
                               block->content.web.description);
        break;
      case F_BLOCK_FILE:
        g_string_append_printf(out, "<p>Archivo: %s</p>\n",
                               block->content.file.name);
        break;
      case F_BLOCK_AUDIO:
        g_string_append_printf(out, "<p>Audio: %s</p>\n",
                               block->content.audio.title);
        break;
      case F_BLOCK_VIDEO:
        g_string_append_printf(out, "<p>Vídeo: %s</p>\n",
                               block->content.video.title);
        break;
      case F_BLOCK_PLUGIN:
        g_string_append_printf(out, "<!-- plugin %s -->\n",
                               block->content.plugin.plugin);
        break;
      case F_BLOCK_CONTAINER:
        break;
      case F_BLOCK_RAW:
        g_string_append_printf(out, "<!-- bloque %s -->\n", block->type);
        break;
    }
  }
  g_string_append(out, "</body></html>\n");
  return g_string_free(out, FALSE);
}

/* -------------------------------------------------------------------- pdf */

typedef struct {
  cairo_t *cr;
  PangoContext *context;
  double width;
  double height;
  double margin;
  double y;
} PdfState;

static void pdf_new_page(PdfState *pdf) {
  cairo_show_page(pdf->cr);
  cairo_set_source_rgb(pdf->cr, 1, 1, 1);
  cairo_paint(pdf->cr);
  pdf->y = pdf->margin;
}

static void pdf_ensure_space(PdfState *pdf, double needed) {
  if (pdf->y + needed > pdf->height - pdf->margin) {
    pdf_new_page(pdf);
  }
}

static void pdf_line(PdfState *pdf, const char *text, double size,
                     PangoWeight weight) {
  PangoLayout *layout = pango_cairo_create_layout(pdf->cr);
  pango_layout_set_text(layout, text == NULL ? "" : text, -1);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, "Sans");
  pango_font_description_set_size(font, (int)(size * PANGO_SCALE));
  pango_font_description_set_weight(font, weight);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_width(layout, (int)(pdf->width * PANGO_SCALE));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  int layout_width = 0;
  int layout_height = 0;
  pango_layout_get_pixel_size(layout, &layout_width, &layout_height);
  pdf_ensure_space(pdf, (double)layout_height + 6.0);
  cairo_move_to(pdf->cr, pdf->margin, pdf->y);
  cairo_set_source_rgb(pdf->cr, 0.12, 0.12, 0.12);
  pango_cairo_show_layout(pdf->cr, layout);
  pdf->y += (double)layout_height + 6.0;
  g_object_unref(layout);
}

static void pdf_image(PdfState *pdf, const char *path) {
  if (path == NULL) {
    return;
  }
  GdkPixbuf *pixbuf = f_image_load(path, 1400, 1400);
  if (pixbuf == NULL) {
    return;
  }
  cairo_surface_t *image = f_image_surface(pixbuf);
  int pw = gdk_pixbuf_get_width(pixbuf);
  int ph = gdk_pixbuf_get_height(pixbuf);
  g_object_unref(pixbuf);
  double max_width = pdf->width;
  double max_height = pdf->height - pdf->margin * 2;
  double scale = MIN(max_width / (double)pw, max_height / (double)ph);
  double h = (double)ph * scale;
  pdf_ensure_space(pdf, h);
  cairo_save(pdf->cr);
  cairo_translate(pdf->cr, pdf->margin, pdf->y);
  cairo_scale(pdf->cr, scale, scale);
  cairo_set_source_surface(pdf->cr, image, 0, 0);
  cairo_rectangle(pdf->cr, 0, 0, (double)pw, (double)ph);
  cairo_fill(pdf->cr);
  cairo_restore(pdf->cr);
  cairo_surface_destroy(image);
  pdf->y += h + 10;
}

static void pdf_drawing(PdfState *pdf, FBlock *block) {
  FDrawingContent *drawing = &block->content.drawing;
  double scale = MIN(pdf->width / MAX(drawing->width, 1.0),
                     (pdf->height - pdf->margin * 2) / MAX(drawing->height, 1.0));
  double h = drawing->height * scale;
  pdf_ensure_space(pdf, h);
  cairo_save(pdf->cr);
  cairo_translate(pdf->cr, pdf->margin, pdf->y);
  for (guint i = 0; i < drawing->strokes->len; i++) {
    drawing_stroke(pdf->cr, g_ptr_array_index(drawing->strokes, i), scale);
  }
  cairo_restore(pdf->cr);
  pdf->y += h + 10;
}

static bool note_to_pdf(FNote *note, FVault *vault, const char *path,
                        GError **error) {
  cairo_surface_t *surface =
      cairo_pdf_surface_create(path, 595, 842);
  cairo_t *cr = cairo_create(surface);
  PdfState pdf = {cr, NULL, 595 - 112, 842, 56, 56};
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  PangoLayout *probe = pango_cairo_create_layout(cr);
  pdf.context = pango_layout_get_context(probe);
  g_object_ref(pdf.context);
  g_object_unref(probe);

  char *title = f_note_display_title(note);
  pdf_line(&pdf, title, 26, PANGO_WEIGHT_BOLD);
  pdf_line(&pdf, note->updated_at, 9, PANGO_WEIGHT_NORMAL);
  pdf.y += 10;
  g_free(title);

  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    switch (block->kind) {
      case F_BLOCK_TEXT:
        for (guint p = 0; p < block->content.text.paragraphs->len; p++) {
          FParagraph *paragraph =
              g_ptr_array_index(block->content.text.paragraphs, p);
          double needed =
              f_paragraph_measure(pdf.context, paragraph, p, pdf.width);
          if (needed > pdf.height - pdf.margin * 2) {
            /* Extremely long paragraph: draw on a fresh page and let it clip. */
            pdf_ensure_space(&pdf, pdf.height - pdf.margin * 2);
          } else {
            pdf_ensure_space(&pdf, needed);
          }
          pdf.y += f_paragraph_draw(cr, paragraph, p, 56, pdf.y, pdf.width);
        }
        pdf.y += 6;
        break;
      case F_BLOCK_TABLE: {
        FTableContent *table = &block->content.table;
        for (guint32 row = 0; row < table->rows; row++) {
          GString *line = g_string_new(NULL);
          for (guint32 col = 0; col < table->cols; col++) {
            FTableCell *cell = f_table_cell(table, row, col);
            char *text = cell != NULL
                             ? f_paragraph_plain_text(
                                   g_ptr_array_index(cell->paragraphs, 0))
                             : g_strdup("");
            if (col > 0) {
              g_string_append(line, "  |  ");
            }
            g_string_append(line, text);
            g_free(text);
          }
          pdf_line(&pdf, line->str, 10, row == 0 ? PANGO_WEIGHT_BOLD
                                                : PANGO_WEIGHT_NORMAL);
          g_string_free(line, TRUE);
        }
        pdf.y += 6;
        break;
      }
      case F_BLOCK_IMAGE: {
        char *asset = f_assets_display_path(vault, block->content.image.asset, NULL);
        pdf_image(&pdf, asset);
        g_free(asset);
        if (block->content.image.caption[0] != '\0') {
          pdf_line(&pdf, block->content.image.caption, 9, PANGO_WEIGHT_NORMAL);
        }
        break;
      }
      case F_BLOCK_DRAWING:
        pdf_drawing(&pdf, block);
        break;
      case F_BLOCK_WEB:
        pdf_line(&pdf, block->content.web.title, 12, PANGO_WEIGHT_BOLD);
        pdf_line(&pdf, block->content.web.url, 9, PANGO_WEIGHT_NORMAL);
        if (block->content.web.description[0] != '\0') {
          pdf_line(&pdf, block->content.web.description, 9, PANGO_WEIGHT_NORMAL);
        }
        pdf.y += 4;
        break;
      case F_BLOCK_FILE:
        pdf_line(&pdf, block->content.file.name, 10, PANGO_WEIGHT_NORMAL);
        break;
      case F_BLOCK_AUDIO:
        pdf_line(&pdf, block->content.audio.title, 10, PANGO_WEIGHT_NORMAL);
        break;
      case F_BLOCK_VIDEO:
        pdf_line(&pdf, block->content.video.title, 10, PANGO_WEIGHT_NORMAL);
        break;
      case F_BLOCK_PLUGIN:
        pdf_line(&pdf, block->content.plugin.plugin, 9, PANGO_WEIGHT_NORMAL);
        break;
      case F_BLOCK_CONTAINER:
        break;
      case F_BLOCK_RAW:
        pdf_line(&pdf, block->type, 9, PANGO_WEIGHT_NORMAL);
        break;
    }
  }
  g_object_unref(pdf.context);
  cairo_show_page(cr);
  cairo_destroy(cr);
  cairo_status_t status = cairo_surface_status(surface);
  cairo_surface_destroy(surface);
  if (status != CAIRO_STATUS_SUCCESS) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "PDF: %s", cairo_status_to_string(status));
    return false;
  }
  return true;
}

/* ------------------------------------------------------------------- API */

bool f_export_note(FNote *note, FExportFormat format, const char *path,
                   FVault *vault, GError **error) {
  if (note == NULL || path == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "exportación inválida");
    return false;
  }
  if (format == F_EXPORT_PDF) {
    return note_to_pdf(note, vault, path, error);
  }
  char *text = format == F_EXPORT_MARKDOWN ? note_to_markdown(note, vault, path, error)
                                          : note_to_html(note, vault, path, error);
  bool ok = f_atomic_write_string(path, text, error);
  g_free(text);
  return ok;
}
