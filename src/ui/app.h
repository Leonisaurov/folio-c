#pragma once

#include <adwaita.h>

#include "settings/settings.h"

#define F_TYPE_APP (folio_app_get_type())
G_DECLARE_FINAL_TYPE(FolioApp, folio_app, FOLIO, APP, AdwApplication)

FolioApp *folio_app_new(void);
FSettings *folio_app_settings(FolioApp *app);
FState *folio_app_state(FolioApp *app);
void folio_app_set_initial_vault(FolioApp *app, const char *path);
const char *folio_app_initial_vault(FolioApp *app);
