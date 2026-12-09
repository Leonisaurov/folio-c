#include <glib.h>
#include <string.h>

#include "core/model.h"
#include "core/id.h"

static void test_note_defaults(void) {
  FNote *note = f_note_new("Hola");
  g_assert_cmpuint(note->schema, ==, 1);
  g_assert_true(f_id_is_valid(note->id));
  g_assert_cmpstr(note->title, ==, "Hola");
  g_assert_cmpstr(note->created_at, ==, note->updated_at);
  g_assert_cmpstr(note->layout.mode, ==, "flow");
  g_assert_cmpfloat(note->layout.flow_width, ==, 720.0);
  g_assert_false(note->layout.show_grid);
  f_note_free(note);
}

static void test_roundtrip_with_marks_and_placement(void) {
  FNote *note = f_note_new("Jardín");
  FBlock *block = f_block_text("Primero");
  FParagraph *paragraph = g_ptr_array_index(block->content.text.paragraphs, 0);
  const char *marks[] = {"bold", "italic", NULL};
  g_ptr_array_add(paragraph->spans, f_span_marked("observar", marks));
  f_placement_clear(&block->placement);
  block->placement = f_placement_free(780.0, 40.0, 360.0, 240.0);
  block->placement.z = 10;
  g_ptr_array_add(note->blocks, block);

  char *json = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(json, "\"observar\""));
  g_assert_nonnull(strstr(json, "\"kind\": \"free\""));

  GError *error = NULL;
  FNote *parsed = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(parsed);
  g_assert_cmpuint(parsed->blocks->len, ==, 1);
  FBlock *first = g_ptr_array_index(parsed->blocks, 0);
  g_assert_true(f_placement_is_free(&first->placement));
  g_assert_cmpfloat(first->placement.x, ==, 780.0);
  g_assert_cmpint(first->placement.z, ==, 10);
  FParagraph *parsed_paragraph =
      g_ptr_array_index(first->content.text.paragraphs, 0);
  g_assert_cmpuint(parsed_paragraph->spans->len, ==, 2);
  FSpan *second = g_ptr_array_index(parsed_paragraph->spans, 1);
  g_assert_cmpstr(second->text, ==, "observar");
  g_assert_cmpuint(second->marks->len, ==, 2);

  g_free(json);
  f_note_free(parsed);
  f_note_free(note);
}

static void test_unknown_fields_survive(void) {
  const char *json =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"title\":\"T\",\"created_at\":\"2026-10-29T09:10:00Z\","
      "\"updated_at\":\"2026-10-29T09:42:11Z\",\"futuro\":{\"a\":1},"
      "\"blocks\":[{\"id\":\"b1\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"paragraphs\":[]},\"extra_block\":true}]}";
  GError *error = NULL;
  FNote *note = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  char *out = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(out, "futuro"));
  g_assert_nonnull(strstr(out, "extra_block"));
  g_free(out);
  f_note_free(note);
}

static void test_unknown_block_is_preserved(void) {
  const char *json =
      "{\"id\":\"b1\",\"type\":\"callout\",\"placement\":{\"kind\":\"free\","
      "\"x\":1.0,\"y\":2.0,\"w\":3.0,\"h\":4.0},\"content\":{\"text\":\"futuro\","
      "\"color\":\"red\"}}";
  json_object *root = json_tokener_parse(json);
  g_assert_nonnull(root);
  /* Wrap in a note so the public parser is exercised. */
  json_object *note_json = json_object_new_object();
  json_object_object_add(note_json, "schema", json_object_new_int(1));
  json_object_object_add(note_json, "id",
                         json_object_new_string("01J9Z6Q3K8V5N2M1P0R7T4W6X9"));
  json_object_object_add(note_json, "title", json_object_new_string("T"));
  json_object_object_add(note_json, "created_at",
                         json_object_new_string("2026-10-29T09:10:00Z"));
  json_object_object_add(note_json, "updated_at",
                         json_object_new_string("2026-10-29T09:10:00Z"));
  json_object *blocks = json_object_new_array();
  json_object_array_add(blocks, root);
  json_object_object_add(note_json, "blocks", blocks);
  const char *bytes = json_object_to_json_string(note_json);
  GError *error = NULL;
  FNote *note = f_note_parse(bytes, -1, &error);
  g_assert_no_error(error);
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  g_assert_true(block->kind == F_BLOCK_RAW);
  g_assert_true(f_block_is_preserved_unknown(block));
  char *out = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(out, "\"color\": \"red\""));
  g_free(out);
  f_note_free(note);
  json_object_put(note_json);
}

