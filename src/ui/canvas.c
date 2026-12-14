#include "canvas.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#include "core/id.h"
#include "core/str.h"
#include "diagnostics/diagnostics.h"
#include "editor.h"
#ifdef FOLIO_HAVE_WEB
#include <webkit/webkit.h>
#endif
#include "layout/layout.h"
#include "render/image.h"
#include "render/text.h"

#define IMAGE_CACHE_LIMIT (64u * 1024u * 1024u)
#define MIN_FREE_W 80.0
#define MIN_FREE_H 40.0

typedef struct {
  int64_t z;
  guint index;
} FDrawItem;

struct _FCanvas {
  GtkBox parent_instance;

  GtkWidget *overlay;
  GtkWidget *drawing;
  FEditor *editor;

  FNote *note;
  FTheme theme;
  FViewport viewport;
  FLayout *layout;
  GHashTable *region_layouts; /* region id -> FLayout* */
  GHashTable *dirty_region_layouts; /* region ids needing recomposition */
  char *active_region_id;
  bool layout_dirty;
  gint64 frame_event_start_us;
  gint64 frame_compose_us;
  guint frame_recomposed_regions;
  guint frame_cached_regions;
  const char *frame_activity;
  const char *frame_layout_kind;
  bool show_grid;
  bool snap;

  GHashTable *selected;      /* id -> id (key owned) */
  GHashTable *block_map;     /* id -> FBlock* (borrowed) */
  GHashTable *measure_cache; /* "id|width" -> double* */
  GHashTable *editor_anchor_marks; /* object id -> GtkTextMark* (borrowed) */
  GHashTable *image_cache;   /* path -> GdkPixbuf* */
  GQueue *image_order;
  gsize image_bytes;
  GArray *draw_order;        /* FDrawItem */

  GPtrArray *undo; /* FNote* */
  GPtrArray *redo; /* FNote* */

  char *editing_id;
  char *last_edit_anchor_block_id;
  guint32 last_edit_anchor_paragraph;
  guint64 last_edit_anchor_byte_offset;
  size_t editor_word_count_base;
  size_t editor_original_block_words;
  bool editor_active;
  bool editor_composed_preview;
  bool editor_selecting_text;
  bool edit_direct;
  GPtrArray *pre_edit_selection; /* char* ids saved at begin_edit (or NULL) */
  bool press_moved;
  bool press_committed_editor;
  GdkModifierType press_state;

  FAssetResolver asset_resolver;
  gpointer asset_user_data;
  FPluginRenderFunc plugin_render;
  FPluginEventFunc plugin_event;
  FPluginEventAsyncFunc plugin_event_async;
  FPluginHitFunc plugin_hit;
  gpointer plugin_user_data;

  GtkWidget *a11y_list;   /* per-block accessible mirror */
  guint a11y_idle;
  char *a11y_signature;
  guint a11y_serial;

  bool dragging;
  bool marquee;
  bool panning;
  bool resizing;
  bool region_gesture;
  bool region_resizing;
  bool region_guide_x_valid;
  bool region_guide_y_valid;
  double region_guide_x;
  double region_guide_y;
  bool space_down;
  bool drag_moved;
  bool drag_snapshot_taken;
  double press_x;
  double press_y;
  double pointer_x;
  double pointer_y;
  double pan_origin_x;
  double pan_origin_y;
  FPoint marquee_start;
  FRect marquee_rect;
  GHashTable *drag_origins; /* id -> FPlacement* */
  GHashTable *drag_rects;   /* id -> FRect* (group resize origins) */
  FRect resize_bbox0;
  FRect region_origin_rect;
  bool resize_group;
  char *press_block;
  char *press_region_id;
  bool debug_printed;
  bool startup_reported;
  bool pending_fit;
  bool auto_fit;
  FSize last_fit_size;

#ifdef FOLIO_HAVE_WEB
  GtkWidget *web_container;
  GtkWidget *web_view;
  GtkWidget *web_label;
  char *web_block_id;
#endif
};

