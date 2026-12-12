#include "composition.h"

#include <math.h>

typedef struct {
  double left;
  double right;
} FBlockedInterval;

static int compare_intervals(gconstpointer a, gconstpointer b) {
  const FBlockedInterval *left = a;
  const FBlockedInterval *right = b;
  if (left->left < right->left) return -1;
  if (left->left > right->left) return 1;
  if (left->right < right->right) return -1;
  if (left->right > right->right) return 1;
  return 0;
}

static bool finite_rect(FRect rect) {
  return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.w) &&
         isfinite(rect.h) && isfinite(rect.x + rect.w) &&
         isfinite(rect.y + rect.h) && rect.w > 0.0 && rect.h > 0.0;
}

static void add_fragment(FTextLineFragments *out, double left, double right,
                         double min_width) {
  if (right - left + 1e-9 < min_width) {
    return;
  }
  FTextLineFragment fragment = {left, right - left};
  g_array_append_val(out->fragments, fragment);
}

bool f_composition_get_line_fragments(
    FRect content, double y, double line_height, double min_fragment_width,
    const FRect *exclusions, gsize exclusion_count, double margin,
    FTextLineFragments *out, GError **error) {
  if (out == NULL || !finite_rect(content) || !isfinite(y) ||
      !isfinite(line_height) || line_height <= 0.0 ||
      !isfinite(min_fragment_width) || min_fragment_width < 0.0 ||
      !isfinite(margin) || margin < 0.0 ||
      (exclusion_count > 0 && exclusions == NULL) ||
      exclusion_count > F_COMPOSITION_MAX_LINE_EXCLUSIONS ||
      y < content.y || y + line_height > content.y + content.h) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Parámetros inválidos para componer una línea");
    return false;
  }
  if (out->fragments == NULL) {
    out->fragments = g_array_new(FALSE, FALSE, sizeof(FTextLineFragment));
  } else {
    g_array_set_size(out->fragments, 0);
  }
  out->has_space = false;
  out->next_y = INFINITY;
  if (min_fragment_width > content.w) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "La anchura mínima excede la región de composición");
    return false;
  }

  GArray *blocked = g_array_sized_new(FALSE, FALSE,
                                      sizeof(FBlockedInterval),
                                      (guint)exclusion_count);
  double line_bottom = y + line_height;
  double content_right = content.x + content.w;
  double earliest_bottom = INFINITY;
  for (gsize i = 0; i < exclusion_count; i++) {
    FRect exclusion = exclusions[i];
    if (!finite_rect(exclusion) || !isfinite(exclusion.x - margin) ||
        !isfinite(exclusion.y - margin) ||
        !isfinite(exclusion.x + exclusion.w + margin) ||
        !isfinite(exclusion.y + exclusion.h + margin)) {
      g_array_unref(blocked);
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "Rectángulo de exclusión inválido");
      return false;
    }
    double top = exclusion.y - margin;
    double bottom = exclusion.y + exclusion.h + margin;
    if (top >= line_bottom || bottom <= y) {
      continue;
    }
    double left = MAX(content.x, exclusion.x - margin);
    double right = MIN(content_right, exclusion.x + exclusion.w + margin);
    if (right <= left) {
      continue;
    }
    FBlockedInterval interval = {left, right};
    g_array_append_val(blocked, interval);
    if (bottom > y) {
      earliest_bottom = MIN(earliest_bottom, bottom);
    }
  }
  g_array_sort(blocked, compare_intervals);

  double cursor = content.x;
  for (guint i = 0; i < blocked->len; i++) {
    FBlockedInterval interval =
        g_array_index(blocked, FBlockedInterval, i);
    if (interval.left > cursor) {
      add_fragment(out, cursor, interval.left, min_fragment_width);
    }
    cursor = MAX(cursor, interval.right);
  }
  if (cursor < content_right) {
    add_fragment(out, cursor, content_right, min_fragment_width);
  }
  g_array_unref(blocked);

  out->has_space = out->fragments->len > 0;
  if (out->has_space) {
    out->next_y = y;
    return true;
  }
  if (isfinite(earliest_bottom) && earliest_bottom > y) {
    out->next_y = earliest_bottom;
  }
  return true;
}

void f_text_line_fragments_clear(FTextLineFragments *fragments) {
  if (fragments == NULL) {
    return;
  }
  if (fragments->fragments != NULL) {
    g_array_unref(fragments->fragments);
  }
  fragments->fragments = NULL;
  fragments->has_space = false;
  fragments->next_y = INFINITY;
}