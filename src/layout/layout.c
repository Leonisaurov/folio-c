#include "layout.h"

#include <math.h>
#include <string.h>

#include "core/model.h"
#include "container_layout.h"

FPoint f_point(double x, double y) {
  FPoint point = {x, y};
  return point;
}

FSize f_size(double width, double height) {
  FSize size = {width, height};
  return size;
}

FRect f_rect(double x, double y, double w, double h) {
  FRect rect = {x, y, w, h};
  return rect;
}

double f_rect_right(FRect rect) { return rect.x + rect.w; }

double f_rect_bottom(FRect rect) { return rect.y + rect.h; }

FPoint f_rect_center(FRect rect) {
  return f_point(rect.x + rect.w / 2.0, rect.y + rect.h / 2.0);
}

bool f_rect_contains(FRect rect, FPoint point) {
  return point.x >= rect.x && point.y >= rect.y && point.x <= f_rect_right(rect) &&
         point.y <= f_rect_bottom(rect);
}

bool f_rect_intersects(FRect rect, FRect other) {
  return rect.x < f_rect_right(other) && f_rect_right(rect) > other.x &&
         rect.y < f_rect_bottom(other) && f_rect_bottom(rect) > other.y;
}

FRect f_rect_union(FRect rect, FRect other) {
  double x = MIN(rect.x, other.x);
  double y = MIN(rect.y, other.y);
  double right = MAX(f_rect_right(rect), f_rect_right(other));
  double bottom = MAX(f_rect_bottom(rect), f_rect_bottom(other));
  return f_rect(x, y, right - x, bottom - y);
}

static FRect rect_intersection(FRect rect, FRect other) {
  double left = MAX(rect.x, other.x);
  double top = MAX(rect.y, other.y);
  double right = MIN(f_rect_right(rect), f_rect_right(other));
  double bottom = MIN(f_rect_bottom(rect), f_rect_bottom(other));
  return f_rect(left, top, MAX(0.0, right - left),
                MAX(0.0, bottom - top));
}

FRect f_rect_translated(FRect rect, double dx, double dy) {
  return f_rect(rect.x + dx, rect.y + dy, rect.w, rect.h);
}

FRect f_rect_inset(FRect rect, double amount) {
  return f_rect(rect.x + amount, rect.y + amount,
                MAX(rect.w - amount * 2.0, 0.0),
                MAX(rect.h - amount * 2.0, 0.0));
}

/* ------------------------------------------------------------- viewport */

FViewport f_viewport_new(FSize size) {
  FViewport viewport = {1.0, {0, 0}, size};
  return viewport;
}

double f_viewport_clamp_scale(double scale) {
  if (isnan(scale) || scale <= 0) {
    return 1.0;
  }
  return CLAMP(scale, F_LAYOUT_MIN_ZOOM, F_LAYOUT_MAX_ZOOM);
}

FPoint f_viewport_screen_from_world(const FViewport *viewport, FPoint point) {
  return f_point((point.x - viewport->offset.x) * viewport->scale,
                 (point.y - viewport->offset.y) * viewport->scale);
}

FPoint f_viewport_world_from_screen(const FViewport *viewport, FPoint point) {
  return f_point(point.x / viewport->scale + viewport->offset.x,
                 point.y / viewport->scale + viewport->offset.y);
}

FRect f_viewport_visible_world(const FViewport *viewport) {
  FPoint top_left = f_viewport_world_from_screen(viewport, f_point(0, 0));
  return f_rect(top_left.x, top_left.y, viewport->size.width / viewport->scale,
                viewport->size.height / viewport->scale);
}

void f_viewport_zoom_at(FViewport *viewport, FPoint screen_point,
                        double new_scale) {
  FPoint anchor = f_viewport_world_from_screen(viewport, screen_point);
  viewport->scale = f_viewport_clamp_scale(new_scale);
  viewport->offset = f_point(anchor.x - screen_point.x / viewport->scale,
                             anchor.y - screen_point.y / viewport->scale);
}

void f_viewport_pan(FViewport *viewport, double dx_screen, double dy_screen) {
  viewport->offset.x -= dx_screen / viewport->scale;
  viewport->offset.y -= dy_screen / viewport->scale;
}