enum {
  SIGNAL_CHANGED = 0,
  SIGNAL_CONTENT_PREVIEW_CHANGED,
  SIGNAL_SELECTION_CHANGED,
  SIGNAL_VIEWPORT_CHANGED,
  SIGNAL_EDIT_DRAWING,
  SIGNAL_EDIT_TABLE,
  SIGNAL_PASTE,
  SIGNAL_OPEN_WEB,
  SIGNAL_OPEN_ASSET,
  SIGNAL_STATUS,
  N_SIGNALS,
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(FCanvas, f_canvas, GTK_TYPE_BOX)

static void ensure_layout(FCanvas *self);
static void emit_selection(FCanvas *self);
static void mark_changed(FCanvas *self);
static void mark_region_changed(FCanvas *self, const char *region_id);
static void mark_block_changed(FCanvas *self, const char *block_id);
static void mark_layout_changed(FCanvas *self);
static void rebuild_block_map(FCanvas *self);
static FBlock *lookup_block(FCanvas *self, const char *id);
static FPoint pointer_world(FCanvas *self, double x, double y);
static void push_undo(FCanvas *self);
static void a11y_schedule(FCanvas *self);
static FGroup *selected_single_group(FCanvas *self);
static bool selection_bbox(FCanvas *self, FRect *out);
static size_t text_content_word_count(const FTextContent *content);
static void invalidate_region_layouts(FCanvas *self);
static void mark_region_layout_dirty_for_block(FCanvas *self,
                                              const char *block_id);
static void frame_mark_activity(FCanvas *self, const char *activity);

/* --------------------------------------------------------------- helpers */

static void rgb(cairo_t *cr, const double color[3]) {
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
}

static void rgb_alpha(cairo_t *cr, const double color[3], double alpha) {
  cairo_set_source_rgba(cr, color[0], color[1], color[2], alpha);
}

static void rounded_rect(cairo_t *cr, FRect rect, double radius) {
  double x = rect.x;
  double y = rect.y;
  double w = rect.w;
  double h = rect.h;
  double r = MIN(radius, MIN(w / 2.0, h / 2.0));
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
  cairo_close_path(cr);
}

static FRect canvas_rect_intersection(FRect rect, FRect other) {
  double left = MAX(rect.x, other.x);
  double top = MAX(rect.y, other.y);
  double right = MIN(f_rect_right(rect), f_rect_right(other));
  double bottom = MIN(f_rect_bottom(rect), f_rect_bottom(other));
  return f_rect(left, top, MAX(0.0, right - left),
                MAX(0.0, bottom - top));
}

static bool parse_hex(const char *text, double out[3]) {
  if (text == NULL || text[0] != '#') {
    return false;
  }
  const char *hex = text + 1;
  size_t length = strlen(hex);
  if (length == 3) {
    for (int i = 0; i < 3; i++) {
      char pair[3] = {hex[i], hex[i], 0};
      out[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
    return true;
  }
  if (length >= 6) {
    for (int i = 0; i < 3; i++) {
      char pair[3] = {hex[i * 2], hex[i * 2 + 1], 0};
      out[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
    return true;
  }
  return false;
}

static char *human_size(guint64 size) {
  if (size >= 1024u * 1024u) {
    return g_strdup_printf("%.1f MB", (double)size / (1024.0 * 1024.0));
  }
  if (size >= 1024u) {
    return g_strdup_printf("%.1f kB", (double)size / 1024.0);
  }
  return g_strdup_printf("%" G_GUINT64_FORMAT " B", size);
}

static char *human_duration(guint64 ms) {
  guint64 seconds = ms / 1000;
  return g_strdup_printf("%" G_GUINT64_FORMAT ":%02" G_GUINT64_FORMAT,
                         seconds / 60, seconds % 60);
}

/* ---------------------------------------------------------------- caches */

static void measure_cache_clear(FCanvas *self) {
  g_hash_table_remove_all(self->measure_cache);
}

static void measure_cache_clear_block(FCanvas *self, const char *block_id) {
  if (self->measure_cache == NULL || block_id == NULL) {
    return;
  }
  char *prefix = g_strconcat(block_id, "|", NULL);
  GHashTableIter iter;
  gpointer key = NULL;
  g_hash_table_iter_init(&iter, self->measure_cache);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    if (g_str_has_prefix(key, prefix)) {
      g_hash_table_iter_remove(&iter);
    }
  }
  g_free(prefix);
}

static cairo_surface_t *load_image(FCanvas *self, const char *path) {
  cairo_surface_t *surface = g_hash_table_lookup(self->image_cache, path);
  if (surface != NULL) {
    GList *node = g_queue_find_custom(self->image_order, path,
                                     (GCompareFunc)g_strcmp0);
    if (node != NULL) {
      g_queue_unlink(self->image_order, node);
      g_queue_push_tail_link(self->image_order, node);
    }
    return surface;
  }
  GdkPixbuf *pixbuf = f_image_load(path, 1600, 1600);
  if (pixbuf == NULL) {
    return NULL;
  }
  cairo_surface_t *loaded = f_image_surface(pixbuf);
  g_object_unref(pixbuf);
  g_hash_table_insert(self->image_cache, g_strdup(path), loaded);
  g_queue_push_tail(self->image_order, g_strdup(path));
  gsize bytes = (gsize)cairo_image_surface_get_width(loaded) *
                (gsize)cairo_image_surface_get_height(loaded) * 4u;
  self->image_bytes += bytes;
  while (self->image_bytes > IMAGE_CACHE_LIMIT &&
         g_queue_get_length(self->image_order) > 1) {
    char *oldest = g_queue_pop_head(self->image_order);
    cairo_surface_t *old = g_hash_table_lookup(self->image_cache, oldest);
    if (old != NULL) {
      self->image_bytes -= (gsize)cairo_image_surface_get_width(old) *
                           (gsize)cairo_image_surface_get_height(old) * 4u;
      g_hash_table_remove(self->image_cache, oldest);
    }
    g_free(oldest);
  }
  return loaded;
}

/* ---------------------------------------------------------------- layout */

static bool is_float_composition(const FBlock *block) {
  return block != NULL && block->has_composition &&
         block->composition.has_anchor &&
         block->composition.position == F_COMPOSITION_RELATIVE &&
         (block->composition.mode == F_COMPOSITION_FLOAT_LEFT ||
          block->composition.mode == F_COMPOSITION_FLOAT_RIGHT);
}

static bool is_anchored_full_width(const FBlock *block) {
  return block != NULL && block->has_composition &&
         block->composition.has_anchor &&
         block->composition.mode == F_COMPOSITION_FULL_WIDTH &&
         block->placement.kind == F_PLACEMENT_FLOW;
}

static bool composition_anchor_location(FCanvas *self, const FBlock *object,
                                        guint32 *paragraph,
                                        guint64 *byte_offset) {
  if (object == NULL || !object->has_composition ||
      !object->composition.has_anchor || paragraph == NULL ||
      byte_offset == NULL) {
    return false;
  }
  *paragraph = object->composition.anchor.paragraph;
  *byte_offset = object->composition.anchor.byte_offset;
  GtkTextMark *mark = self->editor_anchor_marks != NULL
                          ? g_hash_table_lookup(self->editor_anchor_marks,
                                                object->id)
                          : NULL;
  if (self->editor_active && mark != NULL) {
    f_editor_get_anchor_mark_location(self->editor, mark, paragraph,
                                      byte_offset);
  }
  return true;
}

static double paragraph_anchor_y(PangoContext *context,
                                 const FTextContent *content, guint paragraph,
                                 guint64 byte_offset, double width,
                                 const FRect *exclusions,
                                 gsize exclusion_count) {
  if (context == NULL || content == NULL || content->paragraphs == NULL) {
    return 0.0;
  }
  guint target_paragraph = MIN(paragraph, content->paragraphs->len);
  double y = 0.0;
  for (guint i = 0; i < target_paragraph; i++) {
    y += f_paragraph_measure_composed(
        context, g_ptr_array_index(content->paragraphs, i), i, width, y,
        exclusions, exclusion_count, 0.0);
  }
  if (target_paragraph < content->paragraphs->len) {
    y = f_paragraph_cursor_y_composed(
        context, g_ptr_array_index(content->paragraphs, target_paragraph),
        target_paragraph, width, y, byte_offset, exclusions,
        exclusion_count, 0.0);
  }
  return y;
}

static PangoContext *canvas_text_context(void) {
  return pango_font_map_create_context(pango_cairo_font_map_get_default());
}

static GArray *text_block_exclusions_before(FCanvas *self,
                                            const FBlock *anchor,
                                            const FTextContent *content,
                                            double text_width,
                                            const char *before_object_id) {
  GArray *exclusions = g_array_new(FALSE, FALSE, sizeof(FRect));
  if (self->note == NULL || anchor == NULL || anchor->kind != F_BLOCK_TEXT ||
      content == NULL || content->paragraphs == NULL) {
    return exclusions;
  }
  PangoContext *context = canvas_text_context();
  for (guint i = 0; i < self->note->blocks->len; i++) {
    FBlock *object = g_ptr_array_index(self->note->blocks, i);
    if (before_object_id != NULL &&
        g_strcmp0(object->id, before_object_id) == 0) {
      break;
    }
    if (!is_float_composition(object) ||
        g_strcmp0(object->composition.anchor.block_id, anchor->id) != 0) {
      continue;
    }
    guint32 paragraph = 0;
    guint64 byte_offset = 0;
    if (!composition_anchor_location(self, object, &paragraph, &byte_offset)) {
      continue;
    }
    const FRect *previous = exclusions->len > 0
                               ? (const FRect *)exclusions->data
                               : NULL;
    double object_width =
        f_composition_object_width(object, text_width + 16.0);
    double x = f_composition_float_x(
                   object, f_rect(0.0, 0.0, text_width + 16.0, 0.0)) -
               8.0;
    double y = paragraph_anchor_y(context, content, paragraph, byte_offset,
                                  text_width, previous, exclusions->len) +
               object->composition.y;
    double margin = isfinite(object->composition.exclusion_margin)
                        ? CLAMP(object->composition.exclusion_margin, 0.0,
                                200.0)
                        : 0.0;
    FRect exclusion = f_rect(
        x - margin, y - margin, object_width + margin * 2.0,
        f_composition_object_height(object, text_width + 16.0, NULL, NULL) +
            margin * 2.0);
    g_array_append_val(exclusions, exclusion);
  }
  g_object_unref(context);
  return exclusions;
}

static double composition_anchor_offset(const FBlock *object,
                                        const FBlock *anchor, double width,
                                        gpointer user_data) {
  FCanvas *self = user_data;
  if (object == NULL || anchor == NULL || anchor->kind != F_BLOCK_TEXT ||
      anchor->content.text.paragraphs == NULL) {
    return 5.0;
  }
  FTextContent *edited = NULL;
  const FTextContent *content = &anchor->content.text;
  if (self->editor_active && self->editing_id != NULL &&
      strcmp(self->editing_id, anchor->id) == 0) {
    edited = f_editor_collect(self->editor);
    if (edited != NULL) {
      content = edited;
    }
  }
  PangoContext *context = canvas_text_context();
  guint32 paragraph = 0;
  guint64 byte_offset = 0;
  composition_anchor_location(self, object, &paragraph, &byte_offset);
  GArray *previous = text_block_exclusions_before(
      self, anchor, content, MAX(width - 16.0, 1.0), object->id);
  const FRect *rects = previous->len > 0
                           ? (const FRect *)previous->data
                           : NULL;
  double offset = 5.0 + paragraph_anchor_y(
                            context, content, paragraph, byte_offset,
                            MAX(width - 16.0, 1.0), rects, previous->len);
  g_object_unref(context);
  g_array_unref(previous);
  if (edited != NULL) {
    f_text_content_free(edited);
    g_free(edited);
  }
  return offset;
}

static GArray *text_block_exclusions(FCanvas *self, const FBlock *anchor,
                                     double text_width) {
  FTextContent *edited = NULL;
  const FTextContent *content = &anchor->content.text;
  if (self->editor_active && self->editing_id != NULL &&
      g_strcmp0(self->editing_id, anchor->id) == 0) {
    edited = f_editor_collect(self->editor);
    if (edited != NULL) {
      content = edited;
    }
  }
  GArray *exclusions =
      text_block_exclusions_before(self, anchor, content, text_width, NULL);
  if (edited != NULL) {
    f_text_content_free(edited);
    g_free(edited);
  }
  return exclusions;
}

static double measure_block(const FBlock *block, double width,
                            gpointer user_data) {
  FCanvas *self = user_data;
  if (block->kind == F_BLOCK_TEXT) {
    char *key = g_strdup_printf("%s|%.2f", block->id, width);
    double *cached = g_hash_table_lookup(self->measure_cache, key);
    if (cached != NULL) {
      double value = *cached;
      g_free(key);
      return value;
    }
    PangoContext *context = canvas_text_context();
    FTextContent *edited = NULL;
    const FTextContent *content = &block->content.text;
    if (self->editor_active && self->editing_id != NULL &&
        strcmp(self->editing_id, block->id) == 0) {
      edited = f_editor_collect(self->editor);
      if (edited != NULL) {
        content = edited;
      }
    }
    GArray *exclusions =
        text_block_exclusions(self, block, MAX(width - 16.0, 1.0));
    const FRect *rects = exclusions->len > 0
                             ? (const FRect *)exclusions->data
                             : NULL;
    double height = f_text_measure_composed(
        context, content, width - 16.0, rects, exclusions->len,
        0.0);
    for (guint i = 0; i < exclusions->len; i++) {
      FRect exclusion = g_array_index(exclusions, FRect, i);
      height = MAX(height, f_rect_bottom(exclusion));
    }
    g_object_unref(context);
    g_array_unref(exclusions);
    if (edited != NULL) {
      f_text_content_free(edited);
      g_free(edited);
    }
    height = MAX(height + 10.0, 26.0);
    double *store = g_new(double, 1);
    *store = height;
    g_hash_table_insert(self->measure_cache, key, store);
    return height;
  }
  switch (block->kind) {
    case F_BLOCK_TABLE:
      return MAX(40.0, 28.0 * (double)block->content.table.rows + 12.0);
    case F_BLOCK_IMAGE:
      return block->content.image.has_height ? MAX(block->content.image.height, 60.0)
                                             : 220.0;
    case F_BLOCK_DRAWING:
      return CLAMP(width * 0.6, 120.0, 460.0);
    case F_BLOCK_WEB:
      return 104.0;
    case F_BLOCK_PLUGIN:
      return block->content.plugin.has_height
                 ? MAX(block->content.plugin.height, 60.0)
                 : 140.0;
    case F_BLOCK_FILE:
    case F_BLOCK_AUDIO:
    case F_BLOCK_VIDEO:
      return 72.0;
    case F_BLOCK_RAW:
      return 52.0;
    default:
      return 120.0;
  }
}

static gint compare_draw_item(gconstpointer a, gconstpointer b) {
  const FDrawItem *left = a;
  const FDrawItem *right = b;
  if (left->z != right->z) {
    return left->z < right->z ? -1 : 1;
  }
  if (left->index < right->index) return -1;
  if (left->index > right->index) return 1;
  return 0;
}

static void rebuild_draw_order(FCanvas *self) {
  g_array_set_size(self->draw_order, 0);
  if (self->layout == NULL) {
    return;
  }
  for (guint i = 0; i < self->layout->boxes->len; i++) {
    FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
    FDrawItem item = {box->z, i};
    g_array_append_val(self->draw_order, item);
  }
  g_array_sort(self->draw_order, compare_draw_item);
}

static FDocumentRegion *document_region_by_id(FCanvas *self,
                                              const char *region_id) {
  if (self->note == NULL || self->note->regions == NULL || region_id == NULL) {
    return NULL;
  }
  for (guint i = 0; i < self->note->regions->len; i++) {
    FDocumentRegion *region = g_ptr_array_index(self->note->regions, i);
    if (region != NULL && !region->has_raw &&
        g_strcmp0(region->id, region_id) == 0) {
      return region;
    }
  }
  return NULL;
}

static FDocumentRegion *document_region(FCanvas *self) {
  if (self->note == NULL || self->note->regions == NULL ||
      self->note->regions->len == 0) {
    return NULL;
  }
  FDocumentRegion *region =
      document_region_by_id(self, self->active_region_id);
  if (region != NULL) {
    return region;
  }
  for (guint i = 0; i < self->note->regions->len; i++) {
    region = g_ptr_array_index(self->note->regions, i);
    if (region != NULL && !region->has_raw) {
      g_free(self->active_region_id);
      self->active_region_id = g_strdup(region->id);
      return region;
    }
  }
  return NULL;
}

static FDocumentRegion *ensure_document_region(FCanvas *self) {
  if (self->note == NULL || self->note->regions == NULL) {
    return NULL;
  }
  FDocumentRegion *region = NULL;
  if (self->note->regions->len == 0) {
    region = f_document_region_new(
        0.0, 0.0, MAX(self->note->layout.flow_width, 80.0) + 48.0);
    g_ptr_array_add(self->note->regions, region);
    g_free(self->active_region_id);
    self->active_region_id = g_strdup(region->id);
  } else {
    region = document_region(self);
    if (region == NULL) {
      return NULL;
    }
  }
  for (guint i = 0; i < self->note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(self->note->blocks, i);
    if (block->placement.kind == F_PLACEMENT_FLOW &&
        f_note_region_for_block(self->note, block->id) == NULL) {
      g_ptr_array_add(region->block_ids, g_strdup(block->id));
    }
  }
  return region;
}

static FLayout *region_layout(FCanvas *self,
                              const FDocumentRegion *region) {
  return self->region_layouts == NULL || region == NULL
             ? NULL
             : g_hash_table_lookup(self->region_layouts, region->id);
}

static FRect document_region_rect(FCanvas *self,
                                  const FDocumentRegion *region) {
  double insets = region->margin_top + region->margin_bottom +
                  region->padding_top + region->padding_bottom;
  FLayout *region_content = region_layout(self, region);
  double height = region->auto_height
                      ? insets + (region_content != NULL
                                      ? region_content->flow_height
                                      : 0.0)
                      : region->height;
  if (region->auto_height && region_content != NULL) {
    for (guint i = 0; i < region_content->boxes->len; i++) {
      FBlockBox *box = g_ptr_array_index(region_content->boxes, i);
      height = MAX(height, f_rect_bottom(box->rect) - region->y +
                               region->margin_bottom +
                               region->padding_bottom);
    }
  }
  height = MAX(height, 96.0);
  return f_rect(region->x, region->y, region->width, height);
}

static bool document_region_overlaps(FCanvas *self,
                                     const FDocumentRegion *region,
                                     FRect rect) {
  if (self->note == NULL || self->note->regions == NULL) {
    return false;
  }
  for (guint i = 0; i < self->note->regions->len; i++) {
    FDocumentRegion *other = g_ptr_array_index(self->note->regions, i);
    if (other != NULL && other != region && !other->has_raw &&
        f_rect_intersects(rect, document_region_rect(self, other))) {
      return true;
    }
  }
  return false;
}

static void update_region_snap_guides(FCanvas *self,
                                      const FDocumentRegion *region,
                                      FRect rect) {
  self->region_guide_x_valid = false;
  self->region_guide_y_valid = false;
  if (self->note == NULL || self->note->regions == NULL) {
    return;
  }
  double tolerance = 0.5 / self->viewport.scale;
  for (guint i = 0; i < self->note->regions->len; i++) {
    FDocumentRegion *other = g_ptr_array_index(self->note->regions, i);
    if (other == NULL || other == region || other->has_raw) {
      continue;
    }
    FRect other_rect = document_region_rect(self, other);
    double dx[] = {fabs(rect.x - other_rect.x),
                   fabs(f_rect_right(rect) - f_rect_right(other_rect)),
                   fabs(rect.x + rect.w / 2.0 -
                        (other_rect.x + other_rect.w / 2.0))};
    double dy[] = {fabs(rect.y - other_rect.y),
                   fabs(f_rect_bottom(rect) - f_rect_bottom(other_rect)),
                   fabs(rect.y + rect.h / 2.0 -
                        (other_rect.y + other_rect.h / 2.0))};
    if (!self->region_guide_x_valid) {
      for (guint j = 0; j < G_N_ELEMENTS(dx); j++) {
        if (dx[j] <= tolerance) {
          self->region_guide_x = j == 0 ? other_rect.x
                                  : j == 1 ? f_rect_right(other_rect)
                                           : other_rect.x + other_rect.w / 2.0;
          self->region_guide_x_valid = true;
          break;
        }
      }
    }
    if (!self->region_guide_y_valid) {
      for (guint j = 0; j < G_N_ELEMENTS(dy); j++) {
        if (dy[j] <= tolerance) {
          self->region_guide_y = j == 0 ? other_rect.y
                                  : j == 1 ? f_rect_bottom(other_rect)
                                           : other_rect.y + other_rect.h / 2.0;
          self->region_guide_y_valid = true;
          break;
        }
      }
    }
    if (self->region_guide_x_valid && self->region_guide_y_valid) {
      break;
    }
  }
}

static void translate_region_members(FCanvas *self,
                                     const FDocumentRegion *region,
                                     double dx, double dy) {
  if (fabs(dx) < 0.0001 && fabs(dy) < 0.0001) {
    return;
  }
  for (guint i = 0; i < region->block_ids->len; i++) {
    FBlock *member =
        lookup_block(self, g_ptr_array_index(region->block_ids, i));
    if (member == NULL) {
      continue;
    }
    if (member->has_composition &&
        member->composition.position == F_COMPOSITION_ABSOLUTE) {
      member->composition.x += dx;
      member->composition.y += dy;
    } else if (member->placement.kind == F_PLACEMENT_FREE) {
      member->placement.x += dx;
      member->placement.y += dy;
    }
  }
}

static FDocumentRegion *document_region_at(FCanvas *self, FPoint world) {
  if (self->note == NULL || self->note->regions == NULL) {
    return NULL;
  }
  for (guint i = self->note->regions->len; i > 0; i--) {
    FDocumentRegion *region = g_ptr_array_index(self->note->regions, i - 1);
    if (region != NULL && !region->has_raw &&
        f_rect_contains(document_region_rect(self, region), world)) {
      return region;
    }
  }
  return NULL;
}

static bool fixed_document_flow_bounds(FCanvas *self,
                                       const FDocumentRegion *region,
                                       double *top, double *bottom) {
  if (region == NULL || region->auto_height || top == NULL || bottom == NULL) {
    return false;
  }
  *top = region->y + region->margin_top + region->padding_top;
  *bottom = region->y + region->height - region->margin_bottom -
            region->padding_bottom;
  return isfinite(*top) && isfinite(*bottom) && *bottom >= *top;
}

static void append_region_block_tree(FCanvas *self, FBlock *block,
                                     GPtrArray *blocks, GHashTable *included,
                                     guint depth) {
  if (block == NULL || block->id == NULL || depth > F_MAX_CONTAINER_DEPTH ||
      g_hash_table_contains(included, block->id)) {
    return;
  }
  g_hash_table_add(included, block->id);
  g_ptr_array_add(blocks, block);
  if (block->kind != F_BLOCK_CONTAINER ||
      block->content.container.child_ids == NULL) {
    return;
  }
  for (guint i = 0; i < block->content.container.child_ids->len; i++) {
    const char *child_id =
        g_ptr_array_index(block->content.container.child_ids, i);
    append_region_block_tree(self, lookup_block(self, child_id), blocks,
                             included, depth + 1);
  }
}

static FLayout *build_region_layout(FCanvas *self,
                                    const FDocumentRegion *region) {
  GPtrArray *blocks = g_ptr_array_new();
  GHashTable *included = g_hash_table_new(g_str_hash, g_str_equal);
  for (guint i = 0; i < region->block_ids->len; i++) {
    const char *block_id = g_ptr_array_index(region->block_ids, i);
    FBlock *block = lookup_block(self, block_id);
    append_region_block_tree(self, block, blocks, included, 1);
  }
  g_hash_table_unref(included);

  FNote region_note = *self->note;
  region_note.blocks = blocks;
  FFlowOptions options = f_flow_options_default();
  options.left = region->x + region->margin_left + region->padding_left;
  options.top = region->y + region->margin_top + region->padding_top;
  options.flow_width = MAX(
      region->width - region->margin_left - region->margin_right -
          region->padding_left - region->padding_right,
      80.0);
  options.anchor_offset = composition_anchor_offset;
  options.anchor_user_data = self;
  FLayout *layout = f_layout_note_with(&region_note, options, measure_block,
                                       self);
  g_ptr_array_unref(blocks);
  return layout;
}

static FLayout *new_combined_layout(void) {
  FLayout *layout = g_new0(FLayout, 1);
  layout->boxes = g_ptr_array_new_with_free_func((GDestroyNotify)f_block_box_free);
  layout->by_id = g_hash_table_new(g_str_hash, g_str_equal);
  layout->grid = f_spatial_grid_new(512.0);
  return layout;
}

static void append_layout(FLayout *combined, FLayout *part,
                          bool *has_bbox, bool *has_flow_bbox) {
  if (part->boxes->len > 0) {
    combined->bbox = *has_bbox ? f_rect_union(combined->bbox, part->bbox)
                               : part->bbox;
    *has_bbox = true;
  }
  if (part->flow_height > 0.0) {
    combined->flow_bbox = *has_flow_bbox
                              ? f_rect_union(combined->flow_bbox,
                                             part->flow_bbox)
                              : part->flow_bbox;
    *has_flow_bbox = true;
  }
  combined->flow_width = MAX(combined->flow_width, part->flow_width);
  combined->flow_height = MAX(combined->flow_height, part->flow_height);
  for (guint i = 0; i < part->boxes->len; i++) {
    FBlockBox *source = g_ptr_array_index(part->boxes, i);
    FBlockBox *box = g_new(FBlockBox, 1);
    *box = *source;
    box->id = g_strdup(source->id);
    guint index = combined->boxes->len;
    g_ptr_array_add(combined->boxes, box);
    g_hash_table_insert(combined->by_id, box->id, box);
    f_spatial_grid_insert(combined->grid, index, box->rect);
  }
}

static void invalidate_region_layouts(FCanvas *self) {
  if (self->region_layouts != NULL) {
    g_hash_table_remove_all(self->region_layouts);
  }
  if (self->dirty_region_layouts != NULL) {
    g_hash_table_remove_all(self->dirty_region_layouts);
  }
}

static void mark_region_layout_dirty(FCanvas *self, const char *region_id) {
  if (self->dirty_region_layouts != NULL && region_id != NULL) {
    g_hash_table_add(self->dirty_region_layouts, g_strdup(region_id));
  }
  self->layout_dirty = true;
}

static void mark_region_layout_dirty_for_block(FCanvas *self,
                                               const char *block_id) {
  FDocumentRegion *region = self->note == NULL || block_id == NULL
                                ? NULL
                                : f_note_region_for_block(self->note, block_id);
  if (region == NULL) {
    FBlock *block = lookup_block(self, block_id);
    if (block != NULL && block->has_composition &&
        block->composition.has_anchor &&
        block->composition.anchor.block_id != NULL) {
      region = f_note_region_for_block(
          self->note, block->composition.anchor.block_id);
    }
  }
  if (region != NULL) {
    mark_region_layout_dirty(self, region->id);
  } else {
    self->layout_dirty = true;
  }
}

static void clear_region_measure_cache(FCanvas *self,
                                       const FDocumentRegion *region) {
  if (region == NULL) {
    return;
  }
  for (guint i = 0; i < region->block_ids->len; i++) {
    FBlock *block = lookup_block(self, g_ptr_array_index(region->block_ids, i));
    if (block != NULL && block->kind == F_BLOCK_TEXT) {
      measure_cache_clear_block(self, block->id);
    }
  }
}

static void frame_mark_activity(FCanvas *self, const char *activity) {
  self->frame_activity = activity;
  self->frame_event_start_us = g_get_monotonic_time();
}

static void ensure_layout(FCanvas *self) {
  if (!self->layout_dirty && self->layout != NULL) {
    return;
  }
  gint64 compose_start = g_get_monotonic_time();
  bool initial_layout = self->region_layouts == NULL ||
                        g_hash_table_size(self->region_layouts) == 0;
  guint recomposed_regions = 0;
  guint cached_regions = 0;
  self->frame_compose_us = 0;
  self->frame_layout_kind = initial_layout ? "initial" : "incremental";
  if (self->layout != NULL) {
    f_layout_free(self->layout);
  }
  FLayout *combined = new_combined_layout();
  bool has_bbox = false;
  bool has_flow_bbox = false;
  if (self->region_layouts != NULL && self->note != NULL &&
      self->note->regions != NULL && self->note->regions->len > 0) {
    GHashTable *member_ids = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTable *valid_regions = g_hash_table_new(g_str_hash, g_str_equal);
    FDocumentRegion *only_region = NULL;
    guint valid_region_count = 0;
    for (guint i = 0; i < self->note->regions->len; i++) {
      FDocumentRegion *region = g_ptr_array_index(self->note->regions, i);
      if (region != NULL && !region->has_raw && region->id != NULL) {
        only_region = region;
        valid_region_count++;
      }
    }
    if (valid_region_count == 1) {
      for (guint i = 0; i < self->note->blocks->len; i++) {
        FBlock *block = g_ptr_array_index(self->note->blocks, i);
        if (block->placement.kind == F_PLACEMENT_FLOW &&
            f_note_region_for_block(self->note, block->id) == NULL) {
          g_ptr_array_add(only_region->block_ids, g_strdup(block->id));
          mark_region_layout_dirty(self, only_region->id);
        }
      }
    }
    for (guint i = 0; self->note != NULL && self->note->regions != NULL &&
                       i < self->note->regions->len;
         i++) {
      FDocumentRegion *region = g_ptr_array_index(self->note->regions, i);
      if (region == NULL || region->has_raw || region->id == NULL) {
        continue;
      }
      g_hash_table_add(valid_regions, region->id);
      g_hash_table_add(member_ids, region->id);
      for (guint j = 0; j < region->block_ids->len; j++) {
        g_hash_table_add(member_ids, g_ptr_array_index(region->block_ids, j));
      }
      FLayout *part = g_hash_table_lookup(self->region_layouts, region->id);
      bool dirty = g_hash_table_contains(self->dirty_region_layouts,
                                         region->id);
      if (part == NULL || dirty) {
        part = build_region_layout(self, region);
        g_hash_table_replace(self->region_layouts, g_strdup(region->id), part);
        g_hash_table_remove(self->dirty_region_layouts, region->id);
        recomposed_regions++;
      } else {
        cached_regions++;
      }
      append_layout(combined, part, &has_bbox, &has_flow_bbox);
      FRect region_rect = document_region_rect(self, region);
      combined->bbox = has_bbox ? f_rect_union(combined->bbox, region_rect)
                                : region_rect;
      has_bbox = true;
      if (part->flow_height > 0.0) {
        combined->flow_bbox = has_flow_bbox
                                  ? f_rect_union(combined->flow_bbox,
                                                 part->flow_bbox)
                                  : part->flow_bbox;
        has_flow_bbox = true;
      }
      combined->flow_width = MAX(combined->flow_width, part->flow_width);
      combined->flow_height = MAX(combined->flow_height, part->flow_height);
    }

    GHashTableIter cached_iter;
    gpointer cached_id = NULL;
    g_hash_table_iter_init(&cached_iter, self->region_layouts);
    while (g_hash_table_iter_next(&cached_iter, &cached_id, NULL)) {
      if (!g_hash_table_contains(valid_regions, cached_id)) {
        g_hash_table_iter_remove(&cached_iter);
      }
    }
    g_hash_table_iter_init(&cached_iter, self->dirty_region_layouts);
    while (g_hash_table_iter_next(&cached_iter, &cached_id, NULL)) {
      if (!g_hash_table_contains(valid_regions, cached_id)) {
        g_hash_table_iter_remove(&cached_iter);
      }
    }

    if (self->note != NULL && self->note->blocks != NULL) {
      GPtrArray *unassigned = g_ptr_array_new();
      for (guint i = 0; i < self->note->blocks->len; i++) {
        FBlock *block = g_ptr_array_index(self->note->blocks, i);
        if (!g_hash_table_contains(member_ids, block->id)) {
          g_ptr_array_add(unassigned, block);
        }
      }
      if (unassigned->len > 0) {
        FNote unassigned_note = *self->note;
        unassigned_note.blocks = unassigned;
        FLayout *part = f_layout_note(&unassigned_note, measure_block, self);
        append_layout(combined, part, &has_bbox, &has_flow_bbox);
        f_layout_free(part);
      }
      g_ptr_array_unref(unassigned);
    }
    g_hash_table_unref(member_ids);
    g_hash_table_unref(valid_regions);
  } else if (self->note != NULL) {
    FLayout *part = f_layout_note(self->note, measure_block, self);
    append_layout(combined, part, &has_bbox, &has_flow_bbox);
    f_layout_free(part);
    recomposed_regions = 1;
  }
  FDocumentRegion *active_region = document_region(self);
  FLayout *active_layout = region_layout(self, active_region);
  if (active_layout != NULL) {
    combined->flow_width = active_layout->flow_width;
    combined->flow_height = active_layout->flow_height;
  }
  if (!has_bbox) {
    combined->bbox = f_rect(0.0, 0.0, MAX(combined->flow_width, 80.0), 0.0);
  }
  if (!has_flow_bbox) {
    combined->flow_bbox = f_rect(0.0, 0.0, MAX(combined->flow_width, 80.0),
                                 combined->flow_height);
  }
  self->layout = combined;
  self->layout_dirty = false;
  rebuild_draw_order(self);
  self->frame_recomposed_regions = recomposed_regions;
  self->frame_cached_regions = cached_regions;
  self->frame_layout_kind = recomposed_regions == 0
                                ? "merge"
                                : (initial_layout ? "initial"
                                                  : "incremental");
  self->frame_compose_us = g_get_monotonic_time() - compose_start;
}

static void rebuild_block_map(FCanvas *self) {
  g_hash_table_remove_all(self->block_map);
  if (self->note == NULL) {
    return;
  }
  for (guint i = 0; i < self->note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(self->note->blocks, i);
    g_hash_table_insert(self->block_map, block->id, block);
  }
}

static FBlock *lookup_block(FCanvas *self, const char *id) {
  if (id == NULL) {
    return NULL;
  }
  return g_hash_table_lookup(self->block_map, id);
}

/* --------------------------------------------------------------- drawing */

static void draw_grid(FCanvas *self, cairo_t *cr) {
  FRect visible = f_viewport_visible_world(&self->viewport);
  double step = 48.0;
  double major = step * 4.0;
  double start_x = floor(visible.x / step) * step;
  double start_y = floor(visible.y / step) * step;
  double line_width = 1.0 / self->viewport.scale;
  cairo_set_line_width(cr, line_width);
  for (double x = start_x; x <= f_rect_right(visible); x += step) {
    bool is_major = fabs(fmod(x, major)) < 0.01;
    rgb_alpha(cr, self->theme.grid, is_major ? 0.9 : 0.45);
    cairo_move_to(cr, x, visible.y);
    cairo_line_to(cr, x, f_rect_bottom(visible));
    cairo_stroke(cr);
  }
  for (double y = start_y; y <= f_rect_bottom(visible); y += step) {
    bool is_major = fabs(fmod(y, major)) < 0.01;
    rgb_alpha(cr, self->theme.grid, is_major ? 0.9 : 0.45);
    cairo_move_to(cr, visible.x, y);
    cairo_line_to(cr, f_rect_right(visible), y);
    cairo_stroke(cr);
  }
}

static void draw_card(FCanvas *self, cairo_t *cr, FRect rect, bool filled) {
  rounded_rect(cr, rect, self->theme.radius);
  if (filled) {
    cairo_set_source_rgba(cr, self->theme.paper_bg[0], self->theme.paper_bg[1],
                         self->theme.paper_bg[2], 0.98);
    cairo_fill_preserve(cr);
  }
  rgb(cr, self->theme.border);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);
}

static void draw_document_region(FCanvas *self, cairo_t *cr, FRect rect,
                                 const FDocumentRegion *region) {
  rounded_rect(cr, rect, 8.0);
  if (g_strcmp0(region->background, "transparent") != 0) {
    cairo_set_source_rgba(cr, self->theme.paper_bg[0], self->theme.paper_bg[1],
                          self->theme.paper_bg[2], 0.96);
    cairo_fill_preserve(cr);
  }
  bool active = g_strcmp0(self->active_region_id, region->id) == 0;
  bool overlaps = document_region_overlaps(self, region, rect);
  if (active) {
    cairo_set_source_rgba(cr, self->theme.accent[0], self->theme.accent[1],
                          self->theme.accent[2], 0.10);
    cairo_rectangle(cr, rect.x + 1.0, rect.y + 1.0, rect.w - 2.0,
                    MIN(22.0, rect.h - 2.0));
    cairo_fill(cr);
  }
  if (active || overlaps) {
    if (overlaps) {
      cairo_set_source_rgb(cr, 0.82, 0.18, 0.20);
    } else {
      rgb(cr, self->theme.border);
    }
  } else {
    rgb(cr, self->theme.border);
  }
  cairo_set_line_width(cr, 1.0 / self->viewport.scale);
  cairo_stroke(cr);
  if (active) {
    double grip_x = rect.x + 12.0;
    double grip_y = rect.y + 11.0;
    cairo_set_source_rgba(cr, self->theme.text_secondary[0],
                          self->theme.text_secondary[1],
                          self->theme.text_secondary[2], 0.75);
    cairo_set_line_width(cr, 1.5 / self->viewport.scale);
    for (int i = 0; i < 3; i++) {
      cairo_move_to(cr, grip_x, grip_y + i * 3.0);
      cairo_line_to(cr, grip_x + 12.0, grip_y + i * 3.0);
    }
    cairo_stroke(cr);
    double handle_size = 10.0 / self->viewport.scale;
    cairo_rectangle(cr, f_rect_right(rect) - handle_size,
                    f_rect_bottom(rect) - handle_size, handle_size,
                    handle_size);
    if (overlaps) {
      cairo_set_source_rgb(cr, 0.82, 0.18, 0.20);
    } else {
      rgb(cr, self->theme.border);
    }
    cairo_fill(cr);
  }
  if (overlaps) {
    cairo_set_source_rgb(cr, 0.82, 0.18, 0.20);
    cairo_arc(cr, f_rect_right(rect) - 8.0 / self->viewport.scale,
              rect.y + 8.0 / self->viewport.scale,
              3.5 / self->viewport.scale, 0.0, 2.0 * M_PI);
    cairo_fill(cr);
  }
}

static void draw_pango(FCanvas *self, cairo_t *cr, const char *text,
                       double x, double y, double width, double size,
                       PangoWeight weight, const double color[3],
                       bool ellipsize) {
  PangoLayout *layout = pango_cairo_create_layout(cr);
  pango_layout_set_text(layout, text == NULL ? "" : text, -1);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, "Sans");
  pango_font_description_set_size(font, (int)(size * PANGO_SCALE));
  pango_font_description_set_weight(font, weight);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  if (width > 0) {
    pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    if (ellipsize) {
      pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
      pango_layout_set_height(layout, 200 * PANGO_SCALE);
    }
  }
  cairo_move_to(cr, x, y);
  rgb(cr, color);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

static bool text_content_is_empty(const FTextContent *content) {
  if (content == NULL || content->paragraphs == NULL) {
    return true;
  }
  for (guint i = 0; i < content->paragraphs->len; i++) {
    FParagraph *paragraph = g_ptr_array_index(content->paragraphs, i);
    if (paragraph == NULL || paragraph->spans == NULL) {
      continue;
    }
    for (guint s = 0; s < paragraph->spans->len; s++) {
      FSpan *span = g_ptr_array_index(paragraph->spans, s);
      if (span != NULL && span->text != NULL && span->text[0] != '\0') {
        return false;
      }
    }
  }
  return true;
}

static void draw_text_block(FCanvas *self, cairo_t *cr, FBlock *block,
                            FRect rect, bool free_block) {
  cairo_save(cr);
  if (free_block) {
    draw_card(self, cr, rect, true);
  }
  rounded_rect(cr, f_rect_inset(rect, 2), 4);
  cairo_clip(cr);
  /* f_text_draw inherits the cairo ink color; after painting the paper it
   * would be paper-on-paper. Set the theme ink (explicit span colors such
   * as code still win through Pango attributes). */
  rgb(cr, self->theme.text);
  FTextContent *edited = NULL;
  const FTextContent *content = &block->content.text;
  bool editing_this_block = self->editor_active && self->editing_id != NULL &&
                            strcmp(self->editing_id, block->id) == 0;
  if (editing_this_block) {
    edited = f_editor_collect(self->editor);
    if (edited != NULL) {
      content = edited;
    }
  }
  GArray *exclusions =
      text_block_exclusions(self, block, MAX(rect.w - 16.0, 1.0));
  const FRect *exclusion_rects = exclusions->len > 0
                                     ? (const FRect *)exclusions->data
                                     : NULL;
  if (editing_this_block && self->editor_composed_preview) {
    guint32 cursor_paragraph = 0;
    guint64 cursor_byte = 0;
    guint32 selection_start_paragraph = 0;
    guint64 selection_start_byte = 0;
    guint32 selection_end_paragraph = 0;
    guint64 selection_end_byte = 0;
    bool has_cursor = f_editor_get_cursor_location(
        self->editor, &cursor_paragraph, &cursor_byte);
    bool has_selection = f_editor_get_selection_location(
        self->editor, &selection_start_paragraph, &selection_start_byte,
        &selection_end_paragraph, &selection_end_byte);
    if (has_cursor) {
      f_text_draw_composed_editor(
          cr, content, rect.x + 8, rect.y + 5, rect.w - 16, exclusion_rects,
          exclusions->len, 0.0, cursor_paragraph, cursor_byte, has_selection,
          selection_start_paragraph, selection_start_byte,
          selection_end_paragraph, selection_end_byte);
    } else {
      f_text_draw_composed(cr, content, rect.x + 8, rect.y + 5, rect.w - 16,
                           exclusion_rects, exclusions->len, 0.0);
    }
  } else {
    f_text_draw_composed(cr, content, rect.x + 8, rect.y + 5, rect.w - 16,
                         exclusion_rects, exclusions->len, 0.0);
  }
  g_array_unref(exclusions);
  if (edited != NULL) {
    f_text_content_free(edited);
    g_free(edited);
  }
  if (!free_block &&
      !(self->editor_active && self->editing_id != NULL &&
        strcmp(self->editing_id, block->id) == 0) &&
      text_content_is_empty(&block->content.text)) {
    draw_pango(self, cr, "Empieza a escribir…", rect.x + 8, rect.y + 5,
               rect.w - 16, 15, PANGO_WEIGHT_NORMAL, self->theme.text_secondary,
               false);
  }
  cairo_restore(cr);
}

static void draw_table_block(FCanvas *self, cairo_t *cr, FBlock *block,
                             FRect rect) {
  FTableContent *table = &block->content.table;
  draw_card(self, cr, rect, true);
  cairo_save(cr);
  rounded_rect(cr, f_rect_inset(rect, 3), 6);
  cairo_clip(cr);
  double row_height = table->rows > 0 ? (rect.h - 8.0) / (double)table->rows : 24.0;
  row_height = MAX(row_height, 22.0);
  for (guint32 row = 0; row < table->rows; row++) {
    double y = rect.y + 4 + row_height * (double)row;
    for (guint32 col = 0; col < table->cols; col++) {
      double width = table->cols > 0 ? (rect.w - 8.0) / (double)table->cols : rect.w;
      double x = rect.x + 4 + width * (double)col;
      FTableCell *cell = f_table_cell(table, row, col);
      if (cell != NULL) {
        for (guint p = 0; p < cell->paragraphs->len; p++) {
          char *text =
              f_paragraph_plain_text(g_ptr_array_index(cell->paragraphs, p));
          draw_pango(self, cr, text, x + 4, y + 2, width - 8, 13,
                     table->header && row == 0 ? PANGO_WEIGHT_BOLD
                                                : PANGO_WEIGHT_NORMAL,
                     self->theme.text, true);
          g_free(text);
        }
      }
      if (col > 0) {
        rgb_alpha(cr, self->theme.border, 0.8);
        cairo_set_line_width(cr, 0.75);
        cairo_move_to(cr, x, y);
        cairo_line_to(cr, x, y + row_height);
        cairo_stroke(cr);
      }
    }
    if (row > 0) {
      rgb_alpha(cr, self->theme.border, 0.8);
      cairo_set_line_width(cr, 0.75);
      cairo_move_to(cr, rect.x + 4, y);
      cairo_line_to(cr, f_rect_right(rect) - 4, y);
      cairo_stroke(cr);
    }
  }
  cairo_restore(cr);
}

static void draw_image_block(FCanvas *self, cairo_t *cr, FBlock *block,
                             FRect rect) {
  FImageContent *image = &block->content.image;
  draw_card(self, cr, rect, true);
  char *path = self->asset_resolver != NULL
                   ? self->asset_resolver(self->asset_user_data, image->asset)
                   : NULL;
  if (path == NULL && image->external_path != NULL &&
      *image->external_path != '\0') {
    /* Linked (not imported) images live outside the vault assets. */
    path = g_strdup(image->external_path);
  }
  cairo_surface_t *surface = path != NULL ? load_image(self, path) : NULL;
  double caption_height = image->caption != NULL && *image->caption != '\0' ? 20.0 : 0.0;
  FRect area = f_rect(rect.x + 4, rect.y + 4, rect.w - 8, rect.h - 8 - caption_height);
  if (surface != NULL) {
    int pw = cairo_image_surface_get_width(surface);
    int ph = cairo_image_surface_get_height(surface);
    double scale = MIN(area.w / (double)pw, area.h / (double)ph);
    double w = (double)pw * scale;
    double h = (double)ph * scale;
    cairo_save(cr);
    rounded_rect(cr, area, 6);
    cairo_clip(cr);
    cairo_translate(cr, area.x + (area.w - w) / 2.0, area.y + (area.h - h) / 2.0);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  } else {
    draw_pango(self, cr, "No encontramos este archivo", area.x + 8,
               area.y + 8, area.w - 16, 13, PANGO_WEIGHT_NORMAL,
               self->theme.text_secondary, false);
  }
  if (caption_height > 0) {
    draw_pango(self, cr, image->caption, rect.x + 8,
               f_rect_bottom(rect) - caption_height, rect.w - 16, 12,
               PANGO_WEIGHT_NORMAL, self->theme.text_secondary, true);
  }
  g_free(path);
}

static void stroke_path(cairo_t *cr, FStroke *stroke, double scale) {
  if (stroke->points->len == 0) {
    return;
  }
  double color[3] = {0.1, 0.1, 0.1};
  parse_hex(stroke->color, color);
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
  cairo_set_line_width(cr, MAX(stroke->width * scale, 0.5));
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  FStrokePoint *first = g_ptr_array_index(stroke->points, 0);
  cairo_move_to(cr, first->x * scale, first->y * scale);
  if (stroke->points->len == 1) {
    cairo_line_to(cr, first->x * scale + 0.1, first->y * scale + 0.1);
  }
  for (guint i = 1; i < stroke->points->len; i++) {
    FStrokePoint *point = g_ptr_array_index(stroke->points, i);
    if (i + 1 < stroke->points->len) {
      FStrokePoint *next = g_ptr_array_index(stroke->points, i + 1);
      double mx = (point->x + next->x) / 2.0 * scale;
      double my = (point->y + next->y) / 2.0 * scale;
      cairo_curve_to(cr, point->x * scale, point->y * scale, point->x * scale, point->y * scale, mx, my);
    } else {
      cairo_line_to(cr, point->x * scale, point->y * scale);
    }
  }
  cairo_stroke(cr);
}

static void draw_drawing_block(FCanvas *self, cairo_t *cr, FBlock *block,
                               FRect rect) {
  FDrawingContent *drawing = &block->content.drawing;
  draw_card(self, cr, rect, true);
  cairo_save(cr);
  rounded_rect(cr, f_rect_inset(rect, 3), 6);
  cairo_clip(cr);
  double scale = MIN((rect.w - 8) / MAX(drawing->width, 1.0),
                     (rect.h - 8) / MAX(drawing->height, 1.0));
  double offset_x = rect.x + 4;
  double offset_y = rect.y + 4;
  if (drawing->background != NULL &&
      strcmp(drawing->background, "transparent") != 0) {
    double color[3] = {1, 1, 1};
    if (strcmp(drawing->background, "paper") == 0) {
      /* The named paper background follows the theme (dark paper in dark
       * mode); explicit hex colors are honored as stored. */
      color[0] = self->theme.paper_bg[0];
      color[1] = self->theme.paper_bg[1];
      color[2] = self->theme.paper_bg[2];
    } else {
      parse_hex(drawing->background, color);
    }
    cairo_rectangle(cr, offset_x, offset_y, drawing->width * scale,
                    drawing->height * scale);
    cairo_set_source_rgb(cr, color[0], color[1], color[2]);
    cairo_fill(cr);
  }
  cairo_translate(cr, offset_x, offset_y);
  for (guint i = 0; i < drawing->strokes->len; i++) {
    stroke_path(cr, g_ptr_array_index(drawing->strokes, i), scale);
  }
  cairo_restore(cr);
  draw_pango(self, cr, "Dibujo · doble clic para editar", rect.x + 8,
             f_rect_bottom(rect) - 16, rect.w - 16, 10, PANGO_WEIGHT_NORMAL,
             self->theme.text_secondary, true);
}

static void draw_web_block(FCanvas *self, cairo_t *cr, FBlock *block,
                           FRect rect) {
  FWebContent *web = &block->content.web;
  draw_card(self, cr, rect, true);
  draw_pango(self, cr, web->title != NULL && *web->title != '\0' ? web->title
                                                                : web->url,
             rect.x + 10, rect.y + 8, rect.w - 20, 14, PANGO_WEIGHT_BOLD,
             self->theme.text, true);
  draw_pango(self, cr, web->url, rect.x + 10, rect.y + 30, rect.w - 20, 11,
             PANGO_WEIGHT_NORMAL, self->theme.accent, true);
  if (web->description != NULL && *web->description != '\0') {
    draw_pango(self, cr, web->description, rect.x + 10, rect.y + 50,
               rect.w - 20, 11, PANGO_WEIGHT_NORMAL,
               self->theme.text_secondary, true);
  }
  draw_pango(self, cr, "Doble clic para abrir", rect.x + 10,
             f_rect_bottom(rect) - 18, rect.w - 20, 9, PANGO_WEIGHT_NORMAL,
             self->theme.text_secondary, true);
}

static void draw_media_card(FCanvas *self, cairo_t *cr, FBlock *block,
                            FRect rect) {
  const char *title = "";
  const char *subtitle = "";
  char *owned_subtitle = NULL;
  switch (block->kind) {
    case F_BLOCK_FILE: {
      title = block->content.file.name;
      owned_subtitle = human_size(block->content.file.size);
      subtitle = owned_subtitle;
      break;
    }
    case F_BLOCK_AUDIO:
      title = block->content.audio.title;
      owned_subtitle = human_duration(block->content.audio.duration_ms);
      subtitle = owned_subtitle;
      break;
    case F_BLOCK_VIDEO:
      title = block->content.video.title;
      owned_subtitle = human_duration(block->content.video.duration_ms);
      subtitle = owned_subtitle;
      break;
    default:
      break;
  }
  draw_card(self, cr, rect, true);
  draw_pango(self, cr, title, rect.x + 10, rect.y + 10, rect.w - 20, 13,
             PANGO_WEIGHT_BOLD, self->theme.text, true);
  draw_pango(self, cr, subtitle, rect.x + 10, rect.y + 32, rect.w - 20, 11,
             PANGO_WEIGHT_NORMAL, self->theme.text_secondary, true);
  g_free(owned_subtitle);
}

static void draw_plugin_block(FCanvas *self, cairo_t *cr, FBlock *block,
                              FRect rect) {
  draw_card(self, cr, rect, true);
  if (self->plugin_render != NULL) {
    const char *state = json_object_to_json_string_ext(
        block->content.plugin.state, JSON_C_TO_STRING_PLAIN);
    char *error = NULL;
    bool ok = self->plugin_render(
        self->plugin_user_data, block->content.plugin.plugin,
        block->content.plugin.block, block->id, state, cr,
        f_rect_inset(rect, 3), &error);
    if (!ok) {
      draw_pango(self, cr,
                 error != NULL ? error : "Cargando plugin…",
                 rect.x + 10, rect.y + 10, rect.w - 20, 12,
                 PANGO_WEIGHT_NORMAL, self->theme.text_secondary, true);
    }
    g_free(error);
    return;
  }
  char *title = g_strdup(block->content.plugin.plugin);
  json_object *state_title = NULL;
  if (json_object_object_get_ex(block->content.plugin.state, "title",
                                &state_title) &&
      state_title != NULL) {
    g_free(title);
    title = g_strdup(json_object_get_string(state_title));
  }
  draw_pango(self, cr, title, rect.x + 10, rect.y + 10, rect.w - 20, 13,
             PANGO_WEIGHT_BOLD, self->theme.text, true);
  draw_pango(self, cr, block->content.plugin.plugin, rect.x + 10, rect.y + 32,
             rect.w - 20, 10, PANGO_WEIGHT_NORMAL, self->theme.text_secondary,
             true);
  g_free(title);
}

static void draw_raw_block(FCanvas *self, cairo_t *cr, FBlock *block,
                           FRect rect) {
  draw_card(self, cr, rect, true);
  char *message = g_strdup_printf("Bloque no soportado: %s", block->type);
  draw_pango(self, cr, message, rect.x + 10, rect.y + 10, rect.w - 20, 12,
             PANGO_WEIGHT_NORMAL, self->theme.text_secondary, true);
  g_free(message);
}

static void draw_container_block(FCanvas *self, cairo_t *cr, FRect rect) {
  draw_card(self, cr, rect, true);
}

static void draw_block(FCanvas *self, cairo_t *cr, FBlock *block, FRect rect) {
  bool free_block = block->placement.kind == F_PLACEMENT_FREE;
  switch (block->kind) {
    case F_BLOCK_TEXT:
      draw_text_block(self, cr, block, rect, free_block);
      break;
    case F_BLOCK_TABLE:
      draw_table_block(self, cr, block, rect);
      break;
    case F_BLOCK_IMAGE:
      draw_image_block(self, cr, block, rect);
      break;
    case F_BLOCK_DRAWING:
      draw_drawing_block(self, cr, block, rect);
      break;
    case F_BLOCK_WEB:
      draw_web_block(self, cr, block, rect);
      break;
    case F_BLOCK_FILE:
    case F_BLOCK_AUDIO:
    case F_BLOCK_VIDEO:
      draw_media_card(self, cr, block, rect);
      break;
    case F_BLOCK_PLUGIN:
      draw_plugin_block(self, cr, block, rect);
      break;
    case F_BLOCK_CONTAINER:
      draw_container_block(self, cr, rect);
      break;
    case F_BLOCK_RAW:
      draw_raw_block(self, cr, block, rect);
      break;
  }
}

static void draw_selection(FCanvas *self, cairo_t *cr) {
  if (g_hash_table_size(self->selected) == 0 || self->layout == NULL) {
    return;
  }
  double line_width = 1.5 / self->viewport.scale;
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  bool single = g_hash_table_size(self->selected) == 1;
  bool is_group = selected_single_group(self) != NULL;
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    if (self->editor_active && self->editing_id != NULL &&
        g_strcmp0(self->editing_id, key) == 0) {
      continue;
    }
    FRect rect = f_layout_rect(self->layout, key);
    if (rect.w <= 0 && rect.h <= 0) {
      continue;
    }
    FBlockBox *box = g_hash_table_lookup(self->layout->by_id, key);
    if (box != NULL && box->has_clip) {
      cairo_save(cr);
      cairo_rectangle(cr, box->clip.x, box->clip.y, box->clip.w,
                      box->clip.h);
      cairo_clip(cr);
    }
    FRect outline = f_rect(rect.x - 2, rect.y - 2, rect.w + 4, rect.h + 4);
    rounded_rect(cr, outline, 6);
    rgb(cr, self->theme.accent);
    cairo_set_line_width(cr, line_width);
    cairo_stroke(cr);
    if (single && box != NULL && box->free) {
      double handle = 8.0 / self->viewport.scale;
      cairo_rectangle(cr, f_rect_right(rect) - handle / 2,
                      f_rect_bottom(rect) - handle / 2, handle, handle);
      cairo_fill(cr);
    }
    if (box != NULL && box->has_clip) {
      cairo_restore(cr);
    }
  }
  if (is_group) {
    /* One outer outline + resize handle on the group bounding box. */
    FRect bbox;
    if (selection_bbox(self, &bbox)) {
      FRect outline =
          f_rect(bbox.x - 5, bbox.y - 5, bbox.w + 10, bbox.h + 10);
      rounded_rect(cr, outline, 8);
      rgb(cr, self->theme.accent);
      cairo_set_line_width(cr, 2.0 / self->viewport.scale);
      cairo_stroke(cr);
      double handle = 9.0 / self->viewport.scale;
      cairo_rectangle(cr, f_rect_right(outline) - handle / 2,
                      f_rect_bottom(outline) - handle / 2, handle, handle);
      cairo_fill(cr);
    }
  }
  if (self->marquee && self->marquee_rect.w != 0 && self->marquee_rect.h != 0) {
    rounded_rect(cr, self->marquee_rect, 2);
    rgb_alpha(cr, self->theme.accent, 0.12);
    cairo_fill_preserve(cr);
    rgb(cr, self->theme.accent);
    cairo_set_line_width(cr, 1.0 / self->viewport.scale);
    cairo_stroke(cr);
  }
}

/* Optional per-frame timing log; presentation/compositor time is not included. */
static FILE *frame_log_file(void) {
  static FILE *file = NULL;
  static bool tried = false;
  if (!tried) {
    tried = true;
    const char *path = g_getenv("FOLIO_FRAME_LOG");
    if (path != NULL) {
      file = fopen(path, "a");
    }
  }
  return file;
}

static void draw_canvas(GtkDrawingArea *area, cairo_t *cr, int width,
                        int height, gpointer user_data) {
  FCanvas *self = user_data;
  gint64 frame_start = g_get_monotonic_time();
  self->viewport.size = f_size((double)width, (double)height);
  ensure_layout(self);
  gint64 layout_done = g_get_monotonic_time();

  rgb(cr, self->theme.paper_bg);
  cairo_paint(cr);

  cairo_save(cr);
  cairo_scale(cr, self->viewport.scale, self->viewport.scale);
  cairo_translate(cr, -self->viewport.offset.x, -self->viewport.offset.y);

  if (self->show_grid) {
    draw_grid(self, cr);
  }

  FSize current_size = f_size((double)width, (double)height);
  if (self->pending_fit ||
      (self->auto_fit && (current_size.width != self->last_fit_size.width ||
                          current_size.height != self->last_fit_size.height))) {
    self->pending_fit = false;
    self->last_fit_size = current_size;
    f_viewport_fit(&self->viewport, self->layout->bbox, 48.0);
    g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  }
  FRect visible = f_viewport_visible_world(&self->viewport);
  if (self->note != NULL && self->note->regions != NULL) {
    for (guint i = 0; i < self->note->regions->len; i++) {
      FDocumentRegion *region = g_ptr_array_index(self->note->regions, i);
      if (region == NULL || region->has_raw) {
        continue;
      }
      FRect region_rect = document_region_rect(self, region);
      if (f_rect_intersects(region_rect, visible)) {
        draw_document_region(self, cr, region_rect, region);
      }
    }
  }
  if (!self->startup_reported) {
    self->startup_reported = true;
    f_diag_startup_report("first-frame");
  }
  if (!self->debug_printed && g_getenv("FOLIO_DEBUG_CANVAS") != NULL) {
    self->debug_printed = true;
    g_printerr("canvas: size=%.0fx%.0f scale=%.3f offset=(%.1f,%.1f)\n",
               (double)width, (double)height, self->viewport.scale,
               self->viewport.offset.x, self->viewport.offset.y);
    for (guint i = 0; i < self->layout->boxes->len; i++) {
      FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
      FPoint screen = f_viewport_screen_from_world(
          &self->viewport, f_point(box->rect.x, box->rect.y));
      g_printerr("  %s flow=%d rect=(%.0f,%.0f %.0fx%.0f) screen=(%.0f,%.0f)\n",
                 box->id, !box->free, box->rect.x, box->rect.y, box->rect.w,
                 box->rect.h, screen.x, screen.y);
    }
  }
  int visible_count = 0;
  for (guint i = 0; i < self->draw_order->len; i++) {
    FDrawItem *item = &g_array_index(self->draw_order, FDrawItem, i);
    if (item->index >= self->layout->boxes->len) {
      continue;
    }
    FBlockBox *box = g_ptr_array_index(self->layout->boxes, item->index);
    FRect visible_rect = box->has_clip
                             ? canvas_rect_intersection(box->rect, box->clip)
                             : box->rect;
    if (!f_rect_intersects(visible_rect, visible)) {
      continue;
    }
    visible_count++;
    FBlock *block = lookup_block(self, box->id);
    if (block != NULL) {
      cairo_save(cr);
      if (box->has_clip) {
        cairo_rectangle(cr, box->clip.x, box->clip.y, box->clip.w,
                        box->clip.h);
        cairo_clip(cr);
      }
      draw_block(self, cr, block, box->rect);
      cairo_restore(cr);
    }
  }
  draw_selection(self, cr);
  if (self->region_gesture && self->drag_moved &&
      (self->region_guide_x_valid || self->region_guide_y_valid)) {
    double dash[] = {4.0 / self->viewport.scale,
                     4.0 / self->viewport.scale};
    rgb(cr, self->theme.accent);
    cairo_set_line_width(cr, 1.0 / self->viewport.scale);
    cairo_set_dash(cr, dash, G_N_ELEMENTS(dash), 0.0);
    if (self->region_guide_x_valid) {
      cairo_move_to(cr, self->region_guide_x, visible.y);
      cairo_line_to(cr, self->region_guide_x, f_rect_bottom(visible));
    }
    if (self->region_guide_y_valid) {
      cairo_move_to(cr, visible.x, self->region_guide_y);
      cairo_line_to(cr, f_rect_right(visible), self->region_guide_y);
    }
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0.0);
  }
  cairo_restore(cr);
  a11y_schedule(self);
  if (frame_log_file() != NULL) {
    gint64 now = g_get_monotonic_time();
    gint64 event_latency = self->frame_event_start_us > 0
                               ? now - self->frame_event_start_us
                               : -1;
    fprintf(frame_log_file(),
            "frame %lld %lld %lld %lld %lld %lld %s %s %u %u %d %u\n",
            (long long)frame_start, (long long)(now - frame_start),
            (long long)(layout_done - frame_start),
            (long long)(now - layout_done), (long long)self->frame_compose_us,
            (long long)event_latency,
            self->frame_layout_kind == NULL ? "unknown"
                                            : self->frame_layout_kind,
            self->frame_activity == NULL ? "idle" : self->frame_activity,
            self->frame_recomposed_regions, self->frame_cached_regions,
            visible_count, self->layout->boxes->len);
    fflush(frame_log_file());
  }
  self->frame_compose_us = 0;
  self->frame_recomposed_regions = 0;
  self->frame_cached_regions = 0;
  self->frame_layout_kind = "cached";
  self->frame_activity = NULL;
  self->frame_event_start_us = 0;
}

/* -------------------------------------------------------------- editing */

static void clear_editor_anchor_marks(FCanvas *self, bool synchronize) {
  if (self->editor_anchor_marks == NULL) {
    return;
  }
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init(&iter, self->editor_anchor_marks);
  while (g_hash_table_iter_next(&iter, &key, &value)) {
    FBlock *object = lookup_block(self, key);
    GtkTextMark *mark = value;
    if (synchronize && object != NULL && object->has_composition &&
        object->composition.has_anchor) {
      guint32 paragraph = 0;
      guint64 byte_offset = 0;
      if (f_editor_get_anchor_mark_location(self->editor, mark, &paragraph,
                                            &byte_offset)) {
        object->composition.anchor.paragraph = paragraph;
        object->composition.anchor.byte_offset = byte_offset;
      }
    }
    f_editor_delete_anchor_mark(self->editor, mark);
  }
  g_hash_table_remove_all(self->editor_anchor_marks);
}

static void create_editor_anchor_marks(FCanvas *self, FBlock *anchor) {
  clear_editor_anchor_marks(self, false);
  if (self->note == NULL || anchor == NULL || anchor->kind != F_BLOCK_TEXT) {
    return;
  }
  for (guint i = 0; i < self->note->blocks->len; i++) {
    FBlock *object = g_ptr_array_index(self->note->blocks, i);
    if (!object->has_composition || !object->composition.has_anchor ||
        g_strcmp0(object->composition.anchor.block_id, anchor->id) != 0) {
      continue;
    }
    GtkTextMark *mark = f_editor_create_anchor_mark(
        self->editor, object->composition.anchor.paragraph,
        object->composition.anchor.byte_offset,
        object->composition.anchor.after);
    if (mark != NULL) {
      g_hash_table_insert(self->editor_anchor_marks, g_strdup(object->id),
                          mark);
    }
  }
}

static void commit_editor(FCanvas *self, bool commit) {
  if (!self->editor_active) {
    return;
  }
  g_clear_pointer(&self->last_edit_anchor_block_id, g_free);
  if (commit && self->editing_id != NULL &&
      f_editor_get_cursor_location(self->editor,
                                   &self->last_edit_anchor_paragraph,
                                   &self->last_edit_anchor_byte_offset)) {
    self->last_edit_anchor_block_id = g_strdup(self->editing_id);
  }
  clear_editor_anchor_marks(self, commit);
  char *edited_id = g_strdup(self->editing_id);
  bool was_direct = self->edit_direct;
  GPtrArray *saved_selection = self->pre_edit_selection;
  self->pre_edit_selection = NULL;
  self->editor_active = false;
  self->editor_word_count_base = 0;
  self->editor_original_block_words = 0;
  self->editor_composed_preview = false;
  self->editor_selecting_text = false;
  f_editor_end_composed_selection(self->editor);
  f_editor_set_composed_preview(self->editor, false);
  FBlock *block = lookup_block(self, edited_id);
  bool edited_exists = block != NULL;
  if (commit && block != NULL) {
    FTextContent *content = f_editor_collect(self->editor);
    if (content != NULL) {
      push_undo(self);
      f_text_content_free(&block->content.text);
      block->content.text = *content;
      g_free(content);
      mark_block_changed(self, edited_id);
    }
  }
  if (commit || was_direct) {
    if (edited_exists && edited_id != NULL) {
      g_hash_table_remove_all(self->selected);
      g_hash_table_add(self->selected, g_strdup(edited_id));
      emit_selection(self);
    }
  } else if (saved_selection != NULL) {
    /* Classic cancel: restore the selection saved at begin_edit. */
    g_hash_table_remove_all(self->selected);
    for (guint i = 0; i < saved_selection->len; i++) {
      const char *saved_id = g_ptr_array_index(saved_selection, i);
      if (lookup_block(self, saved_id) != NULL) {
        g_hash_table_add(self->selected, g_strdup(saved_id));
      }
    }
    emit_selection(self);
  }
  if (saved_selection != NULL) {
    g_ptr_array_unref(saved_selection);
  }
  self->edit_direct = false;
  f_editor_set_escape_commits(self->editor, false);
  g_free(edited_id);
  g_clear_pointer(&self->editing_id, g_free);
  f_editor_set_visible(self->editor, false);
  f_canvas_queue_draw(self);
}

static void editor_done(FEditor *editor, gpointer user_data, bool commit,
                        bool via_key) {
  (void)editor;
  FCanvas *self = user_data;
  commit_editor(self, commit);
  if (via_key) {
    g_clear_pointer(&self->last_edit_anchor_block_id, g_free);
    gtk_widget_grab_focus(self->drawing);
  }
}

static void editor_buffer_changed(FEditor *editor, gpointer user_data) {
  (void)editor;
  FCanvas *self = user_data;
  if (!self->editor_active) {
    return;
  }
  frame_mark_activity(self, "write");
  mark_region_layout_dirty_for_block(self, self->editing_id);
  measure_cache_clear_block(self, self->editing_id);
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CONTENT_PREVIEW_CHANGED], 0);
}

