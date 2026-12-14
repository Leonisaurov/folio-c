#include "container_layout.h"

#include <math.h>

typedef struct {
  const FBlock *block;
  FSize preferred;
  double main_size;
  double flex;
  FRect rect;
} FContainerItem;

struct FContainerLayoutContext {
  const FNote *note;
  FContainerLayout *layout;
  GHashTable *blocks;
  FMeasureFunc measure;
  gpointer user_data;
};

static const FBlock *block_by_id(FContainerLayoutContext *context,
                                 const char *block_id) {
  gpointer encoded_index = g_hash_table_lookup(context->blocks, block_id);
  if (encoded_index == NULL) {
    return NULL;
  }
  guint index = GPOINTER_TO_UINT(encoded_index) - 1;
  if (index >= context->note->blocks->len) {
    return NULL;
  }
  return g_ptr_array_index(context->note->blocks, index);
}

static FRect rect_intersection(FRect a, FRect b) {
  double left = MAX(a.x, b.x);
  double top = MAX(a.y, b.y);
  double right = MIN(f_rect_right(a), f_rect_right(b));
  double bottom = MIN(f_rect_bottom(a), f_rect_bottom(b));
  return f_rect(left, top, MAX(0.0, right - left), MAX(0.0, bottom - top));
}

static bool rect_is_finite_positive(FRect rect) {
  return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.w) &&
         isfinite(rect.h) && rect.w > 0.0 && rect.h > 0.0 &&
         rect.w <= F_CONTAINER_LAYOUT_MAX_DIMENSION &&
         rect.h <= F_CONTAINER_LAYOUT_MAX_DIMENSION &&
         fabs(rect.x) <= F_CONTAINER_LAYOUT_MAX_DIMENSION * 100.0 &&
         fabs(rect.y) <= F_CONTAINER_LAYOUT_MAX_DIMENSION * 100.0 &&
         isfinite(rect.x + rect.w) && isfinite(rect.y + rect.h);
}

static bool rect_is_finite_nonnegative(FRect rect) {
  return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.w) &&
         isfinite(rect.h) && rect.w >= 0.0 && rect.h >= 0.0 &&
         rect.w <= F_CONTAINER_LAYOUT_MAX_DIMENSION &&
         rect.h <= F_CONTAINER_LAYOUT_MAX_DIMENSION &&
         fabs(rect.x) <= F_CONTAINER_LAYOUT_MAX_DIMENSION * 100.0 &&
         fabs(rect.y) <= F_CONTAINER_LAYOUT_MAX_DIMENSION * 100.0 &&
         isfinite(rect.x + rect.w) && isfinite(rect.y + rect.h);
}

static double composition_dimension(const FBlock *block, bool horizontal,
                                    double fallback) {
  double value = fallback;
  double minimum = 0.0;
  double maximum = F_CONTAINER_LAYOUT_MAX_DIMENSION;
  if (block->has_composition) {
    const FComposition *composition = &block->composition;
    double preferred = horizontal ? composition->width : composition->height;
    double min_value = horizontal ? composition->min_width
                                  : composition->min_height;
    double max_value = horizontal ? composition->max_width
                                  : composition->max_height;
    if (preferred > 0.0) {
      value = preferred;
    }
    minimum = min_value;
    if (max_value > 0.0) {
      maximum = MIN(max_value, maximum);
    }
  }
  maximum = MAX(minimum, maximum);
  return CLAMP(value, minimum, maximum);
}

static bool container_uses_horizontal_axis(const FContainerContent *container) {
  return container->flow == F_CONTAINER_HORIZONTAL ||
         (container->flow == F_CONTAINER_SCROLL &&
          container->scroll_axis == F_CONTAINER_SCROLL_HORIZONTAL);
}

static double block_flex(const FBlock *block) {
  return block->has_composition ? block->composition.flex : 0.0;
}

static FSize preferred_size(FContainerLayoutContext *context,
                            const FBlock *block, double available_width,
                            guint depth);

