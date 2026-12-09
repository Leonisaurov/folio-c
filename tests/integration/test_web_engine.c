#include <gtk/gtk.h>
#include <webkit/webkit.h>

/* Smoke test for the embedded web engine. Needs an X display:
 *   scripts/test-ui.sh build/tests/integration/test_web_engine
 */

static gboolean on_timeout(gpointer data) {
  g_print("WEB-TIMEOUT\n");
  g_application_quit(G_APPLICATION(data));
  return G_SOURCE_REMOVE;
}

static void on_load_changed(WebKitWebView *view, WebKitLoadEvent event,
                            gpointer data) {
  if (event == WEBKIT_LOAD_FINISHED) {
    g_print("WEB-LOADED\n");
    g_application_quit(G_APPLICATION(data));
  }
}

static void activate(GtkApplication *app, gpointer data) {
  GtkWidget *window = gtk_application_window_new(app);
  gtk_window_set_default_size(GTK_WINDOW(window), 640, 420);
  GtkWidget *view = webkit_web_view_new();
  g_signal_connect(view, "load-changed", G_CALLBACK(on_load_changed), app);
  gtk_window_set_child(GTK_WINDOW(window), view);
  gtk_window_present(GTK_WINDOW(window));
  const char *url = g_getenv("FOLIO_WEB_TEST_URL");
  webkit_web_view_load_uri(WEBKIT_WEB_VIEW(view),
                           url == NULL ? "about:blank" : url);
  g_timeout_add_seconds(15, on_timeout, app);
}

int main(int argc, char **argv) {
  GtkApplication *app =
      gtk_application_new("org.folio.WebTest", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  return status;
}
