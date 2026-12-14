#include <glib.h>

#include "core/model.h"
#include "layout/container_layout.h"

static double measure_block(const FBlock *block, double width,
                            gpointer user_data) {
  (void)block;
  (void)width;
  (void)user_data;
  return 40.0;
}

static FBlock *new_container(FNote *note, FContainerFlow flow, double width,
                             double height) {
  FBlock *container = f_block_new("container");
  container->content.container.flow = flow;
  container->content.container.gap = 10.0;
  container->content.container.padding_top = 0.0;
  container->content.container.padding_right = 0.0;
  container->content.container.padding_bottom = 0.0;
  container->content.container.padding_left = 0.0;
  container->has_composition = true;
  container->composition.width = width;
  container->composition.height = height;
  g_ptr_array_add(note->blocks, container);
  return container;
}

static FBlock *new_sized_block(FNote *note, const char *type, double width,
                               double height) {
  FBlock *block = f_block_new(type);
  block->has_composition = true;
  block->composition.width = width;
  block->composition.height = height;
  g_ptr_array_add(note->blocks, block);
  return block;
}

static void add_child(FBlock *container, const FBlock *child) {
  g_ptr_array_add(container->content.container.child_ids,
                  g_strdup(child->id));
}


static void test_vertical_and_horizontal_reflow(void) {
  FNote *note = f_note_new("Layouts");
  FBlock *vertical = new_container(note, F_CONTAINER_VERTICAL, 300.0, 200.0);
  FBlock *first = new_sized_block(note, "text", 0.0, 30.0);
  FBlock *second = new_sized_block(note, "image", 0.0, 50.0);
  add_child(vertical, first);
  add_child(vertical, second);

  GError *error = NULL;
  FContainerLayout *layout = f_container_layout_compute(
      note, vertical->id, f_rect(0.0, 0.0, 300.0, 200.0), measure_block,
      NULL, &error);
  g_assert_no_error(error);
  g_assert_nonnull(layout);
  const FContainerLayoutBox *first_box =
      f_container_layout_box(layout, first->id);
  const FContainerLayoutBox *second_box =
      f_container_layout_box(layout, second->id);
  g_assert_cmpfloat(first_box->rect.y, ==, 0.0);
  g_assert_cmpfloat(second_box->rect.y, ==, 40.0);
  g_assert_cmpfloat(first_box->rect.w, ==, 300.0);
  f_container_layout_free(layout);

  FBlock *horizontal = new_container(note, F_CONTAINER_HORIZONTAL, 300.0,
                                     100.0);
  FBlock *fixed = new_sized_block(note, "text", 80.0, 30.0);
  FBlock *flex = new_sized_block(note, "image", 0.0, 0.0);
  flex->composition.flex = 1.0;
  flex->composition.min_width = 50.0;
  flex->composition.max_width = 200.0;
  add_child(horizontal, fixed);
  add_child(horizontal, flex);
  layout = f_container_layout_compute(
      note, horizontal->id, f_rect(0.0, 0.0, 300.0, 100.0), measure_block,
      NULL, &error);
  g_assert_no_error(error);
  g_assert_nonnull(layout);
  const FContainerLayoutBox *fixed_box =
      f_container_layout_box(layout, fixed->id);
  const FContainerLayoutBox *flex_box =
      f_container_layout_box(layout, flex->id);
  g_assert_cmpfloat(fixed_box->rect.x, ==, 0.0);
  g_assert_cmpfloat(flex_box->rect.x, ==, 90.0);
  g_assert_cmpfloat(flex_box->rect.w, ==, 200.0);
  g_assert_cmpfloat(flex_box->rect.y, ==, 0.0);
  f_container_layout_free(layout);
  f_note_free(note);
}

