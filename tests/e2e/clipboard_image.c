#include <gtk/gtk.h>

#include <stdio.h>
#include <string.h>

typedef struct {
  GMainLoop *loop;
  GCancellable *cancellable;
  guint timeout_source;
  gboolean timed_out;
  char *text;
  GError *error;
} ClipboardRead;

static gboolean quit_after_timeout(gpointer data) {
  g_main_loop_quit(data);
  return G_SOURCE_REMOVE;
}

static void on_read_text(GObject *source, GAsyncResult *result,
                         gpointer user_data) {
  ClipboardRead *read = user_data;
  read->text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result,
                                               &read->error);
  if (read->timeout_source != 0) {
    g_source_remove(read->timeout_source);
    read->timeout_source = 0;
  }
  g_main_loop_quit(read->loop);
}

static gboolean cancel_read_text(gpointer user_data) {
  ClipboardRead *read = user_data;
  read->timeout_source = 0;
  read->timed_out = TRUE;
  g_cancellable_cancel(read->cancellable);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv) {
  if (argc != 2 &&
      !(argc == 3 && strcmp(argv[1], "--mime-image") == 0)) {
    g_printerr("usage: clipboard_image IMAGE | --mime-image IMAGE | "
               "--read-text\n");
    return 2;
  }
  gtk_init();
  GdkDisplay *display = gdk_display_get_default();
  if (display == NULL) {
    g_printerr("no GDK display available\n");
    return 1;
  }
  GdkClipboard *clipboard = gdk_display_get_clipboard(display);
  if (strcmp(argv[1], "--read-text") == 0) {
    ClipboardRead read = {0};
    read.loop = g_main_loop_new(NULL, FALSE);
    read.cancellable = g_cancellable_new();
    read.timeout_source = g_timeout_add_seconds(5, cancel_read_text, &read);
    gdk_clipboard_read_text_async(clipboard, read.cancellable, on_read_text,
                                  &read);
    g_main_loop_run(read.loop);
    if (read.text == NULL) {
      g_printerr("cannot read clipboard text: %s\n",
                 read.timed_out ? "clipboard read timed out"
                                : (read.error == NULL
                                       ? "clipboard has no text"
                                       : read.error->message));
      g_clear_error(&read.error);
      g_object_unref(read.cancellable);
      g_main_loop_unref(read.loop);
      return 1;
    }
    g_print("%s\n", read.text);
    g_free(read.text);
    g_object_unref(read.cancellable);
    g_main_loop_unref(read.loop);
    return 0;
  }
  if (strcmp(argv[1], "--mime-image") == 0) {
    char *contents = NULL;
    gsize length = 0;
    GError *error = NULL;
    if (!g_file_get_contents(argv[2], &contents, &length, &error)) {
      g_printerr("cannot load MIME clipboard image: %s\n",
                 error == NULL ? "unknown error" : error->message);
      g_clear_error(&error);
      return 1;
    }
    GBytes *bytes = g_bytes_new_take(contents, length);
    GdkContentProvider *provider =
        gdk_content_provider_new_for_bytes("image/png", bytes);
    gboolean published = gdk_clipboard_set_content(clipboard, provider);
    g_object_unref(provider);
    g_bytes_unref(bytes);
    if (!published) {
      g_printerr("cannot publish MIME clipboard image\n");
      return 1;
    }
    GdkContentFormats *formats = gdk_clipboard_get_formats(clipboard);
    gboolean has_texture =
        gdk_content_formats_contain_gtype(formats, GDK_TYPE_TEXTURE);
    g_print("clipboard MIME image/png ready (typed texture=%s)\n",
            has_texture ? "yes" : "no");
  } else {
    GError *error = NULL;
    GdkTexture *texture = gdk_texture_new_from_filename(argv[1], &error);
    if (texture == NULL) {
      g_printerr("cannot load clipboard image: %s\n",
                 error == NULL ? "unknown error" : error->message);
      g_clear_error(&error);
      return 1;
    }
    gdk_clipboard_set_texture(clipboard, texture);
    g_object_unref(texture);
    g_print("clipboard texture ready\n");
  }
  fflush(stdout);

  GMainLoop *loop = g_main_loop_new(NULL, FALSE);
  g_timeout_add_seconds(120, quit_after_timeout, loop);
  g_main_loop_run(loop);
  g_main_loop_unref(loop);
  return 0;
}