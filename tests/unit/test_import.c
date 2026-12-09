#include <glib.h>
#include <string.h>

#include "core/import.h"
#include "core/model.h"

static void test_markdown_structure(void) {
  const char *markdown =
      "# Título\n\nHola **mundo** y `código`.\n\n- uno\n- dos\n\n> cita\n\n"
      "- [x] hecho\n\n```\nint main(void);\n```\n";
  FNote *note = f_import_markdown(markdown, "sin título");
  g_assert_cmpstr(note->title, ==, "Título");
  g_assert_cmpuint(note->blocks->len, ==, 1);
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  g_assert_cmpint(block->kind, ==, F_BLOCK_TEXT);
  GPtrArray *paragraphs = block->content.text.paragraphs;
  g_assert_cmpuint(paragraphs->len, ==, 7);
  g_assert_cmpstr(((FParagraph *)g_ptr_array_index(paragraphs, 0))->style, ==, "h1");
  FParagraph *body = g_ptr_array_index(paragraphs, 1);
  g_assert_cmpstr(body->style, ==, "body");
  bool bold = false;
  bool code = false;
  for (guint s = 0; s < body->spans->len; s++) {
    FSpan *span = g_ptr_array_index(body->spans, s);
    for (guint m = 0; m < span->marks->len; m++) {
      if (strcmp(g_ptr_array_index(span->marks, m), "bold") == 0) bold = true;
      if (strcmp(g_ptr_array_index(span->marks, m), "code") == 0) code = true;
    }
  }
  g_assert_true(bold);
  g_assert_true(code);
  g_assert_cmpstr(((FParagraph *)g_ptr_array_index(paragraphs, 2))->style, ==, "list_item");
  g_assert_cmpstr(((FParagraph *)g_ptr_array_index(paragraphs, 4))->style, ==, "quote");
  FParagraph *check = g_ptr_array_index(paragraphs, 5);
  g_assert_cmpstr(check->style, ==, "checklist_item");
  g_assert_cmpint(check->checked, ==, 1);
  g_assert_cmpstr(((FParagraph *)g_ptr_array_index(paragraphs, 6))->style, ==, "code");
  f_note_free(note);
}

static void test_markdown_links_and_empty(void) {
  FNote *note = f_import_markdown("Mira [esto](https://example.com).", "t");
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  FParagraph *paragraph = g_ptr_array_index(block->content.text.paragraphs, 0);
  bool link = false;
  for (guint s = 0; s < paragraph->spans->len; s++) {
    FSpan *span = g_ptr_array_index(paragraph->spans, s);
    if (span->link != NULL && strcmp(span->link, "https://example.com") == 0) {
      link = true;
    }
  }
  g_assert_true(link);
  f_note_free(note);

  note = f_import_markdown("", "vacío");
  g_assert_cmpstr(note->title, ==, "vacío");
  block = g_ptr_array_index(note->blocks, 0);
  g_assert_cmpuint(block->content.text.paragraphs->len, ==, 1);
  f_note_free(note);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/import/markdown-structure", test_markdown_structure);
  g_test_add_func("/import/markdown-links", test_markdown_links_and_empty);
  return g_test_run();
}
