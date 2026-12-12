#include <glib.h>
#include <math.h>

#include "core/model.h"
#include "layout/layout.h"

static double measure(const FBlock *block, double width, gpointer user_data) {
  switch (block->kind) {
    case F_BLOCK_TEXT:
      return 20.0 * (double)block->content.text.paragraphs->len + width / 100.0;
    case F_BLOCK_TABLE:
      return 24.0 * (double)block->content.table.rows;
    case F_BLOCK_DRAWING:
      return 300.0;
    default:
      return 180.0;
  }
}

static FNote *note_with_blocks(guint count) {
  FNote *note = f_note_new("");
  for (guint i = 0; i < count; i++) {
    char *text = g_strdup_printf("bloque %u", i);
    FBlock *block = f_block_text(text);
    g_free(text);
    if (i % 10 == 0) {
      f_placement_clear(&block->placement);
      block->placement =
          f_placement_free(800.0 + (double)i, (double)i * 10.0, 220.0, 90.0);
    }
    g_ptr_array_add(note->blocks, block);
  }
  return note;
}

static void test_flow_stacks_and_free_keeps_position(void) {
  FNote *note = note_with_blocks(12);
  FLayout *layout = f_layout_note(note, measure, NULL);
  FRect free_rect = f_layout_rect(layout, ((FBlock *)g_ptr_array_index(note->blocks, 0))->id);
  FRect flow_a = f_layout_rect(layout, ((FBlock *)g_ptr_array_index(note->blocks, 1))->id);
  FRect flow_b = f_layout_rect(layout, ((FBlock *)g_ptr_array_index(note->blocks, 2))->id);
  g_assert_true(f_placement_is_free(
      &((FBlock *)g_ptr_array_index(note->blocks, 0))->placement));
  g_assert_cmpfloat(free_rect.x, ==, 800.0);
  g_assert_cmpfloat(flow_a.x, ==, 0.0);
  g_assert_cmpfloat(flow_b.y, >, f_rect_bottom(flow_a));
  f_layout_free(layout);
  f_note_free(note);
}