static void editor_cursor_changed(FEditor *editor, gpointer user_data) {
  (void)editor;
  FCanvas *self = user_data;
  if (self->editor_active) {
    f_canvas_queue_draw(self);
  }
}

static void canvas_set_editor_composed_preview(FCanvas *canvas, bool enabled) {
  canvas->editor_composed_preview = enabled;
  f_editor_set_composed_preview(canvas->editor, enabled);
}

static void editor_paste_requested(FEditor *editor, GdkClipboard *clipboard,
                                   gpointer user_data) {
  (void)editor;
  FCanvas *self = user_data;
  g_signal_emit(self, signals[SIGNAL_PASTE], 0, clipboard);
}

static void begin_edit_internal(FCanvas *canvas, const char *block_id,
                                bool direct, bool has_point, double px,
                                double py) {
  FBlock *block = lookup_block(canvas, block_id);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return;
  }
  if (canvas->editor_active) {
    commit_editor(canvas, true);
  }
  g_clear_pointer(&canvas->last_edit_anchor_block_id, g_free);
  /* Save the selection before touching it (restored on classic cancel);
   * the commit above already released the previous edit's saved copy. */
  if (canvas->pre_edit_selection != NULL) {
    g_ptr_array_unref(canvas->pre_edit_selection);
  }
  canvas->pre_edit_selection = f_canvas_selected_ids(canvas);
  canvas->editor_word_count_base = f_note_word_count(canvas->note);
  canvas->editor_original_block_words =
      text_content_word_count(&block->content.text);
  ensure_layout(canvas);
  FRect rect = f_layout_rect(canvas->layout, block_id);
  FPoint screen = f_viewport_screen_from_world(
      &canvas->viewport, f_point(rect.x, rect.y));
  GtkWidget *widget = f_editor_widget(canvas->editor);
  GtkWidget *toolbar = f_editor_toolbar_widget(canvas->editor);
  gtk_widget_set_margin_start(widget, (int)MAX(screen.x, 0));
  gtk_widget_set_margin_top(widget, MAX((int)screen.y, 0));
  gtk_widget_set_margin_start(toolbar, (int)MAX(screen.x, 0));
  int toolbar_height = f_editor_toolbar_height(canvas->editor);
  gtk_widget_set_margin_top(toolbar,
                            MAX((int)screen.y - toolbar_height - 20, 0));
  int editor_width = (int)MAX(rect.w * canvas->viewport.scale, 220.0);
  f_editor_set_extent(canvas->editor, editor_width,
                      rect.h * canvas->viewport.scale);
  g_free(canvas->editing_id);
  canvas->editing_id = g_strdup(block_id);
  canvas->editor_active = true;
  canvas->edit_direct = direct;
  f_editor_set_escape_commits(canvas->editor, direct);
  if (direct) {
    g_hash_table_remove_all(canvas->selected);
    g_hash_table_add(canvas->selected, g_strdup(block_id));
    emit_selection(canvas);
  }
  if (has_point) {
    f_editor_begin_at(canvas->editor, block, canvas->viewport.scale,
                      canvas->drawing, px, py);
  } else {
    f_editor_begin(canvas->editor, block, canvas->viewport.scale);
  }
  create_editor_anchor_marks(canvas, block);
  GArray *exclusions =
      text_block_exclusions(canvas, block, MAX(rect.w - 16.0, 1.0));
  canvas_set_editor_composed_preview(canvas, exclusions->len > 0);
  g_array_unref(exclusions);
}

static void reposition_active_editor(FCanvas *canvas) {
  if (canvas == NULL || !canvas->editor_active || canvas->editing_id == NULL) {
    return;
  }
  ensure_layout(canvas);
  FBlockBox *box = g_hash_table_lookup(canvas->layout->by_id,
                                       canvas->editing_id);
  if (box == NULL) {
    return;
  }
  FPoint screen = f_viewport_screen_from_world(
      &canvas->viewport, f_point(box->rect.x, box->rect.y));
  GtkWidget *widget = f_editor_widget(canvas->editor);
  GtkWidget *toolbar = f_editor_toolbar_widget(canvas->editor);
  gtk_widget_set_margin_start(widget, (int)MAX(screen.x, 0));
  gtk_widget_set_margin_top(widget, MAX((int)screen.y, 0));
  gtk_widget_set_margin_start(toolbar, (int)MAX(screen.x, 0));
  gtk_widget_set_margin_top(
      toolbar, MAX((int)screen.y - f_editor_toolbar_height(canvas->editor) - 20,
                   0));
  f_editor_set_extent(canvas->editor,
                      (int)MAX(box->rect.w * canvas->viewport.scale, 220.0),
                      box->rect.h * canvas->viewport.scale);
}

void f_canvas_begin_edit(FCanvas *canvas, const char *block_id) {
  begin_edit_internal(canvas, block_id, false, false, 0, 0);
}

void f_canvas_begin_edit_direct(FCanvas *canvas, const char *block_id) {
  begin_edit_internal(canvas, block_id, true, false, 0, 0);
}

bool f_canvas_is_editing(FCanvas *canvas) {
  return canvas->editor_active;
}

void f_canvas_commit_edit(FCanvas *canvas) {
  commit_editor(canvas, true);
}

/* ----------------------------------------------------------- undo stack */

static void push_undo(FCanvas *self) {
  if (self->note == NULL) {
    return;
  }
  if (self->undo->len >= 100) {
    g_ptr_array_remove_index(self->undo, 0);
  }
  g_ptr_array_add(self->undo, f_note_copy(self->note));
  g_ptr_array_set_size(self->redo, 0);
}

void f_canvas_push_undo(FCanvas *canvas) {
  push_undo(canvas);
}

