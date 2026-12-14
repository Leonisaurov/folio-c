#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/model.h"

#define F_LAYOUT_DEFAULT_GAP 16.0
#define F_LAYOUT_MIN_ZOOM 0.25
#define F_LAYOUT_MAX_ZOOM 4.0

typedef struct {
  double x;
  double y;
} FPoint;

typedef struct {
  double width;
  double height;
} FSize;

typedef struct {
  double x;
  double y;
  double w;
  double h;
} FRect;

FPoint f_point(double x, double y);
FSize f_size(double width, double height);
FRect f_rect(double x, double y, double w, double h);
double f_rect_right(FRect rect);
double f_rect_bottom(FRect rect);
FPoint f_rect_center(FRect rect);
bool f_rect_contains(FRect rect, FPoint point);
bool f_rect_intersects(FRect rect, FRect other);
FRect f_rect_union(FRect rect, FRect other);
FRect f_rect_translated(FRect rect, double dx, double dy);
FRect f_rect_inset(FRect rect, double amount);

typedef struct {
  double scale;
  FPoint offset;
  FSize size;
} FViewport;

FViewport f_viewport_new(FSize size);
double f_viewport_clamp_scale(double scale);
FPoint f_viewport_screen_from_world(const FViewport *viewport, FPoint point);
FPoint f_viewport_world_from_screen(const FViewport *viewport, FPoint point);
FRect f_viewport_visible_world(const FViewport *viewport);
void f_viewport_zoom_at(FViewport *viewport, FPoint screen_point, double new_scale);
void f_viewport_pan(FViewport *viewport, double dx_screen, double dy_screen);
void f_viewport_fit(FViewport *viewport, FRect rect, double padding);

/* Uniform grid spatial index: O(cells) queries instead of O(blocks). */
typedef struct FSpatialGrid FSpatialGrid;

FSpatialGrid *f_spatial_grid_new(double cell_size);
void f_spatial_grid_insert(FSpatialGrid *grid, guint index, FRect rect);
void f_spatial_grid_query(const FSpatialGrid *grid, FRect rect,
                          GArray *out_indices);
void f_spatial_grid_clear(FSpatialGrid *grid);
void f_spatial_grid_free(FSpatialGrid *grid);

typedef struct {
  char *id;
  FRect rect;
  FRect clip;
  int64_t z;
  bool free;
  bool composed_object;
  bool has_clip;
  bool container;
} FBlockBox;

void f_block_box_free(FBlockBox *box);

typedef struct {
  GPtrArray *boxes;    /* FBlockBox*, insertion order */
  GHashTable *by_id;   /* id -> FBlockBox* (borrowed) */
  FRect bbox;
  FRect flow_bbox;
  double flow_width;
  double flow_height;
  FSpatialGrid *grid;
} FLayout;

typedef struct {
  double gap;
  double top;
  double left;
  double flow_width; /* 0 uses the note's legacy width */
  double (*anchor_offset)(const FBlock *object, const FBlock *anchor,
                          double width, gpointer user_data);
  gpointer anchor_user_data;
} FFlowOptions;

FFlowOptions f_flow_options_default(void);

/* `measure` returns the rendered height of a flow block for a given width. */
typedef double (*FMeasureFunc)(const FBlock *block, double width,
                               gpointer user_data);

/* Shared preferred geometry for composed objects; layout and text exclusions
 * must use the same clamping rules. */
double f_composition_object_width(const FBlock *block, double flow_width);
double f_composition_object_height(const FBlock *block, double width,
                                   FMeasureFunc measure,
                                   gpointer user_data);
double f_composition_float_x(const FBlock *block, FRect anchor_rect);
double f_composition_clamp_float_y(double proposed_offset,
                                   double anchor_base_y, double object_height,
                                   double region_top, double region_bottom);

FLayout *f_layout_note(const FNote *note, FMeasureFunc measure,
                       gpointer user_data);
FLayout *f_layout_note_with(const FNote *note, FFlowOptions options,
                            FMeasureFunc measure, gpointer user_data);
void f_layout_free(FLayout *layout);

FRect f_layout_rect(const FLayout *layout, const char *block_id);
FRect f_layout_flow_bbox(const FLayout *layout);
FBlockBox *f_layout_hit_test(const FLayout *layout, FPoint world);
/* Returns borrowed FBlockBox* pointers. Caller frees the array container. */
GPtrArray *f_layout_visible(const FLayout *layout, const FViewport *viewport,
                           double margin_screens);
GPtrArray *f_layout_recompose_order(const FLayout *layout);

FRect f_snap_rect(FRect rect, const FRect *others, size_t count,
                  double threshold);
FPlacement f_placement_from_drop(const FViewport *viewport, FPoint drop_screen,
                                 FPoint grab_offset, FSize size, int64_t z);
