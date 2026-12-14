#include <glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "layout/composition.h"
#include "layout/text_composition.h"
#include "render/text.h"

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

static void test_text_measurement_reflows_around_exclusion(void) {
  FBlock *block = f_block_text(
      "Folio compone texto continuo alrededor de una imagen anclada. "
      "Cada línea debe aprovechar el espacio libre sin crear columnas o cajas "
      "de edición independientes. Este párrafo tiene contenido suficiente "
      "para continuar después de que termine el objeto flotante. "
      "Unicode también debe permanecer íntegro: café, mañana y 日本語.");
  PangoContext *context = test_pango_context();
  FRect exclusion = {250.0, 0.0, 150.0, 92.0};
  double plain = f_text_measure(context, &block->content.text, 400.0);
  double composed = f_text_measure_composed(
      context, &block->content.text, 400.0, &exclusion, 1, 0.0);
  g_assert_cmpfloat(composed, >, plain);

  g_object_unref(context);
  f_block_free(block);
}

static void test_composed_measurement_covers_last_rendered_line(void) {
  static const char *const paragraphs[] = {
      "A continuous document should wrap naturally when the region changes "
      "width.",
      "This paragraph is edited directly in the new note, without generating "
      "its content in JSON. Writing continues while the image is floating.",
      "The same document keeps its paragraphs while the visible region is "
      "resized from the toolbar.",
      "continuous document should wrap naturally when the region changes "
      "width.",
      "This paragraph is edited directly in the new note, without generating "
      "its content in JSON. Writing continues while the image is floating.",
      "The same document keeps its paragraphs while the visible region is "
      "resized from the too",
  };
  FBlock *block = f_block_text("");
  g_ptr_array_set_size(block->content.text.paragraphs, 0);
  for (guint i = 0; i < G_N_ELEMENTS(paragraphs); i++) {
    g_ptr_array_add(block->content.text.paragraphs,
                    f_paragraph_body(paragraphs[i]));
  }

  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 900, 1000);
  cairo_t *cr = cairo_create(surface);
  PangoContext *context = pango_cairo_create_context(cr);
  const double scale = 0.804;
  FRect exclusion = {506.0, 63.0, 286.0, 183.0};
  double measured = f_text_measure_composed(
      context, &block->content.text, 784.0, &exclusion, 1, 0.0);
  double allocated = MAX(measured, f_rect_bottom(exclusion)) + 10.0;

  cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
  cairo_paint(cr);
  cairo_scale(cr, scale, scale);
  cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
  f_text_draw_composed(cr, &block->content.text, 8.0, 5.0, 784.0,
                       &exclusion, 1, 0.0);
  cairo_surface_flush(surface);
  unsigned char *pixels = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);
  int last_ink_row = -1;
  for (int y = 0; y < 1000; y++) {
    for (int x = 0; x < 900; x++) {
      const unsigned char *pixel = pixels + y * stride + x * 4;
      if (pixel[0] < 250 || pixel[1] < 250 || pixel[2] < 250) {
        last_ink_row = y;
        break;
      }
    }
  }

  g_assert_cmpint(last_ink_row, >=, 0);
  double clip_bottom = (allocated - 2.0) * scale;
  g_test_message("height=%.1f allocated=%.1f clip_px=%.1f last_ink=%d",
                 measured, allocated, clip_bottom, last_ink_row);
  g_assert_cmpfloat(clip_bottom, >=, (double)(last_ink_row + 1));

  g_object_unref(context);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  f_block_free(block);
}