static void test_free_coordinates_and_nested_scroll_clipping(void) {
  FNote *note = f_note_new("Free + scroll");
  FBlock *root = new_container(note, F_CONTAINER_FREE, 240.0, 180.0);
  FBlock *scroll = new_container(note, F_CONTAINER_SCROLL, 120.0, 80.0);
  scroll->content.container.scroll_y = 500.0;
  scroll->content.container.gap = 10.0;
  FBlock *one = new_sized_block(note, "text", 0.0, 60.0);
  FBlock *two = new_sized_block(note, "image", 0.0, 60.0);
  add_child(scroll, one);
  add_child(scroll, two);
  scroll->has_composition = true;
  scroll->composition.x = 20.0;
  scroll->composition.y = 25.0;
  scroll->composition.width = 120.0;
  scroll->composition.height = 80.0;
  add_child(root, scroll);

  GError *error = NULL;
  FContainerLayout *layout = f_container_layout_compute(
      note, root->id, f_rect(100.0, 200.0, 240.0, 180.0), measure_block,
      NULL, &error);
  g_assert_no_error(error);
  g_assert_nonnull(layout);
  const FContainerLayoutBox *scroll_box =
      f_container_layout_box(layout, scroll->id);
  const FContainerLayoutBox *one_box = f_container_layout_box(layout, one->id);
  const FContainerLayoutBox *two_box = f_container_layout_box(layout, two->id);
  g_assert_cmpfloat(scroll_box->rect.x, ==, 120.0);
  g_assert_cmpfloat(scroll_box->rect.y, ==, 225.0);
  g_assert_true(one_box->has_clip);
  g_assert_cmpfloat(one_box->clip.x, ==, 120.0);
  g_assert_cmpfloat(one_box->clip.y, ==, 225.0);
  g_assert_cmpfloat(one_box->rect.y, ==, 175.0);
  g_assert_cmpfloat(two_box->rect.y, ==, 245.0);
  GPtrArray *visible =
      f_container_layout_visible(layout, f_rect(120.0, 215.0, 5.0, 5.0));
  g_assert_cmpuint(visible->len, ==, 1);
  g_assert_cmpstr(((FContainerLayoutBox *)g_ptr_array_index(visible, 0))->id,
                  ==, root->id);
  g_ptr_array_unref(visible);
  const FContainerLayoutBox *outside_child =
      f_container_layout_hit_test(layout, f_point(125.0, 215.0));
  g_assert_nonnull(outside_child);
  g_assert_cmpstr(outside_child->id, ==, root->id);
  const FContainerLayoutBox *hit =
      f_container_layout_hit_test(layout, f_point(125.0, 230.0));
  g_assert_nonnull(hit);
  g_assert_cmpstr(hit->id, ==, one->id);
  f_container_layout_free(layout);
  f_note_free(note);
}

static void test_horizontal_scroll_clamps_and_clips(void) {
  FNote *note = f_note_new("Horizontal scroll");
  FBlock *root = new_container(note, F_CONTAINER_SCROLL, 100.0, 60.0);
  root->content.container.scroll_axis = F_CONTAINER_SCROLL_HORIZONTAL;
  root->content.container.scroll_x = 100.0;
  root->content.container.gap = 0.0;
  FBlock *one = new_sized_block(note, "text", 80.0, 20.0);
  FBlock *two = new_sized_block(note, "text", 80.0, 20.0);
  add_child(root, one);
  add_child(root, two);
  GError *error = NULL;
  FContainerLayout *layout = f_container_layout_compute(
      note, root->id, f_rect(0.0, 0.0, 100.0, 60.0), measure_block, NULL,
      &error);
  g_assert_no_error(error);
  g_assert_nonnull(layout);
  const FContainerLayoutBox *first = f_container_layout_box(layout, one->id);
  const FContainerLayoutBox *second = f_container_layout_box(layout, two->id);
  g_assert_cmpfloat(first->rect.x, ==, -60.0);
  g_assert_cmpfloat(second->rect.x, ==, 20.0);
  g_assert_cmpfloat(first->clip.w, ==, 100.0);
  g_assert_cmpfloat(layout->bounds.x, ==, 0.0);
  g_assert_cmpfloat(layout->bounds.y, ==, 0.0);
  g_assert_cmpfloat(layout->bounds.w, ==, 100.0);
  g_assert_cmpfloat(layout->bounds.h, ==, 60.0);
  g_assert_null(f_container_layout_hit_test(layout, f_point(-5.0, 10.0)));
  f_container_layout_free(layout);
  f_note_free(note);
}

static void test_document_layout_includes_container_members(void) {
  FNote *note = f_note_new("Document layout");
  note->layout.flow_width = 300.0;
  FBlock *root = new_container(note, F_CONTAINER_VERTICAL, 300.0, 0.0);
  FBlock *child = new_sized_block(note, "text", 0.0, 36.0);
  add_child(root, child);
  FDocumentRegion *region = f_document_region_new(0.0, 0.0, 350.0);
  g_ptr_array_add(region->block_ids, g_strdup(root->id));
  g_ptr_array_add(note->regions, region);
  g_assert_true(f_note_region_for_block(note, child->id) == region);

  FLayout *layout = f_layout_note(note, measure_block, NULL);
  FRect child_rect = f_layout_rect(layout, child->id);
  g_assert_cmpfloat(child_rect.x, ==, 0.0);
  g_assert_cmpfloat(child_rect.y, ==, 0.0);
  g_assert_cmpfloat(child_rect.w, ==, 300.0);
  g_assert_cmpfloat(child_rect.h, ==, 36.0);
  FBlockBox *hit = f_layout_hit_test(layout, f_point(12.0, 12.0));
  g_assert_nonnull(hit);
  g_assert_cmpstr(hit->id, ==, child->id);
  g_assert_false(hit->free);

  FBlock *free_root = new_container(note, F_CONTAINER_FREE, 160.0, 0.0);
  FBlock *free_child = new_sized_block(note, "text", 60.0, 30.0);
  free_child->composition.x = 10.0;
  free_child->composition.y = 5.0;
  add_child(free_root, free_child);
  layout = f_layout_note(note, measure_block, NULL);
  FBlockBox *free_box = g_hash_table_lookup(layout->by_id, free_child->id);
  g_assert_nonnull(free_box);
  g_assert_true(free_box->free);
  f_layout_free(layout);

  layout = f_layout_note(note, measure_block, NULL);
  FViewport viewport = f_viewport_new(f_size(300.0, 80.0));
  GPtrArray *visible = f_layout_visible(layout, &viewport, 0.0);
  bool child_visible = false;
  for (guint i = 0; i < visible->len; i++) {
    FBlockBox *box = g_ptr_array_index(visible, i);
    if (g_strcmp0(box->id, child->id) == 0) {
      child_visible = true;
    }
  }
  g_assert_true(child_visible);
  g_ptr_array_unref(visible);
  f_layout_free(layout);
  f_note_free(note);
}