static void mark_changed(FCanvas *self) {
  self->a11y_serial++;
  a11y_schedule(self);
  self->layout_dirty = true;
  invalidate_region_layouts(self);
  measure_cache_clear(self);
  rebuild_block_map(self);
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void mark_region_changed(FCanvas *self, const char *region_id) {
  self->a11y_serial++;
  a11y_schedule(self);
  mark_region_layout_dirty(self, region_id);
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void mark_layout_changed(FCanvas *self) {
  self->a11y_serial++;
  a11y_schedule(self);
  self->layout_dirty = true;
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static void mark_block_changed(FCanvas *self, const char *block_id) {
  FDocumentRegion *region = self->note == NULL || block_id == NULL
                                ? NULL
                                : f_note_region_for_block(self->note, block_id);
  if (region == NULL) {
    FBlock *block = lookup_block(self, block_id);
    if (block != NULL && block->has_composition &&
        block->composition.has_anchor &&
        block->composition.anchor.block_id != NULL) {
      region = f_note_region_for_block(
          self->note, block->composition.anchor.block_id);
    }
  }
  if (region != NULL) {
    mark_region_changed(self, region->id);
  } else {
    mark_layout_changed(self);
  }
}

void f_canvas_note_modified(FCanvas *canvas) {
  canvas->a11y_serial++;
  a11y_schedule(canvas);
  canvas->layout_dirty = true;
  invalidate_region_layouts(canvas);
  measure_cache_clear(canvas);
  rebuild_block_map(canvas);
  f_canvas_queue_draw(canvas);
  g_signal_emit(canvas, signals[SIGNAL_CHANGED], 0);
}

void f_canvas_undo(FCanvas *canvas) {
  if (canvas->undo->len == 0 || canvas->note == NULL) {
    return;
  }
  commit_editor(canvas, true);
  FNote *snapshot = g_ptr_array_steal_index(
      canvas->undo, canvas->undo->len - 1);
  f_note_swap(canvas->note, snapshot);
  g_ptr_array_add(canvas->redo, snapshot);
  g_hash_table_remove_all(canvas->selected);
  canvas->a11y_serial++;
  canvas->layout_dirty = true;
  invalidate_region_layouts(canvas);
  measure_cache_clear(canvas);
  rebuild_block_map(canvas);
  f_canvas_queue_draw(canvas);
  g_signal_emit(canvas, signals[SIGNAL_SELECTION_CHANGED], 0);
  g_signal_emit(canvas, signals[SIGNAL_CHANGED], 0);
}

void f_canvas_redo(FCanvas *canvas) {
  if (canvas->redo->len == 0 || canvas->note == NULL) {
    return;
  }
  commit_editor(canvas, true);
  FNote *snapshot = g_ptr_array_steal_index(
      canvas->redo, canvas->redo->len - 1);
  f_note_swap(canvas->note, snapshot);
  g_ptr_array_add(canvas->undo, snapshot);
  g_hash_table_remove_all(canvas->selected);
  canvas->a11y_serial++;
  canvas->layout_dirty = true;
  invalidate_region_layouts(canvas);
  measure_cache_clear(canvas);
  rebuild_block_map(canvas);
  f_canvas_queue_draw(canvas);
  g_signal_emit(canvas, signals[SIGNAL_SELECTION_CHANGED], 0);
  g_signal_emit(canvas, signals[SIGNAL_CHANGED], 0);
}

bool f_canvas_can_undo(FCanvas *canvas) {
  return canvas->undo->len > 0;
}

bool f_canvas_can_redo(FCanvas *canvas) {
  return canvas->redo->len > 0;
}

/* ------------------------------------------------------------- selection */

static bool is_selected(FCanvas *self, const char *id) {
  return g_hash_table_contains(self->selected, id);
}

/* Groups: selecting any member normally selects the whole group, so drag,
 * arrow keys, align and delete act on it as one unit. Alt+click selects a
 * single member; double-click edits it in place without ungrouping. */
static FGroup *group_of(FCanvas *self, const char *block_id) {
  return self->note != NULL ? f_note_group_for_block(self->note, block_id)
                            : NULL;
}

static void expand_selection_to_groups(FCanvas *self) {
  if (self->note == NULL || g_hash_table_size(self->selected) == 0) {
    return;
  }
  GPtrArray *ids = f_canvas_selected_ids(self);
  for (guint i = 0; i < ids->len; i++) {
    FGroup *group = group_of(self, g_ptr_array_index(ids, i));
    if (group != NULL) {
      for (guint m = 0; m < group->block_ids->len; m++) {
        g_hash_table_add(self->selected,
                         g_strdup(g_ptr_array_index(group->block_ids, m)));
      }
    }
  }
  g_ptr_array_unref(ids);
}

/* The group iff the selection is exactly that group's members. */
static FGroup *selected_single_group(FCanvas *self) {
  guint count = g_hash_table_size(self->selected);
  if (self->note == NULL || count < 2) {
    return NULL;
  }
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  if (!g_hash_table_iter_next(&iter, &key, NULL)) {
    return NULL;
  }
  FGroup *group = group_of(self, key);
  if (group == NULL || group->block_ids->len != count) {
    return NULL;
  }
  for (guint m = 0; m < group->block_ids->len; m++) {
    if (!is_selected(self, g_ptr_array_index(group->block_ids, m))) {
      return NULL;
    }
  }
  return group;
}

static bool selection_bbox(FCanvas *self, FRect *out) {
  if (self->layout == NULL || g_hash_table_size(self->selected) == 0) {
    return false;
  }
  bool found = false;
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FRect r = f_layout_rect(self->layout, key);
    if (r.w <= 0 && r.h <= 0) {
      continue;
    }
    if (!found) {
      x0 = r.x;
      y0 = r.y;
      x1 = f_rect_right(r);
      y1 = f_rect_bottom(r);
      found = true;
    } else {
      x0 = MIN(x0, r.x);
      y0 = MIN(y0, r.y);
      x1 = MAX(x1, f_rect_right(r));
      y1 = MAX(y1, f_rect_bottom(r));
    }
  }
  if (found) {
    *out = f_rect(x0, y0, x1 - x0, y1 - y0);
  }
  return found;
}

/* Selection reaches screen readers through the per-block accessible rows
 * (see a11y_rebuild) and the status signal; gtk_accessible_announce is not
 * used because it dereferences a missing AT backend when no accessibility
 * bus is running. */

static void emit_selection(FCanvas *self) {
  g_signal_emit(self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

void f_canvas_select(FCanvas *canvas, const char *block_id) {
  g_hash_table_remove_all(canvas->selected);
  if (block_id != NULL) {
    g_hash_table_add(canvas->selected, g_strdup(block_id));
    expand_selection_to_groups(canvas);
  }
  f_canvas_queue_draw(canvas);
  emit_selection(canvas);
}

void f_canvas_select_all(FCanvas *canvas) {
  g_hash_table_remove_all(canvas->selected);
  if (canvas->note != NULL) {
    for (guint i = 0; i < canvas->note->blocks->len; i++) {
      FBlock *block = g_ptr_array_index(canvas->note->blocks, i);
      g_hash_table_add(canvas->selected, g_strdup(block->id));
    }
  }
  f_canvas_queue_draw(canvas);
  emit_selection(canvas);
}

void f_canvas_clear_selection(FCanvas *canvas) {
  g_hash_table_remove_all(canvas->selected);
  f_canvas_queue_draw(canvas);
  emit_selection(canvas);
}

GPtrArray *f_canvas_selected_ids(FCanvas *canvas) {
  GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, canvas->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    g_ptr_array_add(ids, g_strdup(key));
  }
  return ids;
}

/* ----------------------------------------------------------- operations */

void f_canvas_add_block(FCanvas *canvas, FBlock *block) {
  if (block == NULL || canvas->note == NULL) {
    return;
  }
  push_undo(canvas);
  g_ptr_array_add(canvas->note->blocks, block);
  FDocumentRegion *region =
      block->has_composition && block->composition.has_anchor
          ? f_note_region_for_block(canvas->note,
                                    block->composition.anchor.block_id)
          : document_region(canvas);
  if (region != NULL && block->placement.kind == F_PLACEMENT_FLOW &&
      f_note_region_for_block(canvas->note, block->id) == NULL) {
    g_ptr_array_add(region->block_ids, g_strdup(block->id));
  }
  rebuild_block_map(canvas);
  f_canvas_select(canvas, block->id);
  if (region != NULL &&
      (block->placement.kind == F_PLACEMENT_FLOW ||
       (block->has_composition && block->composition.has_anchor))) {
    mark_region_changed(canvas, region->id);
  } else {
    mark_layout_changed(canvas);
  }
}

static FBlock *container_parent_for_block(FNote *note, const char *block_id) {
  if (note == NULL || block_id == NULL) {
    return NULL;
  }
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *candidate = g_ptr_array_index(note->blocks, i);
    if (candidate->kind != F_BLOCK_CONTAINER ||
        candidate->content.container.child_ids == NULL) {
      continue;
    }
    for (guint j = 0; j < candidate->content.container.child_ids->len; j++) {
      if (g_strcmp0(g_ptr_array_index(candidate->content.container.child_ids, j),
                    block_id) == 0) {
        return candidate;
      }
    }
  }
  return NULL;
}

bool f_canvas_set_container_flow(FCanvas *canvas, FContainerFlow flow) {
  if (canvas == NULL || canvas->note == NULL ||
      flow < F_CONTAINER_VERTICAL || flow > F_CONTAINER_SCROLL ||
      g_hash_table_size(canvas->selected) != 1) {
    return false;
  }
  gpointer key = NULL;
  GHashTableIter iter;
  g_hash_table_iter_init(&iter, canvas->selected);
  if (!g_hash_table_iter_next(&iter, &key, NULL)) {
    return false;
  }
  FBlock *block = lookup_block(canvas, key);
  if (block == NULL || block->kind != F_BLOCK_CONTAINER) {
    return false;
  }
  if (block->content.container.flow == flow) {
    return true;
  }
  commit_editor(canvas, true);
  ensure_layout(canvas);
  push_undo(canvas);
  if (flow == F_CONTAINER_FREE &&
      block->content.container.flow != F_CONTAINER_FREE) {
    FRect parent_rect = f_layout_rect(canvas->layout, block->id);
    for (guint i = 0; i < block->content.container.child_ids->len; i++) {
      const char *child_id =
          g_ptr_array_index(block->content.container.child_ids, i);
      FBlock *child = lookup_block(canvas, child_id);
      FRect child_rect = f_layout_rect(canvas->layout, child_id);
      if (child == NULL || child_rect.w <= 0.0 || child_rect.h <= 0.0) {
        continue;
      }
      child->has_composition = true;
      child->composition.x = child_rect.x - parent_rect.x;
      child->composition.y = child_rect.y - parent_rect.y;
      child->composition.width = child_rect.w;
      child->composition.height = child_rect.h;
    }
  }
  block->content.container.flow = flow;
  if (flow == F_CONTAINER_SCROLL) {
    block->content.container.scroll_axis = F_CONTAINER_SCROLL_VERTICAL;
  }
  FDocumentRegion *region = f_note_region_for_block(canvas->note, block->id);
  if (region != NULL) {
    mark_region_changed(canvas, region->id);
  } else {
    mark_layout_changed(canvas);
  }
  return true;
}

bool f_canvas_create_container(FCanvas *canvas, FContainerFlow flow,
                               double world_x, double world_y) {
  if (canvas == NULL || canvas->note == NULL ||
      flow < F_CONTAINER_VERTICAL || flow > F_CONTAINER_SCROLL ||
      !isfinite(world_x) || !isfinite(world_y) ||
      canvas->note->blocks->len >= F_MAX_BLOCKS) {
    return false;
  }
  commit_editor(canvas, true);
  FDocumentRegion *active_region = document_region(canvas);
  if (active_region != NULL && active_region->locked) {
    return false;
  }
  GPtrArray *selected = f_canvas_selected_ids(canvas);
  if (selected->len == 1) {
    FBlock *only = lookup_block(canvas, g_ptr_array_index(selected, 0));
    if (only != NULL && only->kind == F_BLOCK_CONTAINER) {
      g_ptr_array_unref(selected);
      return f_canvas_set_container_flow(canvas, flow);
    }
  }
  if (selected->len == 0) {
    FBlock *container = f_block_new("container");
    container->content.container.flow = flow;
    if (active_region != NULL) {
      container->has_composition = true;
      container->composition.height = 180.0;
    } else {
      f_placement_clear(&container->placement);
      container->placement = f_placement_free(world_x, world_y, 360.0, 180.0);
      container->has_composition = true;
      container->composition.width = 360.0;
      container->composition.height = 180.0;
    }
    g_ptr_array_unref(selected);
    f_canvas_add_block(canvas, container);
    return true;
  }

  ensure_layout(canvas);
  GHashTable *selected_ids = g_hash_table_new(g_str_hash, g_str_equal);
  for (guint i = 0; i < selected->len; i++) {
    g_hash_table_add(selected_ids, g_ptr_array_index(selected, i));
  }
  GPtrArray *members = g_ptr_array_new();
  FDocumentRegion *owner_region = NULL;
  bool have_region = false;
  FRect bounds = f_rect(0.0, 0.0, 0.0, 0.0);
  bool have_bounds = false;
  double main_extent = 0.0;
  double cross_extent = 0.0;
  for (guint i = 0; i < canvas->note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(canvas->note->blocks, i);
    if (!g_hash_table_contains(selected_ids, block->id)) {
      continue;
    }
    if (container_parent_for_block(canvas->note, block->id) != NULL ||
        (block->has_composition && block->composition.has_anchor)) {
      g_ptr_array_unref(members);
      g_hash_table_unref(selected_ids);
      g_ptr_array_unref(selected);
      return false;
    }
    FDocumentRegion *region = f_note_region_for_block(canvas->note, block->id);
    if (!have_region) {
      owner_region = region;
      have_region = true;
    } else if (region != owner_region) {
      g_ptr_array_unref(members);
      g_hash_table_unref(selected_ids);
      g_ptr_array_unref(selected);
      return false;
    }
    FRect rect = f_layout_rect(canvas->layout, block->id);
    if (!isfinite(rect.x) || !isfinite(rect.y) || rect.w <= 0.0 ||
        rect.h <= 0.0) {
      g_ptr_array_unref(members);
      g_hash_table_unref(selected_ids);
      g_ptr_array_unref(selected);
      return false;
    }
    bounds = have_bounds ? f_rect_union(bounds, rect) : rect;
    have_bounds = true;
    main_extent += (flow == F_CONTAINER_HORIZONTAL ? rect.w : rect.h);
    cross_extent = MAX(cross_extent,
                       flow == F_CONTAINER_HORIZONTAL ? rect.h : rect.w);
    g_ptr_array_add(members, block);
  }
  if (members->len != selected->len || !have_bounds ||
      (owner_region != NULL && owner_region->locked)) {
    g_ptr_array_unref(members);
    g_hash_table_unref(selected_ids);
    g_ptr_array_unref(selected);
    return false;
  }
  g_ptr_array_unref(selected);
  g_hash_table_unref(selected_ids);

  double width = bounds.w;
  double height = bounds.h;
  if (flow == F_CONTAINER_VERTICAL) {
    height = MAX(height, main_extent + 10.0 * (members->len - 1) + 24.0);
    width = MAX(width, cross_extent + 24.0);
  } else if (flow == F_CONTAINER_HORIZONTAL) {
    width = MAX(width, main_extent + 10.0 * (members->len - 1) + 24.0);
    height = MAX(height, cross_extent + 24.0);
  }
  width = CLAMP(width, 120.0, F_MAX_CONTAINER_DIMENSION);
  height = CLAMP(height, 80.0, F_MAX_CONTAINER_DIMENSION);
  FBlock *container = f_block_new("container");
  container->content.container.flow = flow;
  container->has_composition = true;
  container->composition.width = width;
  container->composition.height = height;
  f_placement_clear(&container->placement);
  container->placement =
      f_placement_free(bounds.x, bounds.y, width, height);
  push_undo(canvas);
  for (guint i = 0; i < members->len; i++) {
    FBlock *block = g_ptr_array_index(members, i);
    g_ptr_array_add(container->content.container.child_ids,
                    g_strdup(block->id));
    if (flow == F_CONTAINER_FREE) {
      FRect rect = f_layout_rect(canvas->layout, block->id);
      block->has_composition = true;
      block->composition.x = rect.x - bounds.x;
      block->composition.y = rect.y - bounds.y;
      block->composition.width = rect.w;
      block->composition.height = rect.h;
    }
  }
  g_ptr_array_unref(members);

  if (owner_region != NULL) {
    for (gint i = (gint)owner_region->block_ids->len - 1; i >= 0; i--) {
      const char *id = g_ptr_array_index(owner_region->block_ids, (guint)i);
      if (f_note_block_by_id(canvas->note, id) != NULL &&
          g_hash_table_contains(canvas->selected, id)) {
        g_ptr_array_remove_index(owner_region->block_ids, (guint)i);
      }
    }
  }
  g_ptr_array_add(canvas->note->blocks, container);
  if (owner_region != NULL) {
    g_ptr_array_add(owner_region->block_ids, g_strdup(container->id));
  }
  rebuild_block_map(canvas);
  f_canvas_select(canvas, container->id);
  if (owner_region != NULL) {
    mark_region_changed(canvas, owner_region->id);
  } else {
    mark_layout_changed(canvas);
  }
  return true;
}

FDocumentRegion *f_canvas_active_document_region(FCanvas *canvas) {
  return canvas == NULL ? NULL : document_region(canvas);
}

static bool align_active_region(FCanvas *canvas, bool align_x) {
  if (canvas == NULL || canvas->note == NULL ||
      canvas->note->regions == NULL) {
    return false;
  }
  commit_editor(canvas, true);
  FDocumentRegion *region = document_region(canvas);
  if (region == NULL || region->locked) {
    return false;
  }
  frame_mark_activity(canvas, "region-align");
  FDocumentRegion *nearest = NULL;
  double nearest_distance = G_MAXDOUBLE;
  for (guint i = 0; i < canvas->note->regions->len; i++) {
    FDocumentRegion *candidate =
        g_ptr_array_index(canvas->note->regions, i);
    if (candidate == NULL || candidate == region || candidate->has_raw) {
      continue;
    }
    double distance = align_x ? fabs(region->x - candidate->x)
                              : fabs(region->y - candidate->y);
    if (distance < nearest_distance) {
      nearest = candidate;
      nearest_distance = distance;
    }
  }
  if (nearest == NULL) {
    return false;
  }
  double dx = align_x ? nearest->x - region->x : 0.0;
  double dy = align_x ? 0.0 : nearest->y - region->y;
  if (fabs(dx) < 0.01 && fabs(dy) < 0.01) {
    return true;
  }
  push_undo(canvas);
  region->x += dx;
  region->y += dy;
  translate_region_members(canvas, region, dx, dy);
  mark_region_changed(canvas, region->id);
  return true;
}

bool f_canvas_align_active_region_x(FCanvas *canvas) {
  return align_active_region(canvas, true);
}

bool f_canvas_align_active_region_y(FCanvas *canvas) {
  return align_active_region(canvas, false);
}

bool f_canvas_create_document_region(FCanvas *canvas, double world_x,
                                    double world_y) {
  if (canvas == NULL || canvas->note == NULL || !isfinite(world_x) ||
      !isfinite(world_y) || canvas->note->regions == NULL ||
      canvas->note->regions->len >= F_MAX_REGIONS ||
      canvas->note->blocks->len >= F_MAX_BLOCKS) {
    return false;
  }
  frame_mark_activity(canvas, "region-create");
  commit_editor(canvas, true);
  FDocumentRegion *active = document_region(canvas);
  double width = active != NULL
                     ? active->width
                     : MAX(canvas->note->layout.flow_width, 80.0) + 48.0;
  FDocumentRegion *region = f_document_region_new(
      world_x, world_y, CLAMP(width, 368.0, 1648.0));
  region->order = (int64_t)canvas->note->regions->len;
  FBlock *text = f_block_text("");
  g_ptr_array_add(region->block_ids, g_strdup(text->id));
  push_undo(canvas);
  g_ptr_array_add(canvas->note->regions, region);
  g_ptr_array_add(canvas->note->blocks, text);
  g_free(canvas->active_region_id);
  canvas->active_region_id = g_strdup(region->id);
  rebuild_block_map(canvas);
  mark_layout_changed(canvas);
  f_canvas_fit_region(canvas, region->id);
  f_canvas_begin_edit_direct(canvas, text->id);
  return true;
}

bool f_canvas_create_free_text(FCanvas *canvas, double world_x,
                               double world_y) {
  if (canvas == NULL || canvas->note == NULL || !isfinite(world_x) ||
      !isfinite(world_y) || canvas->note->blocks->len >= F_MAX_BLOCKS) {
    return false;
  }
  frame_mark_activity(canvas, "free-create");
  commit_editor(canvas, true);
  FBlock *text = f_block_text("");
  f_placement_clear(&text->placement);
  text->placement = f_placement_free(world_x, world_y, 320.0, 144.0);
  f_canvas_add_block(canvas, text);
  f_canvas_begin_edit_direct(canvas, text->id);
  return true;
}

void f_canvas_pointer_world(FCanvas *canvas, double *world_x,
                            double *world_y) {
  if (canvas == NULL) {
    return;
  }
  FPoint point = pointer_world(canvas, canvas->pointer_x, canvas->pointer_y);
  if (world_x != NULL) {
    *world_x = point.x;
  }
  if (world_y != NULL) {
    *world_y = point.y;
  }
}

bool f_canvas_duplicate_active_document_region(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL ||
      canvas->note->regions == NULL ||
      canvas->note->regions->len >= F_MAX_REGIONS) {
    return false;
  }
  frame_mark_activity(canvas, "region-duplicate");
  commit_editor(canvas, true);
  FDocumentRegion *source = document_region(canvas);
  if (source == NULL || canvas->note->blocks->len > F_MAX_BLOCKS ||
      source->block_ids->len > F_MAX_BLOCKS - canvas->note->blocks->len) {
    return false;
  }
  ensure_layout(canvas);
  GPtrArray *copies = g_ptr_array_new_with_free_func(
      (GDestroyNotify)f_block_free);
  GHashTable *id_map =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  for (guint i = 0; i < source->block_ids->len; i++) {
    const char *block_id = g_ptr_array_index(source->block_ids, i);
    FBlock *block = lookup_block(canvas, block_id);
    if (block == NULL) {
      continue;
    }
    FBlock *copy = f_block_copy(block);
    char *old_id = g_strdup(copy->id);
    g_free(copy->id);
    copy->id = f_id_new();
    g_hash_table_insert(id_map, old_id, g_strdup(copy->id));
    g_ptr_array_add(copies, copy);
  }
  if (copies->len == 0) {
    g_hash_table_unref(id_map);
    g_ptr_array_unref(copies);
    return false;
  }
  GPtrArray *group_copies =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_group_free);
  for (guint i = 0; canvas->note->groups != NULL &&
                     i < canvas->note->groups->len;
       i++) {
    FGroup *source_group = g_ptr_array_index(canvas->note->groups, i);
    FGroup *group = g_new0(FGroup, 1);
    group->id = f_id_new();
    group->block_ids = g_ptr_array_new_with_free_func(g_free);
    group->extra = source_group->extra == NULL
                       ? json_object_new_object()
                       : json_object_get(source_group->extra);
    for (guint j = 0; j < source_group->block_ids->len; j++) {
      const char *old_id = g_ptr_array_index(source_group->block_ids, j);
      const char *new_id =
          old_id == NULL ? NULL : g_hash_table_lookup(id_map, old_id);
      if (new_id != NULL) {
        g_ptr_array_add(group->block_ids, g_strdup(new_id));
      }
    }
    if (group->block_ids->len >= 2) {
      g_ptr_array_add(group_copies, group);
    } else {
      f_group_free(group);
    }
  }
  FRect source_rect = document_region_rect(canvas, source);
  double offset_x = source->width + 96.0;
  double copy_x = source->x + offset_x;
  double copy_y = source->y;
  bool copy_placed = false;
  for (guint attempt = 0; attempt <= canvas->note->regions->len; attempt++) {
    FRect candidate = f_rect(copy_x, copy_y, source->width,
                             source_rect.h);
    bool overlaps = false;
    for (guint i = 0; i < canvas->note->regions->len; i++) {
      FDocumentRegion *other =
          g_ptr_array_index(canvas->note->regions, i);
      if (other != NULL && other != source && !other->has_raw &&
          f_rect_intersects(candidate, document_region_rect(canvas, other))) {
        overlaps = true;
        break;
      }
    }
    if (!overlaps) {
      copy_placed = true;
      break;
    }
    copy_x += offset_x;
  }
  if (!copy_placed) {
    copy_x = source->x;
    copy_y = source->y + source_rect.h + 96.0;
    for (guint attempt = 0; attempt <= canvas->note->regions->len;
         attempt++) {
      FRect candidate = f_rect(copy_x, copy_y, source->width,
                               source_rect.h);
      bool overlaps = false;
      for (guint i = 0; i < canvas->note->regions->len; i++) {
        FDocumentRegion *other =
            g_ptr_array_index(canvas->note->regions, i);
        if (other != NULL && other != source && !other->has_raw &&
            f_rect_intersects(candidate,
                              document_region_rect(canvas, other))) {
          overlaps = true;
          break;
        }
      }
      if (!overlaps) {
        copy_placed = true;
        break;
      }
      copy_y += source_rect.h + 96.0;
    }
  }
  if (!copy_placed) {
    g_hash_table_unref(id_map);
    g_ptr_array_unref(copies);
    g_ptr_array_unref(group_copies);
    return false;
  }
  offset_x = copy_x - source->x;
  double offset_y = copy_y - source->y;
  FDocumentRegion *region =
      f_document_region_new(copy_x, copy_y,
                            source->width);
  region->height = source->height;
  region->auto_height = source->auto_height;
  region->margin_top = source->margin_top;
  region->margin_right = source->margin_right;
  region->margin_bottom = source->margin_bottom;
  region->margin_left = source->margin_left;
  region->padding_top = source->padding_top;
  region->padding_right = source->padding_right;
  region->padding_bottom = source->padding_bottom;
  region->padding_left = source->padding_left;
  region->locked = source->locked;
  region->order = (int64_t)canvas->note->regions->len;
  g_free(region->background);
  region->background = g_strdup(source->background);
  json_object_put(region->extra);
  region->extra = source->extra == NULL ? json_object_new_object()
                                        : json_object_get(source->extra);

  for (guint i = 0; i < copies->len; i++) {
    FBlock *copy = g_ptr_array_index(copies, i);
    if (copy->has_composition && copy->composition.has_anchor) {
      const char *old_anchor = copy->composition.anchor.block_id;
      const char *new_anchor = old_anchor == NULL
                                   ? NULL
                                   : g_hash_table_lookup(id_map, old_anchor);
      if (new_anchor != NULL) {
        g_free(copy->composition.anchor.block_id);
        copy->composition.anchor.block_id = g_strdup(new_anchor);
      }
    }
    if (copy->placement.kind == F_PLACEMENT_FREE) {
      copy->placement.x += offset_x;
      copy->placement.y += offset_y;
    }
    if (copy->has_composition &&
        copy->composition.position == F_COMPOSITION_ABSOLUTE) {
      copy->composition.x += offset_x;
      copy->composition.y += offset_y;
    }
    g_ptr_array_add(region->block_ids, g_strdup(copy->id));
  }

  push_undo(canvas);
  while (copies->len > 0) {
    FBlock *copy = g_ptr_array_steal_index(copies, 0);
    g_ptr_array_add(canvas->note->blocks, copy);
  }
  if (group_copies->len > 0 && canvas->note->groups == NULL) {
    canvas->note->groups =
        g_ptr_array_new_with_free_func((GDestroyNotify)f_group_free);
  }
  while (group_copies->len > 0) {
    FGroup *group = g_ptr_array_steal_index(group_copies, 0);
    g_ptr_array_add(canvas->note->groups, group);
  }
  g_ptr_array_add(canvas->note->regions, region);
  g_free(canvas->active_region_id);
  canvas->active_region_id = g_strdup(region->id);
  rebuild_block_map(canvas);
  mark_layout_changed(canvas);
  f_canvas_fit_region(canvas, region->id);
  g_hash_table_unref(id_map);
  g_ptr_array_unref(copies);
  g_ptr_array_unref(group_copies);
  return true;
}

bool f_canvas_delete_active_document_region(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL ||
      canvas->note->regions == NULL) {
    return false;
  }
  frame_mark_activity(canvas, "region-delete");
  commit_editor(canvas, true);
  FDocumentRegion *region = document_region(canvas);
  if (region == NULL || region->locked) {
    return false;
  }
  ensure_layout(canvas);
  double x = region->x;
  double y = region->y;
  double width = region->width;
  GHashTable *remove_ids =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; i < region->block_ids->len; i++) {
    g_hash_table_add(remove_ids,
                     g_strdup(g_ptr_array_index(region->block_ids, i)));
  }
  bool added = true;
  while (added) {
    added = false;
    for (guint i = 0; i < canvas->note->blocks->len; i++) {
      FBlock *block = g_ptr_array_index(canvas->note->blocks, i);
      if (block->has_composition && block->composition.has_anchor &&
          block->composition.anchor.block_id != NULL &&
          g_hash_table_contains(remove_ids,
                                block->composition.anchor.block_id) &&
          !g_hash_table_contains(remove_ids, block->id)) {
        g_hash_table_add(remove_ids, g_strdup(block->id));
        added = true;
      }
    }
  }

  push_undo(canvas);
  for (guint i = canvas->note->blocks->len; i > 0; i--) {
    FBlock *block = g_ptr_array_index(canvas->note->blocks, i - 1);
    if (g_hash_table_contains(remove_ids, block->id)) {
      g_ptr_array_remove_index(canvas->note->blocks, i - 1);
    }
  }
  for (guint i = 0; i < canvas->note->regions->len; i++) {
    FDocumentRegion *other = g_ptr_array_index(canvas->note->regions, i);
    if (other == region || other->block_ids == NULL) {
      continue;
    }
    for (guint j = other->block_ids->len; j > 0; j--) {
      const char *block_id = g_ptr_array_index(other->block_ids, j - 1);
      if (g_hash_table_contains(remove_ids, block_id)) {
        g_ptr_array_remove_index(other->block_ids, j - 1);
      }
    }
  }
  g_ptr_array_remove(canvas->note->regions, region);
  for (guint i = 0; i < canvas->note->regions->len; i++) {
    FDocumentRegion *remaining =
        g_ptr_array_index(canvas->note->regions, i);
    if (remaining != NULL && !remaining->has_raw) {
      remaining->order = (int64_t)i;
    }
  }
  for (guint i = canvas->note->groups->len; i > 0; i--) {
    FGroup *group = g_ptr_array_index(canvas->note->groups, i - 1);
    for (guint j = group->block_ids->len; j > 0; j--) {
      const char *block_id = g_ptr_array_index(group->block_ids, j - 1);
      if (g_hash_table_contains(remove_ids, block_id)) {
        g_ptr_array_remove_index(group->block_ids, j - 1);
      }
    }
    if (group->block_ids->len == 0) {
      g_ptr_array_remove_index(canvas->note->groups, i - 1);
    }
  }
  f_note_prune_groups(canvas->note);
  g_hash_table_remove_all(canvas->selected);
  if (canvas->note->regions->len == 0) {
    FDocumentRegion *replacement = f_document_region_new(x, y, width);
    FBlock *empty_text = f_block_text("");
    g_ptr_array_add(replacement->block_ids, g_strdup(empty_text->id));
    g_ptr_array_add(canvas->note->regions, replacement);
    g_ptr_array_add(canvas->note->blocks, empty_text);
  }
  g_free(canvas->active_region_id);
  canvas->active_region_id = NULL;
  (void)document_region(canvas);
  mark_changed(canvas);
  FDocumentRegion *active = document_region(canvas);
  g_hash_table_unref(remove_ids);
  if (active != NULL) {
    f_canvas_fit_region(canvas, active->id);
  }
  return true;
}

bool f_canvas_has_edit_position(FCanvas *canvas) {
  if (canvas == NULL) {
    return false;
  }
  if (canvas->editor_active) {
    guint32 paragraph = 0;
    guint64 byte_offset = 0;
    return f_editor_get_cursor_location(canvas->editor, &paragraph,
                                        &byte_offset);
  }
  FBlock *anchor = lookup_block(canvas, canvas->last_edit_anchor_block_id);
  return anchor != NULL && anchor->kind == F_BLOCK_TEXT;
}

bool f_canvas_anchor_block_to_edit_position(FCanvas *canvas, FBlock *block) {
  if (canvas == NULL || block == NULL || canvas->note == NULL) {
    return false;
  }
  char *anchor_id = NULL;
  guint32 paragraph = 0;
  guint64 byte_offset = 0;
  if (canvas->editor_active && canvas->editing_id != NULL &&
      f_editor_get_cursor_location(canvas->editor, &paragraph, &byte_offset)) {
    anchor_id = g_strdup(canvas->editing_id);
    f_canvas_commit_edit(canvas);
  } else if (canvas->last_edit_anchor_block_id != NULL) {
    anchor_id = g_strdup(canvas->last_edit_anchor_block_id);
    paragraph = canvas->last_edit_anchor_paragraph;
    byte_offset = canvas->last_edit_anchor_byte_offset;
  }
  FBlock *anchor = lookup_block(canvas, anchor_id);
  if (anchor == NULL || anchor->kind != F_BLOCK_TEXT ||
      anchor->content.text.paragraphs == NULL ||
      anchor->content.text.paragraphs->len == 0) {
    g_free(anchor_id);
    return false;
  }
  paragraph = MIN(paragraph, anchor->content.text.paragraphs->len - 1);
  FParagraph *anchor_paragraph =
      g_ptr_array_index(anchor->content.text.paragraphs, paragraph);
  char *plain = f_paragraph_plain_text(anchor_paragraph);
  byte_offset = MIN(byte_offset, (guint64)strlen(plain));
  while (byte_offset > 0 && byte_offset < strlen(plain) &&
         (((guint8)plain[byte_offset] & 0xc0u) == 0x80u)) {
    byte_offset--;
  }
  g_free(plain);

  if (block->has_composition) {
    f_composition_clear(&block->composition);
  }
  block->has_composition = true;
  block->composition.mode = F_COMPOSITION_FLOAT_RIGHT;
  block->composition.position = F_COMPOSITION_RELATIVE;
  block->composition.layer = F_COMPOSITION_NORMAL;
  block->composition.has_anchor = true;
  block->composition.anchor.block_id = anchor_id;
  block->composition.anchor.paragraph = paragraph;
  block->composition.anchor.byte_offset = byte_offset;
  block->composition.anchor.after = false;
  block->composition.width = 240.0;
  block->composition.height = 180.0;
  if (block->kind == F_BLOCK_IMAGE && block->content.image.has_width &&
      block->content.image.has_height && block->content.image.width > 0.0) {
    block->composition.height = CLAMP(
        240.0 * block->content.image.height / block->content.image.width,
        60.0, 480.0);
  }
  block->composition.min_width = 80.0;
  block->composition.min_height = 48.0;
  block->composition.exclusion_margin = 8.0;
  g_clear_pointer(&canvas->last_edit_anchor_block_id, g_free);
  return true;
}