static void test_display_title_from_first_line(void) {
  FNote *note = f_note_new("");
  g_ptr_array_add(note->blocks, f_block_text("\n  Primera línea\nSegunda"));
  char *title = f_note_display_title(note);
  g_assert_cmpstr(title, ==, "Primera línea");
  g_free(title);
  f_note_free(note);
}

static void test_recompose_orders_visually(void) {
  FNote *note = f_note_new("");
  FBlock *a = f_block_text("a");
  f_placement_clear(&a->placement);
  a->placement = f_placement_free(10.0, 200.0, 100.0, 20.0);
  FBlock *b = f_block_text("b");
  f_placement_clear(&b->placement);
  b->placement = f_placement_free(10.0, 10.0, 100.0, 20.0);
  FBlock *c = f_block_text("c");
  g_ptr_array_add(note->blocks, a);
  g_ptr_array_add(note->blocks, b);
  g_ptr_array_add(note->blocks, c);
  f_note_recompose(note);
  FBlock *first = g_ptr_array_index(note->blocks, 0);
  char *text = f_block_plain_text(first);
  g_assert_cmpstr(text, ==, "b");
  g_free(text);
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    g_assert_false(f_placement_is_free(&block->placement));
  }
  f_note_free(note);
}

static void test_table_roundtrip(void) {
  FNote *note = f_note_new("Tabla");
  FBlock *block = f_block_new("table");
  f_table_free(&block->content.table);
  FTableContent *fresh = f_table_new(2, 2);
  block->content.table = *fresh;
  g_free(fresh);
  f_table_set_cell(&block->content.table, 0, 0, "Nombre");
  f_table_set_cell(&block->content.table, 1, 1, "Valor");
  g_ptr_array_add(note->blocks, block);
  char *json = f_note_to_pretty_json(note);
  GError *error = NULL;
  FNote *parsed = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  FBlock *parsed_block = g_ptr_array_index(parsed->blocks, 0);
  char *text = f_table_plain_text(&parsed_block->content.table);
  g_assert_nonnull(strstr(text, "Nombre"));
  g_assert_nonnull(strstr(text, "Valor"));
  g_free(text);
  g_free(json);
  f_note_free(parsed);
  f_note_free(note);
}

static void test_word_count_and_assets(void) {
  FNote *note = f_note_new("x");
  FBlock *text = f_block_text("uno dos   tres\ncuatro");
  g_ptr_array_add(note->blocks, text);
  FBlock *image = f_block_new("image");
  g_free(image->content.image.asset);
  image->content.image.asset = g_strdup("abc123");
  g_ptr_array_add(note->blocks, image);
  g_assert_cmpuint(f_note_word_count(note), ==, 4);
  GPtrArray *assets = f_note_referenced_assets(note);
  g_assert_cmpuint(assets->len, ==, 1);
  g_assert_cmpstr(g_ptr_array_index(assets, 0), ==, "abc123");
  g_ptr_array_unref(assets);
  f_note_free(note);
}

static void test_invalid_json_reports_error(void) {
  GError *error = NULL;
  FNote *note = f_note_parse("{ no es json", -1, &error);
  g_assert_null(note);
  g_assert_nonnull(error);
  g_clear_error(&error);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/model/defaults", test_note_defaults);
  g_test_add_func("/model/roundtrip", test_roundtrip_with_marks_and_placement);
  g_test_add_func("/model/unknown-fields", test_unknown_fields_survive);
  g_test_add_func("/model/unknown-block", test_unknown_block_is_preserved);
  g_test_add_func("/model/display-title", test_display_title_from_first_line);
  g_test_add_func("/model/recompose", test_recompose_orders_visually);
  g_test_add_func("/model/table", test_table_roundtrip);
  g_test_add_func("/model/word-count-assets", test_word_count_and_assets);
  g_test_add_func("/model/invalid-json", test_invalid_json_reports_error);
  return g_test_run();
}