static void test_composed_fast_path_matches_plain_draw(void) {
  static const char *const paragraphs[] = {
      "A continuous document should wrap naturally when the region changes "
      "width.",
      "This paragraph is edited directly in the new note, without generating "
      "its content in JSON. Writing continues while the image is floating.",
      "The same document keeps its paragraphs while the visible region is "
      "resized from the toolbar.",
      "continuous document should wrap naturally when the region changes "
      "width.",
      "This paragraph is edited directly in the new note, without generating "
      "its content in JSON. Writing continues while the image is floating.",
      "The same document keeps its paragraphs while the visible region is "
      "resized from the toolbar.",
  };
  FBlock *block = f_block_text("");
  FBlock *prefix = f_block_text("");
  FBlock *last = f_block_text(paragraphs[5]);
  g_ptr_array_set_size(block->content.text.paragraphs, 0);
  g_ptr_array_set_size(prefix->content.text.paragraphs, 0);
  for (guint i = 0; i < G_N_ELEMENTS(paragraphs); i++) {
    g_ptr_array_add(block->content.text.paragraphs,
                    f_paragraph_body(paragraphs[i]));
    if (i < G_N_ELEMENTS(paragraphs) - 1) {
      g_ptr_array_add(prefix->content.text.paragraphs,
                      f_paragraph_body(paragraphs[i]));
    }
  }
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 15");
  FRect far_exclusion = {500.0, 800.0, 260.0, 180.0};
  FComposedParagraph shared = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph_aligned(
      context, paragraphs[5], f_rect(0.0, 0.0, 784.0, 1000.0), 0.0, 28.0,
      1.0, &far_exclusion, 1, 0.0, font, NULL, PANGO_ALIGN_LEFT, &shared,
      &error));
  g_assert_no_error(error);
  g_assert_cmpuint(shared.lines->len, ==, 2);
  for (guint i = 0; i < shared.lines->len; i++) {
    FComposedTextLine *line = g_ptr_array_index(shared.lines, i);
    FComposedTextFragment *fragment =
        g_ptr_array_index(line->fragments, 0);
    g_assert_nonnull(fragment->line);
    g_assert_cmpuint(fragment->layout_text_start, ==, 0);
    g_assert_cmpstr(pango_layout_get_text(fragment->layout), ==, paragraphs[5]);
  }
  f_composed_paragraph_clear(&shared);
  pango_font_description_free(font);
  g_object_unref(context);

  const int width = 900;
  const int height = 1000;
  const double scale = 0.804;
  const double draw_x = 32.0;
  const double draw_y = 29.0;
  FRect exclusion = {506.0, 63.0, 286.0, 183.0};
  PangoContext *measure_context = test_pango_context();
  double prefix_height = f_text_measure_composed(
      measure_context, &prefix->content.text, 784.0, &exclusion, 1, 0.0);
  g_object_unref(measure_context);

  cairo_surface_t *plain_surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_surface_t *composed_surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *plain_cr = cairo_create(plain_surface);
  cairo_t *composed_cr = cairo_create(composed_surface);

  cairo_set_source_rgb(plain_cr, 1.0, 1.0, 1.0);
  cairo_paint(plain_cr);
  cairo_set_source_rgb(composed_cr, 1.0, 1.0, 1.0);
  cairo_paint(composed_cr);
  cairo_scale(plain_cr, scale, scale);
  cairo_scale(composed_cr, scale, scale);
  cairo_translate(plain_cr, 59.7, 199.5);
  cairo_translate(composed_cr, 59.7, 199.5);
  f_text_draw(plain_cr, &last->content.text, draw_x,
              draw_y + prefix_height, 784.0);
  f_text_draw_composed(composed_cr, &block->content.text, draw_x, draw_y,
                       784.0, &exclusion, 1, 0.0);
  cairo_surface_flush(plain_surface);
  cairo_surface_flush(composed_surface);

  int plain_stride = cairo_image_surface_get_stride(plain_surface);
  int composed_stride = cairo_image_surface_get_stride(composed_surface);
  g_assert_cmpint(plain_stride, ==, composed_stride);
  int first_line = (int)floor((draw_y + prefix_height + 199.5) * scale);
  g_assert_cmpint(first_line, >=, 0);
  g_assert_cmpint(first_line, <, height);
  g_assert_cmpmem(cairo_image_surface_get_data(plain_surface) +
                      first_line * plain_stride,
                  (gsize)plain_stride * (height - first_line),
                  cairo_image_surface_get_data(composed_surface) +
                      first_line * composed_stride,
                  (gsize)composed_stride * (height - first_line));

  cairo_destroy(plain_cr);
  cairo_destroy(composed_cr);
  cairo_surface_destroy(plain_surface);
  cairo_surface_destroy(composed_surface);
  f_block_free(last);
  f_block_free(prefix);
  f_block_free(block);
}