static FSize container_natural_size(FContainerLayoutContext *context,
                                    const FBlock *block,
                                    double available_width, guint depth) {
  const FContainerContent *container = &block->content.container;
  bool horizontal = container_uses_horizontal_axis(container);
  double content_width = MAX(1.0, available_width - container->padding_left -
                                       container->padding_right);
  double main_sum = 0.0;
  double cross_max = 0.0;
  double free_right = 0.0;
  double free_bottom = 0.0;
  for (guint i = 0; i < container->child_ids->len; i++) {
    const char *child_id = g_ptr_array_index(container->child_ids, i);
    const FBlock *child = block_by_id(context, child_id);
    if (child == NULL) {
      continue;
    }
    FSize size = preferred_size(context, child, content_width, depth + 1);
    if (container->flow == F_CONTAINER_FREE) {
      double x = child->has_composition ? child->composition.x : 0.0;
      double y = child->has_composition ? child->composition.y : 0.0;
      free_right = MAX(free_right, x + size.width);
      free_bottom = MAX(free_bottom, y + size.height);
    } else if (horizontal) {
      main_sum += size.width;
      cross_max = MAX(cross_max, size.height);
    } else {
      main_sum += size.height;
      cross_max = MAX(cross_max, size.width);
    }
  }
  guint count = container->child_ids->len;
  double gap_total = count > 1 ? container->gap * (count - 1) : 0.0;
  FSize result = {0.0, 0.0};
  if (container->flow == F_CONTAINER_FREE) {
    result.width = free_right + container->padding_left +
                   container->padding_right;
    result.height = free_bottom + container->padding_top +
                    container->padding_bottom;
  } else if (horizontal) {
    result.width = main_sum + gap_total + container->padding_left +
                   container->padding_right;
    result.height = cross_max + container->padding_top +
                    container->padding_bottom;
  } else {
    result.width = cross_max + container->padding_left +
                   container->padding_right;
    result.height = main_sum + gap_total + container->padding_top +
                    container->padding_bottom;
  }
  if (container->flow == F_CONTAINER_SCROLL) {
    result.width = available_width;
    result.height = block->has_composition && block->composition.height > 0.0
                        ? block->composition.height
                        : 240.0;
  }
  result.width = composition_dimension(block, true, result.width);
  result.height = composition_dimension(block, false, result.height);
  if (depth >= F_CONTAINER_LAYOUT_MAX_DEPTH) {
    return result;
  }
  return result;
}

static FSize preferred_size(FContainerLayoutContext *context,
                            const FBlock *block, double available_width,
                            guint depth) {
  if (block->kind == F_BLOCK_CONTAINER) {
    return container_natural_size(context, block, available_width, depth);
  }
  double fallback_width =
      block->placement.kind == F_PLACEMENT_FREE && block->placement.w > 0.0
          ? block->placement.w
          : 180.0;
  if (block->kind == F_BLOCK_IMAGE && block->content.image.has_width &&
      block->content.image.width > 0.0) {
    fallback_width = block->content.image.width;
  }
  if (available_width > 0.0) {
    fallback_width = MIN(fallback_width, available_width);
  }
  FSize size = {composition_dimension(block, true, fallback_width), 0.0};
  if (block->has_composition && block->composition.height > 0.0) {
    size.height = composition_dimension(block, false,
                                        block->composition.height);
  } else if (block->kind == F_BLOCK_IMAGE &&
             block->content.image.has_width &&
             block->content.image.has_height &&
             block->content.image.width > 0.0) {
    size.height = size.width * block->content.image.height /
                  block->content.image.width;
  } else if (block->placement.kind == F_PLACEMENT_FREE &&
             block->placement.h > 0.0) {
    size.height = block->placement.h;
  } else if (context->measure != NULL) {
    size.height = context->measure(block, size.width, context->user_data);
  } else if (block->kind == F_BLOCK_PLUGIN &&
             block->content.plugin.has_height) {
    size.height = block->content.plugin.height;
  } else {
    size.height = 96.0;
  }
  size.height = composition_dimension(block, false, size.height);
  if (!isfinite(size.height) || size.height <= 0.0) {
    size.height = 1.0;
  }
  return size;
}