bool f_canvas_set_composition_mode(FCanvas *canvas, FCompositionMode mode) {
  if (canvas == NULL || canvas->note == NULL ||
      (mode != F_COMPOSITION_FLOW && mode != F_COMPOSITION_INLINE &&
       mode != F_COMPOSITION_FULL_WIDTH &&
       mode != F_COMPOSITION_FLOAT_LEFT &&
       mode != F_COMPOSITION_FLOAT_RIGHT && mode != F_COMPOSITION_FREE)) {
    return false;
  }
  GPtrArray *selected = f_canvas_selected_ids(canvas);
  if (selected->len != 1) {
    g_ptr_array_unref(selected);
    return false;
  }
  char *selected_id = g_strdup(g_ptr_array_index(selected, 0));
  g_ptr_array_unref(selected);
  FBlock *block = lookup_block(canvas, selected_id);
  if (block == NULL || block->kind == F_BLOCK_TEXT) {
    g_free(selected_id);
    return false;
  }
  if (canvas->editor_active) {
    commit_editor(canvas, true);
    g_clear_pointer(&canvas->last_edit_anchor_block_id, g_free);
    g_hash_table_remove_all(canvas->selected);
    g_hash_table_add(canvas->selected, g_strdup(selected_id));
    emit_selection(canvas);
    block = lookup_block(canvas, selected_id);
    if (block == NULL) {
      g_free(selected_id);
      return false;
    }
  }
  ensure_layout(canvas);
  FRect rect = f_layout_rect(canvas->layout, block->id);
  double flow_width = canvas->layout->flow_width;
  FCompositionMode previous_mode =
      block->has_composition ? block->composition.mode : F_COMPOSITION_FLOW;
  char *anchor_id = NULL;
  guint32 anchor_paragraph = 0;
  guint64 anchor_byte_offset = 0;
  bool anchor_after = true;
  guint block_index = 0;
  for (; block_index < canvas->note->blocks->len; block_index++) {
    if (g_ptr_array_index(canvas->note->blocks, block_index) == block) {
      break;
    }
  }
  if (mode == F_COMPOSITION_FLOAT_LEFT || mode == F_COMPOSITION_FLOAT_RIGHT) {
    if (block->has_composition && block->composition.has_anchor) {
      FBlock *existing = lookup_block(canvas, block->composition.anchor.block_id);
      if (existing != NULL && existing->kind == F_BLOCK_TEXT) {
        anchor_id = g_strdup(existing->id);
        anchor_paragraph = block->composition.anchor.paragraph;
        anchor_byte_offset = block->composition.anchor.byte_offset;
        anchor_after = block->composition.anchor.after;
      }
    }
    for (gint i = (gint)MIN(block_index, canvas->note->blocks->len) - 1;
         anchor_id == NULL && i >= 0; i--) {
      FBlock *candidate = g_ptr_array_index(canvas->note->blocks, (guint)i);
      if (candidate->kind == F_BLOCK_TEXT) {
        anchor_id = g_strdup(candidate->id);
      }
    }
    for (guint i = block_index + 1;
         anchor_id == NULL && i < canvas->note->blocks->len; i++) {
      FBlock *candidate = g_ptr_array_index(canvas->note->blocks, i);
      if (candidate->kind == F_BLOCK_TEXT) {
        anchor_id = g_strdup(candidate->id);
      }
    }
    if (anchor_id == NULL) {
      g_free(selected_id);
      return false;
    }
  }
  if (anchor_id == NULL && block->has_composition &&
      block->composition.has_anchor) {
    FBlock *existing = lookup_block(canvas, block->composition.anchor.block_id);
    if (existing != NULL && existing->kind == F_BLOCK_TEXT) {
      anchor_id = g_strdup(existing->id);
      anchor_paragraph = block->composition.anchor.paragraph;
      anchor_byte_offset = block->composition.anchor.byte_offset;
      anchor_after = block->composition.anchor.after;
    }
  }

  json_object *composition_extra = NULL;
  json_object *anchor_extra = NULL;
  FCompositionLayer composition_layer = F_COMPOSITION_NORMAL;
  double composition_min_width = 0.0;
  double composition_min_height = 0.0;
  double composition_max_width = 0.0;
  double composition_max_height = 0.0;
  double composition_exclusion_margin = 0.0;
  if (block->has_composition) {
    composition_extra = block->composition.extra == NULL
                            ? NULL
                            : json_object_get(block->composition.extra);
    composition_layer = block->composition.layer;
    composition_min_width = block->composition.min_width;
    composition_min_height = block->composition.min_height;
    composition_max_width = block->composition.max_width;
    composition_max_height = block->composition.max_height;
    composition_exclusion_margin = block->composition.exclusion_margin;
    if (block->composition.has_anchor && anchor_id != NULL &&
        g_strcmp0(block->composition.anchor.block_id, anchor_id) == 0 &&
        block->composition.anchor.extra != NULL) {
      anchor_extra = json_object_get(block->composition.anchor.extra);
    }
  }

  double object_width = 0.0;
  double object_height = rect.h;
  double x_offset = 0.0;
  double y_offset = 0.0;
  bool was_floating = is_float_composition(block);
  if (previous_mode == F_COMPOSITION_FULL_WIDTH) {
    object_width = block->composition.width > 0.0 &&
                           block->composition.width < flow_width
                       ? block->composition.width
                       : MIN(240.0, flow_width * 0.6);
    if (block->kind == F_BLOCK_IMAGE && block->content.image.has_width &&
        block->content.image.has_height && block->content.image.width > 0.0) {
      object_height = object_width * block->content.image.height /
                      block->content.image.width;
    }
  } else if (block->has_composition && block->composition.width > 0.0) {
    object_width = block->composition.width;
    object_height = block->composition.height;
  } else if (block->kind == F_BLOCK_IMAGE && block->content.image.has_width) {
    object_width = MIN(block->content.image.width, MIN(320.0, flow_width * 0.6));
    if (block->content.image.has_height && block->content.image.width > 0.0) {
      object_height = object_width * block->content.image.height /
                      block->content.image.width;
    }
  }
  if (was_floating) {
    x_offset = previous_mode == mode ? block->composition.x : 0.0;
    y_offset = block->composition.y;
  }
  if (object_width <= 0.0) {
    object_width = MIN(MAX(rect.w * 0.45, 120.0), MIN(320.0, flow_width));
  }
  object_width = CLAMP(object_width, 80.0, MAX(flow_width, 80.0));
  object_height = CLAMP(object_height, 48.0, 1000.0);

  push_undo(canvas);
  if (block->has_composition) {
    f_composition_clear(&block->composition);
  }
  block->has_composition = true;
  block->composition.mode = mode;
  block->composition.position =
      mode == F_COMPOSITION_FREE ? F_COMPOSITION_ABSOLUTE
                                 : F_COMPOSITION_RELATIVE;
  block->composition.layer = composition_layer;
  block->composition.extra = composition_extra;
  block->composition.anchor.extra = anchor_extra;
  block->composition.min_width = composition_min_width;
  block->composition.min_height = composition_min_height;
  block->composition.max_width = composition_max_width;
  block->composition.max_height = composition_max_height;
  block->composition.exclusion_margin = composition_exclusion_margin;
  if (mode == F_COMPOSITION_FREE) {
    f_placement_clear(&block->placement);
    block->placement = f_placement_free(rect.x, rect.y, rect.w, rect.h);
    block->composition.x = rect.x;
    block->composition.y = rect.y;
    block->composition.width = rect.w;
    block->composition.height = rect.h;
    if (anchor_id != NULL) {
      block->composition.has_anchor = true;
      block->composition.anchor.block_id = anchor_id;
      anchor_id = NULL;
      block->composition.anchor.paragraph = anchor_paragraph;
      block->composition.anchor.byte_offset = anchor_byte_offset;
      block->composition.anchor.after = anchor_after;
    }
  } else {
    if (block->placement.kind == F_PLACEMENT_FREE) {
      f_placement_clear(&block->placement);
      block->placement = f_placement_flow();
    }
    if (mode == F_COMPOSITION_FLOAT_LEFT ||
        mode == F_COMPOSITION_FLOAT_RIGHT) {
      block->composition.has_anchor = true;
      block->composition.anchor.block_id = anchor_id;
      anchor_id = NULL;
      block->composition.anchor.paragraph = anchor_paragraph;
      block->composition.anchor.byte_offset = anchor_byte_offset;
      block->composition.anchor.after = anchor_after;
      block->composition.width = object_width;
      block->composition.height = object_height;
      if (block->composition.min_width <= 0.0) {
        block->composition.min_width = 80.0;
      }
      if (block->composition.min_height <= 0.0) {
        block->composition.min_height = 48.0;
      }
      if (!isfinite(block->composition.exclusion_margin) ||
          block->composition.exclusion_margin <= 0.0) {
        block->composition.exclusion_margin = 8.0;
      }
      block->composition.x = x_offset;
      block->composition.y = y_offset;
      FDocumentRegion *region = ensure_document_region(canvas);
      if (region != NULL &&
          f_note_region_for_block(canvas->note, block->id) == NULL) {
        g_ptr_array_add(region->block_ids, g_strdup(block->id));
      }
    } else {
      if (anchor_id != NULL) {
        block->composition.has_anchor = true;
        block->composition.anchor.block_id = anchor_id;
        anchor_id = NULL;
        block->composition.anchor.paragraph = anchor_paragraph;
        block->composition.anchor.byte_offset = anchor_byte_offset;
        block->composition.anchor.after = anchor_after;
      }
      block->composition.width = object_width;
      block->composition.height =
          mode == F_COMPOSITION_FULL_WIDTH &&
                  block->kind == F_BLOCK_IMAGE &&
                  block->content.image.has_width &&
                  block->content.image.has_height &&
                  block->content.image.width > 0.0
              ? CLAMP(flow_width * block->content.image.height /
                          block->content.image.width,
                      48.0, 10000.0)
              : object_height;
      FDocumentRegion *region = ensure_document_region(canvas);
      if (region != NULL &&
          f_note_region_for_block(canvas->note, block->id) == NULL) {
        g_ptr_array_add(region->block_ids, g_strdup(block->id));
      }
    }
  }
  g_free(anchor_id);
  g_free(selected_id);
  mark_changed(canvas);
  return true;
}

void f_canvas_begin_edit_at_position(FCanvas *canvas, const char *block_id,
                                     guint32 paragraph, guint64 byte_offset) {
  FBlock *block = lookup_block(canvas, block_id);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return;
  }
  g_hash_table_remove_all(canvas->selected);
  g_hash_table_add(canvas->selected, g_strdup(block_id));
  emit_selection(canvas);
  begin_edit_internal(canvas, block_id, false, false, 0.0, 0.0);
  f_editor_place_cursor(canvas->editor, paragraph, byte_offset);
}

static void detach_compositions_for_deleted_anchor(FCanvas *canvas,
                                                   const char *anchor_id) {
  for (guint i = 0; i < canvas->note->blocks->len; i++) {
    FBlock *object = g_ptr_array_index(canvas->note->blocks, i);
    if (!object->has_composition || !object->composition.has_anchor ||
        g_strcmp0(object->composition.anchor.block_id, anchor_id) != 0 ||
        is_selected(canvas, object->id)) {
      continue;
    }
    FRect rect = f_layout_rect(canvas->layout, object->id);
    g_free(object->composition.anchor.block_id);
    object->composition.anchor.block_id = NULL;
    if (object->composition.anchor.extra != NULL) {
      json_object_put(object->composition.anchor.extra);
    }
    object->composition.anchor.extra = NULL;
    object->composition.has_anchor = false;
    object->composition.mode = F_COMPOSITION_FREE;
    object->composition.position = F_COMPOSITION_ABSOLUTE;
    object->composition.x = rect.x;
    object->composition.y = rect.y;
    object->composition.width = rect.w;
    object->composition.height = rect.h;
    f_placement_clear(&object->placement);
    object->placement = f_placement_free(rect.x, rect.y, rect.w, rect.h);
    FDocumentRegion *region = f_note_region_for_block(canvas->note, object->id);
    if (region != NULL) {
      for (gint member = (gint)region->block_ids->len - 1; member >= 0;
           member--) {
        if (g_strcmp0(g_ptr_array_index(region->block_ids, (guint)member),
                      object->id) == 0) {
          g_ptr_array_remove_index(region->block_ids, (guint)member);
        }
      }
    }
  }
}

void f_canvas_delete_selection(FCanvas *canvas) {
  if (canvas->note == NULL || g_hash_table_size(canvas->selected) == 0) {
    return;
  }
  ensure_layout(canvas);
  push_undo(canvas);
  for (gint i = (gint)canvas->note->blocks->len - 1; i >= 0; i--) {
    FBlock *block = g_ptr_array_index(canvas->note->blocks, (guint)i);
    if (is_selected(canvas, block->id)) {
      detach_compositions_for_deleted_anchor(canvas, block->id);
      g_ptr_array_remove_index(canvas->note->blocks, (guint)i);
    }
  }
  g_hash_table_remove_all(canvas->selected);
  f_note_prune_groups(canvas->note); /* drop members that were deleted */
  f_note_prune_regions(canvas->note);
  mark_changed(canvas);
  emit_selection(canvas);
}

bool f_canvas_group_selection(FCanvas *canvas) {
  if (canvas->note == NULL || g_hash_table_size(canvas->selected) < 2) {
    return false;
  }
  if (selected_single_group(canvas) != NULL) {
    return true; /* already one group: nothing to do */
  }
  GPtrArray *ids = f_canvas_selected_ids(canvas);
  guint valid = 0;
  for (guint i = 0; i < ids->len; i++) {
    if (lookup_block(canvas, g_ptr_array_index(ids, i)) != NULL) {
      valid++;
    }
  }
  if (valid < 2) {
    g_ptr_array_unref(ids);
    return false;
  }
  push_undo(canvas);
  char *gid = f_note_create_group(canvas->note, ids);
  g_ptr_array_unref(ids);
  if (gid == NULL) {
    return false;
  }
  g_free(gid);
  expand_selection_to_groups(canvas);
  mark_changed(canvas);
  emit_selection(canvas);
  f_canvas_queue_draw(canvas);
  return true;
}

bool f_canvas_selection_is_group(FCanvas *canvas) {
  return canvas != NULL && selected_single_group(canvas) != NULL;
}

bool f_canvas_ungroup_selection(FCanvas *canvas) {
  FGroup *group = selected_single_group(canvas);
  if (group == NULL) {
    return false;
  }
  push_undo(canvas);
  char *gid = g_strdup(group->id);
  bool removed = f_note_remove_group(canvas->note, gid);
  g_free(gid);
  mark_changed(canvas);
  f_canvas_queue_draw(canvas);
  return removed;
}

void f_canvas_recompose(FCanvas *canvas) {
  if (canvas->note == NULL) {
    return;
  }
  push_undo(canvas);
  f_note_recompose(canvas->note);
  mark_changed(canvas);
}

bool f_canvas_adjust_document_width(FCanvas *canvas, double delta) {
  if (canvas == NULL || canvas->note == NULL || !isfinite(delta) ||
      delta == 0.0 || canvas->note->regions == NULL) {
    return false;
  }
  frame_mark_activity(canvas, "region-resize");
  FDocumentRegion *region = document_region(canvas);
  if (region != NULL && region->locked) {
    return false;
  }
  if (region == NULL && canvas->note->regions->len != 0) {
    return false;
  }
  double insets = region == NULL
                      ? 48.0
                      : region->margin_left + region->margin_right +
                            region->padding_left + region->padding_right;
  double old_width = region == NULL
                         ? MAX(canvas->note->layout.flow_width, 80.0) + insets
                         : region->width;
  double min_width = MAX(320.0 + insets, 368.0);
  double max_width = MAX(1600.0 + insets, min_width);
  double width = CLAMP(old_width + delta, min_width, max_width);
  if (fabs(width - old_width) < 0.001) {
    return false;
  }
  commit_editor(canvas, true);
  push_undo(canvas);
  region = ensure_document_region(canvas);
  if (region == NULL || region->locked) {
    return false;
  }
  clear_region_measure_cache(canvas, region);
  region->width = width;
  insets = region->margin_left + region->margin_right + region->padding_left +
           region->padding_right;
  if (canvas->note->regions->len == 1) {
    canvas->note->layout.flow_width = MAX(width - insets, 80.0);
  }
  mark_region_changed(canvas, region->id);
  f_canvas_fit_flow(canvas);
  return true;
}

void f_canvas_align_selection(FCanvas *canvas, int alignment) {
  if (canvas->note == NULL || g_hash_table_size(canvas->selected) < 2) {
    return;
  }
  ensure_layout(canvas);
  FRect bounds = f_rect(0, 0, 0, 0);
  bool first = true;
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, canvas->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FRect rect = f_layout_rect(canvas->layout, key);
    bounds = first ? rect : f_rect_union(bounds, rect);
    first = false;
  }
  bool changed = false;
  g_hash_table_iter_init(&iter, canvas->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(canvas, key);
    if (block == NULL || block->placement.kind != F_PLACEMENT_FREE) {
      continue;
    }
    FRect rect = f_layout_rect(canvas->layout, key);
    double x = block->placement.x;
    double y = block->placement.y;
    switch (alignment) {
      case F_ALIGN_LEFT: x = bounds.x; break;
      case F_ALIGN_CENTER_H: x = bounds.x + (bounds.w - rect.w) / 2.0; break;
      case F_ALIGN_RIGHT: x = f_rect_right(bounds) - rect.w; break;
      case F_ALIGN_TOP: y = bounds.y; break;
      case F_ALIGN_CENTER_V: y = bounds.y + (bounds.h - rect.h) / 2.0; break;
      case F_ALIGN_BOTTOM: y = f_rect_bottom(bounds) - rect.h; break;
    }
    if (x != block->placement.x || y != block->placement.y) {
      changed = true;
      block->placement.x = x;
      block->placement.y = y;
    }
  }
  if (changed) {
    canvas->layout_dirty = true;
    f_canvas_queue_draw(canvas);
    g_signal_emit(canvas, signals[SIGNAL_CHANGED], 0);
  }
}

/* ---------------------------------------------------------------- input */

static FPoint pointer_world(FCanvas *self, double x, double y) {
  return f_viewport_world_from_screen(&self->viewport, f_point(x, y));
}

static bool canvas_text_hit_test(FCanvas *self, double screen_x,
                                 double screen_y, guint32 *paragraph,
                                 guint64 *byte_offset) {
  if (!self->editor_active || self->editing_id == NULL) {
    return false;
  }
  ensure_layout(self);
  FBlock *block = lookup_block(self, self->editing_id);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return false;
  }
  FRect rect = f_layout_rect(self->layout, block->id);
  FTextContent *edited = f_editor_collect(self->editor);
  const FTextContent *content = edited != NULL
                                    ? edited
                                    : &block->content.text;
  GArray *exclusions =
      text_block_exclusions(self, block, MAX(rect.w - 16.0, 1.0));
  const FRect *exclusion_rects = exclusions->len > 0
                                    ? (const FRect *)exclusions->data
                                    : NULL;
  FPoint world = pointer_world(self, screen_x, screen_y);
  PangoContext *context = canvas_text_context();
  bool hit = f_text_hit_test_composed(
      context, content, MAX(rect.w - 16.0, 1.0), exclusion_rects,
      exclusions->len, 0.0, world.x - rect.x - 8.0,
      world.y - rect.y - 5.0, paragraph, byte_offset);
  g_object_unref(context);
  g_array_unref(exclusions);
  if (edited != NULL) {
    f_text_content_free(edited);
    g_free(edited);
  }
  return hit;
}

static void begin_edit_at_text_position(FCanvas *self, const char *block_id,
                                        double x, double y) {
  begin_edit_internal(self, block_id, true, false, 0.0, 0.0);
  guint32 paragraph = 0;
  guint64 byte_offset = 0;
  if (canvas_text_hit_test(self, x, y, &paragraph, &byte_offset)) {
    f_editor_place_cursor(self->editor, paragraph, byte_offset);
  }
  f_editor_grab_focus(self->editor);
}

static void collect_other_rects(FCanvas *self, FRect *out, guint *count) {
  guint capacity = self->layout->boxes->len;
  guint n = 0;
  for (guint i = 0; i < capacity; i++) {
    FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
    FRect rect = box->rect;
    if (box->has_clip) {
      double left = MAX(rect.x, box->clip.x);
      double top = MAX(rect.y, box->clip.y);
      double right = MIN(f_rect_right(rect), f_rect_right(box->clip));
      double bottom = MIN(f_rect_bottom(rect), f_rect_bottom(box->clip));
      rect = f_rect(left, top, MAX(0.0, right - left),
                    MAX(0.0, bottom - top));
    }
    if (rect.w <= 0.0 || rect.h <= 0.0) {
      continue;
    }
    if (!is_selected(self, box->id)) {
      out[n++] = rect;
    }
  }
  *count = n;
}

static bool point_in_resize_handle(FCanvas *self, FBlockBox *box, double sx,
                                  double sy) {
  if (selected_single_group(self) != NULL) {
    FRect bbox;
    if (!selection_bbox(self, &bbox)) {
      return false;
    }
    FPoint corner = f_viewport_screen_from_world(
        &self->viewport,
        f_point(f_rect_right(bbox) + 5, f_rect_bottom(bbox) + 5));
    return fabs(sx - corner.x) <= 12 && fabs(sy - corner.y) <= 12;
  }
  if (g_hash_table_size(self->selected) != 1 ||
      !is_selected(self, box->id) || box->free == false) {
    return false;
  }
  FPoint corner = f_viewport_screen_from_world(
      &self->viewport,
      f_point(f_rect_right(box->rect), f_rect_bottom(box->rect)));
  return fabs(sx - corner.x) <= 12 && fabs(sy - corner.y) <= 12;
}

static void dispatch_plugin_event(FCanvas *self, FBlock *block,
                                  const char *event_json) {
  const char *state = json_object_to_json_string_ext(
      block->content.plugin.state, JSON_C_TO_STRING_PLAIN);
  if (self->plugin_event_async != NULL) {
    char *error = NULL;
    self->plugin_event_async(
        self->plugin_user_data, block->content.plugin.plugin,
        block->content.plugin.block, block->id, state, event_json, &error);
    if (error != NULL) {
      g_signal_emit(self, signals[SIGNAL_STATUS], 0, error);
      g_free(error);
    }
    return;
  }
  if (self->plugin_event == NULL) {
    return;
  }
  char *error = NULL;
  char *new_state = self->plugin_event(
      self->plugin_user_data, block->content.plugin.plugin,
      block->content.plugin.block, block->id, state, event_json, &error);
  if (new_state != NULL) {
    json_object *parsed = json_tokener_parse(new_state);
    if (parsed != NULL) {
      push_undo(self);
      json_object_put(block->content.plugin.state);
      block->content.plugin.state = parsed;
      mark_changed(self);
    }
    g_free(new_state);
  }
  if (error != NULL) {
    g_signal_emit(self, signals[SIGNAL_STATUS], 0, error);
    g_free(error);
  }
}

static void activate_plugin(FCanvas *self, FBlock *block) {
  dispatch_plugin_event(self, block, "{\"type\":\"activate\"}");
}

/* Selection update for a press on `hit`, shared by the click gesture and by
 * drag-begin (whose relative order is not guaranteed; see drag_begin). */
static void apply_press_selection(FCanvas *self, FBlockBox *hit,
                                  GdkModifierType state) {
  bool additive = (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;
  bool individual = (state & GDK_ALT_MASK) != 0;
  if (!additive && individual) {
    /* Alt+click: one member only, even inside a group. */
    g_hash_table_remove_all(self->selected);
    g_hash_table_add(self->selected, g_strdup(hit->id));
    emit_selection(self);
  } else if (!additive && !is_selected(self, hit->id)) {
    g_hash_table_remove_all(self->selected);
    g_hash_table_add(self->selected, g_strdup(hit->id));
    expand_selection_to_groups(self);
    emit_selection(self);
  } else if (!additive) {
    expand_selection_to_groups(self);
    emit_selection(self);
  } else {
    if (is_selected(self, hit->id)) {
      g_hash_table_remove(self->selected, hit->id);
    } else {
      g_hash_table_add(self->selected, g_strdup(hit->id));
    }
    emit_selection(self);
  }
}

static void click_released(GtkGestureClick *gesture, int n_press, double x,
                           double y, FCanvas *self) {
  (void)gesture;
  if (n_press == 1 && !self->press_moved && !self->dragging &&
      !self->panning && !self->editor_active && !self->press_committed_editor &&
      !self->region_gesture &&
      (self->press_state &
       (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK)) == 0 &&
      !self->resizing) {
    ensure_layout(self);
    FPoint world = pointer_world(self, x, y);
    FBlockBox *hit =
        self->layout != NULL ? f_layout_hit_test(self->layout, world) : NULL;
    if (g_getenv("FOLIO_DEBUG_CANVAS") != NULL) {
      g_printerr("canvas-click: world=(%.1f,%.1f) hit=%s active-region=%s\n",
                 world.x, world.y, hit == NULL ? "none" : hit->id,
                 self->active_region_id == NULL ? "none"
                                                : self->active_region_id);
    }
    if (hit != NULL) {
      FBlock *block = lookup_block(self, hit->id);
      if (block != NULL && block->kind == F_BLOCK_TEXT &&
          block->placement.kind == F_PLACEMENT_FLOW) {
        begin_edit_at_text_position(self, block->id, x, y);
      }
    } else if (self->layout != NULL && self->note != NULL) {
      FRect flow_bbox = f_layout_flow_bbox(self->layout);
      FDocumentRegion *region = document_region(self);
      FRect document_rect = region == NULL
                                ? flow_bbox
                                : document_region_rect(self, region);
      bool inside_document = f_rect_contains(document_rect, world);
      if (inside_document) {
        bool has_flow_block = false;
        FBlock *nearest_text = NULL;
        double nearest_dist = 0.0;
        for (guint i = 0; i < self->note->blocks->len; i++) {
          FBlock *candidate = g_ptr_array_index(self->note->blocks, i);
          if (candidate->placement.kind != F_PLACEMENT_FLOW) {
            continue;
          }
          if (region != NULL &&
              f_note_region_for_block(self->note, candidate->id) != region) {
            continue;
          }
          has_flow_block = true;
          if (candidate->kind != F_BLOCK_TEXT) {
            continue;
          }
          FRect rect = f_layout_rect(self->layout, candidate->id);
          double dist = 0.0;
          if (world.y < rect.y) {
            dist = rect.y - world.y;
          } else if (world.y > rect.y + rect.h) {
            dist = world.y - (rect.y + rect.h);
          }
          if (nearest_text == NULL || dist < nearest_dist) {
            nearest_text = candidate;
            nearest_dist = dist;
          }
        }
        double threshold = MAX(48.0 / self->viewport.scale, 32.0);
        if (g_getenv("FOLIO_DEBUG_CANVAS") != NULL) {
          g_printerr("canvas-empty-click: inside=%d region=%s flow=%d nearest=%s distance=%.1f\n",
                     inside_document,
                     region == NULL ? "none" : region->id, has_flow_block,
                     nearest_text == NULL ? "none" : nearest_text->id,
                     nearest_dist);
        }
        if (!has_flow_block || (region != NULL && nearest_text == NULL)) {
          FBlock *block = f_block_text("");
          f_canvas_add_block(self, block);
          /* block is owned by the note now; its id stays valid. */
          f_canvas_begin_edit_direct(self, block->id);
        } else if (nearest_text != NULL &&
                   (region != NULL || nearest_dist <= threshold)) {
          begin_edit_at_text_position(self, nearest_text->id, x, y);
        }
      }
    }
  }
  /* A simple click (no drag) leaves press_block set; clear it so the next
   * drag-begin does not mistake it for a live press of this drag. */
  if (!self->dragging) {
    g_clear_pointer(&self->press_block, g_free);
    g_clear_pointer(&self->press_region_id, g_free);
    self->region_gesture = false;
    self->region_resizing = false;
    self->resizing = false;
  }
}

static char *selected_resize_handle_block(FCanvas *self, double x,
                                         double y) {
  if (g_hash_table_size(self->selected) == 0) {
    return NULL;
  }
  ensure_layout(self);
  GHashTableIter iter;
  gpointer key = NULL;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlockBox *box = g_hash_table_lookup(self->layout->by_id, key);
    if (box != NULL && point_in_resize_handle(self, box, x, y)) {
      return g_strdup(key);
    }
  }
  return NULL;
}

