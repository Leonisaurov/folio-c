#include "import.h"

#include <stdio.h>
#include <string.h>

#include "str.h"

typedef struct {
  GString *buffer;
  GPtrArray *spans; /* FSpan* */
  bool bold;
  bool italic;
  bool code;
  bool strike;
  bool underline;
  bool highlight;
} InlineState;

static void inline_flush(InlineState *state) {
  if (state->buffer->len == 0) {
    return;
  }
  const char *marks[8];
  guint count = 0;
  if (state->bold) marks[count++] = "bold";
  if (state->italic) marks[count++] = "italic";
  if (state->code) marks[count++] = "code";
  if (state->strike) marks[count++] = "strikethrough";
  if (state->underline) marks[count++] = "underline";
  if (state->highlight) marks[count++] = "highlight";
  marks[count] = NULL;
  g_ptr_array_add(state->spans,
                  f_span_marked(state->buffer->str, (const char *const *)marks));
  g_string_truncate(state->buffer, 0);
}

static bool starts_with(const char *text, size_t length, size_t offset,
                        const char *needle, size_t *consumed) {
  size_t needle_length = strlen(needle);
  if (offset + needle_length > length) {
    return false;
  }
  if (strncmp(text + offset, needle, needle_length) != 0) {
    return false;
  }
  *consumed = needle_length;
  return true;
}

static void parse_inline(const char *text, size_t length, GPtrArray *spans) {
  InlineState state = {0};
  state.buffer = g_string_new(NULL);
  state.spans = spans;
  size_t i = 0;
  while (i < length) {
    size_t consumed = 0;
    if (starts_with(text, length, i, "**", &consumed)) {
      inline_flush(&state);
      state.bold = !state.bold;
      i += consumed;
    } else if (starts_with(text, length, i, "__", &consumed)) {
      inline_flush(&state);
      state.bold = !state.bold;
      i += consumed;
    } else if (starts_with(text, length, i, "~~", &consumed)) {
      inline_flush(&state);
      state.strike = !state.strike;
      i += consumed;
    } else if (starts_with(text, length, i, "`", &consumed)) {
      inline_flush(&state);
      state.code = !state.code;
      i += consumed;
    } else if (starts_with(text, length, i, "<u>", &consumed)) {
      inline_flush(&state);
      state.underline = true;
      i += consumed;
    } else if (starts_with(text, length, i, "</u>", &consumed)) {
      inline_flush(&state);
      state.underline = false;
      i += consumed;
    } else if (starts_with(text, length, i, "<mark>", &consumed)) {
      inline_flush(&state);
      state.highlight = true;
      i += consumed;
    } else if (starts_with(text, length, i, "</mark>", &consumed)) {
      inline_flush(&state);
      state.highlight = false;
      i += consumed;
    } else if (starts_with(text, length, i, "*", &consumed)) {
      inline_flush(&state);
      state.italic = !state.italic;
      i += consumed;
    } else if (starts_with(text, length, i, "_", &consumed)) {
      inline_flush(&state);
      state.italic = !state.italic;
      i += consumed;
    } else if (text[i] == '[') {
      const char *close = memchr(text + i, ']', length - i);
      if (close != NULL && close + 1 < text + length && close[1] == '(') {
        const char *end = memchr(close + 2, ')', (size_t)(text + length - close - 2));
        if (end != NULL) {
          inline_flush(&state);
          char *label = g_strndup(text + i + 1, (gsize)(close - (text + i + 1)));
          char *url = g_strndup(close + 2, (gsize)(end - (close + 2)));
          FSpan *span = f_span_new(label);
          g_free(span->link);
          span->link = url;
          g_ptr_array_add(spans, span);
          g_free(label);
          i = (size_t)(end - text) + 1;
          continue;
        }
      }
      g_string_append_c(state.buffer, text[i]);
      i++;
    } else {
      g_string_append_c(state.buffer, text[i]);
      i++;
    }
  }
  inline_flush(&state);
  g_string_free(state.buffer, TRUE);
  if (spans->len == 0) {
    g_ptr_array_add(spans, f_span_new(""));
  }
}

static FParagraph *paragraph_from_line(const char *line, const char *style,
                                       int checked) {
  FParagraph *paragraph = f_paragraph_body("");
  g_ptr_array_set_size(paragraph->spans, 0);
  g_free(paragraph->style);
  paragraph->style = g_strdup(style == NULL ? "body" : style);
  paragraph->checked = checked;
  parse_inline(line, strlen(line), paragraph->spans);
  return paragraph;
}