static FContainerLayoutBox *add_box(FContainerLayoutContext *context,
                                    const FBlock *block, FRect rect,
                                    const FRect *clip, guint depth,
                                    bool free_position) {
  FContainerLayoutBox *box = g_new0(FContainerLayoutBox, 1);
  box->id = g_strdup(block->id);
  box->rect = rect;
  box->is_container = block->kind == F_BLOCK_CONTAINER;
  box->free_position = free_position;
  box->depth = depth;
  if (clip != NULL) {
    box->has_clip = true;
    box->clip = *clip;
  }
  g_ptr_array_add(context->layout->boxes, box);
  g_hash_table_insert(context->layout->by_id, box->id, box);
  FRect visible_rect = clip == NULL ? rect : rect_intersection(rect, *clip);
  if (visible_rect.w > 0.0 && visible_rect.h > 0.0) {
    context->layout->bounds = context->layout->bounds.w <= 0.0 ||
                                      context->layout->bounds.h <= 0.0
                                  ? visible_rect
                                  : f_rect_union(context->layout->bounds,
                                                 visible_rect);
  }
  return box;
}

static void distribute_flex(GPtrArray *items, bool horizontal,
                             double available, double gap) {
  double used = items->len > 1 ? gap * (items->len - 1) : 0.0;
  double total_weight = 0.0;
  for (guint i = 0; i < items->len; i++) {
    FContainerItem *item = g_ptr_array_index(items, i);
    used += item->main_size;
    if (item->flex > 0.0) {
      total_weight += item->flex;
    }
  }
  double remaining = MAX(0.0, available - used);
  for (guint pass = 0; pass < items->len && remaining > 1e-6 &&
                       total_weight > 0.0;
       pass++) {
    double distributed = 0.0;
    double active_weight = 0.0;
    for (guint i = 0; i < items->len; i++) {
      FContainerItem *item = g_ptr_array_index(items, i);
      if (item->flex <= 0.0) {
        continue;
      }
      const FComposition *composition = item->block->has_composition
                                            ? &item->block->composition
                                            : NULL;
      double maximum = composition == NULL
                           ? F_CONTAINER_LAYOUT_MAX_DIMENSION
                           : horizontal ? composition->max_width
                                        : composition->max_height;
      if (maximum <= 0.0) {
        maximum = F_CONTAINER_LAYOUT_MAX_DIMENSION;
      }
      if (item->main_size + 1e-6 < maximum) {
        active_weight += item->flex;
      }
    }
    if (active_weight <= 0.0) {
      break;
    }
    for (guint i = 0; i < items->len; i++) {
      FContainerItem *item = g_ptr_array_index(items, i);
      if (item->flex <= 0.0) {
        continue;
      }
      const FComposition *composition = item->block->has_composition
                                            ? &item->block->composition
                                            : NULL;
      double maximum = composition == NULL
                           ? F_CONTAINER_LAYOUT_MAX_DIMENSION
                           : horizontal ? composition->max_width
                                        : composition->max_height;
      if (maximum <= 0.0) {
        maximum = F_CONTAINER_LAYOUT_MAX_DIMENSION;
      }
      double addition = remaining * item->flex / active_weight;
      double accepted = MIN(addition, MAX(0.0, maximum - item->main_size));
      item->main_size += accepted;
      distributed += accepted;
    }
    remaining -= distributed;
    if (distributed <= 1e-6) {
      break;
    }
    total_weight = active_weight;
  }
}