static void test_composed_editor_draws_text_only_in_free_interval(void) {
  FBlock *block = f_block_text(
      "Una línea debe conservar sus glifos visibles al componerse alrededor "
      "de una exclusión de imagen.");
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 400, 180);
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
  FRect exclusion = {250.0, 0.0, 150.0, 92.0};
  f_text_draw_composed_editor(cr, &block->content.text, 0.0, 0.0, 400.0,
                              &exclusion, 1, 0.0, 0, 0, false, 0, 0, 0, 0);
  cairo_destroy(cr);
  cairo_surface_flush(surface);

  const unsigned char *pixels = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);
  guint free_interval_ink = 0;
  guint excluded_interval_ink = 0;
  for (int y = 0; y < 92; y++) {
    for (int x = 0; x < 400; x++) {
      const unsigned char *pixel = pixels + y * stride + x * 4;
      bool ink = pixel[0] < 235 || pixel[1] < 235 || pixel[2] < 235;
      if (!ink) {
        continue;
      }
      if (x < (int)exclusion.x) {
        free_interval_ink++;
      } else if (x < (int)(exclusion.x + exclusion.w)) {
        excluded_interval_ink++;
      }
    }
  }
  g_assert_cmpuint(free_interval_ink, >, 20);
  g_assert_cmpuint(excluded_interval_ink, ==, 0);

  cairo_surface_destroy(surface);
  f_block_free(block);
}

static void test_cursor_y_tracks_prior_object_exclusions(void) {
  GString *text = g_string_sized_new(600);
  for (guint i = 0; i < 80; i++) {
    g_string_append(text, "Párrafo continuo con palabras para reflujo. ");
  }
  FBlock *block = f_block_text(text->str);
  FParagraph *paragraph =
      g_ptr_array_index(block->content.text.paragraphs, 0);
  PangoContext *context = test_pango_context();
  FRect previous_object = {250.0, 0.0, 150.0, 100.0};
  double plain_y =
      f_paragraph_cursor_y(context, paragraph, 0, 400.0, 240);
  double wrapped_y = f_paragraph_cursor_y_composed(
      context, paragraph, 0, 400.0, 0.0, 240, &previous_object, 1, 0.0);
  g_assert_cmpfloat(wrapped_y, >, plain_y);
  g_assert_cmpfloat(wrapped_y, >=, 100.0);

  g_object_unref(context);
  f_block_free(block);
  g_string_free(text, TRUE);
}

static void test_text_hit_test_preserves_utf8_cursor_offsets(void) {
  FBlock *block = f_block_text(
      "Texto con caracteres complejos: café 👩‍👩‍👦 y 日本語. "
      "El hit-testing debe devolver límites de cursor UTF-8 reales incluso "
      "cuando una imagen ocupa parte del ancho de varias líneas.");
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 15");
  FRect exclusion = {250.0, 0.0, 150.0, 92.0};
  FComposedParagraph composed = {0};
  GError *error = NULL;
  FParagraph *paragraph =
      g_ptr_array_index(block->content.text.paragraphs, 0);
  char *plain = f_paragraph_plain_text(paragraph);
  const char *target_text = g_strstr_len(plain, -1, "日本語");
  g_assert_nonnull(target_text);
  guint target = (guint)(target_text - plain);
  g_assert_true(f_composition_compose_paragraph(
      context, plain, f_rect(0.0, 0.0, 400.0, 10000.0), 0.0, 18.0, 1.0,
      &exclusion, 1, 0.0, font, NULL, &composed, &error));
  g_assert_no_error(error);

  double cursor_x = 0.0;
  double cursor_y = 0.0;
  bool found = false;
  for (guint line_index = 0;
       line_index < composed.lines->len && !found; line_index++) {
    FComposedTextLine *line =
        g_ptr_array_index(composed.lines, line_index);
    for (guint fragment_index = 0; fragment_index < line->fragments->len;
         fragment_index++) {
      FComposedTextFragment *fragment =
          g_ptr_array_index(line->fragments, fragment_index);
      if (target >= fragment->start_byte && target <= fragment->end_byte &&
          f_composed_fragment_cursor_x(fragment, target, false, &cursor_x)) {
        cursor_y = fragment->rect.y + fragment->rect.h / 2.0;
        found = true;
        break;
      }
    }
  }
  g_assert_true(found);
  FTextContent *content = &block->content.text;
  guint32 hit_paragraph = G_MAXUINT32;
  guint64 hit_byte = G_MAXUINT64;
  g_assert_true(f_text_hit_test_composed(context, content, 400.0, &exclusion,
                                         1, 0.0, cursor_x, cursor_y,
                                         &hit_paragraph, &hit_byte));
  g_assert_cmpuint(hit_paragraph, ==, 0);
  g_assert_cmpuint(hit_byte, ==, target);

  f_composed_paragraph_clear(&composed);
  g_free(plain);
  pango_font_description_free(font);
  g_object_unref(context);
  f_block_free(block);
}