void f_viewport_fit(FViewport *viewport, FRect rect, double padding) {
  if (rect.w <= 0 || rect.h <= 0) {
    return;
  }
  double available_w = MAX(viewport->size.width - padding * 2.0, 1.0);
  double available_h = MAX(viewport->size.height - padding * 2.0, 1.0);
  double scale = MIN(available_w / rect.w, available_h / rect.h);
  viewport->scale = f_viewport_clamp_scale(MIN(scale, 1.0));
  FPoint center = f_rect_center(rect);
  viewport->offset =
      f_point(center.x - viewport->size.width / (2.0 * viewport->scale),
              center.y - viewport->size.height / (2.0 * viewport->scale));
}

/* --------------------------------------------------------- spatial grid */

typedef struct {
  GArray *indices;
} FGridCell;

struct FSpatialGrid {
  double cell_size;
  GHashTable *cells; /* int64 key -> FGridCell* */
  GArray *overflow_indices; /* Rectangles spanning too many cells. */
  GArray *all_indices;      /* Fallback for huge query rectangles. */
};

static gint64 grid_key(int32_t cx, int32_t cy) {
  guint64 key = ((guint64)(guint32)cx << 32) | (guint64)(guint32)cy;
  return (gint64)key;
}

static int32_t grid_coord(double value, double cell_size) {
  double scaled = floor(value / cell_size);
  if (scaled <= (double)G_MININT32) {
    return G_MININT32;
  }
  if (scaled >= (double)G_MAXINT32) {
    return G_MAXINT32;
  }
  return (int32_t)scaled;
}

static void grid_cell_free(FGridCell *cell) {
  g_array_unref(cell->indices);
  g_free(cell);
}

static bool grid_span_too_large(int32_t x0, int32_t y0, int32_t x1,
                                int32_t y1) {
  int64_t columns = (int64_t)x1 - (int64_t)x0 + 1;
  int64_t rows = (int64_t)y1 - (int64_t)y0 + 1;
  return columns <= 0 || rows <= 0 || columns > 4096 || rows > 4096 ||
         columns > 4096 / rows;
}

FSpatialGrid *f_spatial_grid_new(double cell_size) {
  FSpatialGrid *grid = g_new0(FSpatialGrid, 1);
  grid->cell_size = cell_size > 1.0 ? cell_size : 512.0;
  grid->cells = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free,
                                     (GDestroyNotify)grid_cell_free);
  grid->overflow_indices = g_array_new(FALSE, FALSE, sizeof(guint));
  grid->all_indices = g_array_new(FALSE, FALSE, sizeof(guint));
  return grid;
}

void f_spatial_grid_insert(FSpatialGrid *grid, guint index, FRect rect) {
  if (grid == NULL) {
    return;
  }
  if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.w) ||
      !isfinite(rect.h) || rect.w < 0.0 || rect.h < 0.0 ||
      !isfinite(f_rect_right(rect)) || !isfinite(f_rect_bottom(rect))) {
    return;
  }
  g_array_append_val(grid->all_indices, index);
  int32_t x0 = grid_coord(rect.x, grid->cell_size);
  int32_t y0 = grid_coord(rect.y, grid->cell_size);
  int32_t x1 = grid_coord(f_rect_right(rect), grid->cell_size);
  int32_t y1 = grid_coord(f_rect_bottom(rect), grid->cell_size);
  if (grid_span_too_large(x0, y0, x1, y1)) {
    g_array_append_val(grid->overflow_indices, index);
    return;
  }
  for (int64_t cx = x0; cx <= (int64_t)x1; cx++) {
    for (int64_t cy = y0; cy <= (int64_t)y1; cy++) {
      gint64 key = grid_key((int32_t)cx, (int32_t)cy);
      FGridCell *cell = g_hash_table_lookup(grid->cells, &key);
      if (cell == NULL) {
        cell = g_new0(FGridCell, 1);
        cell->indices = g_array_new(FALSE, FALSE, sizeof(guint));
        gint64 *stored = g_new(gint64, 1);
        *stored = key;
        g_hash_table_insert(grid->cells, stored, cell);
      }
      g_array_append_val(cell->indices, index);
    }
  }
}

