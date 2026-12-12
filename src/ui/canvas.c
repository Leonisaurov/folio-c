#include "canvas.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <string.h>

#include "core/id.h"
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
  bool layout_dirty;
  bool show_grid;
  bool snap;

  GHashTable *selected;      /* id -> id (key owned) */
  GHashTable *block_map;     /* id -> FBlock* (borrowed) */
  GHashTable *measure_cache; /* "id|width" -> double* */
  GHashTable *image_cache;   /* path -> GdkPixbuf* */
  GQueue *image_order;
  gsize image_bytes;
  GArray *draw_order;        /* FDrawItem */

  GPtrArray *undo; /* FNote* */
  GPtrArray *redo; /* FNote* */

  char *editing_id;
  bool editor_active;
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
  bool resize_group;
  char *press_block;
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
static void rebuild_block_map(FCanvas *self);
static void push_undo(FCanvas *self);
static void a11y_schedule(FCanvas *self);
static FGroup *selected_single_group(FCanvas *self);
static bool selection_bbox(FCanvas *self, FRect *out);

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
    PangoContext *context = gtk_widget_get_pango_context(self->drawing);
    double height = f_text_measure(context, &block->content.text, width - 16.0);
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

static FDocumentRegion *document_region(FCanvas *self) {
  if (self->note == NULL || self->note->regions == NULL ||
      self->note->regions->len != 1) {
    return NULL;
  }
  FDocumentRegion *region = g_ptr_array_index(self->note->regions, 0);
  return region == NULL || region->has_raw ? NULL : region;
}