static void test_word_is_not_split_across_exclusion_fragments(void) {
  const char *text =
      "inicio Supercalifragilisticexpialidocious final";
  const char *word = "Supercalifragilisticexpialidocious";
  guint word_start = (guint)(strstr(text, word) - text);
  guint word_end = word_start + (guint)strlen(word);
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 15");
  FRect exclusion = {130.0, 0.0, 140.0, 80.0};
  FComposedParagraph composed = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, f_rect(0.0, 0.0, 400.0, 1000.0), 0.0, 18.0, 60.0,
      &exclusion, 1, 0.0, font, NULL, &composed, &error));
  g_assert_no_error(error);

  bool found_whole_word = false;
  double word_y = -1.0;
  for (guint line_index = 0; line_index < composed.lines->len; line_index++) {
    FComposedTextLine *line =
        g_ptr_array_index(composed.lines, line_index);
    for (guint fragment_index = 0; fragment_index < line->fragments->len;
         fragment_index++) {
      FComposedTextFragment *fragment =
          g_ptr_array_index(line->fragments, fragment_index);
      if (fragment->start_byte <= word_start &&
          fragment->end_byte >= word_end) {
        found_whole_word = true;
        word_y = line->y;
      }
    }
  }
  g_assert_true(found_whole_word);
  g_assert_cmpfloat(word_y, >=, 80.0);

  f_composed_paragraph_clear(&composed);
  pango_font_description_free(font);
  g_object_unref(context);
}

static void test_text_defers_when_both_intervals_are_too_narrow(void) {
  const char *text = "Readable text continues below a narrow image.";
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 15");
  FRect exclusion = {170.0, 0.0, 190.0, 80.0};
  FComposedParagraph composed = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, f_rect(0.0, 0.0, 400.0, 1000.0), 0.0, 18.0, 180.0,
      &exclusion, 1, 0.0, font, NULL, &composed, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(composed.lines->len, >, 0);
  FComposedTextLine *first = g_ptr_array_index(composed.lines, 0);
  g_assert_cmpfloat(first->y, >=, 80.0);
  g_assert_cmpuint(first->fragments->len, ==, 1);
  FComposedTextFragment *fragment = g_ptr_array_index(first->fragments, 0);
  g_assert_cmpfloat(fragment->rect.w, ==, 400.0);

  f_composed_paragraph_clear(&composed);
  pango_font_description_free(font);
  g_object_unref(context);
}

static guint count_ink_pixels(cairo_surface_t *surface, int width, int height) {
  cairo_surface_flush(surface);
  const unsigned char *pixels = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);
  guint count = 0;
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      const unsigned char *pixel = pixels + y * stride + x * 4;
      if (pixel[0] < 235 || pixel[1] < 235 || pixel[2] < 235) {
        count++;
      }
    }
  }
  return count;
}

