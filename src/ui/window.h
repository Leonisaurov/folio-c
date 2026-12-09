#pragma once

#include <gtk/gtk.h>

#include "app.h"

#define F_TYPE_WINDOW (f_window_get_type())
G_DECLARE_FINAL_TYPE(FWindow, f_window, F, WINDOW, GtkApplicationWindow)

FWindow *f_window_new(FolioApp *app);
bool f_window_open_vault(FWindow *window, const char *path, GError **error);
void f_window_show_welcome(FWindow *window);
