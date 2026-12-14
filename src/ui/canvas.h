#pragma once

#include <gtk/gtk.h>

#include "core/model.h"
#include "layout/layout.h"
#include "render/theme.h"

#define F_TYPE_CANVAS (f_canvas_get_type())
G_DECLARE_FINAL_TYPE(FCanvas, f_canvas, F, CANVAS, GtkBox)

/* Called to resolve an asset hash to an absolute path. */
typedef char *(*FAssetResolver)(gpointer user_data, const char *hash);

/* Plugin block callbacks; the window owns the plugin registry. */
typedef bool (*FPluginRenderFunc)(gpointer user_data, const char *plugin_id,
                                  const char *block_type, const char *block_id,
                                  const char *state_json, cairo_t *cr,
                                  FRect rect, char **error);
typedef char *(*FPluginEventFunc)(gpointer user_data, const char *plugin_id,
                                  const char *block_type, const char *block_id,
                                  const char *state_json,
                                  const char *event_json, char **error);
/* Non-blocking event: the result arrives through
 * f_canvas_plugin_event_done() on the main loop. */
typedef bool (*FPluginEventAsyncFunc)(gpointer user_data, const char *plugin_id,
                                      const char *block_type,
                                      const char *block_id,
                                      const char *state_json,
                                      const char *event_json, char **error);
/* Hit-tests a declarative widget at block-local coordinates; returns an
 * allocated event JSON when something was hit. */
typedef char *(*FPluginHitFunc)(gpointer user_data, const char *plugin_id,
                                const char *block_type, const char *block_id,
                                const char *state_json, double x, double y);

FCanvas *f_canvas_new(void);

/* The note is borrowed: the owner keeps it alive while it is displayed. */
void f_canvas_set_note(FCanvas *canvas, FNote *note);
FNote *f_canvas_get_note(FCanvas *canvas);
FDocumentRegion *f_canvas_active_document_region(FCanvas *canvas);
bool f_canvas_create_document_region(FCanvas *canvas, double world_x,
                                    double world_y);
bool f_canvas_create_free_text(FCanvas *canvas, double world_x,
                               double world_y);
void f_canvas_pointer_world(FCanvas *canvas, double *world_x,
                            double *world_y);
bool f_canvas_duplicate_active_document_region(FCanvas *canvas);
bool f_canvas_delete_active_document_region(FCanvas *canvas);
bool f_canvas_align_active_region_x(FCanvas *canvas);
bool f_canvas_align_active_region_y(FCanvas *canvas);
size_t f_canvas_word_count(FCanvas *canvas);
void f_canvas_rebase_editor_word_count(FCanvas *canvas);

void f_canvas_set_theme(FCanvas *canvas, FTheme theme);
void f_canvas_set_asset_resolver(FCanvas *canvas, FAssetResolver resolver,
                                gpointer user_data);
void f_canvas_set_plugin_handlers(FCanvas *canvas, FPluginRenderFunc render,
                                 FPluginEventFunc event, gpointer user_data);
void f_canvas_set_plugin_event_async(FCanvas *canvas,
                                     FPluginEventAsyncFunc event);
void f_canvas_set_plugin_hit(FCanvas *canvas, FPluginHitFunc hit);
/* Applies the result of an async plugin event (state and/or error owned by
 * the caller). */
void f_canvas_plugin_event_done(FCanvas *canvas, const char *block_id,
                               const char *state_json, const char *error);

/* Embeds a live web view over a web block. Returns false when the build has
 * no WebKit support. The engine is released when the view is closed or the
 * note changes. */
bool f_canvas_open_web(FCanvas *canvas, const char *block_id);
void f_canvas_close_web(FCanvas *canvas);
void f_canvas_set_grid(FCanvas *canvas, bool show);
bool f_canvas_grid(FCanvas *canvas);
void f_canvas_set_snap(FCanvas *canvas, bool snap);

double f_canvas_zoom(FCanvas *canvas);
void f_canvas_set_zoom(FCanvas *canvas, double zoom);
void f_canvas_view(FCanvas *canvas, double *zoom, double *offset_x,
                   double *offset_y);
void f_canvas_restore_view(FCanvas *canvas, double zoom, double offset_x,
                          double offset_y);
void f_canvas_fit_flow(FCanvas *canvas);
bool f_canvas_fit_region(FCanvas *canvas, const char *region_id);
bool f_canvas_fit_active_region(FCanvas *canvas);
bool f_canvas_fit_main_region(FCanvas *canvas);
bool f_canvas_navigate_region(FCanvas *canvas, int direction);
bool f_canvas_fit_selection(FCanvas *canvas);
void f_canvas_fit_all(FCanvas *canvas);
/* Defers the fit until the drawing area has its real allocation. */
void f_canvas_schedule_fit_all(FCanvas *canvas);

GPtrArray *f_canvas_selected_ids(FCanvas *canvas); /* char*, caller owns */
void f_canvas_select(FCanvas *canvas, const char *block_id);
void f_canvas_select_all(FCanvas *canvas);
void f_canvas_clear_selection(FCanvas *canvas);

void f_canvas_undo(FCanvas *canvas);
void f_canvas_redo(FCanvas *canvas);
bool f_canvas_can_undo(FCanvas *canvas);
bool f_canvas_can_redo(FCanvas *canvas);

void f_canvas_add_block(FCanvas *canvas, FBlock *block); /* takes ownership */
/* Anchors a new composition object at the live or most recently committed
 * editor caret. Returns false when no text insertion point is available. */
bool f_canvas_anchor_block_to_edit_position(FCanvas *canvas, FBlock *block);
bool f_canvas_has_edit_position(FCanvas *canvas);
bool f_canvas_set_composition_mode(FCanvas *canvas, FCompositionMode mode);
void f_canvas_begin_edit_at_position(FCanvas *canvas, const char *block_id,
                                     guint32 paragraph, guint64 byte_offset);
void f_canvas_delete_selection(FCanvas *canvas);
void f_canvas_duplicate_selection(FCanvas *canvas);
bool f_canvas_group_selection(FCanvas *canvas);
bool f_canvas_ungroup_selection(FCanvas *canvas);
bool f_canvas_selection_is_group(FCanvas *canvas);
bool f_canvas_create_container(FCanvas *canvas, FContainerFlow flow,
                               double world_x, double world_y);
bool f_canvas_set_container_flow(FCanvas *canvas, FContainerFlow flow);
void f_canvas_recompose(FCanvas *canvas);
/* Adjusts the active document region and reflows only its members. */
bool f_canvas_adjust_document_width(FCanvas *canvas, double delta);
void f_canvas_align_selection(FCanvas *canvas, int alignment);
void f_canvas_begin_edit(FCanvas *canvas, const char *block_id);
void f_canvas_begin_edit_direct(FCanvas *canvas, const char *block_id);
bool f_canvas_is_editing(FCanvas *canvas);
void f_canvas_commit_edit(FCanvas *canvas);

/* Notifies the canvas that the note content changed externally (e.g. a
 * drawing edit) so layout, caches and undo bookkeeping are refreshed. */
void f_canvas_note_modified(FCanvas *canvas);
void f_canvas_push_undo(FCanvas *canvas);

void f_canvas_queue_draw(FCanvas *canvas);

/* Widget coordinates (logical pixels) to world coordinates. */
FPoint f_canvas_widget_to_world(FCanvas *canvas, double x, double y);

enum {
  F_ALIGN_LEFT = 0,
  F_ALIGN_CENTER_H,
  F_ALIGN_RIGHT,
  F_ALIGN_TOP,
  F_ALIGN_CENTER_V,
  F_ALIGN_BOTTOM,
};