static void test_fast_path_draws_a_shared_layout_only_once(void) {
  FBlock *block = f_block_text(
      "A continuous paragraph has enough words to wrap across several lines. "
      "The shared shaping layout must draw each line once, not once for every "
      "fragment referencing that layout.");
  cairo_surface_t *plain_surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 180);
  cairo_surface_t *composed_surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 180);
  cairo_t *plain_cr = cairo_create(plain_surface);
  cairo_t *composed_cr = cairo_create(composed_surface);
  cairo_set_source_rgb(plain_cr, 1.0, 1.0, 1.0);
  cairo_paint(plain_cr);
  cairo_set_source_rgb(composed_cr, 1.0, 1.0, 1.0);
  cairo_paint(composed_cr);
  cairo_set_source_rgb(plain_cr, 0.0, 0.0, 0.0);
  cairo_set_source_rgb(composed_cr, 0.0, 0.0, 0.0);
  f_text_draw(plain_cr, &block->content.text, 0.0, 0.0, 300.0);
  FRect outside = {400.0, 1000.0, 80.0, 80.0};
  f_text_draw_composed(composed_cr, &block->content.text, 0.0, 0.0, 300.0,
                       &outside, 1, 0.0);
  cairo_destroy(plain_cr);
  cairo_destroy(composed_cr);
  guint plain_ink = count_ink_pixels(plain_surface, 300, 180);
  guint composed_ink = count_ink_pixels(composed_surface, 300, 180);
  g_assert_cmpuint(plain_ink, >, 100);
  g_assert_cmpuint(composed_ink, >, 100);
  g_assert_cmpuint(composed_ink, <=, plain_ink * 3 / 2);

  cairo_surface_destroy(plain_surface);
  cairo_surface_destroy(composed_surface);
  f_block_free(block);
}

static void test_exclusion_fragments_cover_logical_text_once(void) {
  GString *text = g_string_sized_new(2400);
  for (guint i = 0; i < 120; i++) {
    g_string_append(text, "continuous composition ranges ");
  }
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  FRect exclusion = {145.0, 0.0, 110.0, 96.0};
  FComposedParagraph composed = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text->str, f_rect(0.0, 0.0, 400.0, 10000.0), 0.0, 18.0, 80.0,
      &exclusion, 1, 0.0, font, NULL, &composed, &error));
  g_assert_no_error(error);

  guint expected = 0;
  for (guint line_index = 0; line_index < composed.lines->len; line_index++) {
    FComposedTextLine *line = g_ptr_array_index(composed.lines, line_index);
    for (guint fragment_index = 0; fragment_index < line->fragments->len;
         fragment_index++) {
      FComposedTextFragment *fragment =
          g_ptr_array_index(line->fragments, fragment_index);
      g_assert_cmpuint(fragment->start_byte, ==, expected);
      g_assert_cmpuint(fragment->end_byte, >, fragment->start_byte);
      expected = fragment->end_byte;
    }
    g_assert_cmpuint(line->end_byte, ==, expected);
  }
  g_assert_cmpuint(expected, ==, text->len);

  f_composed_paragraph_clear(&composed);
  pango_font_description_free(font);
  g_object_unref(context);
  g_string_free(text, TRUE);
}

