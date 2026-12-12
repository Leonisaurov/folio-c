#include <glib.h>
#include <math.h>
#include <string.h>

#include "layout/composition.h"
#include "layout/text_composition.h"

static void test_multiple_exclusions_are_merged_and_clipped(void) {
  FRect content = {-100.0, 0.0, 600.0, 300.0};
  FRect exclusions[] = {{-20.0, 10.0, 100.0, 100.0},
                        {60.0, 5.0, 120.0, 50.0},
                        {250.0, 20.0, 60.0, 40.0}};
  FTextLineFragments line = {0};
  GError *error = NULL;
  g_assert_true(f_composition_get_line_fragments(
      content, 20.0, 18.0, 40.0, exclusions, G_N_ELEMENTS(exclusions), 10.0,
      &line, &error));
  g_assert_no_error(error);
  g_assert_true(line.has_space);
  g_assert_cmpuint(line.fragments->len, ==, 3);
  FTextLineFragment first = g_array_index(line.fragments, FTextLineFragment, 0);
  FTextLineFragment second =
      g_array_index(line.fragments, FTextLineFragment, 1);
  FTextLineFragment third =
      g_array_index(line.fragments, FTextLineFragment, 2);
  g_assert_cmpfloat(first.x, ==, -100.0);
  g_assert_cmpfloat(first.width, ==, 70.0);
  g_assert_cmpfloat(second.x, ==, 190.0);
  g_assert_cmpfloat(second.width, ==, 50.0);
  g_assert_cmpfloat(third.x, ==, 320.0);
  g_assert_cmpfloat(third.width, ==, 180.0);
  f_text_line_fragments_clear(&line);
}

static void test_vertical_band_and_unblocked_content(void) {
  FRect content = {0.0, -50.0, 400.0, 250.0};
  FRect exclusion = {20.0, 100.0, 100.0, 50.0};
  FTextLineFragments line = {0};
  GError *error = NULL;
  g_assert_true(f_composition_get_line_fragments(
      content, -30.0, 18.0, 80.0, &exclusion, 1, 0.0, &line, &error));
  g_assert_no_error(error);
  g_assert_true(line.has_space);
  g_assert_cmpuint(line.fragments->len, ==, 1);
  FTextLineFragment fragment =
      g_array_index(line.fragments, FTextLineFragment, 0);
  g_assert_cmpfloat(fragment.x, ==, 0.0);
  g_assert_cmpfloat(fragment.width, ==, 400.0);
  g_assert_cmpfloat(line.next_y, ==, -30.0);
  f_text_line_fragments_clear(&line);
}

static void test_blocked_line_advances_to_object_bottom(void) {
  FRect content = {0.0, 0.0, 200.0, 200.0};
  FRect exclusion = {-4.0, 0.0, 208.0, 30.0};
  FTextLineFragments line = {0};
  GError *error = NULL;
  g_assert_true(f_composition_get_line_fragments(
      content, 10.0, 12.0, 20.0, &exclusion, 1, 0.0, &line, &error));
  g_assert_no_error(error);
  g_assert_false(line.has_space);
  g_assert_cmpuint(line.fragments->len, ==, 0);
  g_assert_cmpfloat(line.next_y, ==, 30.0);
  g_assert_cmpfloat(line.next_y, >, 10.0);
  f_text_line_fragments_clear(&line);
}

