#pragma once

#include <cairo.h>
#include <pango/pangocairo.h>

#include "core/model.h"

#define F_TEXT_BODY_SIZE 15.0
#define F_TEXT_LINE_SPACING 4.0

/* Height of a text block (world units) for a given column width. */
double f_text_measure(PangoContext *context, const FTextContent *content,
                      double width);

/* Draws a text block at world coordinates. The caller is responsible for the
 * cairo transform (zoom/pan). */
void f_text_draw(cairo_t *cr, const FTextContent *content, double x, double y,
                 double width);

/* Single paragraph primitives shared by the canvas and the PDF exporter.
 * `index` is the paragraph position inside the block (ordered-list numbers).
 * The draw function returns the vertical space consumed. */
double f_paragraph_measure(PangoContext *context, const FParagraph *paragraph,
                           guint index, double width);
double f_paragraph_draw(cairo_t *cr, const FParagraph *paragraph, guint index,
                        double x, double y, double width);

/* Plain text of a paragraph, used by the inline editor. */
char *f_paragraph_editor_text(const FParagraph *paragraph);

/* Font size and weight for a paragraph style. */
double f_paragraph_font_size(const char *style);
PangoWeight f_paragraph_weight(const char *style);
PangoStyle f_paragraph_font_style(const char *style);
const char *f_paragraph_font_family(const char *style);