static bool arrange_container(FContainerLayoutContext *context,
                              const FBlock *block, FRect rect,
                              const FRect *inherited_clip, guint depth,
                              bool free_position, GError **error) {
  if (depth > F_CONTAINER_LAYOUT_MAX_DEPTH) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "El árbol de layouts excede la profundidad admitida");
    return false;
  }
  const FContainerContent *container = &block->content.container;
  add_box(context, block, rect, inherited_clip, depth, free_position);
  FRect inner = f_rect(rect.x + container->padding_left,
                       rect.y + container->padding_top,
                       MAX(0.0, rect.w - container->padding_left -
                                       container->padding_right),
                       MAX(0.0, rect.h - container->padding_top -
                                       container->padding_bottom));
  bool horizontal = container_uses_horizontal_axis(container);
  GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < container->child_ids->len; i++) {
    const char *child_id = g_ptr_array_index(container->child_ids, i);
    const FBlock *child = block_by_id(context, child_id);
    FContainerItem *item = g_new0(FContainerItem, 1);
    item->block = child;
    item->preferred = preferred_size(context, child, inner.w, depth + 1);
    item->flex = block_flex(child);
    if (container->flow == F_CONTAINER_FREE) {
      item->main_size = 0.0;
    } else {
      double preferred_main = horizontal ? item->preferred.width
                                         : item->preferred.height;
      double explicit_main = child->has_composition
                                 ? horizontal ? child->composition.width
                                              : child->composition.height
                                 : 0.0;
      if (item->flex > 0.0) {
        double minimum = child->has_composition
                             ? horizontal ? child->composition.min_width
                                          : child->composition.min_height
                             : 0.0;
        item->main_size = explicit_main > 0.0
                              ? composition_dimension(child, horizontal,
                                                      explicit_main)
                              : minimum;
      } else {
        item->main_size = composition_dimension(child, horizontal,
                                                preferred_main);
      }
    }
    g_ptr_array_add(items, item);
  }

  double main_available = horizontal ? inner.w : inner.h;
  if (container->flow != F_CONTAINER_FREE) {
    distribute_flex(items, horizontal, main_available, container->gap);
  }
  double content_main = items->len > 1 ? container->gap * (items->len - 1) : 0.0;
  double content_cross = 0.0;
  for (guint i = 0; i < items->len; i++) {
    FContainerItem *item = g_ptr_array_index(items, i);
    if (container->flow != F_CONTAINER_FREE) {
      content_main += item->main_size;
    }
    content_cross = MAX(content_cross,
                        horizontal ? item->preferred.height
                                   : item->preferred.width);
  }
  double scroll_x = 0.0;
  double scroll_y = 0.0;
  if (container->flow == F_CONTAINER_SCROLL) {
    if (container->scroll_axis != F_CONTAINER_SCROLL_VERTICAL) {
      double horizontal_extent =
          container->scroll_axis == F_CONTAINER_SCROLL_HORIZONTAL
              ? content_main
              : content_cross;
      scroll_x = MIN(container->scroll_x,
                     MAX(0.0, horizontal_extent - inner.w));
    }
    if (container->scroll_axis != F_CONTAINER_SCROLL_HORIZONTAL) {
      scroll_y = MIN(container->scroll_y, MAX(0.0, content_main - inner.h));
    }
  }
  FRect child_clip_value = inner;
  const FRect *child_clip = inherited_clip;
  if (container->clip_children || container->flow == F_CONTAINER_SCROLL) {
    child_clip_value = inherited_clip == NULL
                           ? inner
                           : rect_intersection(*inherited_clip, inner);
    child_clip = &child_clip_value;
  }

  double cursor = horizontal ? inner.x : inner.y;
  for (guint i = 0; i < items->len; i++) {
    FContainerItem *item = g_ptr_array_index(items, i);
    const FBlock *child = item->block;
    FRect child_rect;
    if (container->flow == F_CONTAINER_FREE) {
      double x = child->has_composition ? child->composition.x :
                 child->placement.kind == F_PLACEMENT_FREE
                     ? child->placement.x
                     : 0.0;
      double y = child->has_composition ? child->composition.y :
                 child->placement.kind == F_PLACEMENT_FREE
                     ? child->placement.y
                     : 0.0;
      double width = composition_dimension(child, true,
                                           child->placement.kind == F_PLACEMENT_FREE
                                               ? child->placement.w
                                               : item->preferred.width);
      double height = composition_dimension(
          child, false,
          child->placement.kind == F_PLACEMENT_FREE ? child->placement.h
                                                    : item->preferred.height);
      child_rect = f_rect(inner.x + x, inner.y + y, width, height);
    } else if (horizontal) {
      double height = child->has_composition && child->composition.height > 0.0
                          ? composition_dimension(child, false,
                                                  child->composition.height)
                          : container->align == F_CONTAINER_ALIGN_STRETCH
                                ? inner.h
                                : item->preferred.height;
      double y = inner.y;
      if (container->align == F_CONTAINER_ALIGN_CENTER) {
        y += (inner.h - height) / 2.0;
      } else if (container->align == F_CONTAINER_ALIGN_END) {
        y += inner.h - height;
      }
      child_rect = f_rect(cursor, y - scroll_y, item->main_size, height);
      cursor += item->main_size + container->gap;
    } else {
      double width = child->has_composition && child->composition.width > 0.0
                         ? composition_dimension(child, true,
                                                 child->composition.width)
                         : container->align == F_CONTAINER_ALIGN_STRETCH
                               ? inner.w
                               : item->preferred.width;
      double x = inner.x;
      if (container->align == F_CONTAINER_ALIGN_CENTER) {
        x += (inner.w - width) / 2.0;
      } else if (container->align == F_CONTAINER_ALIGN_END) {
        x += inner.w - width;
      }
      child_rect = f_rect(x - scroll_x, cursor - scroll_y, width,
                          item->main_size);
      cursor += item->main_size + container->gap;
    }
    if (horizontal) {
      child_rect.x -= scroll_x;
    }
    if (!rect_is_finite_nonnegative(child_rect)) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "La geometría calculada del miembro %s no es válida",
                  child->id);
      g_ptr_array_unref(items);
      return false;
    }
    item->rect = child_rect;
    if (child->kind == F_BLOCK_CONTAINER) {
      if (!arrange_container(context, child, child_rect, child_clip, depth + 1,
                             container->flow == F_CONTAINER_FREE &&
                                 child->has_composition,
                             error)) {
        g_ptr_array_unref(items);
        return false;
      }
    } else {
      add_box(context, child, child_rect, child_clip, depth + 1,
              container->flow == F_CONTAINER_FREE &&
                  child->has_composition);
    }
  }
  g_ptr_array_unref(items);
  return true;
}