void f_spatial_grid_query(const FSpatialGrid *grid, FRect rect,
                          GArray *out_indices) {
  if (grid == NULL) {
    return;
  }
  if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.w) ||
      !isfinite(rect.h) || rect.w < 0.0 || rect.h < 0.0 ||
      !isfinite(f_rect_right(rect)) || !isfinite(f_rect_bottom(rect))) {
    return;
  }
  int32_t x0 = grid_coord(rect.x, grid->cell_size);
  int32_t y0 = grid_coord(rect.y, grid->cell_size);
  int32_t x1 = grid_coord(f_rect_right(rect), grid->cell_size);
  int32_t y1 = grid_coord(f_rect_bottom(rect), grid->cell_size);
  if (grid_span_too_large(x0, y0, x1, y1)) {
    for (guint i = 0; i < grid->all_indices->len; i++) {
      guint index = g_array_index(grid->all_indices, guint, i);
      g_array_append_val(out_indices, index);
    }
    return;
  }
  for (int64_t cx = x0; cx <= (int64_t)x1; cx++) {
    for (int64_t cy = y0; cy <= (int64_t)y1; cy++) {
      gint64 key = grid_key((int32_t)cx, (int32_t)cy);
      FGridCell *cell = g_hash_table_lookup(grid->cells, &key);
      if (cell == NULL) {
        continue;
      }
      for (guint i = 0; i < cell->indices->len; i++) {
        guint index = g_array_index(cell->indices, guint, i);
        g_array_append_val(out_indices, index);
      }
    }
  }
  for (guint i = 0; i < grid->overflow_indices->len; i++) {
    guint index = g_array_index(grid->overflow_indices, guint, i);
    g_array_append_val(out_indices, index);
  }
}

void f_spatial_grid_clear(FSpatialGrid *grid) {
  if (grid != NULL) {
    g_hash_table_remove_all(grid->cells);
    g_array_set_size(grid->overflow_indices, 0);
    g_array_set_size(grid->all_indices, 0);
  }
}

void f_spatial_grid_free(FSpatialGrid *grid) {
  if (grid == NULL) {
    return;
  }
  g_hash_table_unref(grid->cells);
  g_array_unref(grid->overflow_indices);
  g_array_unref(grid->all_indices);
  g_free(grid);
}

/* ---------------------------------------------------------------- layout */

void f_block_box_free(FBlockBox *box) {
  if (box == NULL) {
    return;
  }
  g_free(box->id);
  g_free(box);
}

FFlowOptions f_flow_options_default(void) {
  FFlowOptions options = {F_LAYOUT_DEFAULT_GAP, 0, 0, 0, NULL, NULL};
  return options;
}

static bool block_is_anchored_float(const FBlock *block) {
  return block != NULL && block->has_composition &&
         block->composition.has_anchor &&
         (block->composition.mode == F_COMPOSITION_FLOAT_LEFT ||
          block->composition.mode == F_COMPOSITION_FLOAT_RIGHT) &&
         block->placement.kind == F_PLACEMENT_FLOW;
}

static bool block_is_anchored_full_width(const FBlock *block) {
  return block != NULL && block->has_composition &&
         block->composition.has_anchor &&
         block->composition.mode == F_COMPOSITION_FULL_WIDTH &&
         block->placement.kind == F_PLACEMENT_FLOW;
}

double f_composition_object_width(const FBlock *block, double flow_width) {
  double width = block->composition.width;
  if (!isfinite(width) || width <= 0.0) {
    if (block->kind == F_BLOCK_IMAGE && block->content.image.has_width) {
      width = block->content.image.width;
    } else {
      width = MIN(flow_width * 0.45, 320.0);
    }
  }
  double minimum = isfinite(block->composition.min_width) &&
                           block->composition.min_width > 0.0
                       ? block->composition.min_width
                       : 40.0;
  double maximum = isfinite(block->composition.max_width) &&
                           block->composition.max_width > 0.0
                       ? block->composition.max_width
                       : flow_width;
  minimum = MIN(minimum, flow_width);
  maximum = MAX(minimum, MIN(maximum, flow_width));
  return CLAMP(width, minimum, maximum);
}

double f_composition_object_height(const FBlock *block, double width,
                                   FMeasureFunc measure,
                                   gpointer user_data) {
  double height = block->composition.height;
  if (block->composition.mode == F_COMPOSITION_FULL_WIDTH &&
      block->kind == F_BLOCK_IMAGE && block->content.image.has_width &&
      block->content.image.has_height && block->content.image.width > 0.0) {
    height = width * block->content.image.height / block->content.image.width;
  }
  if (!isfinite(height) || height <= 0.0) {
    if (block->kind == F_BLOCK_IMAGE && block->content.image.has_height) {
      height = block->content.image.height;
    } else {
      height = measure == NULL ? 180.0 : measure(block, width, user_data);
    }
  }
  double minimum = isfinite(block->composition.min_height) &&
                           block->composition.min_height > 0.0
                       ? block->composition.min_height
                       : 40.0;
  double maximum = isfinite(block->composition.max_height) &&
                           block->composition.max_height > 0.0
                       ? block->composition.max_height
                       : 10000.0;
  return CLAMP(height, minimum, maximum);
}