static void restore_selected_block(FCanvas *self, const char *block_id) {
  g_hash_table_remove_all(self->selected);
  g_hash_table_add(self->selected, g_strdup(block_id));
  emit_selection(self);
}

static FDocumentRegion *document_region_pointer_action(FCanvas *self,
                                                       double x, double y,
                                                       bool *resize) {
  ensure_layout(self);
  FPoint world = pointer_world(self, x, y);
  FDocumentRegion *region = document_region_at(self, world);
  if (region == NULL || region->locked) {
    return NULL;
  }
  FRect rect = document_region_rect(self, region);
  double handle = 12.0 / self->viewport.scale;
  bool resize_hit = world.x >= f_rect_right(rect) - handle &&
                    world.y >= f_rect_bottom(rect) - handle;
  bool header_hit = world.y >= rect.y && world.y <= rect.y + 22.0 &&
                    world.x >= rect.x + 6.0 && world.x <= rect.x + 42.0;
  if (!resize_hit && !header_hit) {
    return NULL;
  }
  if (resize != NULL) {
    *resize = resize_hit;
  }
  return region;
}

static bool begin_region_gesture(FCanvas *self, double x, double y) {
  bool resize = false;
  FDocumentRegion *region =
      document_region_pointer_action(self, x, y, &resize);
  if (region == NULL) {
    return false;
  }
  if (self->editor_active) {
    commit_editor(self, true);
    ensure_layout(self);
    region = document_region_by_id(self, region->id);
    if (region == NULL) {
      return false;
    }
  }
  g_free(self->active_region_id);
  self->active_region_id = g_strdup(region->id);
  g_free(self->press_region_id);
  self->press_region_id = g_strdup(region->id);
  self->region_origin_rect = document_region_rect(self, region);
  self->region_gesture = true;
  self->region_resizing = resize;
  self->region_guide_x_valid = false;
  self->region_guide_y_valid = false;
  self->press_x = x;
  self->press_y = y;
  self->press_moved = false;
  self->drag_moved = false;
  f_canvas_queue_draw(self);
  return true;
}

static void click_pressed(GtkGestureClick *gesture, int n_press, double x,
                          double y, FCanvas *self) {
  self->pointer_x = x;
  self->pointer_y = y;
  self->press_moved = false;
  self->press_committed_editor = self->editor_active;
  self->press_state =
      gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
  if (begin_region_gesture(self, x, y)) {
    return;
  }
  char *resize_id = selected_resize_handle_block(self, x, y);
  if (resize_id != NULL) {
    bool was_editing = self->editor_active;
    if (was_editing) {
      commit_editor(self, true);
      g_clear_pointer(&self->last_edit_anchor_block_id, g_free);
      restore_selected_block(self, resize_id);
    }
    g_free(self->press_block);
    self->press_block = g_strdup(resize_id);
    self->resizing = true;
    self->press_x = x;
    self->press_y = y;
    self->press_committed_editor = was_editing;
    self->drag_moved = false;
    g_free(resize_id);
    f_canvas_queue_draw(self);
    return;
  }
  if (self->editor_active && self->editor_composed_preview) {
    guint32 paragraph = 0;
    guint64 byte_offset = 0;
    if (canvas_text_hit_test(self, x, y, &paragraph, &byte_offset)) {
      f_editor_place_cursor(self->editor, paragraph, byte_offset);
      f_editor_grab_focus(self->editor);
      return;
    }
  }
  gtk_widget_grab_focus(self->drawing);
  if (self->editor_active) {
    commit_editor(self, true);
  }
  ensure_layout(self);
  FPoint world = pointer_world(self, x, y);
  FDocumentRegion *clicked_region = document_region_at(self, world);
  if (clicked_region != NULL &&
      g_strcmp0(self->active_region_id, clicked_region->id) != 0) {
    g_free(self->active_region_id);
    self->active_region_id = g_strdup(clicked_region->id);
    self->layout_dirty = true;
    ensure_layout(self);
  }
  FBlockBox *hit = f_layout_hit_test(self->layout, world);
  GdkModifierType state =
      gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
  bool additive = (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;

  /* A click on a declarative widget (button, checkbox, slider) goes to the
   * plugin instead of starting a selection drag. */
  if (n_press == 1 && hit != NULL && self->plugin_hit != NULL) {
    FBlock *block = lookup_block(self, hit->id);
    if (block != NULL && block->kind == F_BLOCK_PLUGIN) {
      const char *plugin_state = json_object_to_json_string_ext(
          block->content.plugin.state, JSON_C_TO_STRING_PLAIN);
      char *event_json = self->plugin_hit(
          self->plugin_user_data, block->content.plugin.plugin,
          block->content.plugin.block, block->id, plugin_state,
          world.x - hit->rect.x, world.y - hit->rect.y);
      if (event_json != NULL) {
        dispatch_plugin_event(self, block, event_json);
        g_free(event_json);
        return;
      }
    }
  }

  if (n_press == 2) {
    if (hit != NULL) {
      FBlock *block = lookup_block(self, hit->id);
      if (block != NULL) {
        if (block->kind == F_BLOCK_TEXT) {
          /* FLOW text always edits direct (Escape commits) regardless of
           * which pixel the 2nd press lands on; FREE text stays classic. */
          if (block->placement.kind == F_PLACEMENT_FLOW) {
            begin_edit_internal(self, block->id, true, false, 0, 0);
          } else {
            f_canvas_begin_edit(self, block->id);
          }
        } else if (block->kind == F_BLOCK_DRAWING) {
          g_signal_emit(self, signals[SIGNAL_EDIT_DRAWING], 0, block->id);
        } else if (block->kind == F_BLOCK_TABLE) {
          g_signal_emit(self, signals[SIGNAL_EDIT_TABLE], 0, block->id);
        } else if (block->kind == F_BLOCK_WEB) {
          g_signal_emit(self, signals[SIGNAL_OPEN_WEB], 0, block->id);
        } else if (block->kind == F_BLOCK_PLUGIN) {
          activate_plugin(self, block);
        } else if (block->kind == F_BLOCK_IMAGE ||
                   block->kind == F_BLOCK_FILE ||
                   block->kind == F_BLOCK_AUDIO ||
                   block->kind == F_BLOCK_VIDEO) {
          g_signal_emit(self, signals[SIGNAL_OPEN_ASSET], 0, block->id);
        }
      }
    } else {
      FBlock *block = f_block_text("");
      f_placement_clear(&block->placement);
      block->placement = f_placement_free(world.x, world.y, 320.0, 120.0);
      f_canvas_add_block(self, block);
      f_canvas_begin_edit(self, block->id);
    }
    return;
  }

  if (hit != NULL) {
    /* drag-begin may already have applied this exact press (gesture order
     * is not guaranteed); applying twice would toggle additive selections
     * back off. */
    bool already_applied =
        self->press_block != NULL &&
        strcmp(self->press_block, hit->id) == 0 &&
        fabs(self->press_x - x) < 0.5 && fabs(self->press_y - y) < 0.5;
    if (!already_applied) {
      apply_press_selection(self, hit, state);
    }
    g_free(self->press_block);
    self->press_block = g_strdup(hit->id);
    self->resizing = point_in_resize_handle(self, hit, x, y);
    f_canvas_queue_draw(self);
  } else {
    if (!additive) {
      g_hash_table_remove_all(self->selected);
      emit_selection(self);
    }
    self->marquee = true;
    self->marquee_start = world;
    self->marquee_rect = f_rect(world.x, world.y, 0, 0);
  }
  self->press_x = x;
  self->press_y = y;
}

static void placement_origin_free(FPlacement *placement) {
  if (placement == NULL) {
    return;
  }
  f_placement_clear(placement);
  g_free(placement);
}

static void pan_begin(GtkGestureDrag *gesture, double start_x, double start_y,
                      FCanvas *self) {
  if (self->editor_active) {
    commit_editor(self, true);
  }
  self->panning = true;
  self->pan_origin_x = self->viewport.offset.x;
  self->pan_origin_y = self->viewport.offset.y;
}

static void pan_update(GtkGestureDrag *gesture, double offset_x,
                       double offset_y, FCanvas *self) {
  if (!self->panning) {
    return;
  }
  frame_mark_activity(self, "pan");
  if (fabs(offset_x) > 2.0 || fabs(offset_y) > 2.0) {
    self->press_moved = true;
  }
  self->viewport.offset.x = self->pan_origin_x - offset_x / self->viewport.scale;
  self->viewport.offset.y = self->pan_origin_y - offset_y / self->viewport.scale;
  g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(self);
  f_canvas_queue_draw(self);
}

static void pan_end(GtkGestureDrag *gesture, double offset_x, double offset_y,
                    FCanvas *self) {
  self->panning = false;
}

static void drag_begin(GtkGestureDrag *gesture, double start_x, double start_y,
                       FCanvas *self) {
  if (self->region_gesture ||
      begin_region_gesture(self, start_x, start_y)) {
    self->dragging = true;
    self->drag_moved = false;
    self->drag_snapshot_taken = false;
    gtk_gesture_set_state(GTK_GESTURE(gesture),
                          GTK_EVENT_SEQUENCE_CLAIMED);
    return;
  }
  bool resize_press = self->resizing && self->press_block != NULL &&
                      fabs(self->press_x - start_x) < 0.5 &&
                      fabs(self->press_y - start_y) < 0.5;
  if (!resize_press) {
    char *resize_id = selected_resize_handle_block(self, start_x, start_y);
    if (resize_id != NULL) {
      bool was_editing = self->editor_active;
      if (was_editing) {
        commit_editor(self, true);
        g_clear_pointer(&self->last_edit_anchor_block_id, g_free);
        restore_selected_block(self, resize_id);
      }
      g_free(self->press_block);
      self->press_block = g_strdup(resize_id);
      self->resizing = true;
      self->press_x = start_x;
      self->press_y = start_y;
      self->press_committed_editor = was_editing;
      resize_press = true;
      g_free(resize_id);
    }
  }
  if (!self->editor_active && !self->resizing && self->press_block != NULL &&
      self->layout != NULL) {
    FBlockBox *pressed_box =
        g_hash_table_lookup(self->layout->by_id, self->press_block);
    if (pressed_box != NULL && pressed_box->composed_object &&
        !pressed_box->free) {
      self->dragging = false;
      return;
    }
  }
  if (self->editor_active && self->editor_composed_preview) {
    ensure_layout(self);
    FPoint world = pointer_world(self, start_x, start_y);
    FBlockBox *hit = f_layout_hit_test(self->layout, world);
    if (hit != NULL && self->editing_id != NULL &&
        strcmp(hit->id, self->editing_id) == 0) {
      guint32 paragraph = 0;
      guint64 byte_offset = 0;
      if (canvas_text_hit_test(self, start_x, start_y, &paragraph,
                               &byte_offset)) {
        f_editor_begin_composed_selection(self->editor, paragraph,
                                          byte_offset);
        self->editor_selecting_text = true;
        self->dragging = true;
        self->drag_moved = false;
        self->press_x = start_x;
        self->press_y = start_y;
        gtk_gesture_set_state(GTK_GESTURE(gesture),
                              GTK_EVENT_SEQUENCE_CLAIMED);
        return;
      }
    }
  }
  if (self->marquee) {
    return;
  }
  /* A live press from click_pressed counts only when it matches this drag
   * start (same block, same point). A stale press_block left by an earlier
   * simple click must not suppress deriving this press. */
  bool need_derive = self->press_block == NULL;
  if (!need_derive && !self->marquee && !resize_press) {
    ensure_layout(self);
    FPoint probe = pointer_world(self, start_x, start_y);
    FBlockBox *probe_hit = f_layout_hit_test(self->layout, probe);
    need_derive = probe_hit == NULL ||
                  strcmp(probe_hit->id, self->press_block) != 0 ||
                  fabs(self->press_x - start_x) > 0.5 ||
                  fabs(self->press_y - start_y) > 0.5;
  }
  if (need_derive) {
    /* drag-begin can fire before the click gesture's pressed handler runs
     * for this press (observed with synthetic and fast real drags), leaving
     * press_block still NULL and block dragging dead. Derive the press
     * here from the drag start point; click_pressed recognizes the already
     * applied press by coordinates and does not apply it twice. */
    if (self->editor_active) {
      commit_editor(self, true);
    }
    ensure_layout(self);
    FPoint world = pointer_world(self, start_x, start_y);
    FBlockBox *hit = f_layout_hit_test(self->layout, world);
    GdkModifierType state = gtk_event_controller_get_current_event_state(
        GTK_EVENT_CONTROLLER(gesture));
    self->press_state = state;
    bool additive =
        (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;
    self->press_x = start_x;
    self->press_y = start_y;
    if (hit == NULL) {
      if (!additive) {
        g_hash_table_remove_all(self->selected);
        emit_selection(self);
      }
      self->marquee = true;
      self->marquee_start = world;
      self->marquee_rect = f_rect(world.x, world.y, 0, 0);
      return;
    }
    /* A press consumed by a declarative plugin widget is not a drag: test
     * (without dispatching; click_pressed dispatches exactly once). */
    if (self->plugin_hit != NULL) {
      FBlock *block = lookup_block(self, hit->id);
      if (block != NULL && block->kind == F_BLOCK_PLUGIN) {
        const char *plugin_state = json_object_to_json_string_ext(
            block->content.plugin.state, JSON_C_TO_STRING_PLAIN);
        char *event_json = self->plugin_hit(
            self->plugin_user_data, block->content.plugin.plugin,
            block->content.plugin.block, block->id, plugin_state,
            world.x - hit->rect.x, world.y - hit->rect.y);
        if (event_json != NULL) {
          g_free(event_json);
          return;
        }
      }
    }
    apply_press_selection(self, hit, state);
    g_free(self->press_block);
    self->press_block = g_strdup(hit->id);
    self->resizing = point_in_resize_handle(self, hit, start_x, start_y);
    f_canvas_queue_draw(self);
  }
  self->dragging = true;
  self->drag_moved = false;
  self->drag_snapshot_taken = false;
  g_hash_table_remove_all(self->drag_origins);
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(self, key);
    if (block == NULL) {
      continue;
    }
    FPlacement *origin = g_new0(FPlacement, 1);
    FBlockBox *box = self->layout != NULL
                         ? g_hash_table_lookup(self->layout->by_id, key)
                         : NULL;
    if (box != NULL && box->container && !box->composed_object) {
      *origin = f_placement_free(box->rect.x, box->rect.y, box->rect.w,
                                 box->rect.h);
    } else if (box != NULL && box->composed_object &&
               block->has_composition) {
      *origin = f_placement_free(
          block->composition.x, block->composition.y,
          block->composition.width, block->composition.height);
      if (is_float_composition(block)) {
        FBlock *anchor = lookup_block(self, block->composition.anchor.block_id);
        if (anchor != NULL) {
          FRect anchor_rect = f_layout_rect(self->layout, anchor->id);
          origin->x = block->composition.mode == F_COMPOSITION_FLOAT_LEFT
                          ? box->rect.x - anchor_rect.x
                          : box->rect.x -
                                (f_rect_right(anchor_rect) - box->rect.w);
          origin->y = box->rect.y - anchor_rect.y -
                      composition_anchor_offset(
                          block, anchor, self->layout->flow_width, self);
        }
        origin->w = box->rect.w;
        origin->h = box->rect.h;
      }
    } else {
      *origin = f_placement_copy(&block->placement);
    }
    g_hash_table_insert(self->drag_origins, g_strdup(key), origin);
  }
  /* Group resize: snapshot laid-out rects (flow members included) so the
   * whole group can scale proportionally from its bounding-box handle. */
  self->resize_group = false;
  g_hash_table_remove_all(self->drag_rects);
  if (self->resizing && selected_single_group(self) != NULL) {
    ensure_layout(self);
    FRect bbox;
    if (selection_bbox(self, &bbox) && bbox.w > 0 && bbox.h > 0) {
      self->resize_group = true;
      self->resize_bbox0 = bbox;
      g_hash_table_iter_init(&iter, self->selected);
      while (g_hash_table_iter_next(&iter, &key, NULL)) {
        FRect *rect = g_new(FRect, 1);
        *rect = f_layout_rect(self->layout, key);
        g_hash_table_insert(self->drag_rects, g_strdup(key), rect);
      }
    }
  }
}

static void drag_update(GtkGestureDrag *gesture, double offset_x,
                        double offset_y, FCanvas *self) {
  if (self->region_gesture) {
    frame_mark_activity(self, self->region_resizing ? "region-resize"
                                                    : "region-move");
  } else if (self->editor_selecting_text) {
    frame_mark_activity(self, "selection");
  } else if (self->resizing || self->resize_group) {
    frame_mark_activity(self, "object-resize");
  } else if (self->dragging) {
    frame_mark_activity(self, "object-drag");
  }
  if (self->editor_selecting_text) {
    double x = self->press_x + offset_x;
    double y = self->press_y + offset_y;
    guint32 paragraph = 0;
    guint64 byte_offset = 0;
    if (canvas_text_hit_test(self, x, y, &paragraph, &byte_offset)) {
      f_editor_update_composed_selection(self->editor, paragraph,
                                         byte_offset);
      self->drag_moved = true;
      f_canvas_queue_draw(self);
    }
    return;
  }
  if (self->region_gesture) {
    if (!self->drag_moved &&
        (fabs(offset_x) > 2.0 || fabs(offset_y) > 2.0)) {
      self->drag_moved = true;
      self->press_moved = true;
      if (!self->drag_snapshot_taken) {
        push_undo(self);
        self->drag_snapshot_taken = true;
      }
    }
    if (!self->drag_moved) {
      return;
    }
    FDocumentRegion *region =
        document_region_by_id(self, self->press_region_id);
    if (region == NULL) {
      return;
    }
    self->auto_fit = false;
    double dx = offset_x / self->viewport.scale;
    double dy = offset_y / self->viewport.scale;
    FRect next = self->region_origin_rect;
    if (self->region_resizing) {
      next.w = MAX(208.0, self->region_origin_rect.w + dx);
      if (!region->auto_height) {
        next.h = MAX(96.0, self->region_origin_rect.h + dy);
      }
    } else {
      next.x += dx;
      next.y += dy;
      if (self->snap && self->note->regions->len > 1) {
        FRect *others = g_new(FRect, self->note->regions->len - 1);
        guint count = 0;
        for (guint i = 0; i < self->note->regions->len; i++) {
          FDocumentRegion *other =
              g_ptr_array_index(self->note->regions, i);
          if (other != NULL && other != region && !other->has_raw) {
            others[count++] = document_region_rect(self, other);
          }
        }
        next = f_snap_rect(next, others, count,
                           8.0 / self->viewport.scale);
        g_free(others);
      }
      if (self->snap) {
        update_region_snap_guides(self, region, next);
      } else {
        self->region_guide_x_valid = false;
        self->region_guide_y_valid = false;
      }
    }
    if (!self->region_resizing) {
      double move_x = next.x - region->x;
      double move_y = next.y - region->y;
      translate_region_members(self, region, move_x, move_y);
    }
    region->x = next.x;
    region->y = next.y;
    if (fabs(region->width - next.w) > 0.001) {
      clear_region_measure_cache(self, region);
    }
    region->width = next.w;
    if (!region->auto_height) {
      region->height = next.h;
    }
    mark_region_layout_dirty(self, region->id);
    f_canvas_queue_draw(self);
    return;
  }
  if (self->editor_active) {
    return;
  }
  if (self->marquee) {
    FPoint current =
        pointer_world(self, self->press_x + offset_x, self->press_y + offset_y);
    self->marquee_rect =
        f_rect(MIN(current.x, self->marquee_start.x),
               MIN(current.y, self->marquee_start.y),
               fabs(current.x - self->marquee_start.x),
               fabs(current.y - self->marquee_start.y));
    if ((fabs(offset_x) > 2.0 || fabs(offset_y) > 2.0) &&
        (self->marquee_rect.w > 0 || self->marquee_rect.h > 0)) {
      self->press_moved = true;
    }
    f_canvas_queue_draw(self);
    return;
  }
  if (self->panning) {
    self->auto_fit = false;
    self->viewport.offset.x = self->pan_origin_x - offset_x / self->viewport.scale;
    self->viewport.offset.y = self->pan_origin_y - offset_y / self->viewport.scale;
    g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
    f_canvas_queue_draw(self);
    return;
  }
  if (!self->dragging) {
    return;
  }
  if (!self->drag_moved &&
      (fabs(offset_x) > 2.0 || fabs(offset_y) > 2.0)) {
    self->drag_moved = true;
    self->press_moved = true;
    if (!self->drag_snapshot_taken) {
      push_undo(self);
      self->drag_snapshot_taken = true;
    }
  }
  if (!self->drag_moved) {
    return;
  }
  self->auto_fit = false;
  double dx = offset_x / self->viewport.scale;
  double dy = offset_y / self->viewport.scale;

  if (self->resizing && self->resize_group) {
    /* Scale every member proportionally around the bbox origin; members
     * become free with their laid-out size as the starting point. */
    FRect b0 = self->resize_bbox0;
    double sx = MAX(0.05, (b0.w + dx) / b0.w);
    double sy = MAX(0.05, (b0.h + dy) / b0.h);
    GHashTableIter riter;
    gpointer rkey;
    gpointer rvalue;
    g_hash_table_iter_init(&riter, self->drag_rects);
    while (g_hash_table_iter_next(&riter, &rkey, &rvalue)) {
      FBlock *member = lookup_block(self, rkey);
      FRect *r0 = rvalue;
      if (member == NULL) {
        continue;
      }
      f_placement_clear(&member->placement);
      member->placement = f_placement_free(
          b0.x + (r0->x - b0.x) * sx, b0.y + (r0->y - b0.y) * sy,
          MAX(MIN_FREE_W, r0->w * sx), MAX(MIN_FREE_H, r0->h * sy));
      if (member->kind == F_BLOCK_TEXT) {
        measure_cache_clear_block(self, member->id);
      }
      mark_region_layout_dirty_for_block(self, member->id);
    }
    f_canvas_queue_draw(self);
    return;
  }
  if (self->resizing && self->press_block != NULL) {
    FPlacement *origin = g_hash_table_lookup(self->drag_origins,
                                             self->press_block);
    FBlock *block = lookup_block(self, self->press_block);
    FBlockBox *box = self->layout == NULL
                         ? NULL
                         : g_hash_table_lookup(self->layout->by_id,
                                               self->press_block);
    if (origin != NULL && block != NULL &&
        (is_float_composition(block) || is_anchored_full_width(block))) {
      block->composition.width = is_anchored_full_width(block)
                                     ? self->layout->flow_width
                                     : MAX(80.0, origin->w + dx);
      double height = MAX(48.0, origin->h + dy);
      double region_top = 0.0;
      double region_bottom = 0.0;
      FDocumentRegion *owner_region =
          block->has_composition && block->composition.has_anchor
              ? f_note_region_for_block(
                    self->note, block->composition.anchor.block_id)
              : NULL;
      if (fixed_document_flow_bounds(self, owner_region, &region_top,
                                     &region_bottom)) {
        ensure_layout(self);
        FRect rect = f_layout_rect(self->layout, block->id);
        double minimum_height =
            block->composition.min_height > 0.0
                ? block->composition.min_height
                : 48.0;
        double available_height = region_bottom - rect.y;
        if (available_height >= minimum_height) {
          height = MIN(height, available_height);
        } else {
          height = origin->h;
        }
      }
      block->composition.height = height;
      self->layout_dirty = true;
      if (is_float_composition(block)) {
        measure_cache_clear_block(self, block->composition.anchor.block_id);
      }
      mark_region_layout_dirty_for_block(self, block->id);
      f_canvas_queue_draw(self);
    } else if (origin != NULL && block != NULL && box != NULL &&
               box->container && !box->composed_object &&
               block->placement.kind != F_PLACEMENT_FREE) {
      double width = MAX(MIN_FREE_W, origin->w + dx);
      double height = MAX(MIN_FREE_H, origin->h + dy);
      if (block->composition.min_width > 0.0) {
        width = MAX(width, block->composition.min_width);
      }
      if (block->composition.max_width > 0.0) {
        width = MIN(width, block->composition.max_width);
      }
      if (block->composition.min_height > 0.0) {
        height = MAX(height, block->composition.min_height);
      }
      if (block->composition.max_height > 0.0) {
        height = MIN(height, block->composition.max_height);
      }
      block->has_composition = true;
      block->composition.width = width;
      block->composition.height = height;
      mark_region_layout_dirty_for_block(self, block->id);
      f_canvas_queue_draw(self);
    } else if (origin != NULL && block != NULL && box != NULL &&
               box->composed_object && box->free &&
               block->has_composition) {
      block->composition.width = MAX(MIN_FREE_W, origin->w + dx);
      block->composition.height = MAX(MIN_FREE_H, origin->h + dy);
      mark_region_layout_dirty_for_block(self, block->id);
      f_canvas_queue_draw(self);
    } else if (origin != NULL && block != NULL &&
               block->placement.kind == F_PLACEMENT_FREE) {
      block->placement.w = MAX(MIN_FREE_W, origin->w + dx);
      block->placement.h = MAX(MIN_FREE_H, origin->h + dy);
      self->layout_dirty = true;
      if (block->kind == F_BLOCK_TEXT) {
        measure_cache_clear_block(self, block->id);
      }
      mark_region_layout_dirty_for_block(self, block->id);
      f_canvas_queue_draw(self);
    }
    return;
  }

  ensure_layout(self);
  FRect *others = g_new(FRect, self->layout->boxes->len);
  guint other_count = 0;
  collect_other_rects(self, others, &other_count);
  double threshold = 6.0 / self->viewport.scale;
  GHashTableIter iter;
  gpointer key;
  gpointer value;
  g_hash_table_iter_init(&iter, self->drag_origins);
  while (g_hash_table_iter_next(&iter, &key, &value)) {
    FPlacement *origin = value;
    FBlock *block = lookup_block(self, key);
    if (block == NULL) {
      continue;
    }
    if (is_float_composition(block)) {
      FRect current = f_layout_rect(self->layout, key);
      FBlock *anchor = lookup_block(self, block->composition.anchor.block_id);
      if (anchor == NULL) {
        continue;
      }
      FRect anchor_rect = f_layout_rect(self->layout, anchor->id);
      double current_visual_offset =
          block->composition.mode == F_COMPOSITION_FLOAT_LEFT
              ? current.x - anchor_rect.x
              : current.x - (f_rect_right(anchor_rect) - current.w);
      double max_offset = MAX(anchor_rect.w - current.w, 0.0);
      double target_x = origin->x + dx;
      target_x = block->composition.mode == F_COMPOSITION_FLOAT_LEFT
                     ? CLAMP(target_x, 0.0, max_offset)
                     : CLAMP(target_x, -max_offset, 0.0);
      double target_y = origin->y + dy;
      double current_y_offset =
          current.y - anchor_rect.y -
          composition_anchor_offset(block, anchor, self->layout->flow_width,
                                    self);
      double region_top = 0.0;
      double region_bottom = 0.0;
      FDocumentRegion *owner_region =
          f_note_region_for_block(self->note, anchor->id);
      if (fixed_document_flow_bounds(self, owner_region, &region_top,
                                     &region_bottom)) {
        double anchor_base_y =
            anchor_rect.y +
            composition_anchor_offset(block, anchor, self->layout->flow_width,
                                      self);
        target_y = f_composition_clamp_float_y(
            target_y, anchor_base_y, current.h, region_top, region_bottom);
      }
      double proposed_x = current.x + target_x - current_visual_offset;
      double proposed_y = current.y + target_y - current_y_offset;
      FRect moved = f_rect(proposed_x, proposed_y, current.w, current.h);
      if (self->snap) {
        moved = f_snap_rect(moved, others, other_count, threshold);
      }
      double snapped_x = target_x + moved.x - proposed_x;
      block->composition.x = block->composition.mode == F_COMPOSITION_FLOAT_LEFT
                                 ? CLAMP(snapped_x, 0.0, max_offset)
                                 : CLAMP(snapped_x, -max_offset, 0.0);
      block->composition.y = target_y + moved.y - proposed_y;
      measure_cache_clear_block(self, anchor->id);
      continue;
    }
    if (is_anchored_full_width(block)) {
      FRect current = f_layout_rect(self->layout, key);
      double x = current.x + dx;
      double y = current.y + dy;
      if (self->snap) {
        FRect moved = f_snap_rect(f_rect(x, y, current.w, current.h), others,
                                  other_count, threshold);
        x = moved.x;
        y = moved.y;
      }
      g_free(block->composition.anchor.block_id);
      block->composition.anchor.block_id = NULL;
      if (block->composition.anchor.extra != NULL) {
        json_object_put(block->composition.anchor.extra);
      }
      block->composition.anchor.extra = NULL;
      block->composition.has_anchor = false;
      block->composition.mode = F_COMPOSITION_FREE;
      block->composition.position = F_COMPOSITION_ABSOLUTE;
      block->composition.x = x;
      block->composition.y = y;
      block->composition.width = current.w;
      block->composition.height = current.h;
      f_placement_clear(&block->placement);
      block->placement = f_placement_free(x, y, current.w, current.h);
      mark_region_layout_dirty_for_block(self, block->id);
      continue;
    }
    FBlockBox *box = g_hash_table_lookup(self->layout->by_id, key);
    if (box != NULL && box->composed_object && box->free &&
        block->has_composition) {
      FRect current = f_layout_rect(self->layout, key);
      FRect moved = f_rect(current.x + dx, current.y + dy, current.w,
                           current.h);
      if (self->snap) {
        moved = f_snap_rect(moved, others, other_count, threshold);
      }
      block->composition.x += moved.x - current.x;
      block->composition.y += moved.y - current.y;
      mark_region_layout_dirty_for_block(self, block->id);
      continue;
    }
    if (block->placement.kind == F_PLACEMENT_FLOW) {
      FRect rect = f_layout_rect(self->layout, key);
      f_placement_clear(&block->placement);
      block->placement = f_placement_free(rect.x, rect.y, rect.w, rect.h);
      f_placement_clear(origin);
      *origin = f_placement_copy(&block->placement);
    }
    FRect moved = f_rect(origin->x + dx, origin->y + dy, block->placement.w,
                         block->placement.h);
    if (self->snap) {
      moved = f_snap_rect(moved, others, other_count, threshold);
    }
    block->placement.x = moved.x;
    block->placement.y = moved.y;
    mark_region_layout_dirty_for_block(self, block->id);
  }
  g_free(others);
  f_canvas_queue_draw(self);
}

static void drag_end(GtkGestureDrag *gesture, double offset_x, double offset_y,
                     FCanvas *self) {
  if (self->region_gesture) {
    if (self->dragging && self->drag_moved) {
      g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
    }
    self->dragging = false;
    self->region_gesture = false;
    self->region_resizing = false;
    self->region_guide_x_valid = false;
    self->region_guide_y_valid = false;
    self->drag_moved = false;
    self->drag_snapshot_taken = false;
    g_clear_pointer(&self->press_region_id, g_free);
    f_canvas_queue_draw(self);
    return;
  }
  if (self->editor_selecting_text) {
    double x = self->press_x + offset_x;
    double y = self->press_y + offset_y;
    guint32 paragraph = 0;
    guint64 byte_offset = 0;
    if (canvas_text_hit_test(self, x, y, &paragraph, &byte_offset)) {
      f_editor_update_composed_selection(self->editor, paragraph,
                                         byte_offset);
    }
    f_editor_end_composed_selection(self->editor);
    self->editor_selecting_text = false;
    self->dragging = false;
    self->drag_moved = false;
    f_editor_grab_focus(self->editor);
    f_canvas_queue_draw(self);
    return;
  }
  if (self->marquee) {
    self->marquee = false;
    if (self->marquee_rect.w > 2 || self->marquee_rect.h > 2) {
      ensure_layout(self);
      for (guint i = 0; i < self->layout->boxes->len; i++) {
        FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
        FRect visible_rect = box->rect;
        if (box->has_clip) {
          double left = MAX(visible_rect.x, box->clip.x);
          double top = MAX(visible_rect.y, box->clip.y);
          double right = MIN(f_rect_right(visible_rect),
                             f_rect_right(box->clip));
          double bottom = MIN(f_rect_bottom(visible_rect),
                              f_rect_bottom(box->clip));
          visible_rect = f_rect(left, top, MAX(0.0, right - left),
                                MAX(0.0, bottom - top));
        }
        if (f_rect_intersects(visible_rect, self->marquee_rect)) {
          g_hash_table_add(self->selected, g_strdup(box->id));
        }
      }
      expand_selection_to_groups(self);
      emit_selection(self);
    }
    f_canvas_queue_draw(self);
  }
  if (self->panning) {
    self->panning = false;
  }
  if (self->dragging && self->drag_moved) {
    g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
  }
  self->dragging = false;
  self->resizing = false;
  self->resize_group = false;
  self->drag_moved = false;
  g_hash_table_remove_all(self->drag_origins);
  g_hash_table_remove_all(self->drag_rects);
  g_clear_pointer(&self->press_block, g_free);
}

static void on_motion(GtkEventControllerMotion *controller, double x, double y,
                      FCanvas *self) {
  self->pointer_x = x;
  self->pointer_y = y;
  if (self->editor_active || self->layout == NULL) {
    return;
  }
  bool region_resize = false;
  if (document_region_pointer_action(self, x, y, &region_resize) != NULL) {
    gtk_widget_set_cursor_from_name(self->drawing,
                                    region_resize ? "nwse-resize" : "grab");
    return;
  }
  FPoint world = pointer_world(self, x, y);
  FBlockBox *hit = f_layout_hit_test(self->layout, world);
  if (hit != NULL) {
    FBlock *block = lookup_block(self, hit->id);
    if (block != NULL &&
        (block->kind == F_BLOCK_TEXT || block->kind == F_BLOCK_TABLE)) {
      gtk_widget_set_cursor_from_name(self->drawing, "text");
    } else if (point_in_resize_handle(self, hit, x, y)) {
      gtk_widget_set_cursor_from_name(self->drawing, "nwse-resize");
    } else {
      gtk_widget_set_cursor_from_name(self->drawing, NULL);
    }
  } else {
    gtk_widget_set_cursor_from_name(self->drawing, NULL);
  }
}

static gboolean on_scroll(GtkEventControllerScroll *controller, double dx,
                          double dy, FCanvas *self) {
  self->auto_fit = false;
  GdkModifierType state =
      gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(controller));
  if ((state & GDK_CONTROL_MASK) != 0) {
    frame_mark_activity(self, "zoom");
    double factor = pow(1.12, -dy);
    f_viewport_zoom_at(&self->viewport,
                       f_point(self->pointer_x, self->pointer_y),
                       self->viewport.scale * factor);
  } else {
    frame_mark_activity(self, "pan");
    f_viewport_pan(&self->viewport, dx * 60.0, dy * 60.0);
  }
  g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(self);
  f_canvas_queue_draw(self);
  return TRUE;
}