static void test_container_persistence_and_independent_copy(void) {
  FNote *note = f_note_new("Round trip");
  FBlock *container = new_container(note, F_CONTAINER_HORIZONTAL, 420.0, 90.0);
  container->content.container.align = F_CONTAINER_ALIGN_CENTER;
  container->content.container.scroll_axis = F_CONTAINER_SCROLL_BOTH;
  container->content.container.padding_left = 18.0;
  container->content.container.scroll_x = 22.0;
  FBlock *child = new_sized_block(note, "text", 0.0, 0.0);
  child->composition.flex = 2.0;
  add_child(container, child);

  char *json = f_note_to_pretty_json(note);
  GError *error = NULL;
  FNote *copy = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(copy);
  g_assert_true(f_note_validate(copy, &error));
  g_assert_no_error(error);
  FBlock *copy_container = g_ptr_array_index(copy->blocks, 0);
  FBlock *copy_child = g_ptr_array_index(copy->blocks, 1);
  g_assert_cmpint(copy_container->content.container.flow, ==,
                  F_CONTAINER_HORIZONTAL);
  g_assert_cmpint(copy_container->content.container.align, ==,
                  F_CONTAINER_ALIGN_CENTER);
  g_assert_cmpint(copy_container->content.container.scroll_axis, ==,
                  F_CONTAINER_SCROLL_BOTH);
  g_assert_cmpfloat(copy_container->content.container.padding_left, ==, 18.0);
  g_assert_cmpfloat(copy_child->composition.flex, ==, 2.0);
  g_assert_cmpstr(g_ptr_array_index(copy_container->content.container.child_ids,
                                    0),
                  ==, copy_child->id);
  g_assert_true(copy_container->content.container.child_ids !=
                container->content.container.child_ids);
  f_note_free(copy);
  f_note_free(note);
  g_free(json);
}

static void test_invalid_container_graphs_rejected(void) {
  FNote *note = f_note_new("Cycle");
  FBlock *first = new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
  FBlock *second = new_container(note, F_CONTAINER_HORIZONTAL, 100.0, 80.0);
  add_child(first, second);
  add_child(second, first);
  GError *error = NULL;
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_note_free(note);

  note = f_note_new("Missing reference");
  first = new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
  g_ptr_array_add(first->content.container.child_ids, g_strdup("missing"));
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_note_free(note);

  note = f_note_new("Depth limit");
  first = new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
  FBlock *parent = first;
  for (guint i = 1; i < F_MAX_CONTAINER_DEPTH + 1; i++) {
    FBlock *child_container =
        new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
    add_child(parent, child_container);
    parent = child_container;
  }
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_note_free(note);

  note = f_note_new("Multiple parents");
  first = new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
  second = new_container(note, F_CONTAINER_VERTICAL, 200.0, 100.0);
  FBlock *child = f_block_text("shared");
  g_ptr_array_add(note->blocks, child);
  add_child(first, child);
  add_child(second, child);
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_note_free(note);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/container-layout/vertical-horizontal-flex",
                  test_vertical_and_horizontal_reflow);
  g_test_add_func("/container-layout/free-nested-scroll-clip",
                  test_free_coordinates_and_nested_scroll_clipping);
  g_test_add_func("/container-layout/horizontal-scroll",
                  test_horizontal_scroll_clamps_and_clips);
  g_test_add_func("/container-layout/document-integration",
                  test_document_layout_includes_container_members);
  g_test_add_func("/container-layout/persistence-copy",
                  test_container_persistence_and_independent_copy);
  g_test_add_func("/container-layout/invalid-graphs",
                  test_invalid_container_graphs_rejected);
  return g_test_run();
}