double f_composition_float_x(const FBlock *block, FRect anchor_rect) {
  if (block == NULL || !block->has_composition) {
    return anchor_rect.x;
  }
  double width = f_composition_object_width(block, anchor_rect.w);
  double max_offset = MAX(anchor_rect.w - width, 0.0);
  double offset = block->composition.mode == F_COMPOSITION_FLOAT_LEFT
                      ? CLAMP(block->composition.x, 0.0, max_offset)
                      : CLAMP(block->composition.x, -max_offset, 0.0);
  return block->composition.mode == F_COMPOSITION_FLOAT_LEFT
             ? anchor_rect.x + offset
             : f_rect_right(anchor_rect) - width + offset;
}

double f_composition_clamp_float_y(double proposed_offset,
                                   double anchor_base_y, double object_height,
                                   double region_top, double region_bottom) {
  if (!isfinite(proposed_offset) || !isfinite(anchor_base_y) ||
      !isfinite(object_height) || !isfinite(region_top) ||
      !isfinite(region_bottom) || object_height < 0.0 ||
      region_bottom < region_top) {
    return 0.0;
  }
  double minimum = region_top - anchor_base_y;
  double maximum = region_bottom - anchor_base_y - object_height;
  return maximum < minimum ? minimum : CLAMP(proposed_offset, minimum, maximum);
}

static void append_container_boxes(FLayout *layout,
                                   const FContainerLayout *container_layout,
                                   GHashTable *blocks_by_id,
                                   const char *root_id, FRect *bbox,
                                   bool *any) {
  FBlock *root = g_hash_table_lookup(blocks_by_id, root_id);
  int64_t root_z = root == NULL
                       ? 0
                       : root->placement.kind == F_PLACEMENT_FREE
                             ? root->placement.z
                             : root->has_composition
                                   ? root->composition.layer
                                   : 0;
  for (guint i = 0; i < container_layout->boxes->len; i++) {
    const FContainerLayoutBox *source =
        g_ptr_array_index(container_layout->boxes, i);
    FBlock *block = g_hash_table_lookup(blocks_by_id, source->id);
    if (block == NULL) {
      continue;
    }
    FBlockBox *box = g_new0(FBlockBox, 1);
    box->id = g_strdup(source->id);
    box->rect = source->rect;
    box->clip = source->clip;
    box->has_clip = source->has_clip;
    box->container = source->is_container;
    box->composed_object = g_strcmp0(source->id, root_id) != 0;
    box->free = box->composed_object
                    ? source->free_position
                    : block->placement.kind == F_PLACEMENT_FREE ||
                          source->is_container;
    box->z = root_z;
    g_ptr_array_add(layout->boxes, box);
    g_hash_table_insert(layout->by_id, box->id, box);
    f_spatial_grid_insert(layout->grid, layout->boxes->len - 1, box->rect);
    FRect visible_rect = box->has_clip
                             ? rect_intersection(box->rect, box->clip)
                             : box->rect;
    if (visible_rect.w > 0.0 && visible_rect.h > 0.0) {
      *bbox = *any ? f_rect_union(*bbox, visible_rect) : visible_rect;
      *any = true;
    }
  }
}

FLayout *f_layout_note(const FNote *note, FMeasureFunc measure,
                       gpointer user_data) {
  return f_layout_note_with(note, f_flow_options_default(), measure, user_data);
}