static void move_selection(FCanvas *self, double dx, double dy) {
  bool any = false;
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(self, key);
    if (block != NULL && block->placement.kind == F_PLACEMENT_FREE) {
      any = true;
    }
  }
  if (!any) {
    return;
  }
  push_undo(self);
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(self, key);
    if (block != NULL && block->placement.kind == F_PLACEMENT_FREE) {
      block->placement.x += dx;
      block->placement.y += dy;
    }
  }
  self->layout_dirty = true;
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

static FBlock *duplicate_block_tree(FCanvas *self, FBlock *source,
                                    GHashTable *id_map,
                                    GHashTable *visiting,
                                    GPtrArray *copies) {
  if (source == NULL || source->id == NULL ||
      g_hash_table_contains(visiting, source->id)) {
    return NULL;
  }
  FBlock *existing = g_hash_table_lookup(id_map, source->id);
  if (existing != NULL) {
    return existing;
  }
  if (self->note->blocks->len + copies->len >= F_MAX_BLOCKS) {
    return NULL;
  }
  g_hash_table_add(visiting, source->id);
  FBlock *copy = f_block_copy(source);
  char *source_id = g_strdup(source->id);
  g_free(copy->id);
  copy->id = f_id_new();
  g_hash_table_insert(id_map, source_id, copy);
  g_ptr_array_add(copies, copy);
  if (source->kind == F_BLOCK_CONTAINER) {
    if (source->content.container.child_ids == NULL ||
        copy->content.container.child_ids == NULL) {
      return NULL;
    }
    g_ptr_array_set_size(copy->content.container.child_ids, 0);
    for (guint i = 0; i < source->content.container.child_ids->len; i++) {
      const char *child_id =
          g_ptr_array_index(source->content.container.child_ids, i);
      FBlock *child = lookup_block(self, child_id);
      FBlock *child_copy =
          duplicate_block_tree(self, child, id_map, visiting, copies);
      if (child_copy == NULL) {
        return NULL;
      }
      g_ptr_array_add(copy->content.container.child_ids,
                      g_strdup(child_copy->id));
    }
  }
  g_hash_table_remove(visiting, source->id);
  return copy;
}

static bool selected_has_container_ancestor(FNote *note, const char *block_id,
                                            GHashTable *selected_ids) {
  const char *id = block_id;
  for (guint depth = 0; depth < F_MAX_CONTAINER_DEPTH; depth++) {
    FBlock *parent = container_parent_for_block(note, id);
    if (parent == NULL) {
      return false;
    }
    if (g_hash_table_contains(selected_ids, parent->id)) {
      return true;
    }
    id = parent->id;
  }
  return false;
}

static void duplicate_selection(FCanvas *self) {
  if (g_hash_table_size(self->selected) == 0) {
    return;
  }
  GError *validation_error = NULL;
  if (!f_note_validate_containers(self->note, &validation_error)) {
    g_clear_error(&validation_error);
    return;
  }
  /* Duplicating a whole group mirrors it as a new independent group (new
   * ids, same relative offsets); partial duplicates stay ungrouped. */
  FGroup *mirror_source_group = selected_single_group(self);
  bool mirror_group = mirror_source_group != NULL;
  GHashTable *selected_ids = g_hash_table_new(g_str_hash, g_str_equal);
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    g_hash_table_add(selected_ids, key);
  }
  GHashTable *id_map =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GHashTable *copy_regions =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GHashTable *visiting = g_hash_table_new(g_str_hash, g_str_equal);
  GPtrArray *copies =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_block_free);
  GPtrArray *created = g_ptr_array_new_with_free_func(g_free);
  g_hash_table_iter_init(&iter, self->selected);
  bool valid = true;
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(self, key);
    if (block == NULL) {
      continue;
    }
    if (selected_has_container_ancestor(self->note, block->id, selected_ids)) {
      continue;
    }
    FBlock *copy =
        duplicate_block_tree(self, block, id_map, visiting, copies);
    if (copy == NULL) {
      valid = false;
      break;
    }
    FDocumentRegion *region = f_note_region_for_block(self->note, block->id);
    if (region != NULL) {
      if (region->locked) {
        valid = false;
        break;
      }
      g_hash_table_insert(copy_regions, g_strdup(copy->id),
                          g_strdup(region->id));
    }
    if (copy->placement.kind == F_PLACEMENT_FREE) {
      copy->placement.x += 24;
      copy->placement.y += 24;
    }
    g_ptr_array_add(created, g_strdup(copy->id));
  }
  if (!valid || created->len == 0) {
    g_ptr_array_unref(created);
    g_ptr_array_unref(copies);
    g_hash_table_unref(visiting);
    g_hash_table_unref(copy_regions);
    g_hash_table_unref(id_map);
    g_hash_table_unref(selected_ids);
    return;
  }
  for (guint i = 0; i < copies->len; i++) {
    FBlock *copy = g_ptr_array_index(copies, i);
    if (copy->has_composition && copy->composition.has_anchor &&
        copy->composition.anchor.block_id != NULL) {
      FBlock *new_anchor =
          g_hash_table_lookup(id_map, copy->composition.anchor.block_id);
      if (new_anchor != NULL) {
        g_free(copy->composition.anchor.block_id);
        copy->composition.anchor.block_id = g_strdup(new_anchor->id);
      }
    }
  }
  push_undo(self);
  g_ptr_array_set_free_func(copies, NULL);
  for (guint i = 0; i < copies->len; i++) {
    g_ptr_array_add(self->note->blocks, g_ptr_array_index(copies, i));
  }
  GHashTableIter region_iter;
  gpointer copied_id = NULL;
  gpointer region_id = NULL;
  g_hash_table_iter_init(&region_iter, copy_regions);
  while (g_hash_table_iter_next(&region_iter, &copied_id, &region_id)) {
    FDocumentRegion *region = document_region_by_id(self, region_id);
    if (region != NULL && region->block_ids != NULL && !region->locked) {
      g_ptr_array_add(region->block_ids, g_strdup(copied_id));
    }
  }
  g_hash_table_remove_all(self->selected);
  for (guint i = 0; i < created->len; i++) {
    g_hash_table_add(self->selected, g_strdup(g_ptr_array_index(created, i)));
  }
  if (mirror_group && mirror_source_group != NULL) {
    GPtrArray *group_members = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < mirror_source_group->block_ids->len; i++) {
      const char *source_id =
          g_ptr_array_index(mirror_source_group->block_ids, i);
      FBlock *copy = g_hash_table_lookup(id_map, source_id);
      if (copy != NULL) {
        g_ptr_array_add(group_members, g_strdup(copy->id));
      }
    }
    if (group_members->len >= 2) {
      char *gid = f_note_create_group(self->note, group_members);
      g_free(gid);
    }
    g_ptr_array_unref(group_members);
  }
  g_ptr_array_unref(created);
  g_ptr_array_unref(copies);
  g_hash_table_unref(visiting);
  g_hash_table_unref(copy_regions);
  g_hash_table_unref(id_map);
  g_hash_table_unref(selected_ids);
  mark_changed(self);
  emit_selection(self);
}

void f_canvas_duplicate_selection(FCanvas *canvas) {
  if (canvas != NULL) {
    duplicate_selection(canvas);
  }
}

static gboolean on_key_pressed(GtkEventControllerKey *controller, guint keyval,
                               guint keycode, GdkModifierType state,
                               FCanvas *self) {
  bool ctrl = (state & GDK_CONTROL_MASK) != 0;
  bool shift = (state & GDK_SHIFT_MASK) != 0;
  if (keyval == GDK_KEY_space) {
    self->space_down = true;
    return FALSE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_n || keyval == GDK_KEY_N)) {
    FDocumentRegion *active = document_region(self);
    double x = active != NULL ? active->x + active->width + 96.0 : 0.0;
    double y = active != NULL ? active->y : 0.0;
    if (shift) {
      FPoint world = pointer_world(self, self->pointer_x, self->pointer_y);
      x = world.x;
      y = world.y;
    }
    f_canvas_create_document_region(self, x, y);
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_t || keyval == GDK_KEY_T)) {
    FPoint world = pointer_world(self, self->pointer_x, self->pointer_y);
    f_canvas_create_free_text(self, world.x, world.y);
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_l || keyval == GDK_KEY_L)) {
    if (shift) {
      f_canvas_align_active_region_y(self);
    } else {
      f_canvas_align_active_region_x(self);
    }
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_d || keyval == GDK_KEY_D)) {
    f_canvas_duplicate_active_document_region(self);
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 && keyval == GDK_KEY_Home) {
    f_canvas_fit_main_region(self);
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_f || keyval == GDK_KEY_F)) {
    if (shift) {
      f_canvas_fit_selection(self);
    } else {
      f_canvas_fit_all(self);
    }
    return TRUE;
  }
  if (ctrl && (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down)) {
    f_canvas_navigate_region(self,
                             keyval == GDK_KEY_Page_Down ? 1 : -1);
    return TRUE;
  }
  if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
    if (shift) {
      f_canvas_redo(self);
    } else {
      f_canvas_undo(self);
    }
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_y) {
    f_canvas_redo(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_v) {
    GdkClipboard *clipboard = gtk_widget_get_clipboard(self->drawing);
    g_signal_emit(self, signals[SIGNAL_PASTE], 0, clipboard);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_a) {
    f_canvas_select_all(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_d) {
    duplicate_selection(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_0) {
    f_viewport_zoom_at(&self->viewport,
                       f_point(self->viewport.size.width / 2,
                               self->viewport.size.height / 2),
                       1.0);
    g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
    reposition_active_editor(self);
    f_canvas_queue_draw(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_1) {
    f_canvas_fit_flow(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_2) {
    f_canvas_fit_all(self);
    return TRUE;
  }
  if (ctrl && keyval == GDK_KEY_3) {
    f_canvas_fit_selection(self);
    return TRUE;
  }
  if (ctrl && (state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_g || keyval == GDK_KEY_G)) {
    if (shift) {
      f_canvas_ungroup_selection(self);
    } else {
      f_canvas_group_selection(self);
    }
    return TRUE;
  }
  if (ctrl && shift && (keyval == GDK_KEY_g || keyval == GDK_KEY_G)) {
    self->show_grid = !self->show_grid;
    f_canvas_queue_draw(self);
    return TRUE;
  }
  if (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace) {
    f_canvas_delete_selection(self);
    return TRUE;
  }
  if (keyval == GDK_KEY_Escape) {
    f_canvas_clear_selection(self);
    return TRUE;
  }
  if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ||
      keyval == GDK_KEY_Up || keyval == GDK_KEY_Down) {
    double step = shift ? 10.0 : 1.0;
    double dx = keyval == GDK_KEY_Left ? -step : (keyval == GDK_KEY_Right ? step : 0);
    double dy = keyval == GDK_KEY_Up ? -step : (keyval == GDK_KEY_Down ? step : 0);
    move_selection(self, dx, dy);
    return TRUE;
  }
  return FALSE;
}

static gboolean on_editor_navigation_key_pressed(
    GtkEventControllerKey *controller, guint keyval, guint keycode,
    GdkModifierType state, FCanvas *self) {
  (void)controller;
  (void)keycode;
  if (!self->editor_active || (state & GDK_CONTROL_MASK) == 0) {
    return FALSE;
  }
  bool shift = (state & GDK_SHIFT_MASK) != 0;
  if (keyval == GDK_KEY_1) {
    f_canvas_fit_flow(self);
    return TRUE;
  }
  if (keyval == GDK_KEY_2) {
    f_canvas_fit_all(self);
    return TRUE;
  }
  if (keyval == GDK_KEY_3) {
    f_canvas_fit_selection(self);
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_n || keyval == GDK_KEY_N)) {
    FDocumentRegion *active = document_region(self);
    double x = active != NULL ? active->x + active->width + 96.0 : 0.0;
    double y = active != NULL ? active->y : 0.0;
    if (shift) {
      FPoint world = pointer_world(self, self->pointer_x, self->pointer_y);
      x = world.x;
      y = world.y;
    }
    f_canvas_create_document_region(self, x, y);
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_t || keyval == GDK_KEY_T)) {
    FPoint world = pointer_world(self, self->pointer_x, self->pointer_y);
    f_canvas_create_free_text(self, world.x, world.y);
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_l || keyval == GDK_KEY_L)) {
    if (shift) {
      f_canvas_align_active_region_y(self);
    } else {
      f_canvas_align_active_region_x(self);
    }
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_d || keyval == GDK_KEY_D)) {
    f_canvas_duplicate_active_document_region(self);
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 && keyval == GDK_KEY_Home) {
    f_canvas_fit_main_region(self);
    return TRUE;
  }
  if ((state & GDK_ALT_MASK) != 0 &&
      (keyval == GDK_KEY_f || keyval == GDK_KEY_F)) {
    if (shift) {
      f_canvas_fit_selection(self);
    } else {
      f_canvas_fit_all(self);
    }
    return TRUE;
  }
  if (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down) {
    f_canvas_navigate_region(self,
                             keyval == GDK_KEY_Page_Down ? 1 : -1);
    return TRUE;
  }
  if (keyval == GDK_KEY_c || keyval == GDK_KEY_C) {
    return f_editor_copy_selection(self->editor);
  }
  if (keyval == GDK_KEY_Home || keyval == GDK_KEY_End) {
    return f_editor_move_cursor_to_boundary(
        self->editor, keyval == GDK_KEY_End,
        (state & GDK_SHIFT_MASK) != 0);
  }
  return FALSE;
}

static void on_key_released(GtkEventControllerKey *controller, guint keyval,
                            guint keycode, GdkModifierType state,
                            FCanvas *self) {
  if (keyval == GDK_KEY_space) {
    self->space_down = false;
  }
}

/* ------------------------------------------------------------ public API */

FCanvas *f_canvas_new(void) {
  return g_object_new(F_TYPE_CANVAS, NULL);
}

void f_canvas_set_note(FCanvas *canvas, FNote *note) {
  commit_editor(canvas, true);
  g_clear_pointer(&canvas->last_edit_anchor_block_id, g_free);
  f_canvas_close_web(canvas);
  canvas->debug_printed = false;
  canvas->startup_reported = false;
  canvas->note = note;
  g_clear_pointer(&canvas->active_region_id, g_free);
  invalidate_region_layouts(canvas);
  if (note != NULL) {
    (void)document_region(canvas);
  }
  canvas->a11y_serial++;
  a11y_schedule(canvas);
  g_hash_table_remove_all(canvas->selected);
  g_ptr_array_set_size(canvas->undo, 0);
  g_ptr_array_set_size(canvas->redo, 0);
  canvas->layout_dirty = true;
  measure_cache_clear(canvas);
  rebuild_block_map(canvas);
  f_canvas_queue_draw(canvas);
  emit_selection(canvas);
}

FNote *f_canvas_get_note(FCanvas *canvas) {
  return canvas->note;
}

static size_t text_content_word_count(const FTextContent *content) {
  if (content == NULL || content->paragraphs == NULL) {
    return 0;
  }
  GString *text = g_string_new(NULL);
  for (guint i = 0; i < content->paragraphs->len; i++) {
    if (i > 0) {
      g_string_append_c(text, '\n');
    }
    char *paragraph =
        f_paragraph_plain_text(g_ptr_array_index(content->paragraphs, i));
    g_string_append(text, paragraph);
    g_free(paragraph);
  }
  size_t count = f_word_count(text->str);
  g_string_free(text, TRUE);
  return count;
}

size_t f_canvas_word_count(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL) {
    return 0;
  }
  if (canvas->editor_active && canvas->editing_id != NULL) {
    FBlock *block = lookup_block(canvas, canvas->editing_id);
    if (block != NULL && block->kind == F_BLOCK_TEXT) {
      size_t current_words = f_editor_word_count(canvas->editor);
      size_t base_words = canvas->editor_word_count_base;
      size_t original_words = canvas->editor_original_block_words;
      return base_words >= original_words
                 ? base_words - original_words + current_words
                 : current_words;
    }
  }
  return f_note_word_count(canvas->note);
}

void f_canvas_rebase_editor_word_count(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL || !canvas->editor_active ||
      canvas->editing_id == NULL) {
    return;
  }
  FBlock *block = lookup_block(canvas, canvas->editing_id);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return;
  }
  canvas->editor_word_count_base = f_note_word_count(canvas->note);
  canvas->editor_original_block_words =
      text_content_word_count(&block->content.text);
  g_signal_emit(canvas, signals[SIGNAL_CONTENT_PREVIEW_CHANGED], 0);
}

void f_canvas_set_theme(FCanvas *canvas, FTheme theme) {
  canvas->theme = theme;
  f_canvas_queue_draw(canvas);
}

void f_canvas_set_asset_resolver(FCanvas *canvas, FAssetResolver resolver,
                                gpointer user_data) {
  canvas->asset_resolver = resolver;
  canvas->asset_user_data = user_data;
  g_hash_table_remove_all(canvas->image_cache);
  g_queue_clear_full(canvas->image_order, g_free);
  canvas->image_bytes = 0;
  f_canvas_queue_draw(canvas);
}

void f_canvas_set_plugin_handlers(FCanvas *canvas, FPluginRenderFunc render,
                                 FPluginEventFunc event, gpointer user_data) {
  canvas->plugin_render = render;
  canvas->plugin_event = event;
  canvas->plugin_user_data = user_data;
  f_canvas_queue_draw(canvas);
}

void f_canvas_set_plugin_event_async(FCanvas *canvas,
                                     FPluginEventAsyncFunc event) {
  canvas->plugin_event_async = event;
}

void f_canvas_set_plugin_hit(FCanvas *canvas, FPluginHitFunc hit) {
  canvas->plugin_hit = hit;
}

void f_canvas_plugin_event_done(FCanvas *canvas, const char *block_id,
                               const char *state_json, const char *error) {
  if (canvas->note != NULL && state_json != NULL) {
    FBlock *block = f_note_block_by_id(canvas->note, block_id);
    json_object *parsed = json_tokener_parse(state_json);
    if (block != NULL && block->kind == F_BLOCK_PLUGIN && parsed != NULL) {
      push_undo(canvas);
      json_object_put(block->content.plugin.state);
      block->content.plugin.state = parsed;
      mark_changed(canvas);
    } else if (parsed != NULL) {
      json_object_put(parsed);
    }
  }
  if (error != NULL) {
    g_signal_emit(canvas, signals[SIGNAL_STATUS], 0, error);
  }
}

void f_canvas_set_grid(FCanvas *canvas, bool show) {
  canvas->show_grid = show;
  f_canvas_queue_draw(canvas);
}

bool f_canvas_grid(FCanvas *canvas) {
  return canvas->show_grid;
}

void f_canvas_set_snap(FCanvas *canvas, bool snap) {
  canvas->snap = snap;
}

double f_canvas_zoom(FCanvas *canvas) {
  return canvas->viewport.scale;
}

void f_canvas_set_zoom(FCanvas *canvas, double zoom) {
  frame_mark_activity(canvas, "zoom");
  commit_editor(canvas, true);
  canvas->auto_fit = false;
  f_viewport_zoom_at(&canvas->viewport,
                     f_point(canvas->viewport.size.width / 2,
                             canvas->viewport.size.height / 2),
                     zoom);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
}

void f_canvas_view(FCanvas *canvas, double *zoom, double *offset_x,
                   double *offset_y) {
  if (zoom != NULL) {
    *zoom = canvas->viewport.scale;
  }
  if (offset_x != NULL) {
    *offset_x = canvas->viewport.offset.x;
  }
  if (offset_y != NULL) {
    *offset_y = canvas->viewport.offset.y;
  }
}

void f_canvas_restore_view(FCanvas *canvas, double zoom, double offset_x,
                          double offset_y) {
  commit_editor(canvas, true);
  canvas->auto_fit = false;
  canvas->viewport.scale = f_viewport_clamp_scale(zoom);
  canvas->viewport.offset = f_point(offset_x, offset_y);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
}

static void sync_viewport_size(FCanvas *canvas) {
  if (canvas->drawing != NULL) {
    int width = gtk_widget_get_width(canvas->drawing);
    int height = gtk_widget_get_height(canvas->drawing);
    if (width > 0 && height > 0) {
      canvas->viewport.size = f_size((double)width, (double)height);
    }
  }
}

