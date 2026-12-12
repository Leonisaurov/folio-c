#pragma once

#include <glib.h>
#include <stdbool.h>

#include "layout.h"

#define F_COMPOSITION_MAX_LINE_EXCLUSIONS 4096u

typedef struct {
  double x;
  double width;
} FTextLineFragment;

typedef struct {
  GArray *fragments; /* FTextLineFragment*, in visual left-to-right order */
  bool has_space;
  double next_y; /* y of the next exclusion edge, or +inf if impossible */
} FTextLineFragments;

/* Compute available horizontal fragments for one line band. Exclusions are
 * expanded by margin, clipped to content, and merged before subtraction. If
 * no fragment reaches min_fragment_width, next_y identifies a monotonic
 * advance point; +inf means the width constraint can never be met here. */
bool f_composition_get_line_fragments(
    FRect content, double y, double line_height, double min_fragment_width,
    const FRect *exclusions, gsize exclusion_count, double margin,
    FTextLineFragments *out, GError **error);

void f_text_line_fragments_clear(FTextLineFragments *fragments);