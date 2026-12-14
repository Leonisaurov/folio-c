#pragma once

#include <cairo.h>
#include <pango/pangocairo.h>

#include "core/model.h"
#include "layout/layout.h"

#define F_TEXT_BODY_SIZE 15.0
#define F_TEXT_LINE_SPACING 4.0

/* Height of a text block (world units) for a given column width. */
double f_text_measure(PangoContext *context, const FTextContent *content,
                      double width);

/* Draws a text block at world coordinates. The caller is responsible for the
 * cairo transform (zoom/pan). */
void f_text_draw(cairo_t *cr, const FTextContent *content, double x, double y,
                 double width);

/* Measure and draw one continuous text block around world-local exclusion
 * rectangles. Exclusions use the text block's top-left as their origin. */
double f_text_measure_composed(PangoContext *context,
                               const FTextContent *content, double width,
                               const FRect *exclusions,
                               gsize exclusion_count, double margin);
double f_paragraph_cursor_y(PangoContext *context,
                            const FParagraph *paragraph, guint index,
                            double width, guint64 byte_offset);
double f_paragraph_measure_composed(PangoContext *context,
                                    const FParagraph *paragraph, guint index,
                                    double width, double start_y,
                                    const FRect *exclusions,
                                    gsize exclusion_count, double margin);
double f_paragraph_cursor_y_composed(
    PangoContext *context, const FParagraph *paragraph, guint index,
    double width, double start_y, guint64 byte_offset,
    const FRect *exclusions, gsize exclusion_count, double margin);
void f_text_draw_composed(cairo_t *cr, const FTextContent *content, double x,
                          double y, double width, const FRect *exclusions,
                          gsize exclusion_count, double margin);
void f_text_draw_composed_editor(
    cairo_t *cr, const FTextContent *content, double x, double y,
    double width, const FRect *exclusions, gsize exclusion_count,
    double margin, guint32 cursor_paragraph, guint64 cursor_byte_offset,
    bool has_selection, guint32 selection_start_paragraph,
    guint64 selection_start_byte, guint32 selection_end_paragraph,
    guint64 selection_end_byte);
bool f_text_hit_test_composed(PangoContext *context,
                              const FTextContent *content, double width,
                              const FRect *exclusions,
                              gsize exclusion_count, double margin,
                              double x, double y, guint32 *paragraph,
                              guint64 *byte_offset);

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
