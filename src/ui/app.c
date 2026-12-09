#include "app.h"

#include <string.h>

#include "diagnostics/diagnostics.h"
#include "window.h"

struct _FolioApp {
  AdwApplication parent_instance;
  FSettings *settings;
  FState *state;
  char *initial_vault;
};

G_DEFINE_FINAL_TYPE(FolioApp, folio_app, ADW_TYPE_APPLICATION)

static void folio_app_activate(GApplication *application) {
  FolioApp *self = FOLIO_APP(application);
  GtkWindow *window = gtk_application_get_active_window(GTK_APPLICATION(application));
  if (window == NULL) {
    window = GTK_WINDOW(f_window_new(self));
    const char *vault = self->initial_vault;
    if (vault == NULL) {
      vault = f_state_last_vault(self->state);
    }
    if (vault != NULL && *vault != '\0') {
      GError *error = NULL;
      if (!f_window_open_vault(F_WINDOW(window), vault, &error)) {
        g_clear_error(&error);
        f_window_show_welcome(F_WINDOW(window));
      }
    } else {
      f_window_show_welcome(F_WINDOW(window));
    }
    gtk_window_present(window);
  } else {
    gtk_window_present(window);
  }
  f_diag_startup_report("window-presented");
}

static void folio_app_startup(GApplication *application) {
  GApplicationClass *parent = G_APPLICATION_CLASS(folio_app_parent_class);
  parent->startup(application);
  FolioApp *self = FOLIO_APP(application);
  GError *error = NULL;
  self->settings = f_settings_load(&error);
  if (self->settings == NULL) {
    g_clear_error(&error);
    self->settings = f_settings_load(NULL);
  }
  self->state = f_state_load();
  f_diag_startup_report("app-startup");
}

static void folio_app_shutdown(GApplication *application) {
  FolioApp *self = FOLIO_APP(application);
  if (self->state != NULL) {
    f_state_save(self->state);
  }
  GApplicationClass *parent = G_APPLICATION_CLASS(folio_app_parent_class);
  if (parent->shutdown != NULL) {
    parent->shutdown(application);
  }
}

static void folio_app_dispose(GObject *object) {
  FolioApp *self = FOLIO_APP(object);
  g_clear_pointer(&self->settings, f_settings_free);
  g_clear_pointer(&self->state, f_state_free);
  g_clear_pointer(&self->initial_vault, g_free);
  G_OBJECT_CLASS(folio_app_parent_class)->dispose(object);
}

static void folio_app_class_init(FolioAppClass *klass) {
  GApplicationClass *application_class = G_APPLICATION_CLASS(klass);
  application_class->activate = folio_app_activate;
  application_class->startup = folio_app_startup;
  application_class->shutdown = folio_app_shutdown;
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = folio_app_dispose;
}

static void folio_app_init(FolioApp *self) {
  self->initial_vault = NULL;
}

FolioApp *folio_app_new(void) {
  return g_object_new(F_TYPE_APP, "application-id", "io.github.leonisauro.FolioC",
                      "flags", G_APPLICATION_DEFAULT_FLAGS, NULL);
}

FSettings *folio_app_settings(FolioApp *app) {
  return app->settings;
}

FState *folio_app_state(FolioApp *app) {
  return app->state;
}

void folio_app_set_initial_vault(FolioApp *app, const char *path) {
  g_free(app->initial_vault);
  app->initial_vault = path == NULL ? NULL : g_strdup(path);
}

const char *folio_app_initial_vault(FolioApp *app) {
  return app->initial_vault;
}