static bool is_blank(const char *text) {
  for (const char *p = text; *p != '\0'; p++) {
    if (!g_ascii_isspace(*p)) {
      return false;
    }
  }
  return true;
}

FNote *f_import_markdown(const char *text, const char *fallback_title) {
  FNote *note = f_note_new(fallback_title == NULL ? "" : fallback_title);
  FBlock *block = f_block_text("");
  g_ptr_array_set_size(block->content.text.paragraphs, 0);
  g_ptr_array_add(note->blocks, block);

  char **lines = g_strsplit(text == NULL ? "" : text, "\n", -1);
  bool in_code = false;
  GString *pending = g_string_new(NULL);
  bool title_taken = false;

  for (char **cursor = lines; *cursor != NULL; cursor++) {
    char *line = *cursor;
    char *trailing = line + strlen(line);
    while (trailing > line && (trailing[-1] == '\r' || trailing[-1] == ' ')) {
      trailing--;
    }
    *trailing = '\0';

    if (g_str_has_prefix(g_strstrip(line), "```")) {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      in_code = !in_code;
      continue;
    }
    if (in_code) {
      g_ptr_array_add(block->content.text.paragraphs,
                      paragraph_from_line(*cursor, "code", -1));
      continue;
    }
    if (is_blank(line)) {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      continue;
    }
    const char *trimmed = line;
    while (*trimmed == ' ') {
      trimmed++;
    }
    int heading = 0;
    while (trimmed[heading] == '#' && heading < 6) {
      heading++;
    }
    if (heading > 0 && trimmed[heading] == ' ') {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      const char *content = trimmed + heading + 1;
      char style[4];
      snprintf(style, sizeof style, "h%d", MIN(heading, 3));
      g_ptr_array_add(block->content.text.paragraphs,
                      paragraph_from_line(content, style, -1));
      if (!title_taken && heading == 1) {
        g_free(note->title);
        note->title = g_strdup(content);
        title_taken = true;
      }
      continue;
    }
    if (g_str_has_prefix(trimmed, "> ")) {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      g_ptr_array_add(block->content.text.paragraphs,
                      paragraph_from_line(trimmed + 2, "quote", -1));
      continue;
    }
    if (g_str_has_prefix(trimmed, "- [ ] ") || g_str_has_prefix(trimmed, "- [x] ") ||
        g_str_has_prefix(trimmed, "- [X] ")) {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      int checked = trimmed[3] == ' ' ? 0 : 1;
      g_ptr_array_add(block->content.text.paragraphs,
                      paragraph_from_line(trimmed + 6, "checklist_item", checked));
      continue;
    }
    if (g_str_has_prefix(trimmed, "- ") || g_str_has_prefix(trimmed, "* ") ||
        g_str_has_prefix(trimmed, "+ ")) {
      if (pending->len > 0) {
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(pending->str, "body", -1));
        g_string_truncate(pending, 0);
      }
      g_ptr_array_add(block->content.text.paragraphs,
                      paragraph_from_line(trimmed + 2, "list_item", -1));
      continue;
    }
    if (g_ascii_isdigit(trimmed[0])) {
      const char *dot = strchr(trimmed, '.');
      if (dot != NULL && dot[1] == ' ') {
        if (pending->len > 0) {
          g_ptr_array_add(block->content.text.paragraphs,
                          paragraph_from_line(pending->str, "body", -1));
          g_string_truncate(pending, 0);
        }
        g_ptr_array_add(block->content.text.paragraphs,
                        paragraph_from_line(dot + 2, "ordered_list_item", -1));
        continue;
      }
    }
    if (pending->len > 0) {
      g_string_append_c(pending, ' ');
    }
    g_string_append(pending, trimmed);
  }
  if (pending->len > 0) {
    g_ptr_array_add(block->content.text.paragraphs,
                    paragraph_from_line(pending->str, "body", -1));
  }
  g_string_free(pending, TRUE);
  g_strfreev(lines);
  if (block->content.text.paragraphs->len == 0) {
    g_ptr_array_add(block->content.text.paragraphs, f_paragraph_body(""));
  }
  f_note_touch(note);
  return note;
}