static void test_exclusion_outside_paragraph_keeps_full_line_layout(void) {
  const char *text = "Este párrafo está por encima de la imagen flotante.";
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 15");
  FRect exclusion = {250.0, 180.0, 150.0, 100.0};
  FComposedParagraph composed = {0};
  GError *error = NULL;
  g_assert_true(f_composition_compose_paragraph(
      context, text, f_rect(0.0, 0.0, 400.0, 1000.0), 0.0, 18.0, 160.0,
      &exclusion, 1, 0.0, font, NULL, &composed, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(composed.lines->len, >, 0);
  for (guint i = 0; i < composed.lines->len; i++) {
    FComposedTextLine *line = g_ptr_array_index(composed.lines, i);
    g_assert_cmpfloat(line->y, <, 180.0);
    g_assert_cmpuint(line->fragments->len, ==, 1);
    FComposedTextFragment *fragment = g_ptr_array_index(line->fragments, 0);
    g_assert_nonnull(fragment->line);
    g_assert_cmpint(fragment->line->length,
                    ==, (int)(line->end_byte - line->start_byte));
    g_assert_cmpstr(pango_layout_get_text(fragment->layout), ==, text);
    g_assert_cmpfloat(fragment->rect.w, ==, 400.0);
  }

  f_composed_paragraph_clear(&composed);
  pango_font_description_free(font);
  g_object_unref(context);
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

static gint compare_elapsed(gconstpointer left, gconstpointer right) {
  double a = *(const double *)left;
  double b = *(const double *)right;
  return (a > b) - (a < b);
}

static double percentile(const GArray *samples, double fraction) {
  guint index = (guint)ceil(fraction * (double)samples->len) - 1;
  index = MIN(index, samples->len - 1);
  return g_array_index(samples, double, index);
}

static void test_medium_paragraph_with_multiple_exclusions_timings(void) {
  PangoContext *context = test_pango_context();
  PangoFontDescription *font = pango_font_description_from_string("Sans 12");
  GString *text = g_string_sized_new(6000);
  for (guint i = 0; i < 1000; i++) {
    g_string_append(text, "folio composition ");
  }
  FRect exclusions[] = {{320.0, 0.0, 180.0, 160.0},
                        {80.0, 400.0, 220.0, 130.0}};
  GArray *samples = g_array_sized_new(FALSE, FALSE, sizeof(double), 30);
  for (guint i = 0; i < 30; i++) {
    FComposedParagraph paragraph = {0};
    f_composed_paragraph_init(&paragraph);
    GError *error = NULL;
    gint64 start = g_get_monotonic_time();
    g_assert_true(f_composition_compose_paragraph(
        context, text->str, f_rect(0.0, 0.0, 720.0, 20000.0), 0.0, 18.0,
        60.0, exclusions, G_N_ELEMENTS(exclusions), 8.0, font, NULL,
        &paragraph, &error));
    double elapsed = (double)(g_get_monotonic_time() - start) / 1000000.0;
    g_assert_no_error(error);
    g_assert_cmpuint(paragraph.text_length, ==, text->len);
    g_assert_cmpuint(paragraph.lines->len, >, 10);
    g_array_append_val(samples, elapsed);
    f_composed_paragraph_clear(&paragraph);
  }
  g_array_sort(samples, compare_elapsed);
  g_test_message("6000 B + 2 exclusions, 30 full compositions: p50=%.3f s, "
                 "p95=%.3f s, p99=%.3f s",
                 percentile(samples, 0.50), percentile(samples, 0.95),
                 percentile(samples, 0.99));

  g_array_unref(samples);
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
  g_test_add_func("/composition/text-reflows-around-exclusion",
                  test_text_measurement_reflows_around_exclusion);
  g_test_add_func("/composition/measure-covers-last-rendered-line",
                  test_composed_measurement_covers_last_rendered_line);
  g_test_add_func("/composition/fast-path-matches-plain-draw",
                  test_composed_fast_path_matches_plain_draw);
  g_test_add_func("/composition/editor-draws-free-interval",
                  test_composed_editor_draws_text_only_in_free_interval);
  g_test_add_func("/composition/cursor-anchor-follows-exclusions",
                  test_cursor_y_tracks_prior_object_exclusions);
  g_test_add_func("/composition/text-hit-test-utf8",
                  test_text_hit_test_preserves_utf8_cursor_offsets);
  g_test_add_func("/composition/word-wrap-across-exclusion",
                  test_word_is_not_split_across_exclusion_fragments);
  g_test_add_func("/composition/defer-narrow-fragments",
                  test_text_defers_when_both_intervals_are_too_narrow);
  g_test_add_func("/composition/fast-path-no-duplicate-glyphs",
                  test_fast_path_draws_a_shared_layout_only_once);
  g_test_add_func("/composition/exclusion-fragments-cover-once",
                  test_exclusion_fragments_cover_logical_text_once);
  g_test_add_func("/composition/exclusion-outside-paragraph-fastpath",
                  test_exclusion_outside_paragraph_keeps_full_line_layout);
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
  g_test_add_func("/composition/medium-multiple-exclusions-timings",
                  test_medium_paragraph_with_multiple_exclusions_timings);
  return g_test_run();
}