FContainerLayoutContext *f_container_layout_context_new(
    const FNote *note, FMeasureFunc measure, gpointer user_data,
    GError **error) {
  if (note == NULL || note->blocks == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Nota inválida para composición de contenedores");
    return NULL;
  }
  if (!f_note_validate_containers(note, error)) {
    return NULL;
  }
  FContainerLayoutContext *context = g_new0(FContainerLayoutContext, 1);
  context->note = note;
  context->measure = measure;
  context->user_data = user_data;
  context->blocks = g_hash_table_new(g_str_hash, g_str_equal);
  for (guint i = 0; i < note->blocks->len; i++) {
    const FBlock *block = g_ptr_array_index(note->blocks, i);
    g_hash_table_insert(context->blocks, block->id, GUINT_TO_POINTER(i + 1));
  }
  return context;
}
FSize f_container_layout_context_measure(FContainerLayoutContext *context,
                                        const char *root_id,
                                        double available_width,
                                        GError **error) {
  if (context == NULL || root_id == NULL || !isfinite(available_width) ||
      available_width <= 0.0 ||
      available_width > F_CONTAINER_LAYOUT_MAX_DIMENSION) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Dimensiones inválidas para medir el contenedor");
    return f_size(0.0, 0.0);
  }
  const FBlock *root = block_by_id(context, root_id);
  if (root == NULL || root->kind != F_BLOCK_CONTAINER) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "No existe un contenedor con id %s", root_id);
    return f_size(0.0, 0.0);
  }
  FSize result = preferred_size(context, root, available_width, 1);
  if (!isfinite(result.width) || !isfinite(result.height) ||
      result.width <= 0.0 || result.height <= 0.0 ||
      result.width > F_CONTAINER_LAYOUT_MAX_DIMENSION ||
      result.height > F_CONTAINER_LAYOUT_MAX_DIMENSION) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "El tamaño preferido del contenedor no es válido");
    return f_size(0.0, 0.0);
  }
  return result;
}
FContainerLayout *f_container_layout_context_compute(
    FContainerLayoutContext *context, const char *root_id, FRect root_rect,
    GError **error) {
  if (context == NULL || root_id == NULL ||
      !rect_is_finite_positive(root_rect)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "Parámetros de composición inválidos");
    return NULL;
  }
  const FBlock *root = block_by_id(context, root_id);
  if (root == NULL || root->kind != F_BLOCK_CONTAINER) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "No existe un contenedor raíz con id %s", root_id);
    return NULL;
  }
  if (context->layout != NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "El contexto ya está componiendo otro árbol");
    return NULL;
  }
  FContainerLayout *layout = g_new0(FContainerLayout, 1);
  layout->boxes = g_ptr_array_new_with_free_func(g_free);
  layout->by_id = g_hash_table_new(g_str_hash, g_str_equal);
  context->layout = layout;
  if (!arrange_container(context, root, root_rect, NULL, 1, false, error)) {
    context->layout = NULL;
    f_container_layout_free(layout);
    return NULL;
  }
  context->layout = NULL;
  return layout;
}
void f_container_layout_context_free(FContainerLayoutContext *context) {
  if (context == NULL) {
    return;
  }
  g_hash_table_unref(context->blocks);
  g_free(context);
}
FContainerLayout *f_container_layout_compute(const FNote *note,
                                              const char *root_id,
                                              FRect root_rect,
                                              FMeasureFunc measure,
                                              gpointer user_data,
                                              GError **error) {
  FContainerLayoutContext *context = f_container_layout_context_new(
      note, measure, user_data, error);
  if (context == NULL) {
    return NULL;
  }
  FContainerLayout *layout = f_container_layout_context_compute(
      context, root_id, root_rect, error);
  f_container_layout_context_free(context);
  return layout;
}