static void test_flow_options_reflow_at_region_origin_and_width(void) {
  FNote *note = note_with_blocks(4);
  FFlowOptions options = f_flow_options_default();
  options.left = -120.0;
  options.top = 35.0;
  options.flow_width = 400.0;
  FLayout *layout = f_layout_note_with(note, options, measure, NULL);
  FBlock *first_flow = g_ptr_array_index(note->blocks, 1);
  FBlock *second_flow = g_ptr_array_index(note->blocks, 2);
  FRect first_rect = f_layout_rect(layout, first_flow->id);
  FRect second_rect = f_layout_rect(layout, second_flow->id);
  FRect flow_bbox = f_layout_flow_bbox(layout);
  g_assert_cmpfloat(layout->flow_width, ==, 400.0);
  g_assert_cmpfloat(first_rect.x, ==, -120.0);
  g_assert_cmpfloat(first_rect.y, ==, 35.0);
  g_assert_cmpfloat(first_rect.w, ==, 400.0);
  g_assert_cmpfloat(second_rect.y, >, f_rect_bottom(first_rect));
  g_assert_cmpfloat(flow_bbox.x, ==, -120.0);
  g_assert_cmpfloat(flow_bbox.y, ==, 35.0);
  g_assert_cmpfloat(flow_bbox.w, ==, 400.0);
  g_assert_cmpfloat(f_rect_right(layout->bbox), >=, 280.0);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_bbox_contains_everything(void) {
  FNote *note = note_with_blocks(50);
  FLayout *layout = f_layout_note(note, measure, NULL);
  for (guint i = 0; i < layout->boxes->len; i++) {
    FBlockBox *box = g_ptr_array_index(layout->boxes, i);
    g_assert_cmpfloat(layout->bbox.x, <=, box->rect.x);
    g_assert_cmpfloat(layout->bbox.y, <=, box->rect.y);
    g_assert_cmpfloat(f_rect_right(layout->bbox), >=, f_rect_right(box->rect));
    g_assert_cmpfloat(f_rect_bottom(layout->bbox), >=, f_rect_bottom(box->rect));
  }
  f_layout_free(layout);
  f_note_free(note);
}

static void test_hit_testing_at_all_zooms(void) {
  FNote *note = note_with_blocks(10);
  FLayout *layout = f_layout_note(note, measure, NULL);
  FBlockBox *target = g_ptr_array_index(layout->boxes, 3);
  double scales[] = {0.25, 1.0, 4.0};
  for (int i = 0; i < 3; i++) {
    FViewport viewport = f_viewport_new(f_size(1200.0, 800.0));
    viewport.scale = scales[i];
    FPoint screen = f_viewport_screen_from_world(&viewport, f_rect_center(target->rect));
    FPoint world = f_viewport_world_from_screen(&viewport, screen);
    FBlockBox *hit = f_layout_hit_test(layout, world);
    g_assert_nonnull(hit);
    g_assert_cmpstr(hit->id, ==, target->id);
  }
  f_layout_free(layout);
  f_note_free(note);
}

static void test_zoom_keeps_point_under_cursor(void) {
  FViewport viewport = f_viewport_new(f_size(1000.0, 700.0));
  FPoint screen = f_point(400.0, 300.0);
  FPoint before = f_viewport_world_from_screen(&viewport, screen);
  f_viewport_zoom_at(&viewport, screen, 2.5);
  FPoint after = f_viewport_world_from_screen(&viewport, screen);
  g_assert_cmpfloat(fabs(before.x - after.x), <, 1e-9);
  g_assert_cmpfloat(fabs(before.y - after.y), <, 1e-9);
}

static void test_fit_document_and_all(void) {
  FNote *note = note_with_blocks(20);
  FLayout *layout = f_layout_note(note, measure, NULL);
  FViewport viewport = f_viewport_new(f_size(1000.0, 700.0));
  f_viewport_fit(&viewport, f_layout_flow_bbox(layout), 24.0);
  g_assert_cmpfloat(viewport.scale, <=, 1.0);
  g_assert_cmpfloat(viewport.scale, >=, F_LAYOUT_MIN_ZOOM);
  f_viewport_fit(&viewport, layout->bbox, 24.0);
  g_assert_cmpfloat(layout->bbox.w, >=, layout->flow_width);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_recompose_order_is_visual(void) {
  FNote *note = note_with_blocks(10);
  FLayout *layout = f_layout_note(note, measure, NULL);
  GPtrArray *order = f_layout_recompose_order(layout);
  g_assert_cmpuint(order->len, ==, 10);
  double previous_y = -1e18;
  for (guint i = 0; i < order->len; i++) {
    FRect rect = f_layout_rect(layout, g_ptr_array_index(order, i));
    g_assert_cmpfloat(rect.y, >=, previous_y);
    previous_y = rect.y;
  }
  g_ptr_array_unref(order);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_snapping_to_guides(void) {
  FRect rect = f_rect(103.0, 50.0, 100.0, 40.0);
  FRect other = f_rect(100.0, 200.0, 100.0, 40.0);
  FRect snapped = f_snap_rect(rect, &other, 1, 8.0);
  g_assert_cmpfloat(snapped.x, ==, 100.0);
  FRect far = f_snap_rect(f_rect(300.0, 300.0, 10.0, 10.0), &other, 1, 8.0);
  g_assert_cmpfloat(far.x, ==, 300.0);
}

static void test_drop_converts_to_world(void) {
  FViewport viewport = f_viewport_new(f_size(1000.0, 700.0));
  viewport.offset = f_point(20.0, 10.0);
  viewport.scale = 2.0;
  FPlacement placement = f_placement_from_drop(
      &viewport, f_point(220.0, 210.0), f_point(10.0, 10.0),
      f_size(200.0, 100.0), 7);
  g_assert_true(f_placement_is_free(&placement));
  g_assert_cmpfloat(placement.x, ==, 120.0);
  g_assert_cmpfloat(placement.y, ==, 105.0);
  g_assert_cmpfloat(placement.w, ==, 200.0);
  g_assert_cmpfloat(placement.h, ==, 100.0);
  g_assert_cmpint(placement.z, ==, 7);
  f_placement_clear(&placement);
}

static void test_five_hundred_blocks_layout_quickly(void) {
  FNote *note = note_with_blocks(500);
  g_test_timer_start();
  FLayout *layout = f_layout_note(note, measure, NULL);
  double elapsed = g_test_timer_elapsed();
  g_assert_cmpuint(layout->boxes->len, ==, 500);
  g_assert_cmpfloat(elapsed, <, 0.1);
  FViewport viewport = f_viewport_new(f_size(1200.0, 800.0));
  GPtrArray *visible = f_layout_visible(layout, &viewport, 2.0);
  g_assert_cmpuint(visible->len, >, 0);
  g_assert_cmpuint(visible->len, <, 500);
  g_ptr_array_unref(visible);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_table_and_drawing_have_intrinsic_heights(void) {
  FNote *note = f_note_new("");
  FBlock *table = f_block_new("table");
  f_table_set_cell(&table->content.table, 0, 0, "x");
  table->content.table.rows = 10;
  table->content.table.cols = 4;
  g_ptr_array_add(note->blocks, table);
  g_ptr_array_add(note->blocks, f_block_new("drawing"));
  FLayout *layout = f_layout_note(note, measure, NULL);
  FRect table_rect = f_layout_rect(layout, ((FBlock *)g_ptr_array_index(note->blocks, 0))->id);
  FRect drawing_rect = f_layout_rect(layout, ((FBlock *)g_ptr_array_index(note->blocks, 1))->id);
  g_assert_cmpfloat(table_rect.h, ==, 240.0);
  g_assert_cmpfloat(drawing_rect.h, ==, 300.0);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_negative_and_huge_coordinates(void) {
  FNote *note = f_note_new("");
  FBlock *tiny = f_block_text("x");
  f_placement_clear(&tiny->placement);
  tiny->placement = f_placement_free(-1e7, -1e7, 10, 10);
  FBlock *huge = f_block_text("y");
  f_placement_clear(&huge->placement);
  huge->placement = f_placement_free(1e12, 1e12, 10, 10);
  g_ptr_array_add(note->blocks, tiny);
  g_ptr_array_add(note->blocks, huge);
  FLayout *layout = f_layout_note(note, measure, NULL);
  FBlockBox *hit = f_layout_hit_test(layout, f_point(-1e7 + 5, -1e7 + 5));
  g_assert_nonnull(hit);
  g_assert_cmpstr(hit->id, ==, tiny->id);
  FViewport viewport = f_viewport_new(f_size(800.0, 600.0));
  viewport.offset = f_point(1e12, 1e12);
  GPtrArray *visible = f_layout_visible(layout, &viewport, 0.0);
  g_assert_nonnull(visible);
  g_ptr_array_unref(visible);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_free_text_grows_to_fit_content(void) {
  FNote *note = f_note_new("");
  FBlock *block = f_block_text("uno");
  /* Ten paragraphs need ~200px at width 100, but placement says 30. */
  for (int i = 0; i < 9; i++) {
    g_ptr_array_add(block->content.text.paragraphs,
                    f_paragraph_body("extra"));
  }
  f_placement_clear(&block->placement);
  block->placement = f_placement_free(0, 0, 100.0, 30.0);
  char *id = g_strdup(block->id);
  g_ptr_array_add(note->blocks, block);
  FLayout *layout = f_layout_note(note, measure, NULL);
  FRect rect = f_layout_rect(layout, id);
  g_assert_cmpfloat(rect.h, >=, 200.0);
  f_layout_free(layout);
  f_note_free(note);
  g_free(id);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/layout/flow-free", test_flow_stacks_and_free_keeps_position);
  g_test_add_func("/layout/region-origin-width",
                  test_flow_options_reflow_at_region_origin_and_width);
  g_test_add_func("/layout/bbox", test_bbox_contains_everything);
  g_test_add_func("/layout/hit-zoom", test_hit_testing_at_all_zooms);
  g_test_add_func("/layout/zoom-anchor", test_zoom_keeps_point_under_cursor);
  g_test_add_func("/layout/fit", test_fit_document_and_all);
  g_test_add_func("/layout/recompose", test_recompose_order_is_visual);
  g_test_add_func("/layout/snap", test_snapping_to_guides);
  g_test_add_func("/layout/drop", test_drop_converts_to_world);
  g_test_add_func("/layout/perf-500", test_five_hundred_blocks_layout_quickly);
  g_test_add_func("/layout/intrinsic", test_table_and_drawing_have_intrinsic_heights);
  g_test_add_func("/layout/extreme-coords", test_negative_and_huge_coordinates);
  g_test_add_func("/layout/free-text-grows", test_free_text_grows_to_fit_content);
  return g_test_run();
}