static FDocumentRegion *ensure_document_region(FCanvas *self) {
  if (self->note == NULL || self->note->regions == NULL ||
      self->note->regions->len > 1) {
    return NULL;
  }
  FDocumentRegion *region = NULL;
  if (self->note->regions->len == 0) {
    region = f_document_region_new(
        0.0, 0.0, MAX(self->note->layout.flow_width, 80.0) + 48.0);
    g_ptr_array_add(self->note->regions, region);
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

static FRect document_region_rect(FCanvas *self,
                                  const FDocumentRegion *region) {
  double insets = region->margin_top + region->margin_bottom +
                  region->padding_top + region->padding_bottom;
  double height = region->auto_height
                      ? insets + (self->layout != NULL
                                      ? self->layout->flow_height
                                      : 0.0)
                      : region->height;
  height = MAX(height, 96.0);
  return f_rect(region->x, region->y, region->width, height);
}

static void ensure_layout(FCanvas *self) {
  if (!self->layout_dirty && self->layout != NULL) {
    return;
  }
  if (self->layout != NULL) {
    f_layout_free(self->layout);
  }
  FFlowOptions options = f_flow_options_default();
  FDocumentRegion *region = document_region(self);
  if (region != NULL) {
    options.left = region->x + region->margin_left + region->padding_left;
    options.top = region->y + region->margin_top + region->padding_top;
    options.flow_width = MAX(
        region->width - region->margin_left - region->margin_right -
            region->padding_left - region->padding_right,
        80.0);
  }
  self->layout = f_layout_note_with(self->note, options, measure_block, self);
  if (region != NULL) {
    FRect region_rect = document_region_rect(self, region);
    self->layout->bbox = self->layout->boxes->len == 0
                             ? region_rect
                             : f_rect_union(self->layout->bbox, region_rect);
  }
  self->layout_dirty = false;
  rebuild_draw_order(self);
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
  rgb(cr, self->theme.border);
  cairo_set_line_width(cr, 1.0 / self->viewport.scale);
  cairo_stroke(cr);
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
  f_text_draw(cr, &block->content.text, rect.x + 8, rect.y + 5, rect.w - 16);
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
    FRect rect = f_layout_rect(self->layout, key);
    if (rect.w <= 0 && rect.h <= 0) {
      continue;
    }
    FRect outline = f_rect(rect.x - 2, rect.y - 2, rect.w + 4, rect.h + 4);
    rounded_rect(cr, outline, 6);
    rgb(cr, self->theme.accent);
    cairo_set_line_width(cr, line_width);
    cairo_stroke(cr);
    FBlock *block = lookup_block(self, key);
    if (single && block != NULL && block->placement.kind == F_PLACEMENT_FREE) {
      double handle = 8.0 / self->viewport.scale;
      cairo_rectangle(cr, f_rect_right(rect) - handle / 2,
                      f_rect_bottom(rect) - handle / 2, handle, handle);
      cairo_fill(cr);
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

/* Optional per-frame timing log (FOLIO_FRAME_LOG=path): one line per drawn
 * frame with start time, total draw time, layout time and visible/total
 * block counts. Draw time is CPU time to layout+paint into the cairo
 * context; presentation/compositing time is not measurable from here. */
static FILE *frame_log_file(void) {
  static FILE *file = NULL;
  static bool tried = false;
  if (!tried) {
    tried = true;
    const char *path = g_getenv("FOLIO_FRAME_LOG");
    if (path != NULL) {
      file = fopen(path, "w");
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
  FDocumentRegion *region = document_region(self);
  if (region != NULL) {
    FRect region_rect = document_region_rect(self, region);
    if (f_rect_intersects(region_rect, visible)) {
      draw_document_region(self, cr, region_rect, region);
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
    if (!f_rect_intersects(box->rect, visible)) {
      continue;
    }
    visible_count++;
    FBlock *block = lookup_block(self, box->id);
    if (block != NULL) {
      draw_block(self, cr, block, box->rect);
    }
  }
  draw_selection(self, cr);
  cairo_restore(cr);
  a11y_schedule(self);
  if (frame_log_file() != NULL) {
    gint64 now = g_get_monotonic_time();
    fprintf(frame_log_file(), "frame %lld %lld %lld %d %u\n",
            (long long)frame_start, (long long)(now - frame_start),
            (long long)(layout_done - frame_start), visible_count,
            self->layout->boxes->len);
    fflush(frame_log_file());
  }
}

/* -------------------------------------------------------------- editing */

static void commit_editor(FCanvas *self, bool commit) {
  if (!self->editor_active) {
    return;
  }
  char *edited_id = g_strdup(self->editing_id);
  bool was_direct = self->edit_direct;
  GPtrArray *saved_selection = self->pre_edit_selection;
  self->pre_edit_selection = NULL;
  self->editor_active = false;
  FBlock *block = lookup_block(self, edited_id);
  bool edited_exists = block != NULL;
  if (commit && block != NULL) {
    FTextContent *content = f_editor_collect(self->editor);
    if (content != NULL) {
      push_undo(self);
      f_text_content_free(&block->content.text);
      block->content.text = *content;
      g_free(content);
      mark_changed(self);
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
  gtk_widget_set_visible(f_editor_widget(self->editor), FALSE);
  f_canvas_queue_draw(self);
}

static void editor_done(FEditor *editor, gpointer user_data, bool commit,
                        bool via_key) {
  (void)editor;
  FCanvas *self = user_data;
  commit_editor(self, commit);
  if (via_key) {
    gtk_widget_grab_focus(self->drawing);
  }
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
  /* Save the selection before touching it (restored on classic cancel);
   * the commit above already released the previous edit's saved copy. */
  if (canvas->pre_edit_selection != NULL) {
    g_ptr_array_unref(canvas->pre_edit_selection);
  }
  canvas->pre_edit_selection = f_canvas_selected_ids(canvas);
  ensure_layout(canvas);
  FRect rect = f_layout_rect(canvas->layout, block_id);
  FPoint screen = f_viewport_screen_from_world(
      &canvas->viewport, f_point(rect.x, rect.y));
  GtkWidget *widget = f_editor_widget(canvas->editor);
  gtk_widget_set_margin_start(widget, (int)MAX(screen.x, 0));
  int toolbar_height = f_editor_toolbar_height(canvas->editor);
  gtk_widget_set_margin_top(widget,
                            MAX((int)screen.y - toolbar_height, 0));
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
  measure_cache_clear(self);
  rebuild_block_map(self);
  f_canvas_queue_draw(self);
  g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

void f_canvas_note_modified(FCanvas *canvas) {
  canvas->a11y_serial++;
  a11y_schedule(canvas);
  canvas->layout_dirty = true;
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
  FDocumentRegion *region = document_region(canvas);
  if (region != NULL && block->placement.kind == F_PLACEMENT_FLOW &&
      f_note_region_for_block(canvas->note, block->id) == NULL) {
    g_ptr_array_add(region->block_ids, g_strdup(block->id));
  }
  f_canvas_select(canvas, block->id);
  mark_changed(canvas);
}

void f_canvas_delete_selection(FCanvas *canvas) {
  if (canvas->note == NULL || g_hash_table_size(canvas->selected) == 0) {
    return;
  }
  push_undo(canvas);
  for (gint i = (gint)canvas->note->blocks->len - 1; i >= 0; i--) {
    FBlock *block = g_ptr_array_index(canvas->note->blocks, (guint)i);
    if (is_selected(canvas, block->id)) {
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
      delta == 0.0 || canvas->note->regions == NULL ||
      canvas->note->regions->len > 1) {
    return false;
  }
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
  region->width = width;
  insets = region->margin_left + region->margin_right + region->padding_left +
           region->padding_right;
  canvas->note->layout.flow_width = MAX(width - insets, 80.0);
  mark_changed(canvas);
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

static void collect_other_rects(FCanvas *self, FRect *out, guint *count) {
  guint capacity = self->layout->boxes->len;
  guint n = 0;
  for (guint i = 0; i < capacity; i++) {
    FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
    if (!is_selected(self, box->id)) {
      out[n++] = box->rect;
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
      !is_selected(self, box->id) ||
      box->free == false) {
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
      (self->press_state &
       (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK)) == 0 &&
      !self->resizing) {
    ensure_layout(self);
    FPoint world = pointer_world(self, x, y);
    FBlockBox *hit =
        self->layout != NULL ? f_layout_hit_test(self->layout, world) : NULL;
    if (hit != NULL) {
      FBlock *block = lookup_block(self, hit->id);
      if (block != NULL && block->kind == F_BLOCK_TEXT &&
          block->placement.kind == F_PLACEMENT_FLOW) {
        begin_edit_internal(self, block->id, true, true, x, y);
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
        if (!has_flow_block || (region != NULL && nearest_text == NULL)) {
          FBlock *block = f_block_text("");
          f_canvas_add_block(self, block);
          /* block is owned by the note now; its id stays valid. */
          f_canvas_begin_edit_direct(self, block->id);
        } else if (nearest_text != NULL &&
                   (region != NULL || nearest_dist <= threshold)) {
          begin_edit_internal(self, nearest_text->id, true, true, x, y);
        }
      }
    }
  }
  /* A simple click (no drag) leaves press_block set; clear it so the next
   * drag-begin does not mistake it for a live press of this drag. */
  if (!self->dragging) {
    g_clear_pointer(&self->press_block, g_free);
    self->resizing = false;
  }
}

static void click_pressed(GtkGestureClick *gesture, int n_press, double x,
                          double y, FCanvas *self) {
  self->pointer_x = x;
  self->pointer_y = y;
  self->press_moved = false;
  self->press_committed_editor = self->editor_active;
  self->press_state =
      gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
  gtk_widget_grab_focus(self->drawing);
  if (self->editor_active) {
    commit_editor(self, true);
  }
  ensure_layout(self);
  FPoint world = pointer_world(self, x, y);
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
  self->panning = true;
  self->pan_origin_x = self->viewport.offset.x;
  self->pan_origin_y = self->viewport.offset.y;
}

static void pan_update(GtkGestureDrag *gesture, double offset_x,
                       double offset_y, FCanvas *self) {
  if (!self->panning) {
    return;
  }
  if (fabs(offset_x) > 2.0 || fabs(offset_y) > 2.0) {
    self->press_moved = true;
  }
  self->viewport.offset.x = self->pan_origin_x - offset_x / self->viewport.scale;
  self->viewport.offset.y = self->pan_origin_y - offset_y / self->viewport.scale;
  g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  f_canvas_queue_draw(self);
}

static void pan_end(GtkGestureDrag *gesture, double offset_x, double offset_y,
                    FCanvas *self) {
  self->panning = false;
}

static void drag_begin(GtkGestureDrag *gesture, double start_x, double start_y,
                       FCanvas *self) {
  if (self->marquee) {
    return;
  }
  /* A live press from click_pressed counts only when it matches this drag
   * start (same block, same point). A stale press_block left by an earlier
   * simple click must not suppress deriving this press. */
  bool need_derive = self->press_block == NULL;
  if (!need_derive && !self->marquee) {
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
    *origin = f_placement_copy(&block->placement);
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
    }
    self->layout_dirty = true;
    f_canvas_queue_draw(self);
    return;
  }
  if (self->resizing && self->press_block != NULL) {
    FPlacement *origin = g_hash_table_lookup(self->drag_origins,
                                             self->press_block);
    FBlock *block = lookup_block(self, self->press_block);
    if (origin != NULL && block != NULL &&
        block->placement.kind == F_PLACEMENT_FREE) {
      block->placement.w = MAX(MIN_FREE_W, origin->w + dx);
      block->placement.h = MAX(MIN_FREE_H, origin->h + dy);
      self->layout_dirty = true;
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
  }
  g_free(others);
  self->layout_dirty = true;
  f_canvas_queue_draw(self);
}

static void drag_end(GtkGestureDrag *gesture, double offset_x, double offset_y,
                     FCanvas *self) {
  if (self->marquee) {
    self->marquee = false;
    if (self->marquee_rect.w > 2 || self->marquee_rect.h > 2) {
      ensure_layout(self);
      for (guint i = 0; i < self->layout->boxes->len; i++) {
        FBlockBox *box = g_ptr_array_index(self->layout->boxes, i);
        if (f_rect_intersects(box->rect, self->marquee_rect)) {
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
    measure_cache_clear(self);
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
    double factor = pow(1.12, -dy);
    f_viewport_zoom_at(&self->viewport,
                       f_point(self->pointer_x, self->pointer_y),
                       self->viewport.scale * factor);
  } else {
    f_viewport_pan(&self->viewport, dx * 60.0, dy * 60.0);
  }
  g_signal_emit(self, signals[SIGNAL_VIEWPORT_CHANGED], 0);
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

static void duplicate_selection(FCanvas *self) {
  if (g_hash_table_size(self->selected) == 0) {
    return;
  }
  /* Duplicating a whole group mirrors it as a new independent group (new
   * ids, same relative offsets); partial duplicates stay ungrouped. */
  bool mirror_group = selected_single_group(self) != NULL;
  push_undo(self);
  GPtrArray *created = g_ptr_array_new_with_free_func(g_free);
  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init(&iter, self->selected);
  while (g_hash_table_iter_next(&iter, &key, NULL)) {
    FBlock *block = lookup_block(self, key);
    if (block == NULL) {
      continue;
    }
    FBlock *copy = f_block_copy(block);
    g_free(copy->id);
    copy->id = f_id_new();
    if (copy->placement.kind == F_PLACEMENT_FREE) {
      copy->placement.x += 24;
      copy->placement.y += 24;
    }
    g_ptr_array_add(self->note->blocks, copy);
    g_ptr_array_add(created, g_strdup(copy->id));
  }
  g_hash_table_remove_all(self->selected);
  for (guint i = 0; i < created->len; i++) {
    g_hash_table_add(self->selected, g_strdup(g_ptr_array_index(created, i)));
  }
  if (mirror_group && created->len >= 2) {
    char *gid = f_note_create_group(self->note, created);
    g_free(gid);
  }
  g_ptr_array_unref(created);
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
    g_signal_emit(self, signals[SIGNAL_PASTE], 0);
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
  f_canvas_close_web(canvas);
  canvas->debug_printed = false;
  canvas->startup_reported = false;
  canvas->note = note;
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
  canvas->auto_fit = false;
  f_viewport_zoom_at(&canvas->viewport,
                     f_point(canvas->viewport.size.width / 2,
                             canvas->viewport.size.height / 2),
                     zoom);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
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
  canvas->auto_fit = false;
  canvas->viewport.scale = f_viewport_clamp_scale(zoom);
  canvas->viewport.offset = f_point(offset_x, offset_y);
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
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  FDocumentRegion *region = document_region(canvas);
  FRect rect = region == NULL
                   ? f_layout_flow_bbox(canvas->layout)
                   : document_region_rect(canvas, region);
  f_viewport_fit(&canvas->viewport, rect, 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
  f_canvas_queue_draw(canvas);
}

void f_canvas_fit_all(FCanvas *canvas) {
  sync_viewport_size(canvas);
  ensure_layout(canvas);
  f_viewport_fit(&canvas->viewport, canvas->layout->bbox, 48.0);
  g_signal_emit(canvas, signals[SIGNAL_VIEWPORT_CHANGED], 0);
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
  g_clear_pointer(&self->block_map, g_hash_table_unref);
  g_clear_pointer(&self->selected, g_hash_table_unref);
  g_clear_pointer(&self->measure_cache, g_hash_table_unref);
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
      G_TYPE_NONE, 0);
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
    if (!f_rect_intersects(box->rect, visible)) {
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
  GtkWidget *editor_widget = f_editor_widget(self->editor);
  gtk_widget_set_halign(editor_widget, GTK_ALIGN_START);
  gtk_widget_set_valign(editor_widget, GTK_ALIGN_START);
  gtk_overlay_add_overlay(GTK_OVERLAY(self->overlay), editor_widget);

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
}