FLayout *f_layout_note_with(const FNote *note, FFlowOptions options,
                            FMeasureFunc measure, gpointer user_data) {
  FLayout *layout = g_new0(FLayout, 1);
  layout->boxes = g_ptr_array_new_with_free_func((GDestroyNotify)f_block_box_free);
  layout->by_id = g_hash_table_new(g_str_hash, g_str_equal);
  layout->grid = f_spatial_grid_new(512.0);
  layout->flow_width = note == NULL ? 720.0 : MAX(note->layout.flow_width, 80.0);
  if (isfinite(options.flow_width) && options.flow_width >= 80.0) {
    layout->flow_width = options.flow_width;
  }
  double y = options.top;
  bool any = false;
  FRect bbox = f_rect(0, 0, layout->flow_width, 0);

  GHashTable *blocks_by_id = g_hash_table_new(g_str_hash, g_str_equal);
  GHashTable *contained_blocks = g_hash_table_new(g_str_hash, g_str_equal);
  FContainerLayoutContext *container_context = NULL;
  if (note != NULL) {
    bool has_container = false;
    for (guint i = 0; i < note->blocks->len; i++) {
      FBlock *block = g_ptr_array_index(note->blocks, i);
      g_hash_table_insert(blocks_by_id, block->id, block);
      if (block->kind != F_BLOCK_CONTAINER) {
        continue;
      }
      has_container = true;
      if (block->content.container.child_ids == NULL) {
        continue;
      }
      for (guint child_index = 0;
           child_index < block->content.container.child_ids->len;
           child_index++) {
        g_hash_table_add(
            contained_blocks,
            g_ptr_array_index(block->content.container.child_ids, child_index));
      }
    }
    if (has_container) {
      GError *container_error = NULL;
      container_context = f_container_layout_context_new(
          note, measure, user_data, &container_error);
      g_clear_error(&container_error);
    }
  }

  if (note != NULL) {
    GHashTable *full_width_by_anchor = g_hash_table_new_full(
        g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
    for (guint i = 0; i < note->blocks->len; i++) {
      FBlock *object = g_ptr_array_index(note->blocks, i);
      if (!block_is_anchored_full_width(object) ||
          object->composition.anchor.block_id == NULL) {
        continue;
      }
      GPtrArray *objects = g_hash_table_lookup(
          full_width_by_anchor, object->composition.anchor.block_id);
      if (objects == NULL) {
        objects = g_ptr_array_new();
        g_hash_table_insert(full_width_by_anchor,
                            object->composition.anchor.block_id, objects);
      }
      g_ptr_array_add(objects, object);
    }
    for (guint i = 0; i < note->blocks->len; i++) {
      const FBlock *block = g_ptr_array_index(note->blocks, i);
      if (container_context != NULL &&
          g_hash_table_contains(contained_blocks, block->id)) {
        continue;
      }
      if (block_is_anchored_float(block) ||
          block_is_anchored_full_width(block)) {
        continue;
      }
      if (container_context != NULL && block->kind == F_BLOCK_CONTAINER) {
        FRect rect;
        bool free_container = block->placement.kind == F_PLACEMENT_FREE;
        bool measured = true;
        if (free_container) {
          rect = f_rect(block->placement.x, block->placement.y,
                        block->placement.w, block->placement.h);
        } else {
          GError *container_error = NULL;
          FSize preferred = f_container_layout_context_measure(
              container_context, block->id, layout->flow_width,
              &container_error);
          if (container_error != NULL) {
            g_clear_error(&container_error);
            measured = false;
          }
          double width = block->has_composition &&
                                 block->composition.width > 0.0
                             ? preferred.width
                             : layout->flow_width;
          rect = f_rect(options.left, y, width, preferred.height);
        }
        if (measured) {
          GError *container_error = NULL;
          FContainerLayout *nested = f_container_layout_context_compute(
              container_context, block->id, rect, &container_error);
          if (nested != NULL) {
            append_container_boxes(layout, nested, blocks_by_id, block->id,
                                   &bbox, &any);
            f_container_layout_free(nested);
            if (!free_container) {
              y += rect.h + options.gap;
            }
            continue;
          }
          g_clear_error(&container_error);
        }
      }
      FRect rect;
      if (block->placement.kind == F_PLACEMENT_FREE) {
        rect = f_rect(block->placement.x, block->placement.y,
                      block->placement.w, block->placement.h);
        /* A free text block must never clip its own content: grow to fit
         * (the stored placement height is only a minimum). */
        if (measure != NULL && block->type != NULL &&
            strcmp(block->type, "text") == 0 && block->placement.w > 0) {
          double needed = measure(block, block->placement.w, user_data);
          if (needed > rect.h) {
            rect.h = needed;
          }
        }
      } else {
        double height = measure == NULL ? 24.0 : measure(block, layout->flow_width, user_data);
        height = MAX(height, 1.0);
        rect = f_rect(options.left, y, layout->flow_width, height);
        y += height + options.gap;
      }
      FBlockBox *box = g_new0(FBlockBox, 1);
      box->id = g_strdup(block->id);
      box->rect = rect;
      box->z = block->placement.kind == F_PLACEMENT_FREE ? block->placement.z : 0;
      box->free = block->placement.kind == F_PLACEMENT_FREE;
      g_ptr_array_add(layout->boxes, box);
      g_hash_table_insert(layout->by_id, box->id, box);
      f_spatial_grid_insert(layout->grid, layout->boxes->len - 1, rect);
      bbox = any ? f_rect_union(bbox, rect) : rect;
      any = true;
      if (box->free) {
        continue;
      }
      GPtrArray *objects = g_hash_table_lookup(full_width_by_anchor, block->id);
      for (guint object_index = 0;
           objects != NULL && object_index < objects->len; object_index++) {
        const FBlock *object = g_ptr_array_index(objects, object_index);
        double object_height =
            f_composition_object_height(object, layout->flow_width, measure,
                                        user_data);
        FRect object_rect =
            f_rect(options.left, y, layout->flow_width, object_height);
        y += object_height + options.gap;
        FBlockBox *object_box = g_new0(FBlockBox, 1);
        object_box->id = g_strdup(object->id);
        object_box->rect = object_rect;
        object_box->z = object->composition.layer;
        object_box->free = true;
        object_box->composed_object = true;
        g_ptr_array_add(layout->boxes, object_box);
        g_hash_table_insert(layout->by_id, object_box->id, object_box);
        f_spatial_grid_insert(layout->grid, layout->boxes->len - 1,
                              object_rect);
        bbox = f_rect_union(bbox, object_rect);
      }
    }
    g_hash_table_unref(full_width_by_anchor);

    /* Anchored floats are overlaid on their anchor block and do not consume a
     * separate flow row. Their text exclusion is composed by the renderer. */
    for (guint i = 0; i < note->blocks->len; i++) {
      const FBlock *block = g_ptr_array_index(note->blocks, i);
      if (!block_is_anchored_float(block)) {
        continue;
      }
      FBlockBox *anchor = g_hash_table_lookup(
          layout->by_id, block->composition.anchor.block_id);
      FRect rect;
      bool anchored = anchor != NULL && !anchor->free;
      if (anchored) {
        double width = f_composition_object_width(block, layout->flow_width);
        double height =
            f_composition_object_height(block, width, measure, user_data);
        const FBlock *anchor_block = NULL;
        for (guint anchor_index = 0; anchor_index < note->blocks->len;
             anchor_index++) {
          const FBlock *candidate =
              g_ptr_array_index(note->blocks, anchor_index);
          if (g_strcmp0(candidate->id,
                        block->composition.anchor.block_id) == 0) {
            anchor_block = candidate;
            break;
          }
        }
        double x = f_composition_float_x(block, anchor->rect);
        double anchor_offset =
            anchor_block != NULL && options.anchor_offset != NULL
                ? options.anchor_offset(block, anchor_block,
                                        layout->flow_width,
                                        options.anchor_user_data)
                : 0.0;
        double object_y = anchor->rect.y + anchor_offset +
                          block->composition.y;
        if (block->composition.position == F_COMPOSITION_ABSOLUTE) {
          x = block->composition.x;
          object_y = block->composition.y;
        }
        rect = f_rect(x, object_y, width, height);
      } else {
        /* Missing anchors must not make content disappear. Degrade the object
         * to a visible flow item until the anchor is repaired. */
        double height = measure == NULL ? 24.0 : measure(block, layout->flow_width,
                                                        user_data);
        rect = f_rect(options.left, y, layout->flow_width, MAX(height, 1.0));
        y += rect.h + options.gap;
      }
      FBlockBox *box = g_new0(FBlockBox, 1);
      box->id = g_strdup(block->id);
      box->rect = rect;
      box->z = block->composition.layer;
      box->free = true;
      box->composed_object = anchored;
      g_ptr_array_add(layout->boxes, box);
      g_hash_table_insert(layout->by_id, box->id, box);
      f_spatial_grid_insert(layout->grid, layout->boxes->len - 1, rect);
      bbox = any ? f_rect_union(bbox, rect) : rect;
      any = true;
    }

    /* If a full-width object's anchor cannot be placed in flow, retain it as
     * a visible flow row rather than dropping it. */
    for (guint i = 0; i < note->blocks->len; i++) {
      const FBlock *block = g_ptr_array_index(note->blocks, i);
      if (!block_is_anchored_full_width(block) ||
          g_hash_table_contains(layout->by_id, block->id)) {
        continue;
      }
      double height = f_composition_object_height(
          block, layout->flow_width, measure, user_data);
      FRect rect = f_rect(options.left, y, layout->flow_width, height);
      y += height + options.gap;
      FBlockBox *box = g_new0(FBlockBox, 1);
      box->id = g_strdup(block->id);
      box->rect = rect;
      box->z = block->composition.layer;
      box->free = true;
      box->composed_object = true;
      g_ptr_array_add(layout->boxes, box);
      g_hash_table_insert(layout->by_id, box->id, box);
      f_spatial_grid_insert(layout->grid, layout->boxes->len - 1, rect);
      bbox = any ? f_rect_union(bbox, rect) : rect;
      any = true;
    }
  }
  f_container_layout_context_free(container_context);
  g_hash_table_unref(contained_blocks);
  g_hash_table_unref(blocks_by_id);
  layout->bbox = any ? bbox : f_rect(0, 0, layout->flow_width, 0);
  layout->flow_height = MAX(y - options.gap - options.top, 0.0);
  layout->flow_bbox =
      f_rect(options.left, options.top, layout->flow_width, layout->flow_height);
  return layout;
}

void f_layout_free(FLayout *layout) {
  if (layout == NULL) {
    return;
  }
  g_ptr_array_unref(layout->boxes);
  g_hash_table_unref(layout->by_id);
  f_spatial_grid_free(layout->grid);
  g_free(layout);
}

FRect f_layout_rect(const FLayout *layout, const char *block_id) {
  if (layout == NULL || block_id == NULL) {
    return f_rect(0, 0, 0, 0);
  }
  FBlockBox *box = g_hash_table_lookup(layout->by_id, block_id);
  return box == NULL ? f_rect(0, 0, 0, 0) : box->rect;
}

FRect f_layout_flow_bbox(const FLayout *layout) {
  if (layout == NULL) {
    return f_rect(0, 0, 0, 0);
  }
  return layout->flow_bbox;
}

FBlockBox *f_layout_hit_test(const FLayout *layout, FPoint world) {
  if (layout == NULL) {
    return NULL;
  }
  GArray *indices = g_array_new(FALSE, FALSE, sizeof(guint));
  f_spatial_grid_query(layout->grid, f_rect(world.x, world.y, 0, 0), indices);
  FBlockBox *best = NULL;
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (guint i = 0; i < indices->len; i++) {
    guint index = g_array_index(indices, guint, i);
    if (g_hash_table_contains(seen, GUINT_TO_POINTER(index + 1))) {
      continue;
    }
    g_hash_table_add(seen, GUINT_TO_POINTER(index + 1));
    if (index >= layout->boxes->len) {
      continue;
    }
    FBlockBox *box = g_ptr_array_index(layout->boxes, index);
    if (!f_rect_contains(box->rect, world) ||
        (box->has_clip && !f_rect_contains(box->clip, world))) {
      continue;
    }
    if (best == NULL || box->z >= best->z) {
      best = box;
    }
  }
  g_hash_table_unref(seen);
  g_array_unref(indices);
  return best;
}

GPtrArray *f_layout_visible(const FLayout *layout, const FViewport *viewport,
                           double margin_screens) {
  GPtrArray *visible =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_block_box_free);
  if (layout == NULL || viewport == NULL) {
    return visible;
  }
  FRect world = f_viewport_visible_world(viewport);
  double dx = world.w * margin_screens;
  double dy = world.h * margin_screens;
  FRect expanded = f_rect(world.x - dx, world.y - dy, world.w + dx * 2.0,
                          world.h + dy * 2.0);
  GArray *indices = g_array_new(FALSE, FALSE, sizeof(guint));
  f_spatial_grid_query(layout->grid, expanded, indices);
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (guint i = 0; i < indices->len; i++) {
    guint index = g_array_index(indices, guint, i);
    if (g_hash_table_contains(seen, GUINT_TO_POINTER(index + 1))) {
      continue;
    }
    g_hash_table_add(seen, GUINT_TO_POINTER(index + 1));
    if (index >= layout->boxes->len) {
      continue;
    }
    FBlockBox *box = g_ptr_array_index(layout->boxes, index);
    FRect visible_rect = box->rect;
    if (box->has_clip) {
      double left = MAX(visible_rect.x, box->clip.x);
      double top = MAX(visible_rect.y, box->clip.y);
      double right = MIN(f_rect_right(visible_rect), f_rect_right(box->clip));
      double bottom = MIN(f_rect_bottom(visible_rect), f_rect_bottom(box->clip));
      visible_rect = f_rect(left, top, MAX(0.0, right - left),
                            MAX(0.0, bottom - top));
    }
    if (f_rect_intersects(visible_rect, expanded)) {
      /* Return an independent copy so callers can sort/free freely. */
      FBlockBox *copy = g_new0(FBlockBox, 1);
      copy->id = g_strdup(box->id);
      copy->rect = box->rect;
      copy->clip = box->clip;
      copy->z = box->z;
      copy->free = box->free;
      copy->composed_object = box->composed_object;
      copy->has_clip = box->has_clip;
      copy->container = box->container;
      g_ptr_array_add(visible, copy);
    }
  }
  g_hash_table_unref(seen);
  g_array_unref(indices);
  return visible;
}