void f_container_layout_free(FContainerLayout *layout) {
  if (layout == NULL) {
    return;
  }
  g_hash_table_unref(layout->by_id);
  for (guint i = 0; i < layout->boxes->len; i++) {
    FContainerLayoutBox *box = g_ptr_array_index(layout->boxes, i);
    g_free(box->id);
  }
  g_ptr_array_unref(layout->boxes);
  g_free(layout);
}

const FContainerLayoutBox *f_container_layout_box(
    const FContainerLayout *layout, const char *block_id) {
  return layout == NULL || block_id == NULL
             ? NULL
             : g_hash_table_lookup(layout->by_id, block_id);
}

const FContainerLayoutBox *f_container_layout_hit_test(
    const FContainerLayout *layout, FPoint world) {
  if (layout == NULL) {
    return NULL;
  }
  for (guint i = layout->boxes->len; i > 0; i--) {
    const FContainerLayoutBox *box = g_ptr_array_index(layout->boxes, i - 1);
    if (f_rect_contains(box->rect, world) &&
        (!box->has_clip || f_rect_contains(box->clip, world))) {
      return box;
    }
  }
  return NULL;
}

GPtrArray *f_container_layout_visible(const FContainerLayout *layout,
                                      FRect world_rect) {
  GPtrArray *visible = g_ptr_array_new();
  if (layout == NULL) {
    return visible;
  }
  for (guint i = 0; i < layout->boxes->len; i++) {
    gpointer box_value = g_ptr_array_index(layout->boxes, i);
    const FContainerLayoutBox *box = box_value;
    FRect visible_rect = box->has_clip
                             ? rect_intersection(box->rect, box->clip)
                             : box->rect;
    if (f_rect_intersects(visible_rect, world_rect)) {
      g_ptr_array_add(visible, box_value);
    }
  }
  return visible;
}