static void test_invalid_geometry_is_rejected(void) {
  FRect content = {0.0, 0.0, 200.0, 200.0};
  FRect exclusion = {0.0, 0.0, -1.0, 10.0};
  FTextLineFragments line = {0};
  GError *error = NULL;
  g_assert_false(f_composition_get_line_fragments(
      content, 10.0, 12.0, 20.0, &exclusion, 1, 0.0, &line, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_text_line_fragments_clear(&line);

  g_assert_false(f_composition_get_line_fragments(
      content, 10.0, 12.0, 201.0, NULL, 0, 0.0, &line, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  f_text_line_fragments_clear(&line);
}

static PangoContext *test_pango_context(void) {
  return pango_font_map_create_context(
      PANGO_FONT_MAP(pango_cairo_font_map_get_default()));
}

static void test_pango_paragraph_preserves_byte_ranges_and_carets(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  PangoAttrList *attributes = pango_attr_list_new();
  PangoAttribute *bold = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
  bold->start_index = 0;
  bold->end_index = 3;
  pango_attr_list_insert(attributes, bold);
  const char *text = "uno café — texto suficientemente largo para partir en líneas";
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, (FRect){0.0, 0.0, 150.0, 400.0}, 0.0, 24.0, 10.0, NULL,
      0, 0.0, font, attributes, &paragraph, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(paragraph.lines->len, >, 1);
  guint expected_start = 0;
  for (guint i = 0; i < paragraph.lines->len; i++) {
    FComposedTextLine *line = g_ptr_array_index(paragraph.lines, i);
    g_assert_cmpuint(line->start_byte, ==, expected_start);
    g_assert_cmpuint(line->fragments->len, ==, 1);
    FComposedTextFragment *fragment = g_ptr_array_index(line->fragments, 0);
    g_assert_cmpuint(fragment->start_byte, ==, line->start_byte);
    g_assert_cmpuint(fragment->end_byte, ==, line->end_byte);
    guint local_start = fragment->start_byte - fragment->layout_text_start;
    char *expected = g_strndup(text + fragment->start_byte,
                               fragment->end_byte - fragment->start_byte);
    char *actual = g_strndup(pango_layout_get_text(fragment->layout) + local_start,
                             fragment->end_byte - fragment->start_byte);
    g_assert_cmpstr(actual, ==, expected);
    g_free(actual);
    g_free(expected);
    expected_start = line->end_byte;
  }
  g_assert_cmpuint(expected_start, ==, strlen(text));
  FComposedTextLine *first_line = g_ptr_array_index(paragraph.lines, 0);
  FComposedTextFragment *first_fragment =
      g_ptr_array_index(first_line->fragments, 0);
  double cursor_x = 0.0;
  g_assert_true(f_composed_fragment_cursor_x(first_fragment,
                                             first_fragment->start_byte, false,
                                             &cursor_x));
  g_assert_true(isfinite(cursor_x));
  GArray *selection = f_composed_fragment_selection_rects(
      first_fragment, first_fragment->start_byte, first_fragment->end_byte,
      &error);
  g_assert_no_error(error);
  g_assert_cmpuint(selection->len, >, 0);
  g_array_unref(selection);

  f_composed_paragraph_clear(&paragraph);
  pango_attr_list_unref(attributes);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_rtl_composition_uses_rightmost_fragment_first(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  const char *text = "مرحبا بالعالم هذا نص عربي طويل لاختبار اتجاه القراءة";
  FRect exclusion = {120.0, 0.0, 60.0, 20.0};
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, (FRect){0.0, 0.0, 300.0, 160.0}, 0.0, 20.0, 20.0,
      &exclusion, 1, 0.0, font, NULL, &paragraph, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(paragraph.lines->len, >, 1);
  FComposedTextLine *first = g_ptr_array_index(paragraph.lines, 0);
  FComposedTextFragment *first_fragment =
      g_ptr_array_index(first->fragments, 0);
  g_assert_cmpfloat(first_fragment->rect.x, ==, 180.0);
  FComposedTextLine *last =
      g_ptr_array_index(paragraph.lines, paragraph.lines->len - 1);
  FComposedTextFragment *last_fragment =
      g_ptr_array_index(last->fragments, 0);
  g_assert_cmpfloat(last_fragment->rect.x, ==, 0.0);

  f_composed_paragraph_clear(&paragraph);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_fully_blocked_paragraph_advances_without_looping(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  FRect exclusion = {0.0, 0.0, 200.0, 30.0};
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, "texto", (FRect){0.0, 0.0, 200.0, 100.0}, 0.0, 18.0, 10.0,
      &exclusion, 1, 0.0, font, NULL, &paragraph, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(paragraph.lines->len, ==, 1);
  FComposedTextLine *line = g_ptr_array_index(paragraph.lines, 0);
  g_assert_cmpfloat(line->y, ==, 30.0);
  f_composed_paragraph_clear(&paragraph);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_cursor_and_selection_reject_interior_grapheme_offsets(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  const char *text = "a\xCC\x81" "b"; /* a + combining acute + b */
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, (FRect){0.0, 0.0, 200.0, 60.0}, 0.0, 20.0, 1.0, NULL, 0,
      0.0, font, NULL, &paragraph, &error));
  g_assert_no_error(error);
  FComposedTextLine *line = g_ptr_array_index(paragraph.lines, 0);
  FComposedTextFragment *fragment = g_ptr_array_index(line->fragments, 0);
  double x = 0.0;
  g_assert_false(f_composed_fragment_cursor_x(fragment, 1, false, &x));
  g_assert_true(f_composed_fragment_cursor_x(fragment, 3, false, &x));
  GArray *selection =
      f_composed_fragment_selection_rects(fragment, 0, 1, &error);
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  g_assert_cmpuint(selection->len, ==, 0);
  g_array_unref(selection);
  f_composed_paragraph_clear(&paragraph);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_wide_glyph_defers_until_it_fits(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 96");
  FRect exclusion = {75.0, 0.0, 50.0, 18.0};
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, "W", (FRect){0.0, 0.0, 200.0, 300.0}, 0.0, 18.0, 1.0,
      &exclusion, 1, 0.0, font, NULL, &paragraph, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(paragraph.lines->len, ==, 1);
  FComposedTextLine *line = g_ptr_array_index(paragraph.lines, 0);
  FComposedTextFragment *fragment = g_ptr_array_index(line->fragments, 0);
  g_assert_cmpfloat(line->y, ==, 18.0);
  PangoLayoutLine *pango_line = pango_layout_get_line_readonly(fragment->layout, 0);
  PangoRectangle logical;
  pango_layout_line_get_extents(pango_line, NULL, &logical);
  g_assert_cmpfloat((double)logical.width / PANGO_SCALE, <=,
                    fragment->rect.w);
  f_composed_paragraph_clear(&paragraph);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_large_unexcluded_paragraph_composes_as_one_shaping_pass(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  GString *text = g_string_sized_new(36000);
  for (guint i = 0; i < 6000; i++) {
    g_string_append(text, "folio ");
  }
  FComposedParagraph paragraph = {0};
  GError *error = NULL;
  g_test_timer_start();
  g_assert_true(f_composition_compose_paragraph(
      context, text->str, (FRect){0.0, 0.0, 140.0, 100000.0}, 0.0, 1.0, 1.0,
      NULL, 0, 0.0, font, NULL, &paragraph, &error));
  double elapsed = g_test_timer_elapsed();
  g_assert_no_error(error);
  g_assert_cmpuint(paragraph.lines->len, >, 100);
  g_assert_cmpuint(paragraph.text_length, ==, text->len);
  guint expected_start = 0;
  for (guint i = 0; i < paragraph.lines->len; i++) {
    FComposedTextLine *line = g_ptr_array_index(paragraph.lines, i);
    g_assert_cmpuint(line->start_byte, ==, expected_start);
    g_assert_cmpuint(line->end_byte, >=, line->start_byte);
    expected_start = line->end_byte;
  }
  g_assert_cmpuint(expected_start, ==, text->len);
  g_test_message("compuso %" G_GSIZE_FORMAT " bytes en %.3f s", text->len,
                 elapsed);
  f_composed_paragraph_clear(&paragraph);
  g_string_free(text, TRUE);
  pango_font_description_free(font);
  g_object_unref(context);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/composition/multiple-exclusions",
                  test_multiple_exclusions_are_merged_and_clipped);
  g_test_add_func("/composition/vertical-band",
                  test_vertical_band_and_unblocked_content);
  g_test_add_func("/composition/blocked-line-advance",
                  test_blocked_line_advances_to_object_bottom);
  g_test_add_func("/composition/invalid-geometry",
                  test_invalid_geometry_is_rejected);
  g_test_add_func("/composition/pango-byte-ranges",
                  test_pango_paragraph_preserves_byte_ranges_and_carets);
  g_test_add_func("/composition/rtl-order",
                  test_rtl_composition_uses_rightmost_fragment_first);
  g_test_add_func("/composition/blocked-paragraph",
                  test_fully_blocked_paragraph_advances_without_looping);
  g_test_add_func("/composition/grapheme-boundaries",
                  test_cursor_and_selection_reject_interior_grapheme_offsets);
  g_test_add_func("/composition/wide-glyph",
                  test_wide_glyph_defers_until_it_fits);
  g_test_add_func("/composition/large-unexcluded",
                  test_large_unexcluded_paragraph_composes_as_one_shaping_pass);
  return g_test_run();
}