void f_canvas_fit_flow(FCanvas *canvas) {
  commit_editor(canvas, true);
  canvas->auto_fit = false;
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  FDocumentRegion *region = document_region(canvas);
  FRect rect = region == NULL
                   ? f_layout_flow_bbox(canvas->layout)
                   : document_region_rect(canvas, region);
  f_viewport_fit(&canvas->viewport, rect, 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
}

bool f_canvas_fit_region(FCanvas *canvas, const char *region_id) {
  if (canvas == NULL || canvas->note == NULL) {
    return false;
  }
  commit_editor(canvas, true);
  FDocumentRegion *region = document_region_by_id(canvas, region_id);
  if (region == NULL) {
    return false;
  }
  canvas->auto_fit = false;
  g_free(canvas->active_region_id);
  canvas->active_region_id = g_strdup(region->id);
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  f_viewport_fit(&canvas->viewport, document_region_rect(canvas, region),
                 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
  return true;
}

bool f_canvas_fit_active_region(FCanvas *canvas) {
  FDocumentRegion *region =
      canvas == NULL ? NULL : document_region(canvas);
  return region != NULL && f_canvas_fit_region(canvas, region->id);
}

bool f_canvas_fit_main_region(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL ||
      canvas->note->regions == NULL) {
    return false;
  }
  for (guint i = 0; i < canvas->note->regions->len; i++) {
    FDocumentRegion *region = g_ptr_array_index(canvas->note->regions, i);
    if (region != NULL && !region->has_raw) {
      return f_canvas_fit_region(canvas, region->id);
    }
  }
  return false;
}

bool f_canvas_navigate_region(FCanvas *canvas, int direction) {
  if (canvas == NULL || canvas->note == NULL ||
      canvas->note->regions == NULL || canvas->note->regions->len == 0 ||
      direction == 0) {
    return false;
  }
  int count = (int)canvas->note->regions->len;
  int active = -1;
  for (int i = 0; i < count; i++) {
    FDocumentRegion *region = g_ptr_array_index(canvas->note->regions, i);
    if (region != NULL && g_strcmp0(region->id, canvas->active_region_id) == 0) {
      active = i;
      break;
    }
  }
  int step = direction > 0 ? 1 : -1;
  for (int i = 1; i <= count; i++) {
    int index = active < 0 ? (step > 0 ? i - 1 : count - i)
                           : (active + step * i + count * i) % count;
    FDocumentRegion *region = g_ptr_array_index(canvas->note->regions, index);
    if (region != NULL && !region->has_raw) {
      return f_canvas_fit_region(canvas, region->id);
    }
  }
  return false;
}

bool f_canvas_fit_selection(FCanvas *canvas) {
  if (canvas == NULL || canvas->note == NULL) {
    return false;
  }
  commit_editor(canvas, true);
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  FRect bounds;
  if (!selection_bbox(canvas, &bounds)) {
    return false;
  }
  canvas->auto_fit = false;
  f_viewport_fit(&canvas->viewport, bounds, 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
  return true;
}

void f_canvas_fit_all(FCanvas *canvas) {
  commit_editor(canvas, true);
  canvas->auto_fit = false;
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  f_viewport_fit(&canvas->viewport, canvas->layout->bbox, 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  reposition_active_editor(canvas);
  f_canvas_queue_draw(canvas);
}

void f_canvas_schedule_fit_all(FCanvas *canvas) {
  canvas->pending_fit = true;
  canvas->auto_fit = true;
  f_canvas_queue_draw(canvas);
}

#ifdef FOLIO_HAVE_WEB
/* WebKit is loaded lazily on first use (dlopen via GModule) instead of being
 * a DT_NEEDED dependency: linking it directly maps ~36 MB of libraries even
 * for users who never open a web block. Headers are still needed at compile
 * time; if the library is absent at runtime, web blocks degrade to their
 * card (open_web reports the view unavailable). The module is deliberately
 * never unloaded while the process lives. */
typedef struct {
  WebKitWebView *(*web_view_new)(void);
  WebKitSettings *(*web_view_get_settings)(WebKitWebView *);
  void (*web_view_load_uri)(WebKitWebView *, const gchar *);
  void (*web_view_stop_loading)(WebKitWebView *);
  WebKitNetworkSession *(*web_view_get_network_session)(WebKitWebView *);
  WebKitWebsiteDataManager *(*network_session_get_website_data_manager)(
      WebKitNetworkSession *);
  void (*website_data_manager_clear)(WebKitWebsiteDataManager *, guint64, gint,
                                     GCancellable *, GAsyncReadyCallback,
                                     gpointer);
  void (*permission_request_deny)(WebKitPermissionRequest *);
  void (*policy_decision_ignore)(WebKitPolicyDecision *);
  gboolean (*response_is_mime_type_supported)(WebKitResponsePolicyDecision *);
  void (*settings_set_allow_file_access)(WebKitSettings *, gboolean);
  void (*settings_set_allow_universal_access)(WebKitSettings *, gboolean);
  void (*settings_set_enable_developer_extras)(WebKitSettings *, gboolean);
  void (*settings_set_enable_media_stream)(WebKitSettings *, gboolean);
  void (*settings_set_enable_webrtc)(WebKitSettings *, gboolean);
  void (*settings_set_javascript_can_access_clipboard)(WebKitSettings *,
                                                       gboolean);
  void (*settings_set_javascript_can_open_windows)(WebKitSettings *, gboolean);
  GType (*web_view_get_type)(void);
  GType (*response_policy_decision_get_type)(void);
} FWebKitApi;

static FWebKitApi wk_api;
static bool wk_loaded = false;
static bool wk_failed = false;

#define WK_WEB_VIEW(object)                                                    \
  ((WebKitWebView *)g_type_check_instance_cast(                                \
      (GTypeInstance *)(object), wk_api.web_view_get_type()))
#define WK_RESPONSE_POLICY_DECISION(object)                                    \
  ((WebKitResponsePolicyDecision *)g_type_check_instance_cast(                 \
      (GTypeInstance *)(object), wk_api.response_policy_decision_get_type()))

static bool ensure_webkit_loaded(void) {
  if (wk_loaded) {
    return true;
  }
  if (wk_failed) {
    return false;
  }
  GModule *module = g_module_open("libwebkitgtk-6.0.so.4", G_MODULE_BIND_LAZY);
  if (module == NULL) {
    wk_failed = true;
    g_debug("folio: libwebkitgtk-6.0 no disponible: %s",
            g_module_error() != NULL ? g_module_error() : "(sin detalle)");
    return false;
  }
#define WK_RESOLVE(field, symbol)                                              \
  if (!g_module_symbol(module, symbol, (gpointer *)&wk_api.field)) {           \
    g_module_close(module);                                                    \
    wk_failed = true;                                                          \
    g_debug("folio: falta %s en libwebkitgtk-6.0", symbol);                    \
    return false;                                                              \
  }
  WK_RESOLVE(web_view_new, "webkit_web_view_new")
  WK_RESOLVE(web_view_get_settings, "webkit_web_view_get_settings")
  WK_RESOLVE(web_view_load_uri, "webkit_web_view_load_uri")
  WK_RESOLVE(web_view_stop_loading, "webkit_web_view_stop_loading")
  WK_RESOLVE(web_view_get_network_session, "webkit_web_view_get_network_session")
  WK_RESOLVE(network_session_get_website_data_manager,
             "webkit_network_session_get_website_data_manager")
  WK_RESOLVE(website_data_manager_clear, "webkit_website_data_manager_clear")
  WK_RESOLVE(permission_request_deny, "webkit_permission_request_deny")
  WK_RESOLVE(policy_decision_ignore, "webkit_policy_decision_ignore")
  WK_RESOLVE(response_is_mime_type_supported,
             "webkit_response_policy_decision_is_mime_type_supported")
  WK_RESOLVE(settings_set_allow_file_access,
             "webkit_settings_set_allow_file_access_from_file_urls")
  WK_RESOLVE(settings_set_allow_universal_access,
             "webkit_settings_set_allow_universal_access_from_file_urls")
  WK_RESOLVE(settings_set_enable_developer_extras,
             "webkit_settings_set_enable_developer_extras")
  WK_RESOLVE(settings_set_enable_media_stream,
             "webkit_settings_set_enable_media_stream")
  WK_RESOLVE(settings_set_enable_webrtc, "webkit_settings_set_enable_webrtc")
  WK_RESOLVE(settings_set_javascript_can_access_clipboard,
             "webkit_settings_set_javascript_can_access_clipboard")
  WK_RESOLVE(settings_set_javascript_can_open_windows,
             "webkit_settings_set_javascript_can_open_windows_automatically")
  WK_RESOLVE(web_view_get_type, "webkit_web_view_get_type")
  WK_RESOLVE(response_policy_decision_get_type,
             "webkit_response_policy_decision_get_type")
#undef WK_RESOLVE
  wk_loaded = true;
  return true;
}

static void web_close_clicked(GtkButton *button, FCanvas *self) {
  f_canvas_close_web(self);
}

/* Remote content runs with no ambient authority: permissions are denied,
 * popups and unsupported downloads are ignored, local file access is off. */
static gboolean web_permission_request(WebKitWebView *view,
                                       WebKitPermissionRequest *request,
                                       gpointer user_data) {
  wk_api.permission_request_deny(request);
  return TRUE;
}

static gboolean web_decide_policy(WebKitWebView *view,
                                  WebKitPolicyDecision *decision,
                                  WebKitPolicyDecisionType type,
                                  gpointer user_data) {
  if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
    wk_api.policy_decision_ignore(decision);
    return TRUE;
  }
  if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
    WebKitResponsePolicyDecision *response =
        WK_RESPONSE_POLICY_DECISION(decision);
    if (!wk_api.response_is_mime_type_supported(response)) {
      wk_api.policy_decision_ignore(decision);
      return TRUE;
    }
  }
  return FALSE;
}

static void ensure_web_container(FCanvas *self) {
  if (self->web_container != NULL) {
    return;
  }
  self->web_container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_halign(self->web_container, GTK_ALIGN_START);
  gtk_widget_set_valign(self->web_container, GTK_ALIGN_START);
  gtk_widget_add_css_class(self->web_container, "frame");
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class(bar, "toolbar");
  self->web_label = gtk_label_new("");
  gtk_label_set_ellipsize(GTK_LABEL(self->web_label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_xalign(GTK_LABEL(self->web_label), 0);
  gtk_widget_set_hexpand(self->web_label, TRUE);
  gtk_box_append(GTK_BOX(bar), self->web_label);
  GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
  gtk_widget_add_css_class(close, "flat");
  g_signal_connect(close, "clicked", G_CALLBACK(web_close_clicked), self);
  gtk_box_append(GTK_BOX(bar), close);
  gtk_box_append(GTK_BOX(self->web_container), bar);
  if (ensure_webkit_loaded()) {
    self->web_view = (GtkWidget *)wk_api.web_view_new();
    WebKitSettings *settings =
        wk_api.web_view_get_settings(WK_WEB_VIEW(self->web_view));
    wk_api.settings_set_allow_file_access(settings, FALSE);
    wk_api.settings_set_allow_universal_access(settings, FALSE);
    wk_api.settings_set_enable_developer_extras(settings, FALSE);
    wk_api.settings_set_enable_media_stream(settings, FALSE);
    wk_api.settings_set_enable_webrtc(settings, FALSE);
    wk_api.settings_set_javascript_can_access_clipboard(settings, FALSE);
    wk_api.settings_set_javascript_can_open_windows(settings, FALSE);
    g_signal_connect(self->web_view, "permission-request",
                     G_CALLBACK(web_permission_request), self);
    g_signal_connect(self->web_view, "decide-policy",
                     G_CALLBACK(web_decide_policy), self);
    gtk_widget_set_vexpand(self->web_view, TRUE);
    gtk_box_append(GTK_BOX(self->web_container), self->web_view);
  } else {
    gtk_label_set_text(GTK_LABEL(self->web_label),
                       "WebKit no disponible en este sistema");
  }
  gtk_widget_set_visible(self->web_container, FALSE);
  gtk_overlay_add_overlay(GTK_OVERLAY(self->overlay), self->web_container);
}

bool f_canvas_open_web(FCanvas *canvas, const char *block_id) {
  FBlock *block = lookup_block(canvas, block_id);
  if (block == NULL || block->kind != F_BLOCK_WEB || block->content.web.url == NULL ||
      *block->content.web.url == '\0') {
    return false;
  }
  ensure_layout(canvas);
  FRect rect = f_layout_rect(canvas->layout, block_id);
  FPoint screen = f_viewport_screen_from_world(
      &canvas->viewport, f_point(rect.x, rect.y));
  ensure_web_container(canvas);
  gtk_widget_set_margin_start(canvas->web_container, (int)MAX(screen.x, 0));
  gtk_widget_set_margin_top(canvas->web_container, (int)MAX(screen.y, 0));
  gtk_widget_set_size_request(
      canvas->web_container,
      (int)MAX(rect.w * canvas->viewport.scale, 420.0),
      (int)MAX(rect.h * canvas->viewport.scale, 320.0));
  gtk_label_set_text(GTK_LABEL(canvas->web_label), block->content.web.url);
  if (canvas->web_view != NULL) {
    wk_api.web_view_load_uri(WK_WEB_VIEW(canvas->web_view),
                             block->content.web.url);
  }
  gtk_widget_set_visible(canvas->web_container, TRUE);
  g_debug("folio: vista web abierta para %s (%s)", block_id,
          block->content.web.url);
  g_free(canvas->web_block_id);
  canvas->web_block_id = g_strdup(block_id);
  return true;
}

void f_canvas_close_web(FCanvas *canvas) {
  if (canvas->web_container == NULL) {
    return;
  }
  if (canvas->web_view != NULL) {
    wk_api.web_view_stop_loading(WK_WEB_VIEW(canvas->web_view));
    WebKitNetworkSession *session =
        wk_api.web_view_get_network_session(WK_WEB_VIEW(canvas->web_view));
    WebKitWebsiteDataManager *manager =
        wk_api.network_session_get_website_data_manager(session);
    wk_api.website_data_manager_clear(manager, WEBKIT_WEBSITE_DATA_ALL, 0, NULL,
                                      NULL, NULL);
  }
  /* Destroy the view: hiding it would keep the web process and its memory
   * alive. The container is owned by the overlay, so unparenting releases it. */
  gtk_widget_unparent(canvas->web_container);
  canvas->web_container = NULL;
  canvas->web_view = NULL;
  canvas->web_label = NULL;
  g_clear_pointer(&canvas->web_block_id, g_free);
}

#else

bool f_canvas_open_web(FCanvas *canvas, const char *block_id) {
  (void)canvas;
  (void)block_id;
  return false;
}

void f_canvas_close_web(FCanvas *canvas) {
  (void)canvas;
}

#endif

void f_canvas_queue_draw(FCanvas *canvas) {
  if (canvas->drawing != NULL) {
    gtk_widget_queue_draw(canvas->drawing);
  }
}

FPoint f_canvas_widget_to_world(FCanvas *canvas, double x, double y) {
  return f_viewport_world_from_screen(&canvas->viewport, f_point(x, y));
}

/* --------------------------------------------------------- GObject glue */

static void f_canvas_dispose(GObject *object) {
  FCanvas *self = F_CANVAS(object);
  if (self->layout != NULL) {
    f_layout_free(self->layout);
    self->layout = NULL;
  }
  clear_editor_anchor_marks(self, false);
  g_clear_pointer(&self->block_map, g_hash_table_unref);
  g_clear_pointer(&self->selected, g_hash_table_unref);
  g_clear_pointer(&self->measure_cache, g_hash_table_unref);
  g_clear_pointer(&self->region_layouts, g_hash_table_unref);
  g_clear_pointer(&self->dirty_region_layouts, g_hash_table_unref);
  g_clear_pointer(&self->active_region_id, g_free);
  g_clear_pointer(&self->editor_anchor_marks, g_hash_table_unref);
  g_clear_pointer(&self->image_cache, g_hash_table_unref);
  if (self->image_order != NULL) {
    g_queue_free_full(self->image_order, g_free);
    self->image_order = NULL;
  }
  g_clear_pointer(&self->draw_order, g_array_unref);
  g_clear_pointer(&self->undo, g_ptr_array_unref);
  g_clear_pointer(&self->redo, g_ptr_array_unref);
  g_clear_pointer(&self->drag_origins, g_hash_table_unref);
  g_clear_pointer(&self->drag_rects, g_hash_table_unref);
  g_clear_pointer(&self->editing_id, g_free);
  g_clear_pointer(&self->last_edit_anchor_block_id, g_free);
  g_clear_pointer(&self->pre_edit_selection, g_ptr_array_unref);
  g_clear_pointer(&self->press_block, g_free);
  if (self->a11y_idle != 0) {
    g_source_remove(self->a11y_idle);
    self->a11y_idle = 0;
  }
  g_clear_pointer(&self->a11y_signature, g_free);
  if (self->editor != NULL) {
    f_editor_free(self->editor);
    self->editor = NULL;
  }
  G_OBJECT_CLASS(f_canvas_parent_class)->dispose(object);
}

static void f_canvas_class_init(FCanvasClass *klass) {
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = f_canvas_dispose;
  signals[SIGNAL_CHANGED] = g_signal_new(
      "changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 0);
  signals[SIGNAL_CONTENT_PREVIEW_CHANGED] = g_signal_new(
      "content-preview-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
      0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_SELECTION_CHANGED] = g_signal_new(
      "selection-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
      NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_VIEWPORT_CHANGED] = g_signal_new(
      "viewport-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
      NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_EDIT_DRAWING] = g_signal_new(
      "edit-drawing", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
      NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIGNAL_EDIT_TABLE] = g_signal_new(
      "edit-table", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
      NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIGNAL_PASTE] = g_signal_new(
      "paste", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 1, GDK_TYPE_CLIPBOARD);
  signals[SIGNAL_OPEN_WEB] = g_signal_new(
      "open-web", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
      NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIGNAL_OPEN_ASSET] = g_signal_new(
      "open-asset", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
      NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIGNAL_STATUS] = g_signal_new(
      "status", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_STRING);
}

/* --------------------------------------------------- accessibility mirror */

/* GTK4 has no public API for virtual accessible children, so the canvas
 * exposes one real list item per visible block in an input-transparent
 * overlay: screen readers get block-level objects instead of a single
 * drawing area. */
static char *describe_block(FBlock *block) {
  switch (block->kind) {
    case F_BLOCK_TEXT: {
      char *plain = f_block_plain_text(block);
      char *text = g_strdup(plain != NULL ? plain : "");
      g_strdelimit(text, "\n\r\t", ' ');
      char *result = g_strdup_printf("Texto: %.160s", text);
      g_free(text);
      g_free(plain);
      return result;
    }
    case F_BLOCK_TABLE:
      return g_strdup("Tabla");
    case F_BLOCK_IMAGE:
      return g_strdup_printf(
          "Imagen%s%s", block->content.image.alt != NULL ? ": " : "",
          block->content.image.alt != NULL ? block->content.image.alt : "");
    case F_BLOCK_FILE:
      return g_strdup_printf(
          "Archivo: %s",
          block->content.file.name != NULL ? block->content.file.name : "");
    case F_BLOCK_AUDIO:
      return g_strdup_printf(
          "Audio: %s",
          block->content.audio.title != NULL ? block->content.audio.title : "");
    case F_BLOCK_VIDEO:
      return g_strdup_printf(
          "Vídeo: %s",
          block->content.video.title != NULL ? block->content.video.title : "");
    case F_BLOCK_WEB:
      return g_strdup_printf(
          "Página web: %s",
          block->content.web.url != NULL ? block->content.web.url : "");
    case F_BLOCK_DRAWING:
      return g_strdup("Dibujo");
    case F_BLOCK_PLUGIN:
      return g_strdup_printf(
          "Plugin: %s",
          block->content.plugin.plugin != NULL ? block->content.plugin.plugin
                                               : "");
    case F_BLOCK_RAW:
    default:
      return g_strdup_printf("Bloque %s",
                             block->type != NULL ? block->type : "?");
  }
}

static void a11y_row_activated(GtkListBox *box, GtkListBoxRow *row,
                               FCanvas *self) {
  (void)box;
  const char *id = g_object_get_data(G_OBJECT(row), "block-id");
  if (id == NULL) {
    return;
  }
  g_hash_table_remove_all(self->selected);
  g_hash_table_add(self->selected, g_strdup(id));
  emit_selection(self);
  FBlock *block = lookup_block(self, id);
  if (block != NULL && block->kind == F_BLOCK_TEXT) {
    f_canvas_begin_edit(self, id);
  }
  f_canvas_queue_draw(self);
}

static void a11y_rebuild(FCanvas *self) {
  if (self->a11y_list == NULL) {
    return;
  }
  ensure_layout(self);
  char *signature = g_strdup_printf(
      "%u|%.3f|%.3f|%.3f|%u", self->a11y_serial, self->viewport.scale,
      self->viewport.offset.x, self->viewport.offset.y,
      self->layout != NULL ? self->layout->boxes->len : 0);
  if (g_strcmp0(signature, self->a11y_signature) == 0) {
    g_free(signature);
    return;
  }
  g_free(self->a11y_signature);
  self->a11y_signature = signature;
  GtkWidget *child = gtk_widget_get_first_child(self->a11y_list);
  while (child != NULL) {
    GtkWidget *next = gtk_widget_get_next_sibling(child);
    gtk_list_box_remove(GTK_LIST_BOX(self->a11y_list), child);
    child = next;
  }
  if (self->note == NULL || self->layout == NULL) {
    return;
  }
  FRect visible = f_viewport_visible_world(&self->viewport);
  guint rows = 0;
  for (guint i = 0; i < self->layout->boxes->len && rows < 200; i++) {
    FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
    FRect visible_rect = box->has_clip
                             ? canvas_rect_intersection(box->rect, box->clip)
                             : box->rect;
    if (!f_rect_intersects(visible_rect, visible)) {
      continue;
    }
    FBlock *block = lookup_block(self, box->id);
    if (block == NULL) {
      continue;
    }
    char *description = describe_block(block);
    GtkWidget *row = gtk_list_box_row_new();
    g_object_set_data_full(G_OBJECT(row), "block-id", g_strdup(block->id),
                           g_free);
    gtk_widget_set_can_target(row, FALSE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL, description,
                                   -1);
    GtkWidget *label = gtk_label_new(description);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
    gtk_list_box_append(GTK_LIST_BOX(self->a11y_list), row);
    g_free(description);
    rows++;
  }
}

static gboolean a11y_idle_cb(gpointer data) {
  FCanvas *self = data;
  self->a11y_idle = 0;
  a11y_rebuild(self);
  return G_SOURCE_REMOVE;
}

static void a11y_schedule(FCanvas *self) {
  if (self->a11y_idle == 0) {
    self->a11y_idle = g_idle_add(a11y_idle_cb, self);
  }
}

static void f_canvas_init(FCanvas *self) {
  self->theme = f_theme_for(false);
  self->viewport = f_viewport_new(f_size(1000, 700));
  self->layout_dirty = true;
  self->snap = true;
  self->selected = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  self->block_map = g_hash_table_new(g_str_hash, g_str_equal);
  self->measure_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                              g_free);
  self->region_layouts =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                            (GDestroyNotify)f_layout_free);
  self->dirty_region_layouts =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  self->editor_anchor_marks =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  self->image_cache = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
  self->image_order = g_queue_new();
  self->draw_order = g_array_new(FALSE, FALSE, sizeof(FDrawItem));
  self->undo = g_ptr_array_new_with_free_func((GDestroyNotify)f_note_free);
  self->redo = g_ptr_array_new_with_free_func((GDestroyNotify)f_note_free);
  self->drag_origins = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, (GDestroyNotify)placement_origin_free);
  self->drag_rects =
      g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

  self->drawing = gtk_drawing_area_new();
  gtk_widget_set_hexpand(self->drawing, TRUE);
  gtk_widget_set_vexpand(self->drawing, TRUE);
  gtk_widget_set_focusable(self->drawing, TRUE);
  gtk_accessible_update_property(
      GTK_ACCESSIBLE(self->drawing), GTK_ACCESSIBLE_PROPERTY_LABEL,
      "Lienzo de notas", -1);
  gtk_accessible_update_property(
      GTK_ACCESSIBLE(self->drawing), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
      "Flechas: mover la selección; Ctrl+0: ajustar; doble clic: editar",
      -1);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(self->drawing), draw_canvas,
                                self, NULL);
  self->overlay = gtk_overlay_new();
  gtk_widget_set_hexpand(self->overlay, TRUE);
  gtk_widget_set_vexpand(self->overlay, TRUE);
  gtk_box_append(GTK_BOX(self), self->overlay);
  gtk_overlay_set_child(GTK_OVERLAY(self->overlay), self->drawing);

  self->editor = f_editor_new(editor_done, self);
  f_editor_set_changed_callback(self->editor, editor_buffer_changed, self);
  f_editor_set_cursor_changed_callback(self->editor, editor_cursor_changed,
                                        self);
  f_editor_set_paste_callback(self->editor, editor_paste_requested, self);
  GtkWidget *editor_widget = f_editor_widget(self->editor);
  GtkWidget *editor_toolbar = f_editor_toolbar_widget(self->editor);
  gtk_widget_set_halign(editor_widget, GTK_ALIGN_START);
  gtk_widget_set_valign(editor_widget, GTK_ALIGN_START);
  gtk_widget_set_halign(editor_toolbar, GTK_ALIGN_START);
  gtk_widget_set_valign(editor_toolbar, GTK_ALIGN_START);
  gtk_widget_set_hexpand(editor_toolbar, FALSE);
  gtk_widget_set_vexpand(editor_toolbar, FALSE);
  gtk_overlay_add_overlay(GTK_OVERLAY(self->overlay), editor_widget);
  gtk_overlay_add_overlay(GTK_OVERLAY(self->overlay), editor_toolbar);
  gtk_widget_set_halign(editor_toolbar, GTK_ALIGN_START);
  gtk_widget_set_valign(editor_toolbar, GTK_ALIGN_START);

  self->a11y_list = gtk_list_box_new();
  gtk_widget_set_can_target(self->a11y_list, FALSE);
  gtk_widget_set_opacity(self->a11y_list, 0.0);
  gtk_accessible_update_property(GTK_ACCESSIBLE(self->a11y_list),
                                 GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 "Bloques de la nota", -1);
  g_signal_connect(self->a11y_list, "row-activated",
                   G_CALLBACK(a11y_row_activated), self);
  gtk_overlay_add_overlay(GTK_OVERLAY(self->overlay), self->a11y_list);

  GtkGesture *click = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
  g_signal_connect(click, "pressed", G_CALLBACK(click_pressed), self);
  g_signal_connect(click, "released", G_CALLBACK(click_released), self);
  gtk_widget_add_controller(self->drawing, GTK_EVENT_CONTROLLER(click));

  GtkGesture *drag = gtk_gesture_drag_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
  g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), self);
  g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), self);
  g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), self);
  gtk_widget_add_controller(self->drawing, GTK_EVENT_CONTROLLER(drag));

  GtkGesture *pan = gtk_gesture_drag_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pan), GDK_BUTTON_MIDDLE);
  g_signal_connect(pan, "drag-begin", G_CALLBACK(pan_begin), self);
  g_signal_connect(pan, "drag-update", G_CALLBACK(pan_update), self);
  g_signal_connect(pan, "drag-end", G_CALLBACK(pan_end), self);
  gtk_widget_add_controller(self->drawing, GTK_EVENT_CONTROLLER(pan));

  GtkEventController *motion = gtk_event_controller_motion_new();
  g_signal_connect(motion, "motion", G_CALLBACK(on_motion), self);
  gtk_widget_add_controller(self->drawing, motion);

  GtkEventController *scroll =
      gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), self);
  gtk_widget_add_controller(self->drawing, scroll);

  GtkEventController *keys = gtk_event_controller_key_new();
  g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
  g_signal_connect(keys, "key-released", G_CALLBACK(on_key_released), self);
  gtk_widget_add_controller(self->drawing, keys);

  GtkEventController *editor_keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(editor_keys, GTK_PHASE_CAPTURE);
  g_signal_connect(editor_keys, "key-pressed",
                   G_CALLBACK(on_editor_navigation_key_pressed), self);
  gtk_widget_add_controller(GTK_WIDGET(self), editor_keys);
}
