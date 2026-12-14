#pragma once

#include "layout/layout.h"

#define F_CONTAINER_LAYOUT_MAX_DEPTH F_MAX_CONTAINER_DEPTH
#define F_CONTAINER_LAYOUT_MAX_DIMENSION F_MAX_CONTAINER_DIMENSION

typedef struct {
  char *id;
  FRect rect;
  FRect clip;
  bool has_clip;
  bool is_container;
  bool free_position;
  guint depth;
} FContainerLayoutBox;

typedef struct {
  GPtrArray *boxes; /* FContainerLayoutBox*, preorder */
  GHashTable *by_id; /* id -> FContainerLayoutBox* (borrowed) */
  FRect bounds;
} FContainerLayout;

typedef struct FContainerLayoutContext FContainerLayoutContext;

FContainerLayoutContext *f_container_layout_context_new(
    const FNote *note, FMeasureFunc measure, gpointer user_data,
    GError **error);
FSize f_container_layout_context_measure(FContainerLayoutContext *context,
                                        const char *root_id,
                                        double available_width,
                                        GError **error);
FContainerLayout *f_container_layout_context_compute(
    FContainerLayoutContext *context, const char *root_id, FRect root_rect,
    GError **error);
void f_container_layout_context_free(FContainerLayoutContext *context);

FContainerLayout *f_container_layout_compute(const FNote *note,
                                              const char *root_id,
                                              FRect root_rect,
                                              FMeasureFunc measure,
                                              gpointer user_data,
                                              GError **error);
void f_container_layout_free(FContainerLayout *layout);
const FContainerLayoutBox *f_container_layout_box(
    const FContainerLayout *layout, const char *block_id);
const FContainerLayoutBox *f_container_layout_hit_test(
    const FContainerLayout *layout, FPoint world);
GPtrArray *f_container_layout_visible(const FContainerLayout *layout,
                                      FRect world_rect);