static gint compare_boxes_visual(gconstpointer a, gconstpointer b,
                                 gpointer user_data) {
  const FBlockBox *left = *(FBlockBox *const *)a;
  const FBlockBox *right = *(FBlockBox *const *)b;
  if (left->rect.y < right->rect.y) return -1;
  if (left->rect.y > right->rect.y) return 1;
  if (left->rect.x < right->rect.x) return -1;
  if (left->rect.x > right->rect.x) return 1;
  return 0;
}

GPtrArray *f_layout_recompose_order(const FLayout *layout) {
  GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
  if (layout == NULL) {
    return ids;
  }
  GPtrArray *boxes = g_ptr_array_new();
  for (guint i = 0; i < layout->boxes->len; i++) {
    g_ptr_array_add(boxes, g_ptr_array_index(layout->boxes, i));
  }
#if GLIB_CHECK_VERSION(2, 82, 0)
  g_sort_array(boxes->pdata, boxes->len, sizeof(gpointer),
               compare_boxes_visual, NULL);
#else
  g_qsort_with_data(boxes->pdata, boxes->len, sizeof(gpointer),
                    compare_boxes_visual, NULL);
#endif
  for (guint i = 0; i < boxes->len; i++) {
    FBlockBox *box = g_ptr_array_index(boxes, i);
    g_ptr_array_add(ids, g_strdup(box->id));
  }
  g_ptr_array_unref(boxes);
  return ids;
}

FRect f_snap_rect(FRect rect, const FRect *others, size_t count,
                  double threshold) {
  bool has_x = false;
  bool has_y = false;
  double best_x = 0;
  double best_y = 0;
  for (size_t i = 0; i < count; i++) {
    FRect other = others[i];
    double x_candidates[4][2] = {
        {rect.x, other.x},
        {rect.x, f_rect_right(other) - rect.w},
        {f_rect_right(rect), f_rect_right(other)},
        {f_rect_right(rect), other.x + rect.w},
    };
    for (int c = 0; c < 4; c++) {
      double delta = x_candidates[c][1] - x_candidates[c][0];
      if (fabs(delta) <= threshold && (!has_x || fabs(delta) < fabs(best_x))) {
        has_x = true;
        best_x = delta;
      }
    }
    double y_candidates[3][2] = {
        {rect.y, other.y},
        {rect.y, f_rect_bottom(other) - rect.h},
        {f_rect_bottom(rect), f_rect_bottom(other)},
    };
    for (int c = 0; c < 3; c++) {
      double delta = y_candidates[c][1] - y_candidates[c][0];
      if (fabs(delta) <= threshold && (!has_y || fabs(delta) < fabs(best_y))) {
        has_y = true;
        best_y = delta;
      }
    }
  }
  return f_rect(rect.x + (has_x ? best_x : 0), rect.y + (has_y ? best_y : 0),
                rect.w, rect.h);
}

FPlacement f_placement_from_drop(const FViewport *viewport, FPoint drop_screen,
                                 FPoint grab_offset, FSize size, int64_t z) {
  FPoint world = f_viewport_world_from_screen(viewport, drop_screen);
  FPlacement placement =
      f_placement_free(world.x - grab_offset.x, world.y - grab_offset.y,
                       size.width, size.height);
  placement.z = z;
  return placement;
}
