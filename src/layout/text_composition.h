#pragma once

#include <glib.h>
#include <pango/pangocairo.h>
#include <stdbool.h>

#include "composition.h"

typedef struct {
  guint start_byte;
  guint end_byte;
  FRect rect;
  PangoLayout *layout;
  PangoLayoutLine *line; /* borrowed from layout for the shared-layout path */
  double baseline_offset;
  guint layout_text_start;
  GByteArray *cursor_boundaries; /* packed paragraph-byte cursor positions */
} FComposedTextFragment;

typedef struct {
  guint start_byte;
  guint end_byte;
  double y;
  double height;
  GPtrArray *fragments; /* FComposedTextFragment*, logical reading order */
} FComposedTextLine;

typedef struct {
  guint text_length;
  GPtrArray *lines; /* FComposedTextLine* */
} FComposedParagraph;

void f_composed_paragraph_init(FComposedParagraph *paragraph);
void f_composed_paragraph_clear(FComposedParagraph *paragraph);

/* Shape a UTF-8 paragraph into real Pango layouts across the available
 * intervals. start_y and line_height are in layout coordinates; exclusions
 * use the same coordinate space. Attributes are indexed in paragraph bytes.
 * Fragment byte ranges are half-open and remain mappable to cursor/selection. */
bool f_composition_compose_paragraph(
    PangoContext *context, const char *text, FRect content, double start_y,
    double line_height, double min_fragment_width, const FRect *exclusions,
    gsize exclusion_count, double exclusion_margin,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    FComposedParagraph *out, GError **error);
bool f_composition_compose_paragraph_aligned(
    PangoContext *context, const char *text, FRect content, double start_y,
    double line_height, double min_fragment_width, const FRect *exclusions,
    gsize exclusion_count, double exclusion_margin,
    const PangoFontDescription *font_description, PangoAttrList *attributes,
    PangoAlignment alignment, FComposedParagraph *out, GError **error);

/* Return the strong or weak caret x for a UTF-8 byte position in a fragment. */
bool f_composed_fragment_cursor_x(const FComposedTextFragment *fragment,
                                  guint byte_offset, bool weak,
                                  double *out_x);
bool f_composed_fragment_hit_test(const FComposedTextFragment *fragment,
                                  double x, double y,
                                  guint *out_byte_offset);

/* Return visual rectangles for the intersection of a logical byte selection
 * and this fragment (one selection may yield several bidi ranges). */
GArray *f_composed_fragment_selection_rects(
    const FComposedTextFragment *fragment, guint start_byte, guint end_byte,
    